#include "system_contacts_internal.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <charconv>
#include <map>
#include <mutex>
#include <sstream>
#include <utility>

namespace huxerui::systemcontacts::detail {

namespace {

constexpr std::uint32_t kAllKnownFieldBits =
    static_cast<std::uint32_t>(ContactField::DisplayName) |
    static_cast<std::uint32_t>(ContactField::StructuredName) |
    static_cast<std::uint32_t>(ContactField::Phones) |
    static_cast<std::uint32_t>(ContactField::Emails) |
    static_cast<std::uint32_t>(ContactField::PostalAddresses) |
    static_cast<std::uint32_t>(ContactField::Organization) |
    static_cast<std::uint32_t>(ContactField::Birthday) |
    static_cast<std::uint32_t>(ContactField::Urls) |
    static_cast<std::uint32_t>(ContactField::Note) |
    static_cast<std::uint32_t>(ContactField::Thumbnail);

constexpr char kCursorPrefix[] = "sc1:";

bool HasEmbeddedNull(std::string_view value) noexcept {
  return value.find('\0') != std::string_view::npos;
}

bool ValidFieldMask(ContactFieldMask mask) noexcept {
  return (mask.bits & ~kAllKnownFieldBits) == 0;
}

bool ValidSortOrder(ContactSortOrder order) noexcept {
  switch (order) {
    case ContactSortOrder::PlatformDefault:
    case ContactSortOrder::DisplayNameAscending:
    case ContactSortOrder::GivenNameAscending:
    case ContactSortOrder::FamilyNameAscending:
      return true;
  }
  return false;
}

std::string ToLowerAscii(std::string_view input) {
  std::string out;
  out.reserve(input.size());
  for (const unsigned char ch : input) {
    out.push_back(static_cast<char>(std::tolower(ch)));
  }
  return out;
}

void HashBytes(std::uint64_t& hash, std::string_view data) noexcept {
  for (const unsigned char ch : data) {
    hash ^= static_cast<std::uint64_t>(ch);
    hash *= 1099511628211ULL;
  }
  hash ^= 0xffULL;
  hash *= 1099511628211ULL;
}

void HashUint64(std::uint64_t& hash, std::uint64_t value) noexcept {
  for (int i = 0; i < 8; ++i) {
    hash ^= (value >> (i * 8)) & 0xffULL;
    hash *= 1099511628211ULL;
  }
}

std::string SortKeyPrimary(const Contact& contact, ContactSortOrder order) {
  switch (order) {
    case ContactSortOrder::GivenNameAscending:
      if (contact.name && !contact.name->given_name.empty()) {
        return ToLowerAscii(contact.name->given_name);
      }
      return ToLowerAscii(contact.display_name);
    case ContactSortOrder::FamilyNameAscending:
      if (contact.name && !contact.name->family_name.empty()) {
        return ToLowerAscii(contact.name->family_name);
      }
      return ToLowerAscii(contact.display_name);
    case ContactSortOrder::PlatformDefault:
    case ContactSortOrder::DisplayNameAscending:
      return ToLowerAscii(contact.display_name);
  }
  return ToLowerAscii(contact.display_name);
}

std::string SortKeySecondary(const Contact& contact, ContactSortOrder order) {
  switch (order) {
    case ContactSortOrder::GivenNameAscending:
      if (contact.name && !contact.name->family_name.empty()) {
        return ToLowerAscii(contact.name->family_name);
      }
      break;
    case ContactSortOrder::FamilyNameAscending:
      if (contact.name && !contact.name->given_name.empty()) {
        return ToLowerAscii(contact.name->given_name);
      }
      break;
    case ContactSortOrder::PlatformDefault:
    case ContactSortOrder::DisplayNameAscending:
      break;
  }
  return ToLowerAscii(contact.display_name);
}

ContactsResult<void> ValidateContactId(const ContactId& id) {
  if (id.Empty() || HasEmbeddedNull(id.value)) {
    return Failure<void>(ContactsErrorCode::InvalidArgument, "ContactId must be a non-empty string without null bytes");
  }
  return ContactsResult<void>::Success();
}

ContactsResult<void> ValidatePickOptions(const ContactPickOptions& options) {
  if (!ValidFieldMask(options.fields)) {
    return Failure<void>(ContactsErrorCode::InvalidArgument, "ContactPickOptions contains unknown field bits");
  }
  return ContactsResult<void>::Success();
}

ContactsResult<void> ValidateQuery(const ContactQuery& query) {
  if (query.page_size < kMinPageSize || query.page_size > kMaxPageSize) {
    return Failure<void>(ContactsErrorCode::InvalidArgument, "ContactQuery::page_size must be between 1 and 200");
  }
  if (!ValidFieldMask(query.fields)) {
    return Failure<void>(ContactsErrorCode::InvalidArgument, "ContactQuery::fields contains unknown field bits");
  }
  if (!ValidSortOrder(query.sort_order)) {
    return Failure<void>(ContactsErrorCode::InvalidArgument, "ContactQuery::sort_order is invalid");
  }
  if (HasEmbeddedNull(query.query_text)) {
    return Failure<void>(ContactsErrorCode::InvalidArgument, "ContactQuery::query_text contains a null byte");
  }
  if (query.phone_filter && HasEmbeddedNull(*query.phone_filter)) {
    return Failure<void>(ContactsErrorCode::InvalidArgument, "ContactQuery::phone_filter contains a null byte");
  }
  if (query.email_filter && HasEmbeddedNull(*query.email_filter)) {
    return Failure<void>(ContactsErrorCode::InvalidArgument, "ContactQuery::email_filter contains a null byte");
  }
  if (query.cursor) {
    if (query.cursor->empty() || HasEmbeddedNull(*query.cursor)) {
      return Failure<void>(ContactsErrorCode::InvalidArgument, "ContactQuery::cursor is malformed");
    }
    if (!DecodeCursor(*query.cursor, QueryFingerprint(query)).has_value()) {
      return Failure<void>(
          ContactsErrorCode::InvalidArgument,
          "ContactQuery::cursor is malformed or does not match the current query parameters");
    }
  }
  return ContactsResult<void>::Success();
}

} // namespace

ContactsError DefaultError(ContactsErrorCode code) {
  switch (code) {
    case ContactsErrorCode::Unsupported:
      return {code, "Operation is unsupported on this platform"};
    case ContactsErrorCode::Unavailable:
      return {code, "The contact service or originating window is unavailable"};
    case ContactsErrorCode::PermissionRequired:
      return {code, "ContactsRead permission has not been requested"};
    case ContactsErrorCode::PermissionDenied:
      return {code, "ContactsRead permission was denied or restricted"};
    case ContactsErrorCode::ConfigurationMissing:
      return {code, "Required contacts usage description or entitlement is missing"};
    case ContactsErrorCode::Busy:
      return {code, "Another contact picker or limited-access presentation is already active"};
    case ContactsErrorCode::UserActivationRequired:
      return {code, "Contact picker requires transient user activation"};
    case ContactsErrorCode::InvalidArgument:
      return {code, "Invalid contacts argument"};
    case ContactsErrorCode::NotFound:
      return {code, "The requested contact was not found"};
    case ContactsErrorCode::Closed:
      return {code, "The SystemContacts service has shut down"};
    case ContactsErrorCode::PlatformFailure:
      return {code, "Platform contacts operation failed"};
  }
  return {ContactsErrorCode::PlatformFailure, "Unknown contacts error"};
}

std::uint64_t QueryFingerprint(const ContactQuery& query) noexcept {
  std::uint64_t hash = 14695981039346656037ULL;
  HashBytes(hash, query.query_text);
  HashUint64(hash, query.phone_filter ? 1ULL : 0ULL);
  if (query.phone_filter) HashBytes(hash, *query.phone_filter);
  HashUint64(hash, query.email_filter ? 1ULL : 0ULL);
  if (query.email_filter) HashBytes(hash, *query.email_filter);
  HashUint64(hash, query.require_phone ? 1ULL : 0ULL);
  HashUint64(hash, query.require_email ? 1ULL : 0ULL);
  HashUint64(hash, static_cast<std::uint64_t>(query.sort_order));
  HashUint64(hash, static_cast<std::uint64_t>(query.fields.bits));
  return hash;
}

std::string EncodeCursor(std::size_t offset, std::uint64_t fingerprint) {
  std::ostringstream out;
  out << kCursorPrefix << std::hex << fingerprint << ':' << std::dec << offset;
  return out.str();
}

std::optional<std::size_t> DecodeCursor(std::string_view cursor, std::uint64_t expected_fingerprint) {
  const std::string_view prefix(kCursorPrefix);
  if (!cursor.starts_with(prefix)) return std::nullopt;
  const std::string_view rest = cursor.substr(prefix.size());
  const std::size_t sep = rest.find(':');
  if (sep == std::string_view::npos || sep == 0 || sep + 1 >= rest.size()) return std::nullopt;

  const std::string_view fp_part = rest.substr(0, sep);
  const std::string_view off_part = rest.substr(sep + 1);

  std::uint64_t parsed_fp = 0;
  const auto fp_res = std::from_chars(fp_part.data(), fp_part.data() + fp_part.size(), parsed_fp, 16);
  if (fp_res.ec != std::errc{} || fp_res.ptr != fp_part.data() + fp_part.size()) return std::nullopt;
  if (parsed_fp != expected_fingerprint) return std::nullopt;

  std::size_t parsed_offset = 0;
  const auto off_res = std::from_chars(off_part.data(), off_part.data() + off_part.size(), parsed_offset, 10);
  if (off_res.ec != std::errc{} || off_res.ptr != off_part.data() + off_part.size()) return std::nullopt;
  return parsed_offset;
}

std::string NormalizeDigits(std::string_view input) {
  std::string digits;
  digits.reserve(input.size());
  for (const unsigned char ch : input) {
    if (std::isdigit(ch)) {
      digits.push_back(static_cast<char>(ch));
    }
  }
  return digits;
}

bool ContainsCaseInsensitive(std::string_view haystack, std::string_view needle) {
  if (needle.empty()) return true;
  if (haystack.size() < needle.size()) return false;
  const std::string h = ToLowerAscii(haystack);
  const std::string n = ToLowerAscii(needle);
  return h.find(n) != std::string::npos;
}

bool MatchesQuery(const Contact& contact, const ContactQuery& query) {
  if (query.require_phone && contact.phones.empty()) return false;
  if (query.require_email && contact.emails.empty()) return false;

  if (query.phone_filter && !query.phone_filter->empty()) {
    const std::string filter_digits = NormalizeDigits(*query.phone_filter);
    bool phone_matched = false;
    for (const auto& phone : contact.phones) {
      if (ContainsCaseInsensitive(phone.value, *query.phone_filter)) {
        phone_matched = true;
        break;
      }
      if (!filter_digits.empty()) {
        if (NormalizeDigits(phone.value).find(filter_digits) != std::string::npos) {
          phone_matched = true;
          break;
        }
        if (phone.normalized_value &&
            NormalizeDigits(*phone.normalized_value).find(filter_digits) != std::string::npos) {
          phone_matched = true;
          break;
        }
      }
    }
    if (!phone_matched) return false;
  }

  if (query.email_filter && !query.email_filter->empty()) {
    bool email_matched = false;
    for (const auto& email : contact.emails) {
      if (ContainsCaseInsensitive(email.value, *query.email_filter)) {
        email_matched = true;
        break;
      }
    }
    if (!email_matched) return false;
  }

  if (!query.query_text.empty()) {
    bool text_matched = ContainsCaseInsensitive(contact.display_name, query.query_text);
    if (!text_matched && contact.name) {
      text_matched = ContainsCaseInsensitive(contact.name->given_name, query.query_text) ||
                     ContainsCaseInsensitive(contact.name->middle_name, query.query_text) ||
                     ContainsCaseInsensitive(contact.name->family_name, query.query_text) ||
                     ContainsCaseInsensitive(contact.name->nickname, query.query_text) ||
                     ContainsCaseInsensitive(contact.name->phonetic_given_name, query.query_text) ||
                     ContainsCaseInsensitive(contact.name->phonetic_family_name, query.query_text);
    }
    if (!text_matched && contact.organization) {
      text_matched = ContainsCaseInsensitive(contact.organization->company, query.query_text) ||
                     ContainsCaseInsensitive(contact.organization->job_title, query.query_text);
    }
    if (!text_matched) {
      const std::string query_digits = NormalizeDigits(query.query_text);
      for (const auto& phone : contact.phones) {
        if (ContainsCaseInsensitive(phone.value, query.query_text) ||
            (!query_digits.empty() && NormalizeDigits(phone.value).find(query_digits) != std::string::npos)) {
          text_matched = true;
          break;
        }
      }
    }
    if (!text_matched) {
      for (const auto& email : contact.emails) {
        if (ContainsCaseInsensitive(email.value, query.query_text)) {
          text_matched = true;
          break;
        }
      }
    }
    if (!text_matched) return false;
  }

  return true;
}

bool CompareContacts(const Contact& lhs, const Contact& rhs, ContactSortOrder sort_order) {
  const std::string lp = SortKeyPrimary(lhs, sort_order);
  const std::string rp = SortKeyPrimary(rhs, sort_order);
  if (lp != rp) return lp < rp;

  const std::string ls = SortKeySecondary(lhs, sort_order);
  const std::string rs = SortKeySecondary(rhs, sort_order);
  if (ls != rs) return ls < rs;

  const std::string lid = lhs.id ? lhs.id->value : std::string{};
  const std::string rid = rhs.id ? rhs.id->value : std::string{};
  return lid < rid;
}

ContactsResult<ContactPage> PaginateContacts(
    std::vector<Contact> candidates, const ContactQuery& query, AccessScope scope) {
  const std::uint64_t fp = QueryFingerprint(query);
  std::size_t offset = 0;
  if (query.cursor) {
    const auto decoded = DecodeCursor(*query.cursor, fp);
    if (!decoded) {
      return Failure<ContactPage>(
          ContactsErrorCode::InvalidArgument,
          "ContactQuery::cursor is malformed or does not match the current query parameters");
    }
    offset = *decoded;
  }

  std::vector<Contact> filtered;
  filtered.reserve(candidates.size());
  for (auto& contact : candidates) {
    if (MatchesQuery(contact, query)) {
      filtered.push_back(std::move(contact));
    }
  }

  std::stable_sort(filtered.begin(), filtered.end(), [&](const Contact& a, const Contact& b) {
    return CompareContacts(a, b, query.sort_order);
  });

  const std::size_t total = filtered.size();
  ContactPage page;
  page.total_count = total;
  page.access_scope = scope;

  if (offset < total) {
    const std::size_t end = std::min(total, offset + query.page_size);
    page.contacts.reserve(end - offset);
    for (std::size_t i = offset; i < end; ++i) {
      page.contacts.push_back(std::move(filtered[i]));
    }
    if (end < total) {
      page.has_more = true;
      page.next_cursor = EncodeCursor(end, fp);
    }
  }

  return ContactsResult<ContactPage>::Success(std::move(page));
}

class Service final : public std::enable_shared_from_this<Service> {
public:
  Service(std::shared_ptr<Backend> backend, TaskScope tasks)
      : backend_(std::move(backend)), tasks_(std::move(tasks)) {}

