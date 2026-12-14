#include <huxerui/huxerui.h>
#include <huxerui/systemcontacts.h>
#include <huxerui/testing/ui_test.h>

#include <emscripten.h>

#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

namespace {

using namespace huxerui;
using namespace huxerui::systemcontacts;
using namespace huxerui::testing;

void Check(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

EM_JS(void, InstallUnsupportedWebContactsMock, (), {
  delete globalThis.window.ContactsManager;
  Object.defineProperty(globalThis.navigator, "contacts", {
    value: undefined,
    configurable: true,
    writable: true,
  });
});

EM_JS(void, InstallSupportedWebContactsMock, (int mode), {
  globalThis.window.ContactsManager = function ContactsManager() {};
  Object.defineProperty(globalThis.navigator, "contacts", {
    configurable: true,
    writable: true,
    value: {
      async getProperties() {
        return ["name", "tel", "email", "address", "icon"];
      },
      async select(props, opts) {
        if (mode === 1) {
          const err = new Error("User gesture required");
          err.name = "SecurityError";
          throw err;
        }
        if (mode === 2) {
          const err = new Error("Picker already active");
          err.name = "InvalidStateError";
          throw err;
        }
        if (mode === 3) {
          const err = new Error("Cancelled");
          err.name = "AbortError";
          throw err;
        }
        if (mode === 4) {
          return [];
        }
        const pngBytes = new Uint8Array([0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A]);
        const fakeBlob = {
          type: "image/png",
          async arrayBuffer() { return pngBytes.buffer; },
        };
        const first = {
          name: props.includes("name") ? ["Ada Lovelace"] : undefined,
          tel: props.includes("tel") ? ["+44 20 7946 0958"] : undefined,
          email: props.includes("email") ? ["ada@analytical.org"] : undefined,
          address: props.includes("address") ? [{
            addressLine: ["10 St James Square"],
            city: "London",
            region: "Greater London",
            postalCode: "SW1Y 4LE",
            country: "UK",
          }] : undefined,
          icon: props.includes("icon") ? [fakeBlob] : undefined,
        };
        if (opts && opts.multiple) {
          return [first, { name: ["Grace Hopper"], tel: ["+1 555 0199"], email: ["grace@navy.mil"] }];
        }
        return [first];
      },
    },
  });
});

struct Capture {
  std::shared_ptr<SystemContacts> service;
  std::optional<TaskScope> tasks;
  std::optional<WindowHandle> window;
};

Capture* g_capture = nullptr;

View RootView() {
  if (g_capture) {
    g_capture->window = UseWindow();
    g_capture->tasks = UseApplicationTaskScope();
    g_capture->service = UseService<SystemContacts>();
  }
  return Text("Web Contacts Test");
}

template <class T>
T RunTask(UiTest& ui, TaskScope& tasks, Task<T> task) {
  std::optional<T> result;
  tasks.Launch([t = std::move(task), &result]() mutable -> Task<void> {
    result.emplace(co_await std::move(t));
  });
  for (int i = 0; i < 60 && !result.has_value(); ++i) {
    emscripten_sleep(5);
    ui.Pump();
  }
  Check(result.has_value(), "Web task did not settle");
  return std::move(*result);
}

} // namespace

int main() {
  try {
    Capture cap;
    g_capture = &cap;
    Application app(RootView, {.application_hooks = {systemcontacts::Install}});
    UiTest ui(app);

    InstallUnsupportedWebContactsMock();
    const auto unsupported_caps = RunTask(ui, *cap.tasks, cap.service->QueryCapabilitiesAsync());
    Check(unsupported_caps.Succeeded() && unsupported_caps.Value() == ContactsCapabilities{},
          "Browser without Contact Picker API must report all capabilities false");
    const auto unsupported_pick = RunTask(ui, *cap.tasks, cap.service->PickContactAsync(*cap.window));
    Check(!unsupported_pick.Succeeded() && unsupported_pick.Error().code == ContactsErrorCode::Unsupported,
          "Unsupported browser picker must return Unsupported");

    InstallSupportedWebContactsMock(0);
    const auto caps = RunTask(ui, *cap.tasks, cap.service->QueryCapabilitiesAsync());
    Check(caps.Succeeded() && caps->can_pick_single && caps->can_pick_multiple &&
              caps->picker_requires_user_activation && !caps->can_query_store &&
              !caps->can_load_thumbnails && !caps->can_observe_changes && !caps->can_expand_limited_access,
          "Supported Web browser capabilities mismatch");
    const ContactFieldMask expected_fields = ContactField::DisplayName | ContactField::Phones |
                                             ContactField::Emails | ContactField::PostalAddresses |
                                             ContactField::Thumbnail;
    Check(caps->picker_supported_fields == expected_fields, "Web picker_supported_fields mismatch");

    const auto single = RunTask(
        ui, *cap.tasks, cap.service->PickContactAsync(*cap.window, {.fields = expected_fields}));
    Check(single.Succeeded() && !single->cancelled && single->contacts.size() == 1,
          "Web single pick must return 1 contact");
    const auto& c = single->contacts.front();
    Check(!c.id.has_value(), "Web picker contacts must omit persistent ContactId");
    Check(c.display_name == "Ada Lovelace", "Web display_name mismatch");
    Check(c.phones.size() == 1 && c.phones[0].value == "+44 20 7946 0958", "Web phone mismatch");
    Check(c.emails.size() == 1 && c.emails[0].value == "ada@analytical.org", "Web email mismatch");
    Check(c.addresses.size() == 1 && c.addresses[0].city == "London", "Web address mismatch");
    Check(c.has_thumbnail && c.thumbnail.has_value() && c.thumbnail->mime_type == "image/png" &&
              c.thumbnail->bytes.size() == 8,
          "Web icon Blob thumbnail decode mismatch");

    const auto multi = RunTask(
        ui, *cap.tasks, cap.service->PickContactsAsync(*cap.window, {.fields = ContactFields::Communication}));
    Check(multi.Succeeded() && !multi->cancelled && multi->contacts.size() == 2 &&
              multi->contacts[1].display_name == "Grace Hopper",
          "Web multi-select pick mismatch");

    InstallSupportedWebContactsMock(1);
    const auto gesture_err = RunTask(ui, *cap.tasks, cap.service->PickContactAsync(*cap.window));
    Check(!gesture_err.Succeeded() && gesture_err.Error().code == ContactsErrorCode::UserActivationRequired,
          "Web SecurityError must map to UserActivationRequired");

    InstallSupportedWebContactsMock(2);
    const auto busy_err = RunTask(ui, *cap.tasks, cap.service->PickContactAsync(*cap.window));
    Check(!busy_err.Succeeded() && busy_err.Error().code == ContactsErrorCode::Busy,
          "Web InvalidStateError must map to Busy");

    InstallSupportedWebContactsMock(3);
    const auto abort_res = RunTask(ui, *cap.tasks, cap.service->PickContactAsync(*cap.window));
    Check(abort_res.Succeeded() && abort_res->cancelled && abort_res->contacts.empty(),
          "Web AbortError must succeed with cancelled=true");

    InstallSupportedWebContactsMock(4);
    const auto empty_res = RunTask(ui, *cap.tasks, cap.service->PickContactAsync(*cap.window));
    Check(empty_res.Succeeded() && empty_res->cancelled && empty_res->contacts.empty(),
          "Web empty selection must succeed with cancelled=true");

    const auto store_err = RunTask(ui, *cap.tasks, cap.service->QueryContactsAsync());
    Check(!store_err.Succeeded() && store_err.Error().code == ContactsErrorCode::Unsupported,
          "Web QueryContactsAsync must return Unsupported");

    const auto sub_err = cap.service->SubscribeChanges([](ContactsChangedEvent) {});
    Check(!sub_err.Succeeded() && sub_err.Error().code == ContactsErrorCode::Unsupported,
          "Web SubscribeChanges must return Unsupported");

    std::cout << "All Web contacts backend tests passed.\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "Web contacts backend test failed: " << error.what() << "\n";
    return 1;
  }
}
