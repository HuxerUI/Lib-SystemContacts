#pragma once

/// @file
/// @brief Operating-system contacts access and privacy-friendly contact pickers for HuxerUI.
///
/// Include <huxerui/systemcontacts.h> and link HuxerUI::SystemContacts, or use `import SystemContacts;` in an mcpp
/// project. Register huxerui::systemcontacts::Install() once in AppOptions::application_hooks before acquiring
/// SystemContacts through huxerui::UseService<huxerui::systemcontacts::SystemContacts>().
///
/// Prefer the system contact pickers (PickContactAsync() and PickContactsAsync()) whenever the user explicitly chooses
/// contacts. System pickers require no broad Permission::ContactsRead grant on iOS, Android, or Web. Read-only store
/// queries (QueryContactsAsync(), GetContactAsync(), LoadThumbnailAsync(), and SubscribeChanges()) consume HuxerUI
/// Core's Permission::ContactsRead authorization managed through ApplicationHandle, support both Granted and Limited
/// access scopes, and never implicitly prompt for operating-system permissions.
///
/// Call and await SystemContacts operations on the application thread outside composition, launching Tasks through a
/// TaskScope from UI events or committed Lifecycle setup.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <huxerui/app.h>
#include <huxerui/data.h>
#include <huxerui/system.h>
#include <huxerui/task.h>
#include <huxerui/window.h>

namespace huxerui::systemcontacts {

namespace detail {
class Service;
}

/// @brief Portable failure categories for contact picker, store query, thumbnail, and observation operations.
///
/// User dismissal of a system contact picker is reported as a successful ContactPickResult with cancelled equal to
/// true rather than an error. Canceling an owning Task suppresses result delivery and does not produce an error code.
enum class ContactsErrorCode {
  /// The platform, browser, or runtime does not support the requested operation or option.
  Unsupported,
  /// The backing service, originating window, or native presentation context is unavailable.
  Unavailable,
  /// Permission::ContactsRead is NotDetermined; request authorization through ApplicationHandle first.
  PermissionRequired,
  /// Permission::ContactsRead is Denied, PermanentlyDenied, or Restricted by user choice or system policy.
  PermissionDenied,
  /// Required application configuration or entitlement is missing, such as NSContactsUsageDescription or the Apple
  /// contacts notes entitlement (com.apple.developer.contacts.notes).
  ConfigurationMissing,
  /// Another system contact picker or limited-access expansion UI presentation is already active.
  Busy,
  /// The Web Contact Picker API was invoked outside a transient user activation gesture.
  UserActivationRequired,
  /// A query parameter, page size, cursor, field mask, callback, or ContactId is invalid.
  InvalidArgument,
  /// The requested ContactId does not match an accessible contact, including deleted entries or contacts outside a
  /// Limited authorization subset.
  NotFound,
  /// The application's SystemContacts service has shut down with its owning Runtime.
  Closed,
  /// The operating system reported an uncategorized backend failure.
  PlatformFailure,
};

/// @brief Operational failure combining a portable category with diagnostic detail.
struct ContactsError {
  /// Portable category intended for programmatic error handling and recovery decisions.
  ContactsErrorCode code = ContactsErrorCode::PlatformFailure;
  /// Human-readable diagnostic text for logs or troubleshooting. Wording may vary across platforms and OS versions;
  /// use code for application control flow.
  std::string message;

  bool operator==(const ContactsError&) const = default;
};

/// @brief Owned result carrying either a success value or a ContactsError.
///
/// Follows the HuxerUI Result contract. Check Succeeded() before accessing Value(), operator->(), or Error(); reading
/// the inactive branch throws std::logic_error. Accessors borrow the stored alternative, and std::move(result).Value()
/// transfers ownership out of the result.
/// @tparam T Owned success payload type, or void when success carries no value.
template <class T>
using ContactsResult = huxerui::Result<T, ContactsError>;

/// @brief Selectable property groups used for field projection in system pickers and store queries.
///
/// Combine values with operator| to form a ContactFieldMask. Standard fields that a platform cannot supply are omitted
/// and reflected in Contact::populated_fields. Opt-in Note and Thumbnail fields are excluded from DefaultQuery and
/// Standard presets because they carry extra entitlement or memory/I/O costs.
enum class ContactField : std::uint32_t {
  /// Empty selection requesting no optional field groups.
  None = 0,
  /// Localized full display name formatted by the platform.
  DisplayName = 1u << 0,
  /// Given, middle, family, prefix, suffix, nickname, and phonetic name components.
  StructuredName = 1u << 1,
  /// Phone numbers, labels, primary flags, and optional normalized values.
  Phones = 1u << 2,
  /// Email addresses, labels, and primary flags.
  Emails = 1u << 3,
  /// Structured and/or platform-formatted postal addresses.
  PostalAddresses = 1u << 4,
  /// Company name, department, and job title.
  Organization = 1u << 5,
  /// Calendar birthday represented as a time-zone-independent PartialDate; year may be absent.
  Birthday = 1u << 6,
  /// Website and profile URLs.
  Urls = 1u << 7,
  /// Free-form contact notes. Opt-in only; Apple platforms require the com.apple.developer.contacts.notes entitlement
  /// and return ContactsErrorCode::ConfigurationMissing when requested without it.
  Note = 1u << 8,
  /// Encoded avatar/thumbnail photo bytes. Opt-in only; delivered inline by pickers and single-contact fetches.
  /// For scrolling lists backed by QueryContactsAsync(), omit Thumbnail and load photos lazily via LoadThumbnailAsync().
  Thumbnail = 1u << 9,
};

/// @brief Type-safe bitmask of ContactField values controlling contact field projection.
struct ContactFieldMask {
  /// Raw bit representation composed from ContactField values.
  std::uint32_t bits = 0;