  ~Service() {
    Shutdown();
  }

  void Shutdown() noexcept {
    std::function<void()> stop_observer;
    {
      std::lock_guard lock(mutex_);
      if (closed_) return;
      closed_ = true;
      subscribers_.clear();
      stop_observer = std::exchange(stop_observer_, nullptr);
    }
    if (stop_observer) {
      try {
        stop_observer();
      } catch (...) {
      }
    }
  }

  bool IsClosed() const noexcept {
    std::lock_guard lock(mutex_);
    return closed_;
  }

  static std::shared_ptr<SystemContacts> CreateFacade(const std::shared_ptr<Service>& service) {
    return std::shared_ptr<SystemContacts>(new SystemContacts(service));
  }

  static Task<ContactsResult<ContactsCapabilities>> QueryCapabilitiesAsync(std::weak_ptr<Service> weak) {
    auto self = weak.lock();
    if (!self || self->IsClosed()) {
      co_return ContactsResult<ContactsCapabilities>::Failure(DefaultError(ContactsErrorCode::Closed));
    }
    auto result = co_await self->backend_->QueryCapabilitiesAsync();
    if (self->IsClosed()) {
      co_return ContactsResult<ContactsCapabilities>::Failure(DefaultError(ContactsErrorCode::Closed));
    }
    co_return result;
  }

