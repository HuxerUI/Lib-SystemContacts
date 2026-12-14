#include "../../apple/src/apple_contacts_store.h"

namespace huxerui::systemcontacts::detail {
namespace {

class MacOsBackend final : public Backend {
public:
  Task<ContactsResult<ContactsCapabilities>> QueryCapabilitiesAsync() override {
    ContactsCapabilities caps;
    caps.can_pick_single = false;
    caps.can_pick_multiple = false;
    caps.can_query_store = true;
    caps.can_load_thumbnails = true;
    caps.can_observe_changes = true;
    caps.can_expand_limited_access = false;
    caps.picker_requires_user_activation = false;
    caps.query_supported_fields = AppleQuerySupportedFields();
    co_return ContactsResult<ContactsCapabilities>::Success(caps);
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

  ContactsResult<std::function<void()>> StartChangeObservation(std::function<void()> on_changed) override {
    return StartAppleChangeObservation(std::move(on_changed));
  }
};

} // namespace

std::shared_ptr<Backend> CreateBackend() {
  return std::make_shared<MacOsBackend>();
}

} // namespace huxerui::systemcontacts::detail
