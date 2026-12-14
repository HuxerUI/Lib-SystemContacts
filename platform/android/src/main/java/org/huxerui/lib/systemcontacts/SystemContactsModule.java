package org.huxerui.lib.systemcontacts;

import android.Manifest;
import android.app.Activity;
import android.content.ContentResolver;
import android.content.Context;
import android.content.ContextWrapper;
import android.content.pm.PackageManager;
import android.database.ContentObserver;
import android.database.Cursor;
import android.net.Uri;
import android.os.Handler;
import android.os.Looper;
import android.provider.ContactsContract;
import android.provider.ContactsContract.CommonDataKinds;
import android.provider.ContactsContract.Contacts;
import android.provider.ContactsContract.Data;
import android.provider.ContactsContract.PhoneLookup;

import org.huxerui.HuxerUIPlatformChannel;
import org.huxerui.HuxerUIPlatformModule;
import org.huxerui.HuxerUIView;
import org.huxerui.PlatformPayload;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashMap;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

public final class SystemContactsModule implements HuxerUIPlatformModule {
    public static final class WindowFactory implements HuxerUIPlatformModule.WindowFactory {
        @Override
        public HuxerUIPlatformModule create(
                HuxerUIView view, PlatformPayload options, HuxerUIPlatformChannel.Events events) {
            return new SystemContactsModule(view.getContext(), activityFor(view.getContext()), events);
        }
    }

    public static final class AppFactory implements HuxerUIPlatformModule.Factory {
        @Override
        public HuxerUIPlatformModule create(
                Context context, PlatformPayload options, HuxerUIPlatformChannel.Events events) {
            return new SystemContactsModule(context, null, events);
        }
    }

    static final int FIELD_DISPLAY_NAME = 1 << 0;
    static final int FIELD_STRUCTURED_NAME = 1 << 1;
    static final int FIELD_PHONES = 1 << 2;
    static final int FIELD_EMAILS = 1 << 3;
    static final int FIELD_POSTAL_ADDRESSES = 1 << 4;
    static final int FIELD_ORGANIZATION = 1 << 5;
    static final int FIELD_BIRTHDAY = 1 << 6;
    static final int FIELD_URLS = 1 << 7;
    static final int FIELD_NOTE = 1 << 8;
    static final int FIELD_THUMBNAIL = 1 << 9;

    static final int LABEL_UNKNOWN = 0;
    static final int LABEL_HOME = 1;
    static final int LABEL_WORK = 2;
    static final int LABEL_MOBILE = 3;
    static final int LABEL_MAIN = 4;
    static final int LABEL_HOME_FAX = 5;
    static final int LABEL_WORK_FAX = 6;
    static final int LABEL_PAGER = 7;
    static final int LABEL_OTHER = 8;
    static final int LABEL_CUSTOM = 9;

    private static volatile Handler mainHandler;
    private static final ExecutorService WORKER = Executors.newFixedThreadPool(2);

    private static Handler mainHandler() {
        Handler current = mainHandler;
        if (current == null) {
            current = new Handler(Looper.getMainLooper());
            mainHandler = current;
        }
        return current;
    }

    private final Context context;
    private final Activity activity;
    private final HuxerUIPlatformChannel.Events events;
    private ContentObserver observer;
    private volatile boolean disposed;

    private SystemContactsModule(Context context, Activity activity, HuxerUIPlatformChannel.Events events) {
        this.context = context.getApplicationContext();
        this.activity = activity;
        this.events = events;
    }

    @Override
    public HuxerUIPlatformChannel.Cancellation invoke(
            String method, PlatformPayload input, HuxerUIPlatformChannel.Result result) {
        try {
            switch (method) {
                case "pick":
                    return startPick(input, result);
                case "query":
                    return startQuery(input, result);
                case "get":
                    return startGet(input, result);
                case "thumbnail":
                    return startThumbnail(input, result);
                case "observeStart":
                    startObserve(result);
                    return null;
                case "observeStop":
                    stopObserve();
                    result.complete(PlatformPayload.nullValue());
                    return null;
                default:
                    result.fail("contacts/unsupported", "Unknown contacts operation: " + method, PlatformPayload.nullValue());
                    return null;
            }
        } catch (RuntimeException error) {
            result.fail("contacts/platform", diagnostic(error), PlatformPayload.nullValue());
            return null;
        }
    }

    @Override
    public void dispose() {
        disposed = true;
        stopObserve();
    }