  static Task<ContactsResult<ContactPickResult>> PickAsync(
      std::weak_ptr<Service> weak, WindowHandle owner, ContactPickOptions options, bool multiple) {
    auto self = weak.lock();
    if (!self || self->IsClosed()) {
      co_return ContactsResult<ContactPickResult>::Failure(DefaultError(ContactsErrorCode::Closed));
    }
    auto valid = ValidatePickOptions(options);
    if (!valid.Succeeded()) {
      co_return ContactsResult<ContactPickResult>::Failure(std::move(valid).Error());
    }
    if (!owner.IsOpen()) {
      co_return Failure<ContactPickResult>(
          ContactsErrorCode::Unavailable, "The originating window has closed");
    }

    auto caps = co_await self->backend_->QueryCapabilitiesAsync();
    if (self->IsClosed()) {
      co_return ContactsResult<ContactPickResult>::Failure(DefaultError(ContactsErrorCode::Closed));
    }
    if (!caps.Succeeded()) {
      co_return ContactsResult<ContactPickResult>::Failure(std::move(caps).Error());
    }
    if (multiple && !caps->can_pick_multiple) {
      co_return Failure<ContactPickResult>(
          ContactsErrorCode::Unsupported, "Multi-select system contact picker is unsupported on this platform");
    }
    if (!multiple && !caps->can_pick_single) {
      co_return Failure<ContactPickResult>(
          ContactsErrorCode::Unsupported, "System contact picker is unsupported on this platform");
    }

    if (self->presentation_active_->exchange(true)) {
      co_return ContactsResult<ContactPickResult>::Failure(DefaultError(ContactsErrorCode::Busy));
    }
    const std::shared_ptr<void> lease(
        nullptr, [active = self->presentation_active_](void*) { active->store(false); });

    if (!owner.IsOpen()) {
      co_return Failure<ContactPickResult>(
          ContactsErrorCode::Unavailable, "The originating window has closed");
    }

    auto result = multiple
                      ? co_await self->backend_->PickContactsAsync(std::move(owner), std::move(options))
                      : co_await self->backend_->PickContactAsync(std::move(owner), std::move(options));
    if (self->IsClosed()) {
      co_return ContactsResult<ContactPickResult>::Failure(DefaultError(ContactsErrorCode::Closed));
    }
    co_return result;
  }

