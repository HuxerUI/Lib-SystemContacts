#include <huxerui/huxerui.h>
#include <huxerui/systemcontacts.h>
#include <huxerui/testing/ui_test.h>

#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <utility>

namespace {

using namespace huxerui;
using namespace huxerui::systemcontacts;
using namespace huxerui::testing;

void Check(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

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
  return Text("Android Contacts Test");
}

template <class T>
T RunTask(UiTest& ui, TaskScope& tasks, Task<T> task) {
  std::optional<T> result;
  tasks.Launch([t = std::move(task), &result]() mutable -> Task<void> {
    result.emplace(co_await std::move(t));
  });
  for (int i = 0; i < 30 && !result.has_value(); ++i) {
    ui.Pump();
  }
  Check(result.has_value(), "Task did not settle");
  return std::move(*result);
}

} // namespace

int main() {
  try {
    Capture cap;
    g_capture = &cap;
    Application app(RootView, {.application_hooks = {systemcontacts::Install}});
    UiTest ui(app);

    const auto caps = RunTask(ui, *cap.tasks, cap.service->QueryCapabilitiesAsync());
    Check(caps.Succeeded(), "Android capability query must succeed");
    Check(caps->can_pick_single, "Android must support single-contact ACTION_PICK");
    Check(!caps->can_pick_multiple, "Android ACTION_PICK must report can_pick_multiple=false");
    Check(caps->can_query_store && caps->can_load_thumbnails && caps->can_observe_changes,
          "Android must advertise store query, thumbnail, and change observation support");
    Check(!caps->can_expand_limited_access && !caps->picker_requires_user_activation,
          "Android must not advertise iOS limited expansion or Web user activation requirement");
    Check(caps->picker_supported_fields.Has(ContactField::Phones) &&
              caps->query_supported_fields.Has(ContactField::Note),
          "Android field masks must advertise ContactsContract fields");

    const auto multi = RunTask(ui, *cap.tasks, cap.service->PickContactsAsync(*cap.window));
    Check(!multi.Succeeded() && multi.Error().code == ContactsErrorCode::Unsupported,
          "Android PickContactsAsync must fail with Unsupported rather than silently downgrading");

    const auto expand = RunTask(ui, *cap.tasks, cap.service->ExpandLimitedAccessAsync(*cap.window));
    Check(!expand.Succeeded() && expand.Error().code == ContactsErrorCode::Unsupported,
          "Android ExpandLimitedAccessAsync must fail with Unsupported");

    std::cout << "All Android backend contract tests passed.\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "Android backend test failed: " << error.what() << "\n";
    return 1;
  }
}
