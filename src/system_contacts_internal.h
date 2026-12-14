#pragma once

#include <huxerui/systemcontacts.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace huxerui::systemcontacts::detail {

constexpr std::size_t kMinPageSize = 1;
constexpr std::size_t kMaxPageSize = 200;

template <class T>
ContactsResult<T> Failure(ContactsErrorCode code, std::string message) {
  return ContactsResult<T>::Failure(ContactsError{code, std::move(message)});
}

ContactsError DefaultError(ContactsErrorCode code);

/// @brief Platform backend interface implemented once per OS family (or mocked in contract tests).
class Backend {
public:
  virtual ~Backend() = default;

  /// Optional registration hook invoked during systemcontacts::Install().
  virtual void Register(ApplicationContext&) {}

  virtual Task<ContactsResult<ContactsCapabilities>> QueryCapabilitiesAsync() = 0;

  virtual Task<ContactsResult<ContactPickResult>> PickContactAsync(
      WindowHandle owner, ContactPickOptions options) {
    (void)owner;
    (void)options;
    co_return Failure<ContactPickResult>(
        ContactsErrorCode::Unsupported, "System contact picker is unsupported on this platform");
  }

  virtual Task<ContactsResult<ContactPickResult>> PickContactsAsync(
      WindowHandle owner, ContactPickOptions options) {
    (void)owner;
    (void)options;
    co_return Failure<ContactPickResult>(
        ContactsErrorCode::Unsupported, "Multi-select system contact picker is unsupported on this platform");
  }

  virtual Task<ContactsResult<ContactPage>> QueryContactsAsync(ContactQuery query) {
    (void)query;
    co_return Failure<ContactPage>(
        ContactsErrorCode::Unsupported, "Contact store queries are unsupported on this platform");
  }

  virtual Task<ContactsResult<Contact>> GetContactAsync(ContactId id, ContactFieldMask fields) {
    (void)id;
    (void)fields;
    co_return Failure<Contact>(
        ContactsErrorCode::Unsupported, "Contact store lookups are unsupported on this platform");
  }

  virtual Task<ContactsResult<std::optional<ContactPhoto>>> LoadThumbnailAsync(ContactId id) {
    (void)id;
    co_return Failure<std::optional<ContactPhoto>>(
        ContactsErrorCode::Unsupported, "Contact thumbnail loading is unsupported on this platform");
  }

  virtual Task<ContactsResult<LimitedAccessExpansionResult>> ExpandLimitedAccessAsync(WindowHandle owner) {
    (void)owner;
    co_return Failure<LimitedAccessExpansionResult>(
        ContactsErrorCode::Unsupported, "In-app limited contacts expansion is unsupported on this platform");
  }

  /// Starts coarse store-change observation; returns a stop callback on success.
  virtual ContactsResult<std::function<void()>> StartChangeObservation(std::function<void()> on_changed) {
    (void)on_changed;
    return Failure<std::function<void()>>(
        ContactsErrorCode::Unsupported, "Contact store change observation is unsupported on this platform");
  }
};

/// Implemented by the active platform backend translation unit.
std::shared_ptr<Backend> CreateBackend();

/// Test/internal entry point allowing contract tests to inject a mock backend.
void InstallService(ApplicationContext& context, std::shared_ptr<Backend> backend);

/// Computes a stable 64-bit fingerprint for query filter/sort/projection parameters (excluding cursor/page_size).
std::uint64_t QueryFingerprint(const ContactQuery& query) noexcept;

/// Encodes an opaque cursor binding offset and query fingerprint.
std::string EncodeCursor(std::size_t offset, std::uint64_t fingerprint);

/// Decodes and validates an opaque cursor against the expected query fingerprint.
std::optional<std::size_t> DecodeCursor(std::string_view cursor, std::uint64_t expected_fingerprint);

/// ASCII-case-insensitive substring match + digits-only normalization for phone matching.
std::string NormalizeDigits(std::string_view input);
bool ContainsCaseInsensitive(std::string_view haystack, std::string_view needle);
bool MatchesQuery(const Contact& contact, const ContactQuery& query);
bool CompareContacts(const Contact& lhs, const Contact& rhs, ContactSortOrder sort_order);

/// Applies query filtering, sorting, and cursor pagination over a snapshot of contacts.
ContactsResult<ContactPage> PaginateContacts(
    std::vector<Contact> candidates, const ContactQuery& query, AccessScope scope);

} // namespace huxerui::systemcontacts::detail
