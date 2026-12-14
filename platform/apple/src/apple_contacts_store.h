#pragma once

#include "../../../src/system_contacts_internal.h"

#import <Contacts/Contacts.h>
#import <Foundation/Foundation.h>

#include <functional>

namespace huxerui::systemcontacts::detail {

/// Full field mask supported by Apple CNContactStore queries (Note remains opt-in and entitlement-checked).
constexpr ContactFieldMask AppleQuerySupportedFields() noexcept {
  return ContactFields::Standard | ContactField::Note | ContactField::Thumbnail;
}

/// Converts a CNContact into a portable Contact value according to the requested field mask.
Contact ConvertAppleContact(CNContact* cn_contact, ContactFieldMask requested_fields, bool include_inline_thumbnail);

/// Checks CNContactStore authorization without prompting; returns AccessScope or a permission error.
ContactsResult<AccessScope> CheckAppleAuthorization();

/// Executes a filtered, sorted, paginated read-only CNContactStore query on a background worker sequence.
Task<ContactsResult<ContactPage>> QueryAppleContactsAsync(ContactQuery query);

/// Fetches a single contact by CNContact.identifier on a background worker sequence.
Task<ContactsResult<Contact>> GetAppleContactAsync(ContactId id, ContactFieldMask fields);

/// Lazily fetches thumbnail image bytes for a single CNContact.identifier on a background worker sequence.
Task<ContactsResult<std::optional<ContactPhoto>>> LoadAppleThumbnailAsync(ContactId id);

/// Observes CNContactStoreDidChangeNotification and returns a stop callback.
ContactsResult<std::function<void()>> StartAppleChangeObservation(std::function<void()> on_changed);

} // namespace huxerui::systemcontacts::detail