  /// Constructs an empty field mask.
  constexpr ContactFieldMask() = default;

  /// Constructs a mask containing a single ContactField flag.
  /// @param field Field group bit to include.
  constexpr ContactFieldMask(ContactField field) noexcept : bits(static_cast<std::uint32_t>(field)) {}

  /// Constructs a mask directly from a raw bit pattern.
  /// @param raw Bitwise combination of ContactField values. Unknown bits are rejected by service admission checks.
  constexpr explicit ContactFieldMask(std::uint32_t raw) noexcept : bits(raw) {}

  /// @brief Tests whether every bit in field is present in this mask.
  /// @param field Field group to test. Passing ContactField::None always returns false.
  /// @return True if field is non-empty and all of its bits are set in this mask; false otherwise.
  constexpr bool Has(ContactField field) const noexcept {
    const auto mask = static_cast<std::uint32_t>(field);
    return mask != 0 && (bits & mask) == mask;
  }

  /// @brief Tests whether no field groups are selected.
  /// @return True when bits is zero; false otherwise.
  constexpr bool Empty() const noexcept { return bits == 0; }

  constexpr bool operator==(const ContactFieldMask&) const = default;
};

/// @brief Computes the bitwise union of two ContactFieldMask values.
/// @param a First field mask.
/// @param b Second field mask.
/// @return Combined mask containing all fields set in either operand.
constexpr ContactFieldMask operator|(ContactFieldMask a, ContactFieldMask b) noexcept {
  return ContactFieldMask{a.bits | b.bits};
}

/// @brief Computes the bitwise union of two ContactField flags.
/// @param a First field flag.
/// @param b Second field flag.
/// @return Combined ContactFieldMask containing both flags.
constexpr ContactFieldMask operator|(ContactField a, ContactField b) noexcept {
  return ContactFieldMask{static_cast<std::uint32_t>(a) | static_cast<std::uint32_t>(b)};
}

/// @brief Computes the bitwise union of a ContactFieldMask and a ContactField flag.
/// @param a Existing field mask.
/// @param b Additional field flag.
/// @return Combined ContactFieldMask.
constexpr ContactFieldMask operator|(ContactFieldMask a, ContactField b) noexcept {
  return ContactFieldMask{a.bits | static_cast<std::uint32_t>(b)};
}

/// @brief Computes the bitwise union of a ContactField flag and a ContactFieldMask.
/// @param a Field flag.
/// @param b Existing field mask.
/// @return Combined ContactFieldMask.
constexpr ContactFieldMask operator|(ContactField a, ContactFieldMask b) noexcept {
  return ContactFieldMask{static_cast<std::uint32_t>(a) | b.bits};
}

/// @brief Computes the bitwise intersection of two ContactFieldMask values.
/// @param a First field mask.
/// @param b Second field mask.
/// @return Mask containing only fields present in both operands.
constexpr ContactFieldMask operator&(ContactFieldMask a, ContactFieldMask b) noexcept {
  return ContactFieldMask{a.bits & b.bits};
}

/// @brief Computes the bitwise intersection of a ContactFieldMask and a ContactField flag.
/// @param a Field mask.
/// @param b Field flag.
/// @return Mask containing b if present in a, or empty otherwise.
constexpr ContactFieldMask operator&(ContactFieldMask a, ContactField b) noexcept {
  return ContactFieldMask{a.bits & static_cast<std::uint32_t>(b)};
}

/// @brief Named field-projection presets for common picker and store query workflows.
namespace ContactFields {
/// Display name and structured name components.
inline constexpr ContactFieldMask Basic = ContactField::DisplayName | ContactField::StructuredName;
/// Display name, phone numbers, and email addresses. Default preset for ContactPickOptions.
inline constexpr ContactFieldMask Communication =
    ContactField::DisplayName | ContactField::Phones | ContactField::Emails;
/// Display name, structured name, phones, emails, and organization. Default preset for ContactQuery.
inline constexpr ContactFieldMask DefaultQuery = ContactField::DisplayName | ContactField::StructuredName |
                                                 ContactField::Phones | ContactField::Emails |
                                                 ContactField::Organization;
/// All portable standard fields, excluding opt-in Note and Thumbnail. Default preset for GetContactAsync().
inline constexpr ContactFieldMask Standard =
    DefaultQuery | ContactField::PostalAddresses | ContactField::Birthday | ContactField::Urls;
} // namespace ContactFields

/// @brief Independent runtime capability snapshot queried without prompting for permissions.
///
/// Obtain through SystemContacts::QueryCapabilitiesAsync(). Modifying a returned copy does not configure the backend.
/// Capability flags report platform support, not current Permission::ContactsRead authorization or non-empty data.
struct ContactsCapabilities {
  /// Whether the platform supports presenting a privacy-friendly single-contact system picker.
  bool can_pick_single = false;
  /// Whether the platform supports selecting multiple contacts in one system picker presentation.
  bool can_pick_multiple = false;
  /// Whether the platform supports read-only queries against the operating system's contact store.
  bool can_query_store = false;
  /// Whether the platform supports lazy thumbnail loading via LoadThumbnailAsync().
  bool can_load_thumbnails = false;
  /// Whether the platform supports coarse store-change notifications via SubscribeChanges().
  bool can_observe_changes = false;
  /// Whether the platform supports presenting an in-app UI to expand a PermissionStatus::Limited subset (iOS 18+).
  bool can_expand_limited_access = false;
  /// True when picker presentation requires transient user activation, as enforced by the Web Contact Picker API.
  bool picker_requires_user_activation = false;
  /// Field groups that system pickers can populate on the current platform or browser.
  ContactFieldMask picker_supported_fields{};
  /// Field groups that contact store queries can populate on the current platform.
  ContactFieldMask query_supported_fields{};