  static Task<ContactsResult<ContactPage>> QueryContactsAsync(std::weak_ptr<Service> weak, ContactQuery query) {
    auto self = weak.lock();
    if (!self || self->IsClosed()) {
      co_return ContactsResult<ContactPage>::Failure(DefaultError(ContactsErrorCode::Closed));
    }
    auto valid = ValidateQuery(query);
    if (!valid.Succeeded()) {
      co_return ContactsResult<ContactPage>::Failure(std::move(valid).Error());
    }
    auto result = co_await self->backend_->QueryContactsAsync(std::move(query));
    if (self->IsClosed()) {
      co_return ContactsResult<ContactPage>::Failure(DefaultError(ContactsErrorCode::Closed));
    }
    co_return result;
  }

  static Task<ContactsResult<Contact>> GetContactAsync(
      std::weak_ptr<Service> weak, ContactId id, ContactFieldMask fields) {
    auto self = weak.lock();
    if (!self || self->IsClosed()) {
      co_return ContactsResult<Contact>::Failure(DefaultError(ContactsErrorCode::Closed));
    }
    auto valid = ValidateContactId(id);
    if (!valid.Succeeded()) {
      co_return ContactsResult<Contact>::Failure(std::move(valid).Error());
    }
    if (!ValidFieldMask(fields)) {
      co_return Failure<Contact>(ContactsErrorCode::InvalidArgument, "Field mask contains unknown bits");
    }
    auto result = co_await self->backend_->GetContactAsync(std::move(id), fields);
    if (self->IsClosed()) {
      co_return ContactsResult<Contact>::Failure(DefaultError(ContactsErrorCode::Closed));
    }
    co_return result;
  }

