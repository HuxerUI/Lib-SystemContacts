#include "../../apple/src/apple_contacts_store.h"

#import <Contacts/Contacts.h>
#import <ContactsUI/ContactsUI.h>
#import <UIKit/UIKit.h>

#include <huxerui/ios/platform_registry.h>

#include <atomic>
#include <memory>
#include <utility>

@protocol HUXSystemContactsLimitedAccessPresenterProtocol <NSObject>
+ (BOOL)isSupported;
+ (nullable void (^)(void))presentFrom:(UIViewController*)presenter
                            completion:(void (^)(NSInteger authorizationStatusRaw,
                                               NSArray<NSString*>* newlyAuthorizedIds,
                                               NSString* _Nullable errorMessage))completion;
@end

@interface HUXContactsSinglePickerDelegate
    : NSObject <CNContactPickerDelegate, UIAdaptivePresentationControllerDelegate>
@property(nonatomic, copy) void (^onPick)(CNContact* _Nullable contact);
@property(nonatomic, copy) void (^onCancel)(void);
@end

@implementation HUXContactsSinglePickerDelegate
- (void)contactPicker:(CNContactPickerViewController*)picker didSelectContact:(CNContact*)contact {
  (void)picker;
  if (self.onPick) {
    auto cb = self.onPick;
    self.onPick = nil;
    self.onCancel = nil;
    cb(contact);
  }
}

- (void)contactPickerDidCancel:(CNContactPickerViewController*)picker {
  (void)picker;
  if (self.onCancel) {
    auto cb = self.onCancel;
    self.onPick = nil;
    self.onCancel = nil;
    cb();
  }
}

- (void)presentationControllerDidDismiss:(UIPresentationController*)presentationController {
  (void)presentationController;
  if (self.onCancel) {
    auto cb = self.onCancel;
    self.onPick = nil;
    self.onCancel = nil;
    cb();
  }
}
@end

@interface HUXContactsMultiPickerDelegate
    : NSObject <CNContactPickerDelegate, UIAdaptivePresentationControllerDelegate>
@property(nonatomic, copy) void (^onPick)(NSArray<CNContact*>* contacts);
@property(nonatomic, copy) void (^onCancel)(void);
@end

@implementation HUXContactsMultiPickerDelegate
- (void)contactPicker:(CNContactPickerViewController*)picker didSelectContacts:(NSArray<CNContact*>*)contacts {
  (void)picker;
  if (self.onPick) {
    auto cb = self.onPick;
    self.onPick = nil;
    self.onCancel = nil;
    cb(contacts);
  }
}

- (void)contactPickerDidCancel:(CNContactPickerViewController*)picker {
  (void)picker;
  if (self.onCancel) {
    auto cb = self.onCancel;
    self.onPick = nil;
    self.onCancel = nil;
    cb();
  }
}

- (void)presentationControllerDidDismiss:(UIPresentationController*)presentationController {
  (void)presentationController;
  if (self.onCancel) {
    auto cb = self.onCancel;
    self.onPick = nil;
    self.onCancel = nil;
    cb();
  }
}
@end