  bool operator==(const ContactsCapabilities&) const = default;
};

/// @brief Opaque, platform-scoped contact identifier for store lookups.
///
/// Apple backends encode CNContact.identifier. Android encodes a stable ContactsContract lookup reference
/// (`lookup:<LOOKUP_KEY>`, falling back to `id:<_ID>`) that survives contact aggregation merges. Web Contact Picker
/// results do not carry a persistent identifier and leave Contact::id empty.
///
/// Holding a ContactId does not confer Permission::ContactsRead access or guarantee that the contact remains present.
struct ContactId {
  /// Opaque UTF-8 identifier string without embedded null characters.
  std::string value;

  /// @brief Reports whether this identifier is empty and refers to no contact.
  /// @return True when value is empty; false otherwise.
  bool Empty() const noexcept { return value.empty(); }

  bool operator==(const ContactId&) const = default;
};

/// @brief Standardized label category for multi-value contact entries.
enum class ContactLabelKind {
  Unknown, ///< Label was absent or could not be categorized.
  Home,    ///< Personal or residential entry.
  Work,    ///< Business or workplace entry.
  Mobile,  ///< Mobile or cellular telephone entry.
  Main,    ///< Primary organization or switchboard number.
  HomeFax, ///< Residential fax number.
  WorkFax, ///< Workplace fax number.
  Pager,   ///< Pager number.
  Other,   ///< Generic non-categorized label.
  Custom,  ///< User-defined or platform-specific label described by ContactLabel::custom_label.
};

/// @brief Label attached to a phone number, email address, postal address, or URL.
struct ContactLabel {
  /// Standardized portable category.
  ContactLabelKind kind = ContactLabelKind::Unknown;
  /// Localized or user-defined label text when kind is Custom; otherwise empty.
  std::string custom_label;

  bool operator==(const ContactLabel&) const = default;
};

/// @brief Structured personal name components of a contact.
struct StructuredName {
  /// Honorific prefix, such as "Dr.".
  std::string prefix;
  /// Given (first) name.
  std::string given_name;
  /// Middle name.
  std::string middle_name;
  /// Family (last) name.
  std::string family_name;
  /// Honorific or generational suffix, such as "Jr.".
  std::string suffix;
  /// Informal nickname.
  std::string nickname;
  /// Phonetic transcription of given_name, when provided by the contact store.
  std::string phonetic_given_name;
  /// Phonetic transcription of middle_name, when provided by the contact store.
  std::string phonetic_middle_name;
  /// Phonetic transcription of family_name, when provided by the contact store.
  std::string phonetic_family_name;