    // Privacy-friendly system picker (zero READ_CONTACTS permission required)
    private HuxerUIPlatformChannel.Cancellation startPick(
            PlatformPayload input, HuxerUIPlatformChannel.Result result) {
        if (activity == null || activity.isFinishing() || activity.isDestroyed()) {
            result.fail("contacts/unavailable", "The originating Android activity is unavailable", PlatformPayload.nullValue());
            return null;
        }
        final Map<String, PlatformPayload> args = input.fields();
        final int fieldMask = args.containsKey("fields") ? (int) args.get("fields").requireInt64() : 0;

        final long requestId = ContactPickerActivity.registerCallback((pickerActivity, cancelled, uri, errorMsg) -> {
            if (disposed) return;
            if (errorMsg != null) {
                mainHandler().post(() -> result.fail("contacts/platform", errorMsg, PlatformPayload.nullValue()));
                return;
            }
            if (cancelled || uri == null) {
                final Map<String, PlatformPayload> out = new HashMap<>();
                out.put("cancelled", PlatformPayload.booleanValue(true));
                out.put("contacts", PlatformPayload.list(Collections.emptyList()));
                mainHandler().post(() -> result.complete(PlatformPayload.object(out)));
                return;
            }
            // Read immediately while the proxy Activity still holds the temporary URI permission grant.
            try {
                final PlatformPayload contact = readPickedContact(pickerActivity.getContentResolver(), uri, fieldMask);
                final Map<String, PlatformPayload> out = new HashMap<>();
                out.put("cancelled", PlatformPayload.booleanValue(false));
                out.put("contacts", PlatformPayload.list(
                        contact != null ? Collections.singletonList(contact) : Collections.emptyList()));
                mainHandler().post(() -> result.complete(PlatformPayload.object(out)));
            } catch (SecurityException error) {
                mainHandler().post(() -> result.fail("contacts/permission_denied", diagnostic(error), PlatformPayload.nullValue()));
            } catch (RuntimeException error) {
                mainHandler().post(() -> result.fail("contacts/platform", diagnostic(error), PlatformPayload.nullValue()));
            }
        });

        mainHandler().post(() -> {
            if (disposed || activity.isFinishing() || activity.isDestroyed()) {
                ContactPickerActivity.cancelCallback(requestId);
                result.fail("contacts/unavailable", "The originating Android activity is unavailable", PlatformPayload.nullValue());
                return;
            }
            try {
                activity.startActivity(ContactPickerActivity.createIntent(activity, requestId));
            } catch (RuntimeException error) {
                ContactPickerActivity.cancelCallback(requestId);
                result.fail("contacts/platform", diagnostic(error), PlatformPayload.nullValue());
            }
        });

        return () -> ContactPickerActivity.cancelCallback(requestId);
    }

    private PlatformPayload readPickedContact(ContentResolver resolver, Uri contactUri, int fieldMask) {
        final ContactBuilder builder = new ContactBuilder();
        try (Cursor c = resolver.query(
                contactUri,
                new String[]{
                        Contacts._ID,
                        Contacts.LOOKUP_KEY,
                        Contacts.DISPLAY_NAME_PRIMARY,
                        Contacts.PHOTO_THUMBNAIL_URI
                },
                null, null, null)) {
            if (c == null || !c.moveToFirst()) {
                return null;
            }
            builder.contactId = c.getLong(0);
            builder.lookupKey = c.getString(1);
            builder.displayName = nonNull(c.getString(2));
            builder.hasThumbnail = c.getString(3) != null;
        }

        // Contacts.Entity sub-URI inherits the temporary URI read grant from ACTION_PICK without READ_CONTACTS.
        if ((fieldMask & ~FIELD_DISPLAY_NAME & ~FIELD_THUMBNAIL) != 0) {
            final Uri entityUri = Uri.withAppendedPath(contactUri, Contacts.Entity.CONTENT_DIRECTORY);
            try (Cursor dc = resolver.query(
                    entityUri,
                    new String[]{
                            Contacts.Entity.MIMETYPE,
                            Contacts.Entity.DATA1,
                            Contacts.Entity.DATA2,
                            Contacts.Entity.DATA3,
                            Contacts.Entity.DATA4,
                            Contacts.Entity.DATA5,
                            Contacts.Entity.DATA6,
                            Contacts.Entity.DATA7,
                            Contacts.Entity.DATA8,
                            Contacts.Entity.DATA9,
                            Contacts.Entity.DATA10,
                            Contacts.Entity.IS_PRIMARY
                    },
                    null, null, null)) {
                if (dc != null) {
                    while (dc.moveToNext()) {
                        applyDataRow(builder, dc, fieldMask, 0);
                    }
                }
            } catch (SecurityException ignored) {
                // Some OEM pickers restrict Entity sub-URI; still return display_name + id cleanly.
            }
        }

        if ((fieldMask & FIELD_THUMBNAIL) != 0) {
            builder.thumbnailBytes = readPhotoBytes(resolver, contactUri);
            if (builder.thumbnailBytes != null) {
                builder.hasThumbnail = true;
            }
        }

        return builder.toPayload(fieldMask, true);
    }

    // Read-only store queries (requires READ_CONTACTS)
    private boolean hasReadPermission() {
        return context.checkSelfPermission(Manifest.permission.READ_CONTACTS) == PackageManager.PERMISSION_GRANTED;
    }

