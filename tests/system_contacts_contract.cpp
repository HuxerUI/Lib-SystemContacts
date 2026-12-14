#include "system_contacts_internal.h"

#include <huxerui/huxerui.h>
#include <huxerui/testing/ui_test.h>

#include <algorithm>
#include <deque>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace huxerui;
using namespace huxerui::systemcontacts;
using namespace huxerui::testing;
namespace sc_detail = huxerui::systemcontacts::detail;

void Check(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

Contact MakeContact(std::string id, std::string display, std::string given, std::string family,
                    std::string phone = {}, std::string email = {}, bool has_photo = false) {
  Contact c;
  c.id = ContactId{std::move(id)};
  c.display_name = std::move(display);
  c.populated_fields = ContactFields::DefaultQuery;
  c.name = StructuredName{.given_name = std::move(given), .family_name = std::move(family)};
  if (!phone.empty()) {
    c.phones.push_back(PhoneNumber{
        .value = phone,
        .normalized_value = sc_detail::NormalizeDigits(phone),
        .label = {ContactLabelKind::Mobile, {}},
        .is_primary = true,
    });
  }
  if (!email.empty()) {
    c.emails.push_back(ContactEmail{
        .value = std::move(email),
        .label = {ContactLabelKind::Work, {}},
        .is_primary = true,
    });
  }
  c.has_thumbnail = has_photo;
  return c;
}

class MockBackend final : public sc_detail::Backend {
public:
  ContactsCapabilities capabilities{
      .can_pick_single = true,
      .can_pick_multiple = true,
      .can_query_store = true,
      .can_load_thumbnails = true,
      .can_observe_changes = true,
      .can_expand_limited_access = true,
      .picker_requires_user_activation = false,
      .picker_supported_fields = ContactFields::Standard | ContactField::Thumbnail,
      .query_supported_fields = ContactFields::Standard | ContactField::Note | ContactField::Thumbnail,
  };

  PermissionStatus permission = PermissionStatus::Granted;
  bool has_note_entitlement = true;
  std::vector<Contact> store;
  std::vector<std::string> limited_ids;

  // Deferred completion hooks to test in-flight Busy rejection.
  std::optional<CallbackCompletion<ContactsResult<ContactPickResult>>> pending_pick;
  bool hold_next_pick = false;
  bool next_pick_cancelled = false;

  int observer_start_count = 0;
  int observer_stop_count = 0;
  std::function<void()> change_emitter;

  Task<ContactsResult<ContactsCapabilities>> QueryCapabilitiesAsync() override {
    co_return ContactsResult<ContactsCapabilities>::Success(capabilities);
  }

  Task<ContactsResult<ContactPickResult>> PickContactAsync(
      WindowHandle owner, ContactPickOptions options) override {
    (void)owner;
    if (hold_next_pick) {
      hold_next_pick = false;
      co_return co_await AwaitCallback<ContactsResult<ContactPickResult>>(
          [this](CallbackCompletion<ContactsResult<ContactPickResult>> completion) -> std::function<void()> {
            pending_pick = completion;
            return {};
          });
    }
    if (next_pick_cancelled) {
      next_pick_cancelled = false;
      co_return ContactsResult<ContactPickResult>::Success(ContactPickResult{.cancelled = true});
    }
    Contact picked = store.empty() ? MakeContact("p1", "Picked One", "Picked", "One", "+1-555-0100") : store.front();
    if (options.fields.Has(ContactField::Thumbnail)) {
      picked.thumbnail = ContactPhoto{.bytes = {std::byte{0xFF}, std::byte{0xD8}, std::byte{0xFF}},
                                      .mime_type = "image/jpeg"};
      picked.has_thumbnail = true;
      picked.populated_fields = picked.populated_fields | ContactField::Thumbnail;
    }
    co_return ContactsResult<ContactPickResult>::Success(
        ContactPickResult{.cancelled = false, .contacts = {std::move(picked)}});
  }

  Task<ContactsResult<ContactPickResult>> PickContactsAsync(
      WindowHandle owner, ContactPickOptions options) override {
    (void)owner;
    (void)options;
    if (next_pick_cancelled) {
      next_pick_cancelled = false;
      co_return ContactsResult<ContactPickResult>::Success(ContactPickResult{.cancelled = true});
    }
    std::vector<Contact> out;
    for (std::size_t i = 0; i < std::min<std::size_t>(2, store.size()); ++i) {
      out.push_back(store[i]);
    }
    co_return ContactsResult<ContactPickResult>::Success(
        ContactPickResult{.cancelled = false, .contacts = std::move(out)});
  }

  Task<ContactsResult<ContactPage>> QueryContactsAsync(ContactQuery query) override {
    if (permission == PermissionStatus::NotDetermined) {
      co_return sc_detail::Failure<ContactPage>(ContactsErrorCode::PermissionRequired, "Not determined");
    }
    if (permission != PermissionStatus::Granted && permission != PermissionStatus::Limited) {
      co_return sc_detail::Failure<ContactPage>(ContactsErrorCode::PermissionDenied, "Denied");
    }
    if (query.fields.Has(ContactField::Note) && !has_note_entitlement) {
      co_return sc_detail::Failure<ContactPage>(ContactsErrorCode::ConfigurationMissing, "Notes entitlement missing");
    }

    const AccessScope scope = permission == PermissionStatus::Limited ? AccessScope::Limited : AccessScope::Full;
    std::vector<Contact> visible;
    for (const auto& c : store) {
      if (scope == AccessScope::Limited) {
        if (!c.id || std::find(limited_ids.begin(), limited_ids.end(), c.id->value) == limited_ids.end()) {
          continue;
        }
      }
      visible.push_back(c);
    }
    co_return sc_detail::PaginateContacts(std::move(visible), query, scope);
  }

  Task<ContactsResult<Contact>> GetContactAsync(ContactId id, ContactFieldMask fields) override {
    if (permission == PermissionStatus::NotDetermined) {
      co_return sc_detail::Failure<Contact>(ContactsErrorCode::PermissionRequired, "Not determined");
    }
    if (permission != PermissionStatus::Granted && permission != PermissionStatus::Limited) {
      co_return sc_detail::Failure<Contact>(ContactsErrorCode::PermissionDenied, "Denied");
    }
    if (fields.Has(ContactField::Note) && !has_note_entitlement) {
      co_return sc_detail::Failure<Contact>(ContactsErrorCode::ConfigurationMissing, "Notes entitlement missing");
    }
    if (permission == PermissionStatus::Limited &&
        std::find(limited_ids.begin(), limited_ids.end(), id.value) == limited_ids.end()) {
      co_return sc_detail::Failure<Contact>(ContactsErrorCode::NotFound, "Outside limited access subset");
    }
    for (const auto& c : store) {
      if (c.id && c.id->value == id.value) {
        co_return ContactsResult<Contact>::Success(c);
      }
    }
    co_return sc_detail::Failure<Contact>(ContactsErrorCode::NotFound, "Not found");
  }

  Task<ContactsResult<std::optional<ContactPhoto>>> LoadThumbnailAsync(ContactId id) override {
    if (permission != PermissionStatus::Granted && permission != PermissionStatus::Limited) {
      co_return sc_detail::Failure<std::optional<ContactPhoto>>(ContactsErrorCode::PermissionDenied, "Denied");
    }
    for (const auto& c : store) {
      if (c.id && c.id->value == id.value) {
        if (!c.has_thumbnail) {
          co_return ContactsResult<std::optional<ContactPhoto>>::Success(std::nullopt);
        }
        ContactPhoto photo;
        photo.bytes = {std::byte{0x89}, std::byte{0x50}, std::byte{0x4E}, std::byte{0x47}};
        photo.mime_type = "image/png";
        co_return ContactsResult<std::optional<ContactPhoto>>::Success(std::move(photo));
      }
    }
    co_return sc_detail::Failure<std::optional<ContactPhoto>>(ContactsErrorCode::NotFound, "Not found");
  }

  Task<ContactsResult<LimitedAccessExpansionResult>> ExpandLimitedAccessAsync(WindowHandle owner) override {
    (void)owner;
    if (!capabilities.can_expand_limited_access) {
      co_return sc_detail::Failure<LimitedAccessExpansionResult>(ContactsErrorCode::Unsupported, "Unsupported");
    }
    limited_ids.push_back("c3");
    co_return ContactsResult<LimitedAccessExpansionResult>::Success(LimitedAccessExpansionResult{
        .permission_status = PermissionStatus::Limited,
        .newly_authorized_ids = {ContactId{"c3"}},
    });
  }

  ContactsResult<std::function<void()>> StartChangeObservation(std::function<void()> on_changed) override {
    if (!capabilities.can_observe_changes) {
      return sc_detail::Failure<std::function<void()>>(ContactsErrorCode::Unsupported, "Unsupported");
    }
    ++observer_start_count;
    change_emitter = std::move(on_changed);
    return ContactsResult<std::function<void()>>::Success([this] {
      ++observer_stop_count;
      change_emitter = nullptr;
    });
  }
};

struct Harness {
  std::shared_ptr<MockBackend> backend = std::make_shared<MockBackend>();
  std::shared_ptr<SystemContacts> service;
  std::optional<WindowHandle> window;
  std::optional<TaskScope> tasks;

  Application MakeApp();
};

Harness* g_active_harness = nullptr;

View HarnessRootView() {
  auto* h = g_active_harness;
  if (h) {
    h->window = UseWindow();
    h->tasks = UseApplicationTaskScope();
    h->service = UseService<SystemContacts>();
  }
  return Text("Contacts Contract Test");
}

Application Harness::MakeApp() {
  g_active_harness = this;
  return Application(
      HarnessRootView,
      {
          .application_hooks = {[b = backend](ApplicationContext& ctx) {
            sc_detail::InstallService(ctx, b);
          }},
      });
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
  Check(result.has_value(), "Task did not settle within pump budget");
  return std::move(*result);
}

struct DefaultBackendCapture {
  std::shared_ptr<SystemContacts> service;
  std::optional<TaskScope> tasks;
  std::optional<WindowHandle> window;
};
DefaultBackendCapture* g_default_capture = nullptr;

View DefaultBackendRootView() {
  if (g_default_capture) {
    g_default_capture->window = UseWindow();
    g_default_capture->tasks = UseApplicationTaskScope();
    g_default_capture->service = UseService<SystemContacts>();
  }
  return Text("Default Backend");
}

void VerifyDefaultPlatformBackend() {
  DefaultBackendCapture cap;
  g_default_capture = &cap;
  Application app(DefaultBackendRootView, {.application_hooks = {systemcontacts::Install}});

  UiTest ui(app);
  auto caps = RunTask(ui, *cap.tasks, cap.service->QueryCapabilitiesAsync());
  Check(caps.Succeeded(), "Default backend capability query must succeed");
#if defined(_WIN32) || (defined(__linux__) && !defined(__ANDROID__))
  Check(!caps->can_pick_single && !caps->can_pick_multiple && !caps->can_query_store,
        "Windows/Linux V1 backend must honestly advertise all capabilities as false");
  auto pick = RunTask(ui, *cap.tasks, cap.service->PickContactAsync(*cap.window));
  Check(!pick.Succeeded() && pick.Error().code == ContactsErrorCode::Unsupported,
        "Windows/Linux picker must return Unsupported");
  auto query = RunTask(ui, *cap.tasks, cap.service->QueryContactsAsync());
  Check(!query.Succeeded() && query.Error().code == ContactsErrorCode::Unsupported,
        "Windows/Linux store query must return Unsupported");
#endif
}

void VerifyPickerAdmissionAndBusy() {
  Harness h;
  h.backend->store = {
      MakeContact("c1", "Alice Zhang", "Alice", "Zhang", "+86 138-0013-8000", "alice@example.com", true),
      MakeContact("c2", "Bob Li", "Bob", "Li", "+1 415-555-0199", "bob@example.com", false),
  };
  Application app = h.MakeApp();
  UiTest ui(app);

  // Single pick with inline thumbnail opt-in works even when ContactsRead is Denied.
  h.backend->permission = PermissionStatus::Denied;
  auto single = RunTask(
      ui, *h.tasks,
      h.service->PickContactAsync(*h.window, {.fields = ContactFields::Communication | ContactField::Thumbnail}));
  Check(single.Succeeded() && !single->cancelled && single->contacts.size() == 1,
        "Single picker must succeed without ContactsRead permission");
  Check(single->contacts[0].thumbnail.has_value() && single->contacts[0].thumbnail->mime_type == "image/jpeg",
        "Picker must deliver inline thumbnail when requested");

  // Dismissal is a successful cancelled result, not an error.
  h.backend->next_pick_cancelled = true;
  auto cancelled = RunTask(ui, *h.tasks, h.service->PickContactAsync(*h.window));
  Check(cancelled.Succeeded() && cancelled->cancelled && cancelled->contacts.empty(),
        "Picker cancellation must succeed with cancelled=true");

  // Multi-select succeeds when supported, fails with Unsupported when disabled (no silent downgrade).
  auto multi = RunTask(ui, *h.tasks, h.service->PickContactsAsync(*h.window));
  Check(multi.Succeeded() && multi->contacts.size() == 2, "Multi-select picker must return selected contacts");
  h.backend->capabilities.can_pick_multiple = false;
  auto multi_unsupported = RunTask(ui, *h.tasks, h.service->PickContactsAsync(*h.window));
  Check(!multi_unsupported.Succeeded() && multi_unsupported.Error().code == ContactsErrorCode::Unsupported,
        "PickContactsAsync must fail with Unsupported when can_pick_multiple is false");
  h.backend->capabilities.can_pick_multiple = true;

  // Invalid field mask rejected cleanly.
  auto bad_mask = RunTask(ui, *h.tasks, h.service->PickContactAsync(*h.window, {.fields = ContactFieldMask{1u << 30}}));
  Check(!bad_mask.Succeeded() && bad_mask.Error().code == ContactsErrorCode::InvalidArgument,
        "Unknown field mask bits must return InvalidArgument");

  // Overlapping picker and ExpandLimitedAccess presentations return Busy.
  h.backend->hold_next_pick = true;
  std::optional<ContactsResult<ContactPickResult>> first_pick;
  h.tasks->Launch([&]() -> Task<void> {
    first_pick.emplace(co_await h.service->PickContactAsync(*h.window));
  });
  ui.Pump();
  Check(h.backend->pending_pick.has_value(), "First picker should be active");

  auto overlapping_pick = RunTask(ui, *h.tasks, h.service->PickContactAsync(*h.window));
  Check(!overlapping_pick.Succeeded() && overlapping_pick.Error().code == ContactsErrorCode::Busy,
        "Concurrent picker presentation must return Busy");

  auto overlapping_expand = RunTask(ui, *h.tasks, h.service->ExpandLimitedAccessAsync(*h.window));
  Check(!overlapping_expand.Succeeded() && overlapping_expand.Error().code == ContactsErrorCode::Busy,
        "ExpandLimitedAccessAsync must share presentation lock and return Busy");

  h.backend->pending_pick->Complete(ContactsResult<ContactPickResult>::Success(ContactPickResult{.cancelled = true}));
  h.backend->pending_pick.reset();
  ui.Pump();
  Check(first_pick.has_value() && first_pick->Succeeded() && first_pick->Value().cancelled,
        "First picker should settle once completed");
}

void VerifyQueryPaginationFilteringAndLimitedScope() {
  Harness h;
  h.backend->store = {
      MakeContact("c1", "Charlie Brown", "Charlie", "Brown", "+1 (555) 111-2222", "charlie@work.io", true),
      MakeContact("c2", "Alice Adams", "Alice", "Adams", "", "alice@example.com", false),
      MakeContact("c3", "Bob Carter", "Bob", "Carter", "+86 139-0000-1234", "", true),
      MakeContact("c4", "Diana Zhou", "Diana", "Zhou", "+86 139-0000-9999", "diana@example.com", false),
      MakeContact("c5", "Evan Li", "Evan", "Li", "+1 555-333-4444", "evan@work.io", false),
  };
  Application app = h.MakeApp();
  UiTest ui(app);

  // Validation: invalid page_size, embedded NUL, invalid cursor.
  auto bad_low = RunTask(ui, *h.tasks, h.service->QueryContactsAsync({.page_size = 0}));
  Check(!bad_low.Succeeded() && bad_low.Error().code == ContactsErrorCode::InvalidArgument, "page_size=0 invalid");
  auto bad_high = RunTask(ui, *h.tasks, h.service->QueryContactsAsync({.page_size = 201}));
  Check(!bad_high.Succeeded() && bad_high.Error().code == ContactsErrorCode::InvalidArgument, "page_size=201 invalid");
  auto bad_cursor = RunTask(ui, *h.tasks, h.service->QueryContactsAsync({.cursor = std::string("bogus")}));
  Check(!bad_cursor.Succeeded() && bad_cursor.Error().code == ContactsErrorCode::InvalidArgument, "bad cursor invalid");
  std::string with_null("abc");
  with_null.push_back('\0');
  auto bad_null = RunTask(ui, *h.tasks, h.service->QueryContactsAsync({.query_text = with_null}));
  Check(!bad_null.Succeeded() && bad_null.Error().code == ContactsErrorCode::InvalidArgument, "embedded NUL invalid");

  // Permission enforcement (never implicitly prompts).
  h.backend->permission = PermissionStatus::NotDetermined;
  auto perm_req = RunTask(ui, *h.tasks, h.service->QueryContactsAsync());
  Check(!perm_req.Succeeded() && perm_req.Error().code == ContactsErrorCode::PermissionRequired,
        "NotDetermined must return PermissionRequired");
  h.backend->permission = PermissionStatus::Denied;
  auto perm_den = RunTask(ui, *h.tasks, h.service->QueryContactsAsync());
  Check(!perm_den.Succeeded() && perm_den.Error().code == ContactsErrorCode::PermissionDenied,
        "Denied must return PermissionDenied");

  // Missing iOS Note entitlement maps to ConfigurationMissing.
  h.backend->permission = PermissionStatus::Granted;
  h.backend->has_note_entitlement = false;
  auto note_err = RunTask(ui, *h.tasks, h.service->QueryContactsAsync({.fields = ContactField::Note}));
  Check(!note_err.Succeeded() && note_err.Error().code == ContactsErrorCode::ConfigurationMissing,
        "Missing notes entitlement must return ConfigurationMissing");
  h.backend->has_note_entitlement = true;

  // Full pagination across 3 pages sorted by DisplayNameAscending.
  ContactQuery q{.sort_order = ContactSortOrder::DisplayNameAscending, .page_size = 2};
  auto p1 = RunTask(ui, *h.tasks, h.service->QueryContactsAsync(q));
  Check(p1.Succeeded() && p1->access_scope == AccessScope::Full && p1->contacts.size() == 2 && p1->has_more &&
            p1->next_cursor.has_value() && p1->total_count == 5,
        "Page 1 pagination mismatch");
  Check(p1->contacts[0].display_name == "Alice Adams" && p1->contacts[1].display_name == "Bob Carter",
        "Page 1 sort order mismatch");

  // Reusing cursor with a different filter must fail with InvalidArgument.
  ContactQuery mismatched = q;
  mismatched.require_phone = true;
  mismatched.cursor = p1->next_cursor;
  auto mismatch_res = RunTask(ui, *h.tasks, h.service->QueryContactsAsync(mismatched));
  Check(!mismatch_res.Succeeded() && mismatch_res.Error().code == ContactsErrorCode::InvalidArgument,
        "Cursor reused with altered query must return InvalidArgument");

  q.cursor = p1->next_cursor;
  auto p2 = RunTask(ui, *h.tasks, h.service->QueryContactsAsync(q));
  Check(p2.Succeeded() && p2->contacts.size() == 2 && p2->has_more && p2->next_cursor.has_value(),
        "Page 2 pagination mismatch");
  Check(p2->contacts[0].display_name == "Charlie Brown" && p2->contacts[1].display_name == "Diana Zhou",
        "Page 2 sort order mismatch");

  q.cursor = p2->next_cursor;
  auto p3 = RunTask(ui, *h.tasks, h.service->QueryContactsAsync(q));
  Check(p3.Succeeded() && p3->contacts.size() == 1 && !p3->has_more && !p3->next_cursor.has_value(),
        "Page 3 pagination mismatch");
  Check(p3->contacts[0].display_name == "Evan Li", "Page 3 item mismatch");

  // Filters: phone_filter normalized digits, email_filter, require_phone, require_email.
  auto phone_res = RunTask(ui, *h.tasks, h.service->QueryContactsAsync({.phone_filter = std::string("5551112222")}));
  Check(phone_res.Succeeded() && phone_res->contacts.size() == 1 && phone_res->contacts[0].id->value == "c1",
        "Normalized phone_filter should match formatted phone");

  auto email_res = RunTask(ui, *h.tasks, h.service->QueryContactsAsync({.email_filter = std::string("@WORK.IO")}));
  Check(email_res.Succeeded() && email_res->contacts.size() == 2,
        "Case-insensitive email_filter should match 2 contacts");

  auto both_req = RunTask(ui, *h.tasks, h.service->QueryContactsAsync({.require_phone = true, .require_email = true}));
  Check(both_req.Succeeded() && both_req->contacts.size() == 3,
        "require_phone && require_email should exclude contacts missing either");

  // Limited permission semantics + ExpandLimitedAccessAsync.
  h.backend->permission = PermissionStatus::Limited;
  h.backend->limited_ids = {"c1"};
  auto lim_page = RunTask(ui, *h.tasks, h.service->QueryContactsAsync());
  Check(lim_page.Succeeded() && lim_page->access_scope == AccessScope::Limited && lim_page->contacts.size() == 1 &&
            lim_page->contacts[0].id->value == "c1",
        "Limited query must return AccessScope::Limited and only authorized contacts");

  auto outside = RunTask(ui, *h.tasks, h.service->GetContactAsync(ContactId{"c3"}));
  Check(!outside.Succeeded() && outside.Error().code == ContactsErrorCode::NotFound,
        "GetContactAsync outside Limited subset must return NotFound");

  auto expanded = RunTask(ui, *h.tasks, h.service->ExpandLimitedAccessAsync(*h.window));
  Check(expanded.Succeeded() && expanded->permission_status == PermissionStatus::Limited &&
            expanded->newly_authorized_ids.size() == 1 && expanded->newly_authorized_ids[0].value == "c3",
        "ExpandLimitedAccessAsync must return newly authorized IDs");

  auto now_visible = RunTask(ui, *h.tasks, h.service->GetContactAsync(ContactId{"c3"}));
  Check(now_visible.Succeeded() && now_visible->id->value == "c3",
        "Expanded contact must become accessible via GetContactAsync");

  // Lazy thumbnails: hit vs nullopt vs invalid empty id.
  auto thumb_hit = RunTask(ui, *h.tasks, h.service->LoadThumbnailAsync(ContactId{"c1"}));
  Check(thumb_hit.Succeeded() && thumb_hit->has_value() && thumb_hit.Value()->mime_type == "image/png",
        "LoadThumbnailAsync must return encoded photo bytes");
  h.backend->permission = PermissionStatus::Granted;
  auto thumb_none = RunTask(ui, *h.tasks, h.service->LoadThumbnailAsync(ContactId{"c2"}));
  Check(thumb_none.Succeeded() && !thumb_none->has_value(),
        "LoadThumbnailAsync must return nullopt when contact has no photo");
  auto thumb_invalid = RunTask(ui, *h.tasks, h.service->LoadThumbnailAsync(ContactId{}));
  Check(!thumb_invalid.Succeeded() && thumb_invalid.Error().code == ContactsErrorCode::InvalidArgument,
        "Empty ContactId must return InvalidArgument");
}

void VerifyChangeSubscriptionAndShutdown() {
  Harness h;
  Application app = h.MakeApp();
  std::shared_ptr<SystemContacts> retained_service;
  std::optional<WindowHandle> retained_window;

  {
    UiTest ui(app);
    retained_service = h.service;
    retained_window = h.window;

    // Empty callback rejected.
    auto empty_sub = h.service->SubscribeChanges({});
    Check(!empty_sub.Succeeded() && empty_sub.Error().code == ContactsErrorCode::InvalidArgument,
          "Empty change callback must fail with InvalidArgument");

    std::vector<std::uint64_t> seq1;
    std::vector<std::uint64_t> seq2;
    auto sub1 = h.service->SubscribeChanges([&](ContactsChangedEvent e) { seq1.push_back(e.sequence); });
    auto sub2 = h.service->SubscribeChanges([&](ContactsChangedEvent e) { seq2.push_back(e.sequence); });
    Check(sub1.Succeeded() && sub2.Succeeded() && sub1->Active() && sub2->Active(),
          "Subscriptions should be active");
    Check(h.backend->observer_start_count == 1 && h.backend->observer_stop_count == 0,
          "Multiple subscribers must multiplex onto one backend observer");

    // Trigger backend change event; stop sub2 BEFORE pump to verify queued delivery suppression.
    h.backend->change_emitter();
    sub2->Stop();
    Check(!sub2->Active(), "Stopped subscription must report Active()==false");
    ui.Pump();
    Check(seq1 == std::vector<std::uint64_t>{1} && seq2.empty(),
          "Stopped subscription must suppress even already-queued callbacks");

    // Stopping last subscriber tears down backend observer.
    sub1->Stop();
    Check(h.backend->observer_stop_count == 1, "Stopping last subscriber must stop backend observer");

    // Re-subscribe and leave active across Runtime shutdown to verify automatic cleanup.
    auto sub3 = h.service->SubscribeChanges([&](ContactsChangedEvent e) { seq1.push_back(e.sequence); });
    Check(sub3.Succeeded() && h.backend->observer_start_count == 2, "Re-subscribing must restart backend observer");
    h.backend->change_emitter();
    // Leave UiTest scope without pumping: teardown must retire service and stop observer.
  }

  Check(h.backend->observer_stop_count == 2, "Runtime shutdown must stop active backend observer");

  // Retained service handle must report Closed after shutdown.
  auto after_sub = retained_service->SubscribeChanges([](ContactsChangedEvent) {});
  Check(!after_sub.Succeeded() && after_sub.Error().code == ContactsErrorCode::Closed,
        "Retained service must report Closed after runtime shutdown");
  Check(!retained_window->IsOpen(), "WindowHandle must be closed after UiTest teardown");
}

} // namespace

int main() {
  try {
    VerifyDefaultPlatformBackend();
    VerifyPickerAdmissionAndBusy();
    VerifyQueryPaginationFilteringAndLimitedScope();
    VerifyChangeSubscriptionAndShutdown();
    std::cout << "All SystemContacts contract tests passed.\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "SystemContacts contract test failed: " << error.what() << "\n";
    return 1;
  }
}