  bool operator==(const StructuredName&) const = default;
};

/// @brief One phone number entry belonging to a contact.
struct PhoneNumber {
  /// Phone number string as stored or formatted by the operating system.
  std::string value;
  /// Best-effort normalized digits or E.164 representation when supplied by the platform.
  std::optional<std::string> normalized_value;
  /// Associated phone label.
  ContactLabel label;
  /// True when the platform marks this entry as the contact's primary phone number.
  bool is_primary = false;

  bool operator==(const PhoneNumber&) const = default;
};

/// @brief One email address entry belonging to a contact.
struct ContactEmail {
  /// Raw email address string stored for the contact.
  std::string value;
  /// Associated email label.
  ContactLabel label;
  /// True when the platform marks this entry as the contact's primary email address.
  bool is_primary = false;

  bool operator==(const ContactEmail&) const = default;
};

/// @brief One postal address entry belonging to a contact.
struct PostalAddress {
  /// Platform-formatted mailing address string when available.
  std::string formatted;
  /// Street lines.
  std::string street;
  /// City or locality.
  std::string city;
  /// State, province, or administrative region.
  std::string region;
  /// Postal or ZIP code.
  std::string postal_code;
  /// Country or territory name.
  std::string country;
  /// ISO 3166-1 alpha-2 country code when supplied by the platform.
  std::string iso_country_code;
  /// Associated address label.
  ContactLabel label;

  bool operator==(const PostalAddress&) const = default;
};

/// @brief Organization metadata associated with a contact.
struct Organization {
  /// Organization or company name.
  std::string company;
  /// Department or team name.
  std::string department;
  /// Job title or role.
  std::string job_title;

  /// @brief Reports whether all organization text fields are empty.
  /// @return True when company, department, and job_title are all empty; false otherwise.
  bool Empty() const noexcept {
    return company.empty() && department.empty() && job_title.empty();
  }

  bool operator==(const Organization&) const = default;
};

/// @brief Calendar date without time-of-day or time-zone conversion.
///
/// Represents birthdays safely across time zones and supports yearless birthdays (such as ISO "--05-20") by leaving
/// year unset.
struct PartialDate {
  /// Optional four-digit calendar year when stored by the contact.
  std::optional<int> year;
  /// One-based calendar month in [1, 12].
  int month = 0;
  /// One-based day of month in [1, 31].
  int day = 0;

  bool operator==(const PartialDate&) const = default;
};

/// @brief One website or profile URL entry belonging to a contact.
struct ContactUrl {
  /// URL text as stored by the operating system.
  std::string value;
  /// Associated URL label.
  ContactLabel label;

  bool operator==(const ContactUrl&) const = default;
};

/// @brief Encoded raster thumbnail payload belonging to a contact.
struct ContactPhoto {
  /// Encoded image bytes, typically JPEG or PNG.
  huxerui::Bytes bytes;
  /// Detected or platform-reported MIME type (such as "image/jpeg" or "image/png"), or empty if unknown.
  std::string mime_type;

  bool operator==(const ContactPhoto&) const = default;
};

/// @brief Read-only value snapshot of one contact.
///
/// Inspect populated_fields to determine which requested field groups were actually populated by the backend.
/// Empty vectors or unset optionals for an unpopulated field mean the field was not requested, unsupported, or
/// withheld by the user (for example, unchecked in a browser contact picker).
struct Contact {
  /// Platform-scoped store identifier when available; empty on Web Contact Picker results.
  std::optional<ContactId> id;
  /// Best-effort localized full display name formatted by the platform.
  std::string display_name;
  /// Intersection of requested, platform-supported, and permitted field groups populated in this snapshot.
  ContactFieldMask populated_fields{};

  /// Structured name components when ContactField::StructuredName was populated.
  std::optional<StructuredName> name;
  /// Phone numbers when ContactField::Phones was populated.
  std::vector<PhoneNumber> phones;
  /// Email addresses when ContactField::Emails was populated.
  std::vector<ContactEmail> emails;
  /// Postal addresses when ContactField::PostalAddresses was populated.
  std::vector<PostalAddress> addresses;
  /// Organization metadata when ContactField::Organization was populated and non-empty.
  std::optional<Organization> organization;
  /// Birthday date when ContactField::Birthday was populated and present.
  std::optional<PartialDate> birthday;
  /// Website URLs when ContactField::Urls was populated.
  std::vector<ContactUrl> urls;
  /// Contact note text when ContactField::Note was populated and non-empty.
  std::optional<std::string> note;

  /// True when the contact has a thumbnail/avatar available in the store or delivered inline.
  bool has_thumbnail = false;
  /// Inline encoded thumbnail photo when ContactField::Thumbnail was requested in a picker or single fetch.
  /// Prefer omitting Thumbnail during QueryContactsAsync() and loading avatars lazily via LoadThumbnailAsync().
  std::optional<ContactPhoto> thumbnail;