    private HuxerUIPlatformChannel.Cancellation startQuery(
            PlatformPayload input, HuxerUIPlatformChannel.Result result) {
        if (!hasReadPermission()) {
            result.fail("contacts/permission_denied", "READ_CONTACTS permission is not granted", PlatformPayload.nullValue());
            return null;
        }
        final Map<String, PlatformPayload> args = input.fields();
        final String queryText = args.containsKey("queryText") ? args.get("queryText").requireString() : "";
        final String phoneFilter = args.containsKey("phoneFilter") ? args.get("phoneFilter").requireString() : null;
        final String emailFilter = args.containsKey("emailFilter") ? args.get("emailFilter").requireString() : null;
        final boolean requirePhone = args.containsKey("requirePhone") && args.get("requirePhone").requireBoolean();
        final boolean requireEmail = args.containsKey("requireEmail") && args.get("requireEmail").requireBoolean();
        final int sortOrder = args.containsKey("sortOrder") ? (int) args.get("sortOrder").requireInt64() : 0;
        final int fieldMask = args.containsKey("fields") ? (int) args.get("fields").requireInt64() : 0;
        final int pageSize = args.containsKey("pageSize") ? (int) args.get("pageSize").requireInt64() : 50;
        final int offset = args.containsKey("offset") ? (int) args.get("offset").requireInt64() : 0;

        WORKER.execute(() -> {
            if (disposed) return;
            try {
                final PlatformPayload payload = executeQuery(
                        queryText, phoneFilter, emailFilter, requirePhone, requireEmail,
                        sortOrder, fieldMask, pageSize, offset);
                mainHandler().post(() -> {
                    if (!disposed) result.complete(payload);
                });
            } catch (SecurityException error) {
                mainHandler().post(() -> {
                    if (!disposed) result.fail("contacts/permission_denied", diagnostic(error), PlatformPayload.nullValue());
                });
            } catch (RuntimeException error) {
                mainHandler().post(() -> {
                    if (!disposed) result.fail("contacts/platform", diagnostic(error), PlatformPayload.nullValue());
                });
            }
        });
        return null;
    }

    private PlatformPayload executeQuery(
            String queryText, String phoneFilter, String emailFilter,
            boolean requirePhone, boolean requireEmail,
            int sortOrder, int fieldMask, int pageSize, int offset) {
        final ContentResolver resolver = context.getContentResolver();

        // Pre-filter contact IDs for email or targeted phone lookup when requested.
        Set<Long> allowedIds = null;
        if (phoneFilter != null && !phoneFilter.isEmpty()) {
            allowedIds = findContactIdsByPhone(resolver, phoneFilter);
        }
        if (emailFilter != null && !emailFilter.isEmpty()) {
            final Set<Long> emailIds = findContactIdsByEmail(resolver, emailFilter);
            allowedIds = intersect(allowedIds, emailIds);
        } else if (requireEmail) {
            final Set<Long> emailIds = findContactIdsWithEmail(resolver);
            allowedIds = intersect(allowedIds, emailIds);
        }

        if (allowedIds != null && allowedIds.isEmpty()) {
            return emptyPagePayload(0);
        }

        final Uri queryUri = (queryText != null && !queryText.isEmpty())
                ? Uri.withAppendedPath(Contacts.CONTENT_FILTER_URI, Uri.encode(queryText))
                : Contacts.CONTENT_URI;

        final String selection = requirePhone ? (Contacts.HAS_PHONE_NUMBER + " > 0") : null;
        final String sqlSort = sortOrder == 3
                ? Contacts.DISPLAY_NAME_ALTERNATIVE + " COLLATE NOCASE ASC"
                : Contacts.DISPLAY_NAME_PRIMARY + " COLLATE NOCASE ASC";

        final List<ContactBuilder> matched = new ArrayList<>();
        try (Cursor c = resolver.query(
                queryUri,
                new String[]{
                        Contacts._ID,
                        Contacts.LOOKUP_KEY,
                        Contacts.DISPLAY_NAME_PRIMARY,
                        Contacts.PHOTO_THUMBNAIL_URI
                },
                selection, null, sqlSort)) {
            if (c != null) {
                while (c.moveToNext()) {
                    final long id = c.getLong(0);
                    if (allowedIds != null && !allowedIds.contains(id)) continue;
                    final ContactBuilder b = new ContactBuilder();
                    b.contactId = id;
                    b.lookupKey = c.getString(1);
                    b.displayName = nonNull(c.getString(2));
                    b.hasThumbnail = c.getString(3) != null;
                    matched.add(b);
                }
            }
        }

        final int total = matched.size();
        final int start = Math.min(offset, total);
        final int end = Math.min(start + pageSize, total);
        final List<ContactBuilder> pageItems = matched.subList(start, end);

        if (!pageItems.isEmpty() && (fieldMask & ~FIELD_DISPLAY_NAME & ~FIELD_THUMBNAIL) != 0) {
            populateDataRowsBatch(resolver, pageItems, fieldMask);
        }
        if ((fieldMask & FIELD_THUMBNAIL) != 0) {
            for (ContactBuilder b : pageItems) {
                if (b.hasThumbnail) {
                    final Uri uri = Contacts.getLookupUri(b.contactId, b.lookupKey);
                    b.thumbnailBytes = readPhotoBytes(resolver, uri != null ? uri : Uri.withAppendedPath(Contacts.CONTENT_URI, String.valueOf(b.contactId)));
                }
            }
        }

        final List<PlatformPayload> outList = new ArrayList<>(pageItems.size());
        for (ContactBuilder b : pageItems) {
            outList.add(b.toPayload(fieldMask, (fieldMask & FIELD_THUMBNAIL) != 0));
        }

        final Map<String, PlatformPayload> out = new HashMap<>();
        out.put("contacts", PlatformPayload.list(outList));
        out.put("totalCount", PlatformPayload.int64(total));
        out.put("hasMore", PlatformPayload.booleanValue(end < total));
        out.put("nextOffset", PlatformPayload.int64(end));
        return PlatformPayload.object(out);
    }

