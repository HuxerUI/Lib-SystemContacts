# Lib-SystemContacts Design

Lib-SystemContacts provides privacy-first contact selection and read-only OS contact store queries for HuxerUI applications, directly consuming HuxerUI Core's `huxerui::Permission::ContactsRead` permission contract.

## Scope and Principles

1. **Privacy-friendly picker first**: Single/multi-select system pickers (`PickContactAsync`, `PickContactsAsync`) run out-of-process or via OS URI grants and require no `Permission::ContactsRead` grant.
2. **Read-only store access in V1**: Store queries (`QueryContactsAsync`, `GetContactAsync`, `LoadThumbnailAsync`) are read-only and never implicitly trigger OS permission dialogs. Applications manage authorization explicitly via `ApplicationHandle::CheckPermissionAsync`, `RequestPermissionAsync`, and `OpenPermissionSettingsAsync`.
3. **No silent capability downgrades**:
   - Calling `PickContactsAsync()` on a platform where `can_pick_multiple == false` (such as Android `ACTION_PICK`) returns `ContactsErrorCode::Unsupported` instead of silently presenting a single-select picker.
   - Unsupported desktop platforms (Windows, Linux in V1) honestly report all capability flags as `false` and return `ContactsErrorCode::Unsupported`.
4. **Honest field projection**:
   - Standard unsupported fields (e.g. `Organization` or `Birthday` on Web) are omitted and reflected in `Contact::populated_fields`.
   - `ContactField::Note` is opt-in and excluded from `ContactFields::DefaultQuery` and `ContactFields::Standard`. Requesting `Note` on Apple platforms without `com.apple.developer.contacts.notes` returns `ContactsErrorCode::ConfigurationMissing`.

## Limited Access Semantics (`PermissionStatus::Limited`)

On iOS 18+, users may grant access only to selected contacts (`CNAuthorizationStatusLimited`), which HuxerUI Core surfaces as `PermissionStatus::Limited`:

- `QueryContactsAsync()`, `GetContactAsync()`, and `LoadThumbnailAsync()` succeed under both `Granted` and `Limited`.
- `ContactPage::access_scope` distinguishes `AccessScope::Full` from `AccessScope::Limited` so UI can differentiate an empty device address book from an empty or partial user-authorized subset.
- `GetContactAsync(id)` returns `ContactsErrorCode::NotFound` for contacts outside the authorized subset.
- `ExpandLimitedAccessAsync(owner)` hosts SwiftUI's `.contactAccessPicker(isPresented:completionHandler:)` via the bundled `SystemContacts` Swift package on iOS 18+, allowing in-app subset expansion without leaving the app. On platforms where `can_expand_limited_access == false`, fall back to `ApplicationHandle::OpenPermissionSettingsAsync(Permission::ContactsRead)`.

## Identifiers, Pagination, and Thumbnails

- **`ContactId`**: Opaque UTF-8 identifier. Apple backends store `CNContact.identifier`; Android encodes `lookup:<LOOKUP_KEY>` (falling back to `id:<_ID>`) to remain resilient across contact aggregation/merges; Web picker results omit `id`.
- **Opaque cursors**: `ContactPage::next_cursor` binds the page offset to a 64-bit fingerprint of the query's filter, sort, and field-projection parameters (`sc1:<hex_fingerprint>:<offset>`). Reusing a cursor with modified query criteria fails with `ContactsErrorCode::InvalidArgument`.
- **Thumbnails**: Store queries expose `Contact::has_thumbnail` and encourage lazy loading via `LoadThumbnailAsync(id)` to avoid large memory spikes in scrolling lists. Pickers support inline thumbnail bytes when `ContactField::Thumbnail` is explicitly requested, since temporary picker grants expire after dismissal.

## Platform Backend Notes

- **iOS / iPadOS**: `platform/apple/src/apple_contacts_store.mm` + `platform/ios/src/system_contacts_ios.mm` + `platform/ios/SystemContacts/Sources/SystemContacts/SystemContacts.swift`. Uses `CNContactPickerViewController` (with dedicated single/multi delegates), `CNContactStore` on a `WorkerSequence`, `CNContactStoreDidChangeNotification`, and runtime-discovered `HUXSystemContactsLimitedAccessPresenter`.
- **macOS**: `platform/apple/src/apple_contacts_store.mm` + `platform/macos/src/system_contacts_macos.mm`. Supports `CNContactStore` read-only queries, lazy thumbnails, and change observation; `can_pick_single` is intentionally `false` in V1.
- **Android**: `platform/android/src/main/cpp/system_contacts_android.cpp` + `SystemContactsModule.java` + `ContactPickerActivity.java`. Uses a translucent library-owned `ContactPickerActivity` for zero-permission `ACTION_PICK` reading via `Contacts.Entity.CONTENT_DIRECTORY`, two-step batched `Contacts` + `Data` (`CONTACT_ID IN (...)`) store queries to prevent N+1 queries, and `ContentObserver` for coarse store-change notifications.
- **Web (Emscripten)**: `platform/web/src/system_contacts_web.cpp`. Bridges `navigator.contacts.getProperties()` and `navigator.contacts.select(props, { multiple })`, mapping `SecurityError` to `UserActivationRequired`, `InvalidStateError` to `Busy`, and `AbortError`/empty selection to `cancelled = true`.
- **Windows / Linux**: `platform/windows/src/system_contacts_windows.cpp`, `platform/linux/src/system_contacts_linux.cpp`. Report unsupported cleanly in V1.