  bool operator==(const Contact&) const = default;
};

/// @brief Visibility scope under which a contact store query executed.
enum class AccessScope {
  /// The application holds full Permission::ContactsRead access to the operating system's contact store.
  Full,
  /// The application holds PermissionStatus::Limited access (such as iOS 18+ selected contacts).
  /// Query results reflect only the user-authorized subset; an empty result does not imply an empty address book.
  Limited,
};

/// @brief Ordering applied to results returned by SystemContacts::QueryContactsAsync().
enum class ContactSortOrder {
  /// Follows the operating system's current user sort preference (e.g. Apple CNContactsUserDefaults sortOrder).
  PlatformDefault,
  /// Case-insensitive ascending order by formatted display name.
  DisplayNameAscending,
  /// Case-insensitive ascending order by given name, falling back to display name.
  GivenNameAscending,
  /// Case-insensitive ascending order by family name, falling back to display name.
  FamilyNameAscending,
};

/// @brief Filtering, sorting, field-projection, and cursor-pagination parameters for QueryContactsAsync().
///
/// Parameters are validated on admission by SystemContacts::QueryContactsAsync(). Reuse a returned
/// ContactPage::next_cursor only with identical filter, sort, and fields values; changing criteria invalidates the
/// cursor and returns ContactsErrorCode::InvalidArgument.
struct ContactQuery {
  /// Optional case-insensitive free-text filter matched across display name, name parts, phones, emails, and company.
  std::string query_text;
  /// Optional targeted phone-number filter matched against formatted or digit-normalized phone values.
  std::optional<std::string> phone_filter;
  /// Optional targeted case-insensitive email-address filter.
  std::optional<std::string> email_filter;
  /// When true, restricts results to contacts with at least one phone number.
  bool require_phone = false;
  /// When true, restricts results to contacts with at least one email address.
  bool require_email = false;
  /// Ordering applied to matched contacts.
  ContactSortOrder sort_order = ContactSortOrder::PlatformDefault;
  /// Requested field projection. Defaults to ContactFields::DefaultQuery.
  /// Requesting ContactField::Note on Apple platforms without the notes entitlement fails with ConfigurationMissing.
  ContactFieldMask fields = ContactFields::DefaultQuery;
  /// Maximum contacts returned in this page, in the inclusive range [1, 200].
  std::size_t page_size = 50;
  /// Opaque pagination continuation from a prior ContactPage::next_cursor with matching query criteria.
  std::optional<std::string> cursor;
};

/// @brief One paginated slice returned by SystemContacts::QueryContactsAsync().
struct ContactPage {
  /// Contacts in this page, ordered according to ContactQuery::sort_order.
  std::vector<Contact> contacts;
  /// Opaque cursor for the subsequent page when has_more is true; empty on the final page.
  std::optional<std::string> next_cursor;
  /// True when additional contacts follow this page.
  bool has_more = false;
  /// Total number of matching contacts when cheaply known by the backend; may be unset on streaming backends.
  std::optional<std::size_t> total_count;
  /// Authorization visibility scope observed while executing this query (Full or Limited).
  AccessScope access_scope = AccessScope::Full;
};

/// @brief Options configuring a privacy-friendly system contact picker presentation.
struct ContactPickOptions {
  /// Requested field groups. On Web, maps directly to navigator.contacts.select(properties) shown in the browser
  /// consent sheet. Unsupported platform fields are omitted and reflected in Contact::populated_fields.
  ContactFieldMask fields = ContactFields::Communication;
  /// Optional soft upper-bound hint for multi-select pickers; zero imposes no explicit limit.
  /// Native pickers that cannot enforce a hard UI cap (such as iOS CNContactPickerViewController and Web) still return
  /// the user's confirmed selection without silent truncation.
  std::size_t max_selection = 0;
};

/// @brief Terminal outcome of one system contact picker presentation.
///
/// User dismissal succeeds with cancelled equal to true and an empty contacts vector. Operational failures are
/// returned through ContactsResult::Error() rather than this struct.
struct ContactPickResult {
  /// True when the user dismissed or canceled the system picker without confirming a selection.
  bool cancelled = false;
  /// Confirmed contact snapshots in platform-provided order; empty when cancelled is true.
  std::vector<Contact> contacts;
};

/// @brief Outcome of an in-app Limited-access expansion flow presented via ExpandLimitedAccessAsync().
struct LimitedAccessExpansionResult {
  /// Effective Permission::ContactsRead status observed after the expansion UI dismissed.
  huxerui::PermissionStatus permission_status = huxerui::PermissionStatus::Limited;
  /// Identifiers newly added to the application's authorized subset when reported by the operating system.
  std::vector<ContactId> newly_authorized_ids;
};

/// @brief Coarse invalidation event signaling that the OS contact store or Limited subset may have changed.
///
/// Notifications may coalesce and do not carry per-record diffs. Applications should invalidate cached pages and
/// re-query when appropriate.
struct ContactsChangedEvent {
  /// Monotonically increasing sequence number within this application service.
  std::uint64_t sequence = 0;