    private HuxerUIPlatformChannel.Cancellation startGet(
            PlatformPayload input, HuxerUIPlatformChannel.Result result) {
        if (!hasReadPermission()) {
            result.fail("contacts/permission_denied", "READ_CONTACTS permission is not granted", PlatformPayload.nullValue());
            return null;
        }
        final Map<String, PlatformPayload> args = input.fields();
        final String encodedId = args.get("id").requireString();
        final int fieldMask = args.containsKey("fields") ? (int) args.get("fields").requireInt64() : 0;

        WORKER.execute(() -> {
            if (disposed) return;
            try {
                final ContentResolver resolver = context.getContentResolver();
                final Uri contactUri = resolveContactUri(resolver, encodedId);
                if (contactUri == null) {
                    mainHandler().post(() -> {
                        if (!disposed) result.fail("contacts/not_found", "Contact was not found", PlatformPayload.nullValue());
                    });
                    return;
                }
                final ContactBuilder builder = readContactHeader(resolver, contactUri);
                if (builder == null) {
                    mainHandler().post(() -> {
                        if (!disposed) result.fail("contacts/not_found", "Contact was not found", PlatformPayload.nullValue());
                    });
                    return;
                }
                if ((fieldMask & ~FIELD_DISPLAY_NAME & ~FIELD_THUMBNAIL) != 0) {
                    populateDataRowsBatch(resolver, Collections.singletonList(builder), fieldMask);
                }
                if ((fieldMask & FIELD_THUMBNAIL) != 0 && builder.hasThumbnail) {
                    builder.thumbnailBytes = readPhotoBytes(resolver, contactUri);
                }
                final PlatformPayload payload = builder.toPayload(fieldMask, (fieldMask & FIELD_THUMBNAIL) != 0);
                mainHandler().post(() -> {
                    if (!disposed) result.complete(payload);
                });
            } catch (SecurityException error) {
                mainHandler().post(() -> {
                    if (!disposed) result.fail("contacts/permission_denied", diagnostic(error), PlatformPayload.nullValue());
                });
            } catch (RuntimeException error) {
                mainHandler().post(() -> {
                    if (!disposed) result.fail("contacts/platform", diagnostic(error), PlatformPayload.nullValue());
                });
            }
        });
        return null;
    }

    private HuxerUIPlatformChannel.Cancellation startThumbnail(
            PlatformPayload input, HuxerUIPlatformChannel.Result result) {
        if (!hasReadPermission()) {
            result.fail("contacts/permission_denied", "READ_CONTACTS permission is not granted", PlatformPayload.nullValue());
            return null;
        }
        final String encodedId = input.fields().get("id").requireString();

        WORKER.execute(() -> {
            if (disposed) return;
            try {
                final ContentResolver resolver = context.getContentResolver();
                final Uri contactUri = resolveContactUri(resolver, encodedId);
                if (contactUri == null || readContactHeader(resolver, contactUri) == null) {
                    mainHandler().post(() -> {
                        if (!disposed) result.fail("contacts/not_found", "Contact was not found", PlatformPayload.nullValue());
                    });
                    return;
                }
                final byte[] bytes = readPhotoBytes(resolver, contactUri);
                final PlatformPayload payload = bytes != null ? PlatformPayload.bytes(bytes) : PlatformPayload.nullValue();
                mainHandler().post(() -> {
                    if (!disposed) result.complete(payload);
                });
            } catch (SecurityException error) {
                mainHandler().post(() -> {
                    if (!disposed) result.fail("contacts/permission_denied", diagnostic(error), PlatformPayload.nullValue());
                });
            } catch (RuntimeException error) {
                mainHandler().post(() -> {
                    if (!disposed) result.fail("contacts/platform", diagnostic(error), PlatformPayload.nullValue());
                });
            }
        });
        return null;
    }

    // Store change observation
    private void startObserve(HuxerUIPlatformChannel.Result result) {
        if (observer == null) {
            observer = new ContentObserver(mainHandler()) {
                @Override
                public void onChange(boolean selfChange) {
                    if (!disposed && events != null) {
                        events.emit("changed", PlatformPayload.nullValue());
                    }
                }
            };
            try {
                context.getContentResolver().registerContentObserver(Contacts.CONTENT_URI, true, observer);
            } catch (SecurityException error) {
                observer = null;
                result.fail("contacts/permission_denied", diagnostic(error), PlatformPayload.nullValue());
                return;
            }
        }
        result.complete(PlatformPayload.nullValue());
    }

