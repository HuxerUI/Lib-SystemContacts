# Lib-SystemContacts

Lib-SystemContacts is a C++20 operating-system contacts access library for [HuxerUI](https://github.com/HuxerUI/HuxerUI).
It provides privacy-friendly system contact pickers that require no broad contacts permission, alongside read-only contact
store queries that consume HuxerUI Core's `Permission::ContactsRead` authorization, including iOS 18+ `Limited` access
and in-app subset expansion.

Applications link `HuxerUI::SystemContacts` and include [`<huxerui/systemcontacts.h>`](include/huxerui/systemcontacts.h),
or use `import SystemContacts;` in an mcpp project. The public API lives in `huxerui::systemcontacts`.

## Integration

Use CMake 3.20 or later with C++20 and load the HuxerUI SDK with `find_package(HuxerUI CONFIG REQUIRED)`. HuxerUI SDK
0.7.0 is the verified integration baseline. Add **one** of the following `huxerui_use_library` calls after creating your
application target (`my_app`).

### CMake

#### Git tag

Set `LIB_SYSTEMCONTACTS_TAG` to a published [Lib-SystemContacts Git tag](https://github.com/HuxerUI/Lib-SystemContacts/tags)
using its plain tag name (for example `v0.1.0`, without `refs/tags/`).

```cmake
huxerui_use_library(my_app
    TARGET HuxerUI::SystemContacts
    URL "https://github.com/HuxerUI/Lib-SystemContacts.git"
    TAG "${LIB_SYSTEMCONTACTS_TAG}"
)
```

#### Git commit

Pin an exact 40-character commit SHA for reproducible builds when targeting an untagged revision.

```cmake
huxerui_use_library(my_app
    TARGET HuxerUI::SystemContacts
    URL "https://github.com/HuxerUI/Lib-SystemContacts.git"
    COMMIT "${LIB_SYSTEMCONTACTS_COMMIT}"
)
```

The helper links privately by default. Add `PUBLIC` if another library exposes `huxerui::systemcontacts` types in its
own public headers.

### mcpp

Declare the Git dependency in your application's `mcpp.toml` (C++23 package standard) and import the `SystemContacts`
module:

```toml
[dependencies]
SystemContacts = { git = "https://github.com/HuxerUI/Lib-SystemContacts.git", tag = "v0.1.0" }
```

```cpp
import SystemContacts;
```

## Quick start

Register `huxerui::systemcontacts::Install` once in `AppOptions::application_hooks` and acquire `SystemContacts` through
`UseService<SystemContacts>()`. Launch asynchronous operations inside a `TaskScope` from UI events or committed
`Lifecycle` callbacks on the application thread.

```cpp
#include <huxerui/huxerui.h>
#include <huxerui/systemcontacts.h>

using namespace huxerui;
namespace sc = huxerui::systemcontacts;

[[huxerui::composable]]
View RecipientPane() {
  auto contacts = UseService<sc::SystemContacts>();
  auto window = UseWindow();
  auto tasks = UseTaskScope();
  auto summary = UseState(std::string("No contact selected."));

  return Column {
    Button("Choose contact").OnClick([contacts, window, tasks, summary] {
      tasks.Launch([contacts, window, summary]() -> Task<void> {
        auto result = co_await contacts->PickContactAsync(
            window, {.fields = sc::ContactFields::Communication});
        if (!result.Succeeded()) {
          summary = result.Error().message;
        } else if (result->cancelled || result->contacts.empty()) {
          summary = "Selection dismissed.";
        } else {
          const auto& c = result->contacts.front();
          summary = c.display_name +
                    (c.phones.empty() ? "" : " (" + c.phones.front().value + ")");
        }
      });
    }),
    Text(summary),
  }.With(Spacing(8.0F));
}

View App() { return RecipientPane(); }

const Application application{
    App,
    {.application_hooks = {sc::Install}},
};
```

For read-only contact store queries, manage `Permission::ContactsRead` explicitly through `UseApplication()` before
calling `QueryContactsAsync()`. Store queries never implicitly trigger operating-system permission dialogs, and succeed
under both `PermissionStatus::Granted` and `PermissionStatus::Limited`:

```cpp
Task<void> QueryStorePage(WindowHandle owner) {
  auto app = UseApplication();
  auto status = co_await app.CheckPermissionAsync(Permission::ContactsRead);
  if (status == PermissionStatus::NotDetermined) {
    status = co_await app.RequestPermissionAsync(Permission::ContactsRead);
  }
  if (status != PermissionStatus::Granted && status != PermissionStatus::Limited) {
    co_return;
  }

  auto contacts = UseService<sc::SystemContacts>();
  auto page = co_await contacts->QueryContactsAsync({
      .require_phone = true,
      .sort_order = sc::ContactSortOrder::DisplayNameAscending,
      .fields = sc::ContactFields::DefaultQuery,
      .page_size = 50,
  });
  if (page.Succeeded() && page->access_scope == sc::AccessScope::Limited) {
    auto caps = co_await contacts->QueryCapabilitiesAsync();
    if (caps.Succeeded() && caps->can_expand_limited_access) {
      (void)co_await contacts->ExpandLimitedAccessAsync(owner);
    } else {
      (void)co_await app.OpenPermissionSettingsAsync(Permission::ContactsRead);
    }
  }
}
```

## Capabilities

| Use case | Public API |
| --- | --- |
| Inspect supported operations and field masks without prompting | `QueryCapabilitiesAsync()`, `ContactsCapabilities` |
| Privacy-friendly single or multi-contact selection (no `ContactsRead` required) | `PickContactAsync()`, `PickContactsAsync()`, `ContactPickOptions`, `ContactPickResult` |
| Filtered, sorted, projected, cursor-paginated contact store queries | `QueryContactsAsync()`, `ContactQuery`, `ContactPage`, `ContactFieldMask` |
| Single-contact lookup and lazy thumbnail fetching | `GetContactAsync()`, `LoadThumbnailAsync()`, `ContactId`, `ContactPhoto` |
| In-app `Limited` subset expansion on iOS 18+ | `ExpandLimitedAccessAsync()`, `LimitedAccessExpansionResult`, `AccessScope` |
| Coarse store invalidation notifications | `SubscribeChanges()`, `ChangeSubscription`, `ContactsChangedEvent` |

See the [public header](include/huxerui/systemcontacts.h) for full parameter, return, and error contracts, and the
[design document](docs/system-contacts-design.md) for platform semantics and projection rules.

## Platform support

| Platform | Single picker | Multi picker | Read-only store query | Change observation | Limited expansion |
| --- | :---: | :---: | :---: | :---: | :---: |
| Android | Yes | — (`Unsupported`) | Yes | Yes | — (`Unsupported`) |
| iOS / iPadOS | Yes | Yes | Yes (`Full` & `Limited`) | Yes | Yes (iOS 18+) |
| macOS | — (`Unsupported`) | — (`Unsupported`) | Yes | Yes | — (`Unsupported`) |
| Web | Browser-dependent | Browser-dependent | — (`Unsupported`) | — (`Unsupported`) | — (`Unsupported`) |
| Windows | — (`Unsupported`) | — (`Unsupported`) | — (`Unsupported`) | — (`Unsupported`) | — (`Unsupported`) |
| Linux | — (`Unsupported`) | — (`Unsupported`) | — (`Unsupported`) | — (`Unsupported`) | — (`Unsupported`) |

- **Android** requires API 23 or later. `PickContactAsync()` uses a library-packaged translucent proxy Activity with
  `Intent.ACTION_PICK` and `Contacts.Entity` temporary URI grants and requires no `READ_CONTACTS` permission. Host
  applications using store queries must declare `<uses-permission android:name="android.permission.READ_CONTACTS" />`.
- **iOS and iPadOS** require iOS 15 or later. `PickContactAsync()` and `PickContactsAsync()` use
  `CNContactPickerViewController` and require neither `ContactsRead` permission nor `NSContactsUsageDescription`. Store
  queries require `NSContactsUsageDescription` in `Info.plist`. Requesting `ContactField::Note` requires the
  `com.apple.developer.contacts.notes` entitlement. `ExpandLimitedAccessAsync()` requires iOS 18+ with the bundled
  `SystemContacts` Swift package linked.
- **macOS** requires macOS 12 or later, `NSContactsUsageDescription`, and
  `com.apple.security.personal-information.addressbook` for sandboxed applications.
- **Web** uses the browser Contact Picker API (`navigator.contacts.select()`) in supported secure contexts (such as
  mobile Chromium). Invocations require transient user activation, and returned contacts omit `Contact::id`.
- **Windows and Linux** report all capability flags as `false` and return `ContactsErrorCode::Unsupported` in V1.

## Preview and automated checks

The [preview application](examples/preview) exercises runtime capability inspection, zero-permission pickers,
`Permission::ContactsRead` authorization, `Limited` access expansion, paginated search, and store-change events.

```sh
cd examples/preview
huxerui run android --config debug
```

### Native and cross-platform tests

Build and run the CMake test targets from the library root:

```sh
cmake -S . -B build/tests -G Ninja \
    -DHUXERUI_HOME=/path/to/huxerui-sdk \
    -DHUXERUI_SYSTEMCONTACTS_BUILD_TESTS=ON \
    -DCMAKE_BUILD_TYPE=Debug
cmake --build build/tests
ctest --test-dir build/tests --output-on-failure
```

Platform-specific test targets cover every platform family:

- **Core contract & Android C++ codec tests**: `system_contacts_contract_tests`, `system_contacts_android_codec_tests` (all hosts).
- **Windows / Linux backend tests**: `system_contacts_windows_tests` (Windows), `system_contacts_linux_tests` (Linux).
- **Apple backend tests**: `system_contacts_apple_tests` (macOS and iOS Objective-C++ `CNContactStore` / `CNContactPickerDelegate` tests) and `swift test` in `platform/ios/SystemContacts` (iOS 18+ Swift bridge).
- **Android tests**: JVM unit tests via `./gradlew testDebugUnitTest` in `platform/android` and native `system_contacts_android_tests` when building for Android.
- **Web tests**: Node.js contract checks (`system_contacts_web_contract`) and Emscripten end-to-end `system_contacts_web_tests` targeting mocked `navigator.contacts`.

## License

Lib-SystemContacts is distributed under the [MIT License](LICENSE).
