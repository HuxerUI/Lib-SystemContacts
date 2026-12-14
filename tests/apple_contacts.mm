#include "../platform/apple/src/apple_contacts_store.h"

#import <Contacts/Contacts.h>
#import <Foundation/Foundation.h>
#import <TargetConditionals.h>

#include <huxerui/huxerui.h>
#include <huxerui/testing/ui_test.h>

#include <atomic>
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
namespace sc_detail = huxerui::systemcontacts::detail;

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
  return Text("Apple Contacts Test");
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

void VerifyAppleContactConversion() {
  @autoreleasepool {
    CNMutableContact* raw = [[CNMutableContact alloc] init];
    raw.namePrefix = @"Dr.";
    raw.givenName = @"Mei";
    raw.middleName = @"Q.";
    raw.familyName = @"Lin";
    raw.nameSuffix = @"PhD";
    raw.nickname = @"MeiL";
    raw.phoneticGivenName = @"mei";
    raw.phoneticFamilyName = @"lin";
    raw.organizationName = @"Huxer Labs";
    raw.departmentName = @"UI";
    raw.jobTitle = @"Staff Engineer";
    raw.note = @"Preferred engineering contact";

    CNPhoneNumber* mobileNum = [CNPhoneNumber phoneNumberWithStringValue:@"+1-415-555-0101"];
    CNPhoneNumber* customNum = [CNPhoneNumber phoneNumberWithStringValue:@"+1-415-555-0102"];
    raw.phoneNumbers = @[
      [CNLabeledValue labeledValueWithLabel:CNLabelPhoneNumberiPhone value:mobileNum],
      [CNLabeledValue labeledValueWithLabel:@"Satellite" value:customNum],
    ];
    raw.emailAddresses = @[
      [CNLabeledValue labeledValueWithLabel:CNLabelWork value:@"mei@example.com"],
    ];

    CNMutablePostalAddress* postal = [[CNMutablePostalAddress alloc] init];
    postal.street = @"1 Infinite Way";
    postal.city = @"Cupertino";
    postal.state = @"CA";
    postal.postalCode = @"95014";
    postal.country = @"United States";
    postal.ISOCountryCode = @"US";
    raw.postalAddresses = @[
      [CNLabeledValue labeledValueWithLabel:CNLabelHome value:postal],
    ];
    raw.urlAddresses = @[
      [CNLabeledValue labeledValueWithLabel:CNLabelWork value:@"https://example.com/mei"],
    ];

    NSDateComponents* yearlessBday = [[NSDateComponents alloc] init];
    yearlessBday.month = 5;
    yearlessBday.day = 20;
    raw.birthday = yearlessBday;

    const unsigned char png_header[] = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
    raw.imageData = [NSData dataWithBytes:png_header length:sizeof(png_header)];

    const ContactFieldMask full = ContactFields::Standard | ContactField::Note | ContactField::Thumbnail;
    const Contact converted = sc_detail::ConvertAppleContact(raw, full, true);

    Check(converted.id.has_value() && !converted.id->Empty(), "CNContact identifier must populate ContactId");
    Check(converted.populated_fields == full, "All requested Apple fields should be marked populated");
    Check(!converted.display_name.empty(), "Display name must be formatted");
    Check(converted.name.has_value() && converted.name->given_name == "Mei" &&
              converted.name->family_name == "Lin" && converted.name->phonetic_family_name == "lin",
          "StructuredName conversion mismatch");
    Check(converted.phones.size() == 2 &&
              converted.phones[0].label.kind == ContactLabelKind::Mobile &&
              converted.phones[1].label.kind == ContactLabelKind::Custom &&
              converted.phones[1].label.custom_label == "Satellite",
          "Phone label conversion mismatch");
    Check(converted.emails.size() == 1 && converted.emails[0].value == "mei@example.com" &&
              converted.emails[0].label.kind == ContactLabelKind::Work,
          "Email conversion mismatch");
    Check(converted.addresses.size() == 1 && converted.addresses[0].city == "Cupertino" &&
              converted.addresses[0].iso_country_code == "US" && !converted.addresses[0].formatted.empty(),
          "PostalAddress conversion mismatch");
    Check(converted.organization.has_value() && converted.organization->company == "Huxer Labs" &&
              converted.organization->job_title == "Staff Engineer",
          "Organization conversion mismatch");
    Check(converted.birthday.has_value() && !converted.birthday->year.has_value() &&
              converted.birthday->month == 5 && converted.birthday->day == 20,
          "Yearless birthday conversion mismatch");
    Check(converted.urls.size() == 1 && converted.urls[0].value == "https://example.com/mei",
          "URL conversion mismatch");
    Check(converted.note == "Preferred engineering contact", "Note conversion mismatch");

    // Verify field projection omits unrequested fields cleanly.
    const Contact projected = sc_detail::ConvertAppleContact(raw, ContactFields::Communication, false);
    Check(projected.populated_fields == ContactFields::Communication, "Projected mask mismatch");
    Check(!projected.name.has_value() && !projected.organization.has_value() &&
              !projected.note.has_value() && !projected.thumbnail.has_value(),
          "Unrequested Apple fields must not be populated");
  }
}