    private void stopObserve() {
        if (observer != null) {
            try {
                context.getContentResolver().unregisterContentObserver(observer);
            } catch (RuntimeException ignored) {
            }
            observer = null;
        }
    }

    // ContactsContract query helpers
    private static Set<Long> findContactIdsByPhone(ContentResolver resolver, String phone) {
        final Set<Long> ids = new HashSet<>();
        final Uri uri = Uri.withAppendedPath(PhoneLookup.CONTENT_FILTER_URI, Uri.encode(phone));
        try (Cursor c = resolver.query(uri, new String[]{PhoneLookup.CONTACT_ID}, null, null, null)) {
            if (c != null) {
                while (c.moveToNext()) ids.add(c.getLong(0));
            }
        }
        return ids;
    }

    private static Set<Long> findContactIdsByEmail(ContentResolver resolver, String email) {
        final Set<Long> ids = new HashSet<>();
        final Uri uri = Uri.withAppendedPath(CommonDataKinds.Email.CONTENT_FILTER_URI, Uri.encode(email));
        try (Cursor c = resolver.query(uri, new String[]{CommonDataKinds.Email.CONTACT_ID}, null, null, null)) {
            if (c != null) {
                while (c.moveToNext()) ids.add(c.getLong(0));
            }
        }
        return ids;
    }

    private static Set<Long> findContactIdsWithEmail(ContentResolver resolver) {
        final Set<Long> ids = new HashSet<>();
        try (Cursor c = resolver.query(
                CommonDataKinds.Email.CONTENT_URI,
                new String[]{CommonDataKinds.Email.CONTACT_ID},
                null, null, null)) {
            if (c != null) {
                while (c.moveToNext()) ids.add(c.getLong(0));
            }
        }
        return ids;
    }

    private static Set<Long> intersect(Set<Long> a, Set<Long> b) {
        if (a == null) return b;
        a.retainAll(b);
        return a;
    }

    private static Uri resolveContactUri(ContentResolver resolver, String encodedId) {
        if (encodedId.startsWith("lookup:")) {
            final String lookupKey = encodedId.substring("lookup:".length());
            final Uri lookupUri = Uri.withAppendedPath(Contacts.CONTENT_LOOKUP_URI, Uri.encode(lookupKey));
            return Contacts.lookupContact(resolver, lookupUri);
        }
        if (encodedId.startsWith("id:")) {
            final String rawId = encodedId.substring("id:".length());
            return Uri.withAppendedPath(Contacts.CONTENT_URI, Uri.encode(rawId));
        }
        return null;
    }

    private static ContactBuilder readContactHeader(ContentResolver resolver, Uri contactUri) {
        try (Cursor c = resolver.query(
                contactUri,
                new String[]{
                        Contacts._ID,
                        Contacts.LOOKUP_KEY,
                        Contacts.DISPLAY_NAME_PRIMARY,
                        Contacts.PHOTO_THUMBNAIL_URI
                },
                null, null, null)) {
            if (c == null || !c.moveToFirst()) return null;
            final ContactBuilder b = new ContactBuilder();
            b.contactId = c.getLong(0);
            b.lookupKey = c.getString(1);
            b.displayName = nonNull(c.getString(2));
            b.hasThumbnail = c.getString(3) != null;
            return b;
        }
    }

    private static void populateDataRowsBatch(
            ContentResolver resolver, List<ContactBuilder> items, int fieldMask) {
        final List<String> mimeTypes = requestedMimeTypes(fieldMask);
        if (mimeTypes.isEmpty()) return;

        final Map<Long, ContactBuilder> byId = new LinkedHashMap<>();
        for (ContactBuilder b : items) {
            byId.put(b.contactId, b);
        }

        final StringBuilder inIds = new StringBuilder();
        final List<String> selectionArgs = new ArrayList<>(items.size() + mimeTypes.size());
        for (int i = 0; i < items.size(); ++i) {
            if (i > 0) inIds.append(',');
            inIds.append('?');
            selectionArgs.add(String.valueOf(items.get(i).contactId));
        }
        final StringBuilder inMimes = new StringBuilder();
        for (int i = 0; i < mimeTypes.size(); ++i) {
            if (i > 0) inMimes.append(',');
            inMimes.append('?');
            selectionArgs.add(mimeTypes.get(i));
        }

        final String selection = Data.CONTACT_ID + " IN (" + inIds + ") AND " + Data.MIMETYPE + " IN (" + inMimes + ")";
        try (Cursor dc = resolver.query(
                Data.CONTENT_URI,
                new String[]{
                        Data.CONTACT_ID,
                        Data.MIMETYPE,
                        Data.DATA1,
                        Data.DATA2,
                        Data.DATA3,
                        Data.DATA4,
                        Data.DATA5,
                        Data.DATA6,
                        Data.DATA7,
                        Data.DATA8,
                        Data.DATA9,
                        Data.DATA10,
                        Data.IS_PRIMARY
                },
                selection,
                selectionArgs.toArray(new String[0]),
                null)) {
            if (dc != null) {
                while (dc.moveToNext()) {
                    final ContactBuilder builder = byId.get(dc.getLong(0));
                    if (builder != null) {
                        applyDataRow(builder, dc, fieldMask, 1);
                    }
                }
            }
        }
    }

