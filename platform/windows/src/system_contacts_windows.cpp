#include "../../../src/system_contacts_internal.h"

namespace huxerui::systemcontacts::detail {
namespace {

class WindowsBackend final : public Backend {
public:
  Task<ContactsResult<ContactsCapabilities>> QueryCapabilitiesAsync() override {
    co_return ContactsResult<ContactsCapabilities>::Success(ContactsCapabilities{});
  }
};

} // namespace

std::shared_ptr<Backend> CreateBackend() {
  return std::make_shared<WindowsBackend>();
}

} // namespace huxerui::systemcontacts::detail