  static Task<ContactsResult<std::optional<ContactPhoto>>> LoadThumbnailAsync(
      std::weak_ptr<Service> weak, ContactId id) {
    auto self = weak.lock();
    if (!self || self->IsClosed()) {
      co_return ContactsResult<std::optional<ContactPhoto>>::Failure(DefaultError(ContactsErrorCode::Closed));
    }
    auto valid = ValidateContactId(id);
    if (!valid.Succeeded()) {
      co_return ContactsResult<std::optional<ContactPhoto>>::Failure(std::move(valid).Error());
    }
    auto result = co_await self->backend_->LoadThumbnailAsync(std::move(id));
    if (self->IsClosed()) {
      co_return ContactsResult<std::optional<ContactPhoto>>::Failure(DefaultError(ContactsErrorCode::Closed));
    }
    co_return result;
  }

  static Task<ContactsResult<LimitedAccessExpansionResult>> ExpandLimitedAccessAsync(
      std::weak_ptr<Service> weak, WindowHandle owner) {
    auto self = weak.lock();
    if (!self || self->IsClosed()) {
      co_return ContactsResult<LimitedAccessExpansionResult>::Failure(DefaultError(ContactsErrorCode::Closed));
    }
    if (!owner.IsOpen()) {
      co_return Failure<LimitedAccessExpansionResult>(
          ContactsErrorCode::Unavailable, "The originating window has closed");
    }
    auto caps = co_await self->backend_->QueryCapabilitiesAsync();
    if (self->IsClosed()) {
      co_return ContactsResult<LimitedAccessExpansionResult>::Failure(DefaultError(ContactsErrorCode::Closed));
    }
    if (!caps.Succeeded()) {
      co_return ContactsResult<LimitedAccessExpansionResult>::Failure(std::move(caps).Error());
    }
    if (!caps->can_expand_limited_access) {
      co_return Failure<LimitedAccessExpansionResult>(
          ContactsErrorCode::Unsupported, "In-app limited contacts expansion is unsupported on this platform");
    }

    if (self->presentation_active_->exchange(true)) {
      co_return ContactsResult<LimitedAccessExpansionResult>::Failure(DefaultError(ContactsErrorCode::Busy));
    }
    const std::shared_ptr<void> lease(
        nullptr, [active = self->presentation_active_](void*) { active->store(false); });

    if (!owner.IsOpen()) {
      co_return Failure<LimitedAccessExpansionResult>(
          ContactsErrorCode::Unavailable, "The originating window has closed");
    }

    auto result = co_await self->backend_->ExpandLimitedAccessAsync(std::move(owner));
    if (self->IsClosed()) {
      co_return ContactsResult<LimitedAccessExpansionResult>::Failure(DefaultError(ContactsErrorCode::Closed));
    }
    co_return result;
  }