    static List<String> requestedMimeTypes(int fieldMask) {
        final List<String> mimes = new ArrayList<>();
        if ((fieldMask & FIELD_STRUCTURED_NAME) != 0) {
            mimes.add(CommonDataKinds.StructuredName.CONTENT_ITEM_TYPE);
            mimes.add(CommonDataKinds.Nickname.CONTENT_ITEM_TYPE);
        }
        if ((fieldMask & FIELD_PHONES) != 0) mimes.add(CommonDataKinds.Phone.CONTENT_ITEM_TYPE);
        if ((fieldMask & FIELD_EMAILS) != 0) mimes.add(CommonDataKinds.Email.CONTENT_ITEM_TYPE);
        if ((fieldMask & FIELD_POSTAL_ADDRESSES) != 0) mimes.add(CommonDataKinds.StructuredPostal.CONTENT_ITEM_TYPE);
        if ((fieldMask & FIELD_ORGANIZATION) != 0) mimes.add(CommonDataKinds.Organization.CONTENT_ITEM_TYPE);
        if ((fieldMask & FIELD_BIRTHDAY) != 0) mimes.add(CommonDataKinds.Event.CONTENT_ITEM_TYPE);
        if ((fieldMask & FIELD_URLS) != 0) mimes.add(CommonDataKinds.Website.CONTENT_ITEM_TYPE);
        if ((fieldMask & FIELD_NOTE) != 0) mimes.add(CommonDataKinds.Note.CONTENT_ITEM_TYPE);
        return mimes;
    }

    private static void applyDataRow(ContactBuilder b, Cursor c, int fieldMask, int mimeCol) {
        final String mime = c.getString(mimeCol);
        if (mime == null) return;
        final String d1 = nonNull(c.getString(mimeCol + 1));
        final String d2 = nonNull(c.getString(mimeCol + 2));
        final String d3 = nonNull(c.getString(mimeCol + 3));
        final String d4 = nonNull(c.getString(mimeCol + 4));
        final String d5 = nonNull(c.getString(mimeCol + 5));
        final String d6 = nonNull(c.getString(mimeCol + 6));
        final String d7 = nonNull(c.getString(mimeCol + 7));
        final String d8 = nonNull(c.getString(mimeCol + 8));
        final String d9 = nonNull(c.getString(mimeCol + 9));
        final String d10 = nonNull(c.getString(mimeCol + 10));
        final boolean isPrimary = c.getInt(mimeCol + 11) != 0;

        switch (mime) {
            case CommonDataKinds.StructuredName.CONTENT_ITEM_TYPE:
                if ((fieldMask & FIELD_STRUCTURED_NAME) != 0) {
                    b.hasStructuredName = true;
                    b.givenName = d2;
                    b.familyName = d3;
                    b.prefix = d4;
                    b.middleName = d5;
                    b.suffix = d6;
                    b.phoneticGivenName = d7;
                    b.phoneticMiddleName = d8;
                    b.phoneticFamilyName = d9;
                }
                break;
            case CommonDataKinds.Nickname.CONTENT_ITEM_TYPE:
                if ((fieldMask & FIELD_STRUCTURED_NAME) != 0 && !d1.isEmpty()) {
                    b.hasStructuredName = true;
                    b.nickname = d1;
                }
                break;
            case CommonDataKinds.Phone.CONTENT_ITEM_TYPE:
                if ((fieldMask & FIELD_PHONES) != 0 && !d1.isEmpty()) {
                    final int type = parseIntOrZero(d2);
                    final Map<String, PlatformPayload> item = new HashMap<>();
                    item.put("value", PlatformPayload.string(d1));
                    if (!d4.isEmpty()) item.put("normalized", PlatformPayload.string(d4));
                    item.put("labelKind", PlatformPayload.int64(mapPhoneLabel(type)));
                    item.put("customLabel", PlatformPayload.string(type == CommonDataKinds.Phone.TYPE_CUSTOM ? d3 : ""));
                    item.put("primary", PlatformPayload.booleanValue(isPrimary));
                    b.phones.add(PlatformPayload.object(item));
                }
                break;
            case CommonDataKinds.Email.CONTENT_ITEM_TYPE:
                if ((fieldMask & FIELD_EMAILS) != 0 && !d1.isEmpty()) {
                    final int type = parseIntOrZero(d2);
                    final Map<String, PlatformPayload> item = new HashMap<>();
                    item.put("value", PlatformPayload.string(d1));
                    item.put("labelKind", PlatformPayload.int64(mapGenericLabel(type)));
                    item.put("customLabel", PlatformPayload.string(type == CommonDataKinds.Email.TYPE_CUSTOM ? d3 : ""));
                    item.put("primary", PlatformPayload.booleanValue(isPrimary));
                    b.emails.add(PlatformPayload.object(item));
                }
                break;
            case CommonDataKinds.StructuredPostal.CONTENT_ITEM_TYPE:
                if ((fieldMask & FIELD_POSTAL_ADDRESSES) != 0) {
                    final int type = parseIntOrZero(d2);
                    final Map<String, PlatformPayload> item = new HashMap<>();
                    item.put("formatted", PlatformPayload.string(d1));
                    item.put("street", PlatformPayload.string(d4));
                    item.put("city", PlatformPayload.string(d7));
                    item.put("region", PlatformPayload.string(d8));
                    item.put("postalCode", PlatformPayload.string(d9));
                    item.put("country", PlatformPayload.string(d10));
                    item.put("labelKind", PlatformPayload.int64(mapGenericLabel(type)));
                    item.put("customLabel", PlatformPayload.string(type == CommonDataKinds.StructuredPostal.TYPE_CUSTOM ? d3 : ""));
                    b.addresses.add(PlatformPayload.object(item));
                }
                break;
            case CommonDataKinds.Organization.CONTENT_ITEM_TYPE:
                if ((fieldMask & FIELD_ORGANIZATION) != 0) {
                    if (!d1.isEmpty() || !d4.isEmpty() || !d5.isEmpty()) {
                        b.company = d1;
                        b.jobTitle = d4;
                        b.department = d5;
                    }
                }
                break;
            case CommonDataKinds.Event.CONTENT_ITEM_TYPE:
                if ((fieldMask & FIELD_BIRTHDAY) != 0 && parseIntOrZero(d2) == CommonDataKinds.Event.TYPE_BIRTHDAY) {
                    if (!d1.isEmpty()) {
                        b.birthdayRaw = d1;
                    }
                }
                break;
            case CommonDataKinds.Website.CONTENT_ITEM_TYPE:
                if ((fieldMask & FIELD_URLS) != 0 && !d1.isEmpty()) {
                    final int type = parseIntOrZero(d2);
                    final Map<String, PlatformPayload> item = new HashMap<>();
                    item.put("value", PlatformPayload.string(d1));
                    item.put("labelKind", PlatformPayload.int64(mapWebsiteLabel(type)));
                    item.put("customLabel", PlatformPayload.string(type == CommonDataKinds.Website.TYPE_CUSTOM ? d3 : ""));
                    b.urls.add(PlatformPayload.object(item));
                }
                break;
            case CommonDataKinds.Note.CONTENT_ITEM_TYPE:
                if ((fieldMask & FIELD_NOTE) != 0 && !d1.isEmpty()) {
                    b.note = d1;
                }
                break;
            default:
                break;
        }
    }

