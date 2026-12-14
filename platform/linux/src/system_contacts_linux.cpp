#include "../../../src/system_contacts_internal.h"

namespace huxerui::systemcontacts::detail {
namespace {

class LinuxBackend final : public Backend {
public:
  Task<ContactsResult<ContactsCapabilities>> QueryCapabilitiesAsync() override {
    co_return ContactsResult<ContactsCapabilities>::Success(ContactsCapabilities{});
  }
};

} // namespace

std::shared_ptr<Backend> CreateBackend() {
  return std::make_shared<LinuxBackend>();
}

} // namespace huxerui::systemcontacts::detail