namespace huxerui::systemcontacts::detail {
namespace {

constexpr ContactFieldMask ApplePickerSupportedFields() noexcept {
  // Exclude Note from picker defaults to avoid requiring com.apple.developer.contacts.notes entitlement.
  return ContactFields::Standard | ContactField::Thumbnail;
}

UIViewController* TopMostPresenter(const WindowHandle& owner) {
  UIWindow* window = ios::GetPlatformWindow(owner);
  if (!window || window.windowScene.activationState != UISceneActivationStateForegroundActive) {
    return nil;
  }
  UIViewController* current = window.rootViewController;
  while (current.presentedViewController && !current.presentedViewController.isBeingDismissed) {
    current = current.presentedViewController;
  }
  return current;
}

Class<HUXSystemContactsLimitedAccessPresenterProtocol> LimitedAccessPresenterClass() {
  Class cls = NSClassFromString(@"HUXSystemContactsLimitedAccessPresenter");
  if (!cls) return nil;
  if (![cls respondsToSelector:@selector(isSupported)] ||
      ![cls respondsToSelector:@selector(presentFrom:completion:)]) {
    return nil;
  }
  return cls;
}

bool SupportsLimitedAccessExpansion() {
  if (@available(iOS 18.0, *)) {
    Class<HUXSystemContactsLimitedAccessPresenterProtocol> cls = LimitedAccessPresenterClass();
    return cls != nil && [cls isSupported] == YES;
  }
  return false;
}

PermissionStatus MapAppleAuthStatus(NSInteger raw_status) {
  switch (static_cast<CNAuthorizationStatus>(raw_status)) {
    case CNAuthorizationStatusNotDetermined:
      return PermissionStatus::NotDetermined;
    case CNAuthorizationStatusRestricted:
      return PermissionStatus::Restricted;
    case CNAuthorizationStatusDenied:
      return PermissionStatus::Denied;
    case CNAuthorizationStatusAuthorized:
      return PermissionStatus::Granted;
    default:
      if (raw_status == 4) {
        return PermissionStatus::Limited;
      }
      return PermissionStatus::Unavailable;
  }
}

Task<ContactsResult<ContactPickResult>> PresentPickerAsync(
    WindowHandle owner, ContactPickOptions options, bool multiple) {
  co_return co_await AwaitCallback<ContactsResult<ContactPickResult>>(
      [owner = std::move(owner), options = std::move(options), multiple](
          CallbackCompletion<ContactsResult<ContactPickResult>> completion) -> std::function<void()> {
        UIViewController* presenter = TopMostPresenter(owner);
        if (!presenter) {
          completion.Complete(Failure<ContactPickResult>(
              ContactsErrorCode::Unavailable, "The originating iOS window is not foreground active"));
          return {};
        }

        CNContactPickerViewController* picker = [[CNContactPickerViewController alloc] init];
        const ContactFieldMask effective_fields = options.fields & ApplePickerSupportedFields();
        const bool include_thumbnail = effective_fields.Has(ContactField::Thumbnail);
        auto settled = std::make_shared<std::atomic_bool>(false);

        if (!multiple) {
          HUXContactsSinglePickerDelegate* delegate = [[HUXContactsSinglePickerDelegate alloc] init];
          picker.delegate = delegate;
          picker.presentationController.delegate = delegate;

          delegate.onPick = ^(CNContact* _Nullable contact) {
            (void)delegate;
            if (settled->exchange(true)) return;
            ContactPickResult out;
            if (contact) {
              out.contacts.push_back(ConvertAppleContact(contact, effective_fields, include_thumbnail));
            } else {
              out.cancelled = true;
            }
            completion.Complete(ContactsResult<ContactPickResult>::Success(std::move(out)));
          };
          delegate.onCancel = ^{
            (void)delegate;
            if (settled->exchange(true)) return;
            completion.Complete(ContactsResult<ContactPickResult>::Success(ContactPickResult{.cancelled = true}));
          };

          [presenter presentViewController:picker animated:YES completion:nil];
          return [picker, delegate, settled] {
            if (!settled->exchange(true)) {
              dispatch_async(dispatch_get_main_queue(), ^{
                delegate.onPick = nil;
                delegate.onCancel = nil;
                if (picker.presentingViewController) {
                  [picker dismissViewControllerAnimated:YES completion:nil];
                }
              });
            }
          };
        }

        HUXContactsMultiPickerDelegate* delegate = [[HUXContactsMultiPickerDelegate alloc] init];
        picker.delegate = delegate;
        picker.presentationController.delegate = delegate;

        delegate.onPick = ^(NSArray<CNContact*>* contacts) {
          (void)delegate;
          if (settled->exchange(true)) return;
          ContactPickResult out;
          if (!contacts || contacts.count == 0) {
            out.cancelled = true;
          } else {
            out.contacts.reserve(contacts.count);
            for (CNContact* item in contacts) {
              out.contacts.push_back(ConvertAppleContact(item, effective_fields, include_thumbnail));
            }
          }
          completion.Complete(ContactsResult<ContactPickResult>::Success(std::move(out)));
        };
        delegate.onCancel = ^{
          (void)delegate;
          if (settled->exchange(true)) return;
          completion.Complete(ContactsResult<ContactPickResult>::Success(ContactPickResult{.cancelled = true}));
        };

        [presenter presentViewController:picker animated:YES completion:nil];
        return [picker, delegate, settled] {
          if (!settled->exchange(true)) {
            dispatch_async(dispatch_get_main_queue(), ^{
              delegate.onPick = nil;
              delegate.onCancel = nil;
              if (picker.presentingViewController) {
                [picker dismissViewControllerAnimated:YES completion:nil];
              }
            });
          }
        };
      });
}

class IosBackend final : public Backend {
public:
  Task<ContactsResult<ContactsCapabilities>> QueryCapabilitiesAsync() override {
    ContactsCapabilities caps;
    caps.can_pick_single = true;
    caps.can_pick_multiple = true;
    caps.can_query_store = true;
    caps.can_load_thumbnails = true;
    caps.can_observe_changes = true;
    caps.can_expand_limited_access = SupportsLimitedAccessExpansion();
    caps.picker_requires_user_activation = false;
    caps.picker_supported_fields = ApplePickerSupportedFields();
    caps.query_supported_fields = AppleQuerySupportedFields();
    co_return ContactsResult<ContactsCapabilities>::Success(caps);
  }