  bool operator==(const ContactsChangedEvent&) const = default;
};

/// @brief Move-only ownership handle for a coarse OS contact store change subscription.
///
/// Stopping or destroying a live handle immediately suppresses callback delivery, including callbacks already queued
/// on the application thread. Obtain through SystemContacts::SubscribeChanges().
class ChangeSubscription final {
public:
  /// Constructs an empty, inactive handle.
  ChangeSubscription() = default;
  /// Stops the owned subscription if still active.
  ~ChangeSubscription();
  /// Transfers ownership of an active subscription.
  /// @param other Source handle, left empty and inactive after the move.
  ChangeSubscription(ChangeSubscription&& other) noexcept;
  /// Stops any currently owned subscription and transfers ownership from other.
  /// @param other Source handle, left empty and inactive after the move.
  /// @return Reference to this handle.
  ChangeSubscription& operator=(ChangeSubscription&& other) noexcept;
  ChangeSubscription(const ChangeSubscription&) = delete;
  ChangeSubscription& operator=(const ChangeSubscription&) = delete;

  /// @brief Immediately stops receiving change notifications.
  ///
  /// Safe to call repeatedly or on an empty handle. Tears down the underlying OS observer when the last active
  /// subscription stops.
  void Stop() noexcept;

  /// @brief Reports whether this handle currently owns an active subscription on a live service.
  /// @return True while active and subscribed; false for empty, stopped, moved-from, or retired handles.
  bool Active() const noexcept;

private:
  ChangeSubscription(std::weak_ptr<detail::Service> service, std::uint64_t id);

  std::weak_ptr<detail::Service> service_;
  std::uint64_t id_ = 0;
  friend class detail::Service;
};

/// @brief Application service for privacy-friendly contact picking and read-only OS contact store queries.
///
/// Register Install() once in AppOptions::application_hooks and obtain a shared handle through
/// UseService<SystemContacts>(). Call and await operations on the application thread outside composition, launching
/// Tasks from UI event handlers or committed Lifecycle callbacks.
///
/// Only one modal presentation (PickContactAsync(), PickContactsAsync(), or ExpandLimitedAccessAsync()) may be active
/// at a time; overlapping presentations fail with ContactsErrorCode::Busy. After Runtime retirement, all operations
/// fail cleanly with ContactsErrorCode::Closed.
///
/// @code{.cpp}
/// #include <huxerui/huxerui.h>
/// #include <huxerui/systemcontacts.h>
///
/// using namespace huxerui;
/// namespace sc = huxerui::systemcontacts;
///
/// [[huxerui::composable]]
/// View PickRecipientButton() {
///   auto contacts = UseService<sc::SystemContacts>();
///   auto window = UseWindow();
///   auto tasks = UseTaskScope();
///   auto label = UseState(std::string("No recipient selected"));
///
///   return Column {
///     Button("Choose contact").OnClick([contacts, window, tasks, label] {
///       tasks.Launch([contacts, window, label]() -> Task<void> {
///         auto picked = co_await contacts->PickContactAsync(
///             window, {.fields = sc::ContactFields::Communication});
///         if (!picked.Succeeded()) {
///           label = picked.Error().message;
///         } else if (picked->cancelled || picked->contacts.empty()) {
///           label = "Selection dismissed";
///         } else {
///           label = picked->contacts.front().display_name;
///         }
///       });
///     }),
///     Text(label),
///   };
/// }
/// @endcode
/// @see Install(), ContactsCapabilities, ContactQuery, ChangeSubscription
class SystemContacts final {
public:
  /// @brief Queries platform capabilities without presenting UI or requesting permissions.
  ///
  /// On Web, this asynchronously inspects navigator.contacts and navigator.contacts.getProperties(). On native
  /// platforms, it reports the active backend's supported picker, query, thumbnail, change observation, and
  /// limited-access expansion capabilities.
  /// @return A lazy Task yielding ContactsResult<ContactsCapabilities> on success, or ContactsErrorCode::Closed if the
  /// owning Runtime has retired.
  /// @pre Call and await on the application thread outside composition.
  Task<ContactsResult<ContactsCapabilities>> QueryCapabilitiesAsync() const;