    private static byte[] readPhotoBytes(ContentResolver resolver, Uri contactUri) {
        try (InputStream stream = Contacts.openContactPhotoInputStream(resolver, contactUri, false)) {
            if (stream == null) return null;
            final ByteArrayOutputStream out = new ByteArrayOutputStream();
            final byte[] buf = new byte[4096];
            int read;
            while ((read = stream.read(buf)) > 0) {
                out.write(buf, 0, read);
            }
            return out.size() > 0 ? out.toByteArray() : null;
        } catch (IOException | SecurityException error) {
            return null;
        }
    }

    static int mapPhoneLabel(int type) {
        switch (type) {
            case CommonDataKinds.Phone.TYPE_HOME: return LABEL_HOME;
            case CommonDataKinds.Phone.TYPE_WORK: return LABEL_WORK;
            case CommonDataKinds.Phone.TYPE_MOBILE: return LABEL_MOBILE;
            case CommonDataKinds.Phone.TYPE_MAIN: return LABEL_MAIN;
            case CommonDataKinds.Phone.TYPE_FAX_HOME: return LABEL_HOME_FAX;
            case CommonDataKinds.Phone.TYPE_FAX_WORK: return LABEL_WORK_FAX;
            case CommonDataKinds.Phone.TYPE_PAGER: return LABEL_PAGER;
            case CommonDataKinds.Phone.TYPE_OTHER: return LABEL_OTHER;
            case CommonDataKinds.Phone.TYPE_CUSTOM: return LABEL_CUSTOM;
            default: return LABEL_UNKNOWN;
        }
    }

    static int mapGenericLabel(int type) {
        switch (type) {
            case CommonDataKinds.Email.TYPE_HOME: return LABEL_HOME;
            case CommonDataKinds.Email.TYPE_WORK: return LABEL_WORK;
            case CommonDataKinds.Email.TYPE_MOBILE: return LABEL_MOBILE;
            case CommonDataKinds.Email.TYPE_OTHER: return LABEL_OTHER;
            case CommonDataKinds.Email.TYPE_CUSTOM: return LABEL_CUSTOM;
            default: return LABEL_UNKNOWN;
        }
    }

    static int mapWebsiteLabel(int type) {
        switch (type) {
            case CommonDataKinds.Website.TYPE_HOME:
            case CommonDataKinds.Website.TYPE_HOMEPAGE: return LABEL_HOME;
            case CommonDataKinds.Website.TYPE_WORK: return LABEL_WORK;
            case CommonDataKinds.Website.TYPE_OTHER: return LABEL_OTHER;
            case CommonDataKinds.Website.TYPE_CUSTOM: return LABEL_CUSTOM;
            default: return LABEL_UNKNOWN;
        }
    }

