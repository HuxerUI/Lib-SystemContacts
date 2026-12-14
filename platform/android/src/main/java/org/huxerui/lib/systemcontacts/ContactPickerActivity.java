package org.huxerui.lib.systemcontacts;

import android.app.Activity;
import android.content.ActivityNotFoundException;
import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.provider.ContactsContract;

import java.util.concurrent.ConcurrentHashMap;
import java.util.concurrent.atomic.AtomicLong;

/**
 * Transparent proxy Activity that launches Android's privacy-friendly ACTION_PICK contact chooser
 * without requiring READ_CONTACTS permission or host MainActivity hooks.
 */
public final class ContactPickerActivity extends Activity {
    interface Callback {
        void onResult(Activity activity, boolean cancelled, Uri contactUri, String errorMessage);
    }

    private static final String EXTRA_REQUEST_ID = "org.huxerui.lib.systemcontacts.REQUEST_ID";
    private static final int REQUEST_CODE_PICK = 0x5C01;
    private static final AtomicLong NEXT_ID = new AtomicLong(1);
    private static final ConcurrentHashMap<Long, Callback> PENDING = new ConcurrentHashMap<>();

    private long requestId;
    private boolean launched;
    private boolean delivered;

    static long registerCallback(Callback callback) {
        final long id = NEXT_ID.getAndIncrement();
        PENDING.put(id, callback);
        return id;
    }

    static void cancelCallback(long id) {
        PENDING.remove(id);
    }

    static Intent createIntent(Activity host, long requestId) {
        final Intent intent = new Intent(host, ContactPickerActivity.class);
        intent.putExtra(EXTRA_REQUEST_ID, requestId);
        return intent;
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        requestId = getIntent().getLongExtra(EXTRA_REQUEST_ID, 0L);
        if (savedInstanceState != null) {
            launched = savedInstanceState.getBoolean("launched", false);
        }
        if (!launched) {
            launched = true;
            try {
                final Intent pick = new Intent(Intent.ACTION_PICK, ContactsContract.Contacts.CONTENT_URI);
                startActivityForResult(pick, REQUEST_CODE_PICK);
            } catch (ActivityNotFoundException error) {
                deliver(false, null, "No system contact picker activity is available on this device");
                finish();
            } catch (RuntimeException error) {
                deliver(false, null, error.getMessage() != null ? error.getMessage() : "Failed to launch contact picker");
                finish();
            }
        }
    }

    @Override
    protected void onSaveInstanceState(Bundle outState) {
        super.onSaveInstanceState(outState);
        outState.putBoolean("launched", launched);
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode == REQUEST_CODE_PICK) {
            if (resultCode == RESULT_OK && data != null && data.getData() != null) {
                deliver(false, data.getData(), null);
            } else {
                deliver(true, null, null);
            }
            finish();
        }
    }

    @Override
    protected void onDestroy() {
        super.onDestroy();
        if (isFinishing() && !delivered) {
            deliver(true, null, null);
        }
    }

    private void deliver(boolean cancelled, Uri uri, String errorMessage) {
        if (delivered) return;
        delivered = true;
        final Callback callback = PENDING.remove(requestId);
        if (callback != null) {
            callback.onResult(this, cancelled, uri, errorMessage);
        }
    }
}