  /// @brief Presents the operating system's privacy-friendly picker to select a single contact.
  ///
  /// Requires no Permission::ContactsRead grant on iOS, Android, or Web. User dismissal returns Succeeded() with
  /// ContactPickResult::cancelled set to true. On Web, invoke directly from a user interaction callback to satisfy
  /// transient user activation; otherwise ContactsErrorCode::UserActivationRequired is returned.
  /// @param owner Open WindowHandle anchoring the native modal presentation.
  /// @param options Requested field projection. Requesting ContactField::Thumbnail delivers inline photo bytes because
  /// temporary picker grants expire after dismissal.
  /// @return A lazy Task yielding ContactsResult<ContactPickResult>. Fails with InvalidArgument for unknown field
  /// bits, Unavailable when owner is closed or inactive, Unsupported when can_pick_single is false, Busy when another
  /// presentation is active, or Closed after shutdown.
  /// @pre Call and await on the application thread from a user event handler.
  /// @see PickContactsAsync(), QueryCapabilitiesAsync(), ContactPickOptions
  Task<ContactsResult<ContactPickResult>> PickContactAsync(
      WindowHandle owner, ContactPickOptions options = {}) const;

  /// @brief Presents the operating system's privacy-friendly picker to select one or more contacts.
  ///
  /// Supported on iOS (CNContactPickerViewController) and Web browsers implementing Contact Picker API multi-select.
  /// On platforms where ContactsCapabilities::can_pick_multiple is false (such as Android ACTION_PICK), this method
  /// returns ContactsErrorCode::Unsupported rather than silently downgrading to single selection.
  /// @param owner Open WindowHandle anchoring the native modal presentation.
  /// @param options Requested field projection and optional soft selection count hint.
  /// @return A lazy Task yielding ContactsResult<ContactPickResult> with one or more contacts, cancelled equal to true
  /// on dismissal, or a ContactsError describing admission or platform failure.
  /// @pre Call and await on the application thread from a user event handler.
  /// @see PickContactAsync(), QueryCapabilitiesAsync()
  Task<ContactsResult<ContactPickResult>> PickContactsAsync(
      WindowHandle owner, ContactPickOptions options = {}) const;

  /// @brief Executes a filtered, sorted, projected, and cursor-paginated read-only query against the OS contact store.
  ///
  /// Consumes HuxerUI Core's Permission::ContactsRead authorization and never implicitly displays a permission prompt.
  /// Succeeds under both PermissionStatus::Granted and PermissionStatus::Limited; inspect ContactPage::access_scope to
  /// distinguish full visibility from a user-selected Limited subset.
  /// @param query Filter, sort order, field mask, page size in [1, 200], and optional opaque continuation cursor.
  /// @return A lazy Task yielding ContactsResult<ContactPage>. Fails with InvalidArgument for invalid page size,
  /// unknown field bits, embedded null bytes, or a mismatched cursor; PermissionRequired when ContactsRead is
  /// NotDetermined; PermissionDenied when denied or restricted; ConfigurationMissing when ContactField::Note is
  /// requested without the required Apple entitlement; Unsupported when can_query_store is false; or Closed after
  /// shutdown.
  /// @pre Call and await on the application thread outside composition.
  /// @code{.cpp}
  /// Task<void> LoadContactsPage(std::shared_ptr<sc::SystemContacts> contacts) {
  ///   auto app = UseApplication();
  ///   auto status = co_await app.CheckPermissionAsync(Permission::ContactsRead);
  ///   if (status == PermissionStatus::NotDetermined) {
  ///     status = co_await app.RequestPermissionAsync(Permission::ContactsRead);
  ///   }
  ///   if (status != PermissionStatus::Granted && status != PermissionStatus::Limited) {
  ///     co_return;
  ///   }
  ///   auto page = co_await contacts->QueryContactsAsync({
  ///       .require_phone = true,
  ///       .sort_order = sc::ContactSortOrder::DisplayNameAscending,
  ///       .fields = sc::ContactFields::DefaultQuery,
  ///       .page_size = 50,
  ///   });
  ///   if (page.Succeeded() && page->has_more && page->next_cursor) {
  ///     auto next = co_await contacts->QueryContactsAsync({
  ///         .require_phone = true,
  ///         .sort_order = sc::ContactSortOrder::DisplayNameAscending,
  ///         .fields = sc::ContactFields::DefaultQuery,
  ///         .page_size = 50,
  ///         .cursor = page->next_cursor,
  ///     });
  ///     (void)next;
  ///   }
  /// }
  /// @endcode
  /// @see GetContactAsync(), LoadThumbnailAsync(), ExpandLimitedAccessAsync()
  Task<ContactsResult<ContactPage>> QueryContactsAsync(ContactQuery query = {}) const;