    private static PlatformPayload emptyPagePayload(int total) {
        final Map<String, PlatformPayload> out = new HashMap<>();
        out.put("contacts", PlatformPayload.list(Collections.emptyList()));
        out.put("totalCount", PlatformPayload.int64(total));
        out.put("hasMore", PlatformPayload.booleanValue(false));
        out.put("nextOffset", PlatformPayload.int64(0));
        return PlatformPayload.object(out);
    }

    static int parseIntOrZero(String value) {
        try {
            return Integer.parseInt(value);
        } catch (NumberFormatException ignored) {
            return 0;
        }
    }

    private static String nonNull(String value) {
        return value != null ? value : "";
    }

    private static String diagnostic(Throwable error) {
        final String msg = error.getMessage();
        return (msg != null && !msg.isEmpty()) ? msg : error.getClass().getSimpleName();
    }

    private static Activity activityFor(Context ctx) {
        Context current = ctx;
        while (current instanceof ContextWrapper) {
            if (current instanceof Activity) return (Activity) current;
            current = ((ContextWrapper) current).getBaseContext();
        }
        return null;
    }

    private static final class ContactBuilder {
        long contactId;
        String lookupKey;
        String displayName = "";
        boolean hasStructuredName;
        String prefix = "";
        String givenName = "";
        String middleName = "";
        String familyName = "";
        String suffix = "";
        String nickname = "";
        String phoneticGivenName = "";
        String phoneticMiddleName = "";
        String phoneticFamilyName = "";
        final List<PlatformPayload> phones = new ArrayList<>();
        final List<PlatformPayload> emails = new ArrayList<>();
        final List<PlatformPayload> addresses = new ArrayList<>();
        String company = "";
        String department = "";
        String jobTitle = "";
        String birthdayRaw;
        final List<PlatformPayload> urls = new ArrayList<>();
        String note;
        boolean hasThumbnail;
        byte[] thumbnailBytes;

        PlatformPayload toPayload(int requestedFields, boolean includeThumbnail) {
            final Map<String, PlatformPayload> m = new HashMap<>();
            if (lookupKey != null && !lookupKey.isEmpty()) {
                m.put("id", PlatformPayload.string("lookup:" + lookupKey));
            } else if (contactId > 0) {
                m.put("id", PlatformPayload.string("id:" + contactId));
            }
            m.put("displayName", PlatformPayload.string(displayName));
            int populated = requestedFields;
            if (!includeThumbnail) {
                populated &= ~FIELD_THUMBNAIL;
            }
            m.put("populatedFields", PlatformPayload.int64(populated));

            if ((requestedFields & FIELD_STRUCTURED_NAME) != 0 && hasStructuredName) {
                final Map<String, PlatformPayload> n = new HashMap<>();
                n.put("prefix", PlatformPayload.string(prefix));
                n.put("given", PlatformPayload.string(givenName));
                n.put("middle", PlatformPayload.string(middleName));
                n.put("family", PlatformPayload.string(familyName));
                n.put("suffix", PlatformPayload.string(suffix));
                n.put("nickname", PlatformPayload.string(nickname));
                n.put("phoneticGiven", PlatformPayload.string(phoneticGivenName));
                n.put("phoneticMiddle", PlatformPayload.string(phoneticMiddleName));
                n.put("phoneticFamily", PlatformPayload.string(phoneticFamilyName));
                m.put("name", PlatformPayload.object(n));
            }
            if ((requestedFields & FIELD_PHONES) != 0) {
                m.put("phones", PlatformPayload.list(phones));
            }
            if ((requestedFields & FIELD_EMAILS) != 0) {
                m.put("emails", PlatformPayload.list(emails));
            }
            if ((requestedFields & FIELD_POSTAL_ADDRESSES) != 0) {
                m.put("addresses", PlatformPayload.list(addresses));
            }
            if ((requestedFields & FIELD_ORGANIZATION) != 0 &&
                    (!company.isEmpty() || !department.isEmpty() || !jobTitle.isEmpty())) {
                final Map<String, PlatformPayload> org = new HashMap<>();
                org.put("company", PlatformPayload.string(company));
                org.put("department", PlatformPayload.string(department));
                org.put("jobTitle", PlatformPayload.string(jobTitle));
                m.put("organization", PlatformPayload.object(org));
            }
            if ((requestedFields & FIELD_BIRTHDAY) != 0 && birthdayRaw != null && !birthdayRaw.isEmpty()) {
                m.put("birthday", PlatformPayload.string(birthdayRaw));
            }
            if ((requestedFields & FIELD_URLS) != 0) {
                m.put("urls", PlatformPayload.list(urls));
            }
            if ((requestedFields & FIELD_NOTE) != 0 && note != null && !note.isEmpty()) {
                m.put("note", PlatformPayload.string(note));
            }
            m.put("hasThumbnail", PlatformPayload.booleanValue(hasThumbnail));
            if (includeThumbnail && thumbnailBytes != null && thumbnailBytes.length > 0) {
                m.put("thumbnail", PlatformPayload.bytes(thumbnailBytes));
            }
            return PlatformPayload.object(m);
        }
    }
}
