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
  return Text("Windows Contacts Test");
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
    Check(caps.Succeeded(), "Windows capability query must succeed");
    Check(caps.Value() == ContactsCapabilities{}, "Windows V1 capabilities must be entirely false and empty");

    const auto pick1 = RunTask(ui, *cap.tasks, cap.service->PickContactAsync(*cap.window));
    Check(!pick1.Succeeded() && pick1.Error().code == ContactsErrorCode::Unsupported,
          "Windows PickContactAsync must return Unsupported");

    const auto pickn = RunTask(ui, *cap.tasks, cap.service->PickContactsAsync(*cap.window));
    Check(!pickn.Succeeded() && pickn.Error().code == ContactsErrorCode::Unsupported,
          "Windows PickContactsAsync must return Unsupported");

    const auto query = RunTask(ui, *cap.tasks, cap.service->QueryContactsAsync());
    Check(!query.Succeeded() && query.Error().code == ContactsErrorCode::Unsupported,
          "Windows QueryContactsAsync must return Unsupported");

    const auto get = RunTask(ui, *cap.tasks, cap.service->GetContactAsync(ContactId{"id-1"}));
    Check(!get.Succeeded() && get.Error().code == ContactsErrorCode::Unsupported,
          "Windows GetContactAsync must return Unsupported");

    const auto thumb = RunTask(ui, *cap.tasks, cap.service->LoadThumbnailAsync(ContactId{"id-1"}));
    Check(!thumb.Succeeded() && thumb.Error().code == ContactsErrorCode::Unsupported,
          "Windows LoadThumbnailAsync must return Unsupported");

    const auto expand = RunTask(ui, *cap.tasks, cap.service->ExpandLimitedAccessAsync(*cap.window));
    Check(!expand.Succeeded() && expand.Error().code == ContactsErrorCode::Unsupported,
          "Windows ExpandLimitedAccessAsync must return Unsupported");

    const auto sub = cap.service->SubscribeChanges([](ContactsChangedEvent) {});
    Check(!sub.Succeeded() && sub.Error().code == ContactsErrorCode::Unsupported,
          "Windows SubscribeChanges must return Unsupported");

    std::cout << "All Windows contacts backend tests passed.\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "Windows contacts backend test failed: " << error.what() << "\n";
    return 1;
  }
}