  ContactsResult<ChangeSubscription> SubscribeChanges(std::function<void(ContactsChangedEvent)> on_changed) {
    if (!on_changed) {
      return Failure<ChangeSubscription>(
          ContactsErrorCode::InvalidArgument, "SubscribeChanges requires a non-empty callback");
    }

    std::uint64_t id = 0;
    bool need_start = false;
    {
      std::lock_guard lock(mutex_);
      if (closed_) {
        return ContactsResult<ChangeSubscription>::Failure(DefaultError(ContactsErrorCode::Closed));
      }
      id = next_subscription_id_++;
      need_start = subscribers_.empty();
      subscribers_.emplace(id, std::move(on_changed));
    }

    if (need_start) {
      auto started = backend_->StartChangeObservation([weak = weak_from_this()] {
        if (auto self = weak.lock()) {
          self->NotifyChangedFromBackend();
        }
      });
      if (!started.Succeeded()) {
        std::lock_guard lock(mutex_);
        subscribers_.erase(id);
        return ContactsResult<ChangeSubscription>::Failure(std::move(started).Error());
      }

      std::function<void()> stop = std::move(started).Value();
      bool stop_immediately = false;
      {
        std::lock_guard lock(mutex_);
        if (closed_ || subscribers_.empty()) {
          stop_immediately = true;
        } else {
          stop_observer_ = std::move(stop);
        }
      }
      if (stop_immediately && stop) {
        try {
          stop();
        } catch (...) {
        }
        return ContactsResult<ChangeSubscription>::Failure(DefaultError(ContactsErrorCode::Closed));
      }
    }

    return ContactsResult<ChangeSubscription>::Success(ChangeSubscription(weak_from_this(), id));
  }