  /// @brief Fetches a single contact from the OS contact store by its opaque ContactId.
  ///
  /// Requires Permission::ContactsRead (Granted or Limited) and never implicitly prompts for permission.
  /// @param id Non-empty opaque ContactId previously returned by this service.
  /// @param fields Requested field projection; defaults to ContactFields::Standard.
  /// @return A lazy Task yielding ContactsResult<Contact>. Returns ContactsErrorCode::NotFound if the contact was
  /// deleted or lies outside the current Limited access subset, InvalidArgument for an empty/malformed id or unknown
  /// field bits, PermissionRequired/PermissionDenied when unauthorized, ConfigurationMissing for unentitled Note
  /// requests on Apple platforms, Unsupported when can_query_store is false, or Closed after shutdown.
  /// @pre Call and await on the application thread outside composition.
  /// @see QueryContactsAsync(), LoadThumbnailAsync()
  Task<ContactsResult<Contact>> GetContactAsync(
      const ContactId& id, ContactFieldMask fields = ContactFields::Standard) const;

  /// @brief Lazily fetches encoded avatar/thumbnail photo bytes for a single contact in the OS store.
  ///
  /// Prefer this method over requesting ContactField::Thumbnail during QueryContactsAsync() when rendering long
  /// scrollable lists. Requires Permission::ContactsRead (Granted or Limited).
  /// @param id Non-empty opaque ContactId identifying the contact.
  /// @return A lazy Task yielding ContactsResult<std::optional<ContactPhoto>>. Succeeds with std::nullopt when the
  /// contact exists but has no photo. Fails with NotFound when the contact is missing or outside the Limited subset,
  /// InvalidArgument for an empty/malformed id, PermissionRequired/PermissionDenied when unauthorized, Unsupported
  /// when can_load_thumbnails is false, or Closed after shutdown.
  /// @pre Call and await on the application thread outside composition.
  /// @see Contact::has_thumbnail, GetContactAsync()
  Task<ContactsResult<std::optional<ContactPhoto>>> LoadThumbnailAsync(const ContactId& id) const;

  /// @brief Presents platform UI to expand the user-selected contacts subset when ContactsRead is Limited.
  ///
  /// Supported on iOS 18+ when the bundled SystemContacts Swift package is linked, presenting SwiftUI's
  /// contactAccessPicker over owner. On platforms where ContactsCapabilities::can_expand_limited_access is false,
  /// returns ContactsErrorCode::Unsupported; fall back to
  /// ApplicationHandle::OpenPermissionSettingsAsync(Permission::ContactsRead).
  /// @param owner Open WindowHandle anchoring the expansion sheet.
  /// @return A lazy Task yielding ContactsResult<LimitedAccessExpansionResult> containing the updated PermissionStatus
  /// and any newly authorized ContactId values, or a ContactsError (Unavailable, Unsupported, Busy, Closed, or
  /// PlatformFailure).
  /// @pre Call and await on the application thread from a user interaction handler.
  /// @see QueryCapabilitiesAsync(), AccessScope::Limited
  Task<ContactsResult<LimitedAccessExpansionResult>> ExpandLimitedAccessAsync(WindowHandle owner) const;

  /// @brief Subscribes to coarse OS contact store change notifications delivered on the application thread.
  ///
  /// Multiple active subscriptions multiplex onto a single underlying OS observer. Stopping or destroying the returned
  /// ChangeSubscription immediately suppresses delivery, including already queued callbacks.
  /// @param on_changed Non-empty callback invoked on the application thread when the OS contact store or visible
  /// Limited subset may have changed.
  /// @return ContactsResult<ChangeSubscription> owning the subscription, or ContactsErrorCode::InvalidArgument for an
  /// empty callback, Unsupported when can_observe_changes is false, PermissionDenied when the OS requires permission
  /// to observe changes, or Closed after shutdown.
  /// @pre Call on the application thread outside composition.
  /// @see ChangeSubscription, ContactsChangedEvent
  ContactsResult<ChangeSubscription> SubscribeChanges(
      std::function<void(ContactsChangedEvent)> on_changed) const;

private:
  explicit SystemContacts(std::weak_ptr<detail::Service> service);

  std::weak_ptr<detail::Service> service_;
  friend class detail::Service;
};

/// @brief Registers SystemContacts and its platform backend for an application's lifetime.
///
/// Add this function once to AppOptions::application_hooks. Installation does not prompt for permissions, open a
/// picker, or read the contact store. Runtime shutdown automatically retires the service and stops active change
/// observers.
/// @param context Application hook context receiving SystemContacts service and platform module registrations.
/// @code{.cpp}
/// const huxerui::Application application{
///     App,
///     {.application_hooks = {huxerui::systemcontacts::Install}},
/// };
/// @endcode
void Install(ApplicationContext& context);

} // namespace huxerui::systemcontacts
