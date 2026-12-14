package org.huxerui.lib.systemcontacts;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;

import android.provider.ContactsContract.CommonDataKinds;

import org.junit.Test;

import java.util.List;

public final class SystemContactsModuleTest {
    @Test
    public void requestedMimeTypesRespectsFieldProjectionMask() {
        final List<String> displayOnly = SystemContactsModule.requestedMimeTypes(
                SystemContactsModule.FIELD_DISPLAY_NAME | SystemContactsModule.FIELD_THUMBNAIL);
        assertTrue(displayOnly.isEmpty());

        final List<String> communication = SystemContactsModule.requestedMimeTypes(
                SystemContactsModule.FIELD_DISPLAY_NAME |
                SystemContactsModule.FIELD_PHONES |
                SystemContactsModule.FIELD_EMAILS);
        assertEquals(2, communication.size());
        assertTrue(communication.contains(CommonDataKinds.Phone.CONTENT_ITEM_TYPE));
        assertTrue(communication.contains(CommonDataKinds.Email.CONTENT_ITEM_TYPE));
        assertFalse(communication.contains(CommonDataKinds.Note.CONTENT_ITEM_TYPE));

        final int allMask = SystemContactsModule.FIELD_STRUCTURED_NAME |
                SystemContactsModule.FIELD_PHONES |
                SystemContactsModule.FIELD_EMAILS |
                SystemContactsModule.FIELD_POSTAL_ADDRESSES |
                SystemContactsModule.FIELD_ORGANIZATION |
                SystemContactsModule.FIELD_BIRTHDAY |
                SystemContactsModule.FIELD_URLS |
                SystemContactsModule.FIELD_NOTE;
        final List<String> allMimes = SystemContactsModule.requestedMimeTypes(allMask);
        assertEquals(9, allMimes.size());
        assertTrue(allMimes.contains(CommonDataKinds.StructuredName.CONTENT_ITEM_TYPE));
        assertTrue(allMimes.contains(CommonDataKinds.Nickname.CONTENT_ITEM_TYPE));
        assertTrue(allMimes.contains(CommonDataKinds.StructuredPostal.CONTENT_ITEM_TYPE));
        assertTrue(allMimes.contains(CommonDataKinds.Organization.CONTENT_ITEM_TYPE));
        assertTrue(allMimes.contains(CommonDataKinds.Event.CONTENT_ITEM_TYPE));
        assertTrue(allMimes.contains(CommonDataKinds.Website.CONTENT_ITEM_TYPE));
        assertTrue(allMimes.contains(CommonDataKinds.Note.CONTENT_ITEM_TYPE));
    }

    @Test
    public void labelMappingsMatchPortableEnumValues() {
        assertEquals(SystemContactsModule.LABEL_HOME, SystemContactsModule.mapPhoneLabel(CommonDataKinds.Phone.TYPE_HOME));
        assertEquals(SystemContactsModule.LABEL_WORK, SystemContactsModule.mapPhoneLabel(CommonDataKinds.Phone.TYPE_WORK));
        assertEquals(SystemContactsModule.LABEL_MOBILE, SystemContactsModule.mapPhoneLabel(CommonDataKinds.Phone.TYPE_MOBILE));
        assertEquals(SystemContactsModule.LABEL_MAIN, SystemContactsModule.mapPhoneLabel(CommonDataKinds.Phone.TYPE_MAIN));
        assertEquals(SystemContactsModule.LABEL_HOME_FAX, SystemContactsModule.mapPhoneLabel(CommonDataKinds.Phone.TYPE_FAX_HOME));
        assertEquals(SystemContactsModule.LABEL_WORK_FAX, SystemContactsModule.mapPhoneLabel(CommonDataKinds.Phone.TYPE_FAX_WORK));
        assertEquals(SystemContactsModule.LABEL_PAGER, SystemContactsModule.mapPhoneLabel(CommonDataKinds.Phone.TYPE_PAGER));
        assertEquals(SystemContactsModule.LABEL_OTHER, SystemContactsModule.mapPhoneLabel(CommonDataKinds.Phone.TYPE_OTHER));
        assertEquals(SystemContactsModule.LABEL_CUSTOM, SystemContactsModule.mapPhoneLabel(CommonDataKinds.Phone.TYPE_CUSTOM));
        assertEquals(SystemContactsModule.LABEL_UNKNOWN, SystemContactsModule.mapPhoneLabel(999));

        assertEquals(SystemContactsModule.LABEL_HOME, SystemContactsModule.mapGenericLabel(CommonDataKinds.Email.TYPE_HOME));
        assertEquals(SystemContactsModule.LABEL_WORK, SystemContactsModule.mapGenericLabel(CommonDataKinds.Email.TYPE_WORK));
        assertEquals(SystemContactsModule.LABEL_MOBILE, SystemContactsModule.mapGenericLabel(CommonDataKinds.Email.TYPE_MOBILE));
        assertEquals(SystemContactsModule.LABEL_OTHER, SystemContactsModule.mapGenericLabel(CommonDataKinds.Email.TYPE_OTHER));
        assertEquals(SystemContactsModule.LABEL_CUSTOM, SystemContactsModule.mapGenericLabel(CommonDataKinds.Email.TYPE_CUSTOM));

        assertEquals(SystemContactsModule.LABEL_HOME, SystemContactsModule.mapWebsiteLabel(CommonDataKinds.Website.TYPE_HOMEPAGE));
        assertEquals(SystemContactsModule.LABEL_WORK, SystemContactsModule.mapWebsiteLabel(CommonDataKinds.Website.TYPE_WORK));
        assertEquals(SystemContactsModule.LABEL_CUSTOM, SystemContactsModule.mapWebsiteLabel(CommonDataKinds.Website.TYPE_CUSTOM));
    }

    @Test
    public void parseIntOrZeroHandlesMalformedStrings() {
        assertEquals(2, SystemContactsModule.parseIntOrZero("2"));
        assertEquals(0, SystemContactsModule.parseIntOrZero(""));
        assertEquals(0, SystemContactsModule.parseIntOrZero("invalid"));
    }

    @Test
    public void pickerCallbackRegistryAllocatesUniqueIdsAndCancelsSafely() {
        final long first = ContactPickerActivity.registerCallback((a, c, u, e) -> {});
        final long second = ContactPickerActivity.registerCallback((a, c, u, e) -> {});
        assertTrue(second > first);
        ContactPickerActivity.cancelCallback(first);
        ContactPickerActivity.cancelCallback(first);
        ContactPickerActivity.cancelCallback(second);
    }
}