  void Unsubscribe(std::uint64_t id) noexcept {
    std::function<void()> stop_observer;
    {
      std::lock_guard lock(mutex_);
      subscribers_.erase(id);
      if (subscribers_.empty() && stop_observer_) {
        stop_observer = std::exchange(stop_observer_, nullptr);
      }
    }
    if (stop_observer) {
      try {
        stop_observer();
      } catch (...) {
      }
    }
  }

  bool HasSubscription(std::uint64_t id) const noexcept {
    std::lock_guard lock(mutex_);
    return !closed_ && subscribers_.find(id) != subscribers_.end();
  }

private:
  void NotifyChangedFromBackend() {
    std::uint64_t seq = 0;
    {
      std::lock_guard lock(mutex_);
      if (closed_ || subscribers_.empty()) return;
      seq = ++change_sequence_;
    }

    tasks_.Post([weak = weak_from_this(), seq] {
      auto self = weak.lock();
      if (!self) return;

      std::vector<std::pair<std::uint64_t, std::function<void(ContactsChangedEvent)>>> snapshot;
      {
        std::lock_guard lock(self->mutex_);
        if (self->closed_ || self->subscribers_.empty()) return;
        snapshot.reserve(self->subscribers_.size());
        for (const auto& [id, cb] : self->subscribers_) {
          snapshot.emplace_back(id, cb);
        }
      }

      for (const auto& [id, cb] : snapshot) {
        if (!self->HasSubscription(id)) continue;
        cb(ContactsChangedEvent{.sequence = seq});
      }
    });
  }

  std::shared_ptr<Backend> backend_;
  TaskScope tasks_;
  std::shared_ptr<std::atomic_bool> presentation_active_ = std::make_shared<std::atomic_bool>(false);

  mutable std::mutex mutex_;
  bool closed_ = false;
  std::uint64_t next_subscription_id_ = 1;
  std::uint64_t change_sequence_ = 0;
  std::map<std::uint64_t, std::function<void(ContactsChangedEvent)>> subscribers_;
  std::function<void()> stop_observer_;
};

namespace {
/// Internal runtime-owned anchor whose destruction signals deterministic service retirement.
struct ServiceLifetimeSentinel {
  explicit ServiceLifetimeSentinel(std::shared_ptr<Service> s) : service(std::move(s)) {}
  ServiceLifetimeSentinel(const ServiceLifetimeSentinel&) = delete;
  ServiceLifetimeSentinel& operator=(const ServiceLifetimeSentinel&) = delete;
  ~ServiceLifetimeSentinel() {
    if (service) service->Shutdown();
  }