void VerifyAppleChangeNotification() {
  @autoreleasepool {
    std::atomic<int> count{0};
    auto started = sc_detail::StartAppleChangeObservation([&] { ++count; });
    Check(started.Succeeded(), "StartAppleChangeObservation must succeed");

    [[NSNotificationCenter defaultCenter] postNotificationName:CNContactStoreDidChangeNotification object:nil];
    Check(count.load() == 1, "Observer must fire on CNContactStoreDidChangeNotification");

    started.Value()();
    [[NSNotificationCenter defaultCenter] postNotificationName:CNContactStoreDidChangeNotification object:nil];
    Check(count.load() == 1, "Stopped Apple observer must not fire again");
  }
}

void VerifyPlatformBackendCapabilities() {
  Capture cap;
  g_capture = &cap;
  Application app(RootView, {.application_hooks = {systemcontacts::Install}});
  UiTest ui(app);

  const auto caps = RunTask(ui, *cap.tasks, cap.service->QueryCapabilitiesAsync());
  Check(caps.Succeeded(), "Apple capability query must succeed");
  Check(caps->can_query_store && caps->can_load_thumbnails && caps->can_observe_changes,
        "Apple platforms must support store query, thumbnails, and change observation");
  Check(!caps->picker_requires_user_activation, "Apple platforms do not require Web user activation");
  Check(caps->query_supported_fields.Has(ContactField::Note) &&
            caps->query_supported_fields.Has(ContactField::Thumbnail),
        "Apple query_supported_fields must include Note and Thumbnail");

#if TARGET_OS_IOS
  Check(caps->can_pick_single && caps->can_pick_multiple,
        "iOS must advertise both single and multi-select CNContactPickerViewController");
  Check(caps->picker_supported_fields.Has(ContactField::Phones) &&
            !caps->picker_supported_fields.Has(ContactField::Note),
        "iOS picker_supported_fields must exclude Note to avoid entitlement requirement");
#else
  Check(!caps->can_pick_single && !caps->can_pick_multiple && !caps->can_expand_limited_access,
        "macOS V1 must report picker and limited expansion as false");
  const auto pick1 = RunTask(ui, *cap.tasks, cap.service->PickContactAsync(*cap.window));
  Check(!pick1.Succeeded() && pick1.Error().code == ContactsErrorCode::Unsupported,
        "macOS PickContactAsync must return Unsupported");
  const auto pickn = RunTask(ui, *cap.tasks, cap.service->PickContactsAsync(*cap.window));
  Check(!pickn.Succeeded() && pickn.Error().code == ContactsErrorCode::Unsupported,
        "macOS PickContactsAsync must return Unsupported");
  const auto expand = RunTask(ui, *cap.tasks, cap.service->ExpandLimitedAccessAsync(*cap.window));
  Check(!expand.Succeeded() && expand.Error().code == ContactsErrorCode::Unsupported,
        "macOS ExpandLimitedAccessAsync must return Unsupported");
#endif
}

} // namespace

int main() {
  try {
    VerifyAppleContactConversion();
    VerifyAppleChangeNotification();
    VerifyPlatformBackendCapabilities();
    std::cout << "All Apple contacts backend tests passed.\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "Apple contacts backend test failed: " << error.what() << "\n";
    return 1;
  }
}