  Task<ContactsResult<ContactPickResult>> PickContactAsync(
      WindowHandle owner, ContactPickOptions options) override {
    co_return co_await PresentPickerAsync(std::move(owner), std::move(options), false);
  }

  Task<ContactsResult<ContactPickResult>> PickContactsAsync(
      WindowHandle owner, ContactPickOptions options) override {
    co_return co_await PresentPickerAsync(std::move(owner), std::move(options), true);
  }

  Task<ContactsResult<ContactPage>> QueryContactsAsync(ContactQuery query) override {
    co_return co_await QueryAppleContactsAsync(std::move(query));
  }

  Task<ContactsResult<Contact>> GetContactAsync(ContactId id, ContactFieldMask fields) override {
    co_return co_await GetAppleContactAsync(std::move(id), fields);
  }

  Task<ContactsResult<std::optional<ContactPhoto>>> LoadThumbnailAsync(ContactId id) override {
    co_return co_await LoadAppleThumbnailAsync(std::move(id));
  }

  Task<ContactsResult<LimitedAccessExpansionResult>> ExpandLimitedAccessAsync(WindowHandle owner) override {
    Class<HUXSystemContactsLimitedAccessPresenterProtocol> cls = LimitedAccessPresenterClass();
    if (!cls || ![cls isSupported]) {
      co_return Failure<LimitedAccessExpansionResult>(
          ContactsErrorCode::Unsupported,
          "In-app limited contacts expansion requires iOS 18 or newer with the SystemContacts Swift package");
    }

    co_return co_await AwaitCallback<ContactsResult<LimitedAccessExpansionResult>>(
        [owner = std::move(owner), cls](
            CallbackCompletion<ContactsResult<LimitedAccessExpansionResult>> completion) -> std::function<void()> {
          UIViewController* presenter = TopMostPresenter(owner);
          if (!presenter) {
            completion.Complete(Failure<LimitedAccessExpansionResult>(
                ContactsErrorCode::Unavailable, "The originating iOS window is not foreground active"));
            return {};
          }

          auto cancel_block = [cls presentFrom:presenter
                                    completion:^(NSInteger status_raw,
                                                 NSArray<NSString*>* newly_authorized,
                                                 NSString* _Nullable error_message) {
                                      if (error_message && error_message.length > 0) {
                                        const char* msg = error_message.UTF8String;
                                        completion.Complete(Failure<LimitedAccessExpansionResult>(
                                            ContactsErrorCode::PlatformFailure,
                                            msg ? msg : "Limited access expansion failed"));
                                        return;
                                      }
                                      LimitedAccessExpansionResult result;
                                      result.permission_status = MapAppleAuthStatus(status_raw);
                                      for (NSString* ident in newly_authorized) {
                                        if (ident.length > 0 && ident.UTF8String) {
                                          result.newly_authorized_ids.push_back(ContactId{ident.UTF8String});
                                        }
                                      }
                                      completion.Complete(
                                          ContactsResult<LimitedAccessExpansionResult>::Success(std::move(result)));
                                    }];
          if (!cancel_block) return {};
          return [cancel_block] { cancel_block(); };
        });
  }

  ContactsResult<std::function<void()>> StartChangeObservation(std::function<void()> on_changed) override {
    return StartAppleChangeObservation(std::move(on_changed));
  }
};

} // namespace

std::shared_ptr<Backend> CreateBackend() {
  return std::make_shared<IosBackend>();
}

} // namespace huxerui::systemcontacts::detail