  std::shared_ptr<Service> service;
};
} // namespace

void InstallService(ApplicationContext& context, std::shared_ptr<Backend> backend) {
  backend->Register(context);
  auto service = std::make_shared<Service>(std::move(backend), UseApplicationTaskScope());
  auto sentinel = std::make_shared<ServiceLifetimeSentinel>(service);
  context.Provide(std::move(sentinel));
  context.Provide(Service::CreateFacade(service));
}

} // namespace huxerui::systemcontacts::detail

namespace huxerui::systemcontacts {

ChangeSubscription::ChangeSubscription(std::weak_ptr<detail::Service> service, std::uint64_t id)
    : service_(std::move(service)), id_(id) {}

ChangeSubscription::~ChangeSubscription() {
  Stop();
}

ChangeSubscription::ChangeSubscription(ChangeSubscription&& other) noexcept
    : service_(std::move(other.service_)), id_(std::exchange(other.id_, 0)) {}

ChangeSubscription& ChangeSubscription::operator=(ChangeSubscription&& other) noexcept {
  if (this == &other) return *this;
  Stop();
  service_ = std::move(other.service_);
  id_ = std::exchange(other.id_, 0);
  return *this;
}

void ChangeSubscription::Stop() noexcept {
  const auto id = std::exchange(id_, 0);
  if (id != 0) {
    if (auto service = service_.lock()) {
      service->Unsubscribe(id);
    }
    service_.reset();
  }
}

bool ChangeSubscription::Active() const noexcept {
  if (id_ == 0) return false;
  const auto service = service_.lock();
  return service && service->HasSubscription(id_);
}

SystemContacts::SystemContacts(std::weak_ptr<detail::Service> service) : service_(std::move(service)) {}

Task<ContactsResult<ContactsCapabilities>> SystemContacts::QueryCapabilitiesAsync() const {
  return detail::Service::QueryCapabilitiesAsync(service_);
}

Task<ContactsResult<ContactPickResult>> SystemContacts::PickContactAsync(
    WindowHandle owner, ContactPickOptions options) const {
  return detail::Service::PickAsync(service_, std::move(owner), std::move(options), false);
}

Task<ContactsResult<ContactPickResult>> SystemContacts::PickContactsAsync(
    WindowHandle owner, ContactPickOptions options) const {
  return detail::Service::PickAsync(service_, std::move(owner), std::move(options), true);
}

Task<ContactsResult<ContactPage>> SystemContacts::QueryContactsAsync(ContactQuery query) const {
  return detail::Service::QueryContactsAsync(service_, std::move(query));
}

Task<ContactsResult<Contact>> SystemContacts::GetContactAsync(
    const ContactId& id, ContactFieldMask fields) const {
  return detail::Service::GetContactAsync(service_, id, fields);
}

Task<ContactsResult<std::optional<ContactPhoto>>> SystemContacts::LoadThumbnailAsync(const ContactId& id) const {
  return detail::Service::LoadThumbnailAsync(service_, id);
}

Task<ContactsResult<LimitedAccessExpansionResult>> SystemContacts::ExpandLimitedAccessAsync(
    WindowHandle owner) const {
  return detail::Service::ExpandLimitedAccessAsync(service_, std::move(owner));
}

ContactsResult<ChangeSubscription> SystemContacts::SubscribeChanges(
    std::function<void(ContactsChangedEvent)> on_changed) const {
  if (auto service = service_.lock()) {
    return service->SubscribeChanges(std::move(on_changed));
  }
  return ContactsResult<ChangeSubscription>::Failure(detail::DefaultError(ContactsErrorCode::Closed));
}

void Install(ApplicationContext& context) {
  detail::InstallService(context, detail::CreateBackend());
}

} // namespace huxerui::systemcontacts
