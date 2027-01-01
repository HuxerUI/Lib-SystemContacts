#include "apple_contacts_store.h"

#include <cstring>
#include <stop_token>
#include <utility>

namespace huxerui::systemcontacts::detail {
namespace {

std::string FromNSString(NSString* value) {
  if (!value || value.length == 0) return {};
  const char* utf8 = value.UTF8String;
  return utf8 ? std::string(utf8) : std::string{};
}

NSString* ToNSString(std::string_view value) {
  return [[NSString alloc] initWithBytes:value.data() length:value.size() encoding:NSUTF8StringEncoding];
}

std::string DescribeError(NSError* error, const char* fallback) {
  if (error && error.localizedDescription.length > 0) {
    return FromNSString(error.localizedDescription);
  }
  return fallback;
}

ContactLabel ConvertLabel(NSString* label) {
  if (!label || label.length == 0) return {};
  if ([label isEqualToString:CNLabelHome]) return {ContactLabelKind::Home, {}};
  if ([label isEqualToString:CNLabelWork]) return {ContactLabelKind::Work, {}};
  if ([label isEqualToString:CNLabelPhoneNumberMobile] || [label isEqualToString:CNLabelPhoneNumberiPhone]) {
    return {ContactLabelKind::Mobile, {}};
  }
  if ([label isEqualToString:CNLabelPhoneNumberMain]) return {ContactLabelKind::Main, {}};
  if ([label isEqualToString:CNLabelPhoneNumberHomeFax]) return {ContactLabelKind::HomeFax, {}};
  if ([label isEqualToString:CNLabelPhoneNumberWorkFax]) return {ContactLabelKind::WorkFax, {}};
  if ([label isEqualToString:CNLabelPhoneNumberPager]) return {ContactLabelKind::Pager, {}};
  if ([label isEqualToString:CNLabelOther]) return {ContactLabelKind::Other, {}};
  NSString* localized = [CNLabeledValue localizedStringForLabel:label];
  return {ContactLabelKind::Custom, FromNSString(localized.length > 0 ? localized : label)};
}

std::string DetectImageMimeType(const huxerui::Bytes& bytes) {
  if (bytes.size() >= 8 &&
      static_cast<unsigned char>(bytes[0]) == 0x89 &&
      static_cast<unsigned char>(bytes[1]) == 0x50 &&
      static_cast<unsigned char>(bytes[2]) == 0x4E &&
      static_cast<unsigned char>(bytes[3]) == 0x47) {
    return "image/png";
  }
  if (bytes.size() >= 3 &&
      static_cast<unsigned char>(bytes[0]) == 0xFF &&
      static_cast<unsigned char>(bytes[1]) == 0xD8 &&
      static_cast<unsigned char>(bytes[2]) == 0xFF) {
    return "image/jpeg";
  }
  return {};
}

std::optional<ContactPhoto> ExtractThumbnail(CNContact* contact) {
  if (![contact isKeyAvailable:CNContactThumbnailImageDataKey]) return std::nullopt;
  NSData* data = contact.thumbnailImageData;
  if (!data || data.length == 0) return std::nullopt;
  ContactPhoto photo;
  photo.bytes.resize(data.length);
  std::memcpy(photo.bytes.data(), data.bytes, data.length);
  photo.mime_type = DetectImageMimeType(photo.bytes);
  return photo;
}

NSArray<id<CNKeyDescriptor>>* BuildKeysToFetch(
    ContactFieldMask requested_fields, bool include_filter_keys, bool include_thumbnail_bytes) {
  NSMutableArray<id<CNKeyDescriptor>>* keys = [NSMutableArray array];
  [keys addObject:CNContactIdentifierKey];
  [keys addObject:[CNContactFormatter descriptorForRequiredKeysForStyle:CNContactFormatterStyleFullName]];
  [keys addObject:CNContactImageDataAvailableKey];

  const bool need_name = requested_fields.Has(ContactField::StructuredName) || include_filter_keys;
  if (need_name) {
    [keys addObject:CNContactNamePrefixKey];
    [keys addObject:CNContactGivenNameKey];
    [keys addObject:CNContactMiddleNameKey];
    [keys addObject:CNContactFamilyNameKey];
    [keys addObject:CNContactNameSuffixKey];
    [keys addObject:CNContactNicknameKey];
    [keys addObject:CNContactPhoneticGivenNameKey];
    [keys addObject:CNContactPhoneticMiddleNameKey];
    [keys addObject:CNContactPhoneticFamilyNameKey];
  }
  if (requested_fields.Has(ContactField::Phones) || include_filter_keys) {
    [keys addObject:CNContactPhoneNumbersKey];
  }
  if (requested_fields.Has(ContactField::Emails) || include_filter_keys) {
    [keys addObject:CNContactEmailAddressesKey];
  }
  if (requested_fields.Has(ContactField::PostalAddresses)) {
    [keys addObject:CNContactPostalAddressesKey];
  }
  if (requested_fields.Has(ContactField::Organization) || include_filter_keys) {
    [keys addObject:CNContactOrganizationNameKey];
    [keys addObject:CNContactDepartmentNameKey];
    [keys addObject:CNContactJobTitleKey];
  }
  if (requested_fields.Has(ContactField::Birthday)) {
    [keys addObject:CNContactBirthdayKey];
  }
  if (requested_fields.Has(ContactField::Urls)) {
    [keys addObject:CNContactUrlAddressesKey];
  }
  if (requested_fields.Has(ContactField::Note)) {
    [keys addObject:CNContactNoteKey];
  }
  if (include_thumbnail_bytes && requested_fields.Has(ContactField::Thumbnail)) {
    [keys addObject:CNContactThumbnailImageDataKey];
  }
  return keys;
}

ContactsError MapStoreError(NSError* error, ContactFieldMask requested_fields, const char* fallback) {
  if (!error) return {ContactsErrorCode::PlatformFailure, fallback};
  if ([error.domain isEqualToString:CNErrorDomain]) {
    if (error.code == CNErrorCodeAuthorizationDenied) {
      if (requested_fields.Has(ContactField::Note)) {
        return {ContactsErrorCode::ConfigurationMissing,
                "Fetching ContactField::Note on Apple platforms requires the com.apple.developer.contacts.notes entitlement (" +
                    DescribeError(error, fallback) + ")"};
      }
      return {ContactsErrorCode::PermissionDenied, DescribeError(error, "Contacts access was denied")};
    }
    if (error.code == CNErrorCodeRecordDoesNotExist) {
      return {ContactsErrorCode::NotFound, DescribeError(error, "Contact was not found")};
    }
  }
  return {ContactsErrorCode::PlatformFailure, DescribeError(error, fallback)};
}

CNContactSortOrder MapAppleSortOrder(ContactSortOrder order) {
  switch (order) {
    case ContactSortOrder::PlatformDefault:
      return CNContactSortOrderUserDefault;
    case ContactSortOrder::GivenNameAscending:
      return CNContactSortOrderGivenName;
    case ContactSortOrder::FamilyNameAscending:
      return CNContactSortOrderFamilyName;
    case ContactSortOrder::DisplayNameAscending:
      return CNContactSortOrderNone;
  }
  return CNContactSortOrderUserDefault;
}

} // namespace

Contact ConvertAppleContact(CNContact* cn_contact, ContactFieldMask requested_fields, bool include_inline_thumbnail) {
  Contact out;
  const std::string identifier = FromNSString(cn_contact.identifier);
  if (!identifier.empty()) {
    out.id = ContactId{identifier};
  }

  if (requested_fields.Has(ContactField::DisplayName) || requested_fields.Empty()) {
    id<CNKeyDescriptor> formatter_keys =
        [CNContactFormatter descriptorForRequiredKeysForStyle:CNContactFormatterStyleFullName];
    if ([cn_contact areKeysAvailable:@[formatter_keys]]) {
      NSString* formatted = [CNContactFormatter stringFromContact:cn_contact style:CNContactFormatterStyleFullName];
      out.display_name = FromNSString(formatted);
    }
    if (out.display_name.empty() && [cn_contact isKeyAvailable:CNContactOrganizationNameKey]) {
      out.display_name = FromNSString(cn_contact.organizationName);
    }
    if (requested_fields.Has(ContactField::DisplayName)) {
      out.populated_fields = out.populated_fields | ContactField::DisplayName;
    }
  }

  if (requested_fields.Has(ContactField::StructuredName) &&
      [cn_contact isKeyAvailable:CNContactGivenNameKey]) {
    StructuredName name;
    name.prefix = FromNSString(cn_contact.namePrefix);
    name.given_name = FromNSString(cn_contact.givenName);
    name.middle_name = FromNSString(cn_contact.middleName);
    name.family_name = FromNSString(cn_contact.familyName);
    name.suffix = FromNSString(cn_contact.nameSuffix);
    name.nickname = FromNSString(cn_contact.nickname);
    name.phonetic_given_name = FromNSString(cn_contact.phoneticGivenName);
    name.phonetic_middle_name = FromNSString(cn_contact.phoneticMiddleName);
    name.phonetic_family_name = FromNSString(cn_contact.phoneticFamilyName);
    out.name = std::move(name);
    out.populated_fields = out.populated_fields | ContactField::StructuredName;
  }

  if (requested_fields.Has(ContactField::Phones) &&
      [cn_contact isKeyAvailable:CNContactPhoneNumbersKey]) {
    for (CNLabeledValue<CNPhoneNumber*>* item in cn_contact.phoneNumbers) {
      PhoneNumber phone;
      phone.value = FromNSString(item.value.stringValue);
      if (phone.value.empty()) continue;
      phone.label = ConvertLabel(item.label);
      out.phones.push_back(std::move(phone));
    }
    out.populated_fields = out.populated_fields | ContactField::Phones;
  }

  if (requested_fields.Has(ContactField::Emails) &&
      [cn_contact isKeyAvailable:CNContactEmailAddressesKey]) {
    for (CNLabeledValue<NSString*>* item in cn_contact.emailAddresses) {
      ContactEmail email;
      email.value = FromNSString(item.value);
      if (email.value.empty()) continue;
      email.label = ConvertLabel(item.label);
      out.emails.push_back(std::move(email));
    }
    out.populated_fields = out.populated_fields | ContactField::Emails;
  }

  if (requested_fields.Has(ContactField::PostalAddresses) &&
      [cn_contact isKeyAvailable:CNContactPostalAddressesKey]) {
    for (CNLabeledValue<CNPostalAddress*>* item in cn_contact.postalAddresses) {
      PostalAddress addr;
      addr.street = FromNSString(item.value.street);
      addr.city = FromNSString(item.value.city);
      addr.region = FromNSString(item.value.state);
      addr.postal_code = FromNSString(item.value.postalCode);
      addr.country = FromNSString(item.value.country);
      addr.iso_country_code = FromNSString(item.value.ISOCountryCode);
      addr.formatted = FromNSString(
          [CNPostalAddressFormatter stringFromPostalAddress:item.value style:CNPostalAddressFormatterStyleMailingAddress]);
      addr.label = ConvertLabel(item.label);
      out.addresses.push_back(std::move(addr));
    }
    out.populated_fields = out.populated_fields | ContactField::PostalAddresses;
  }

  if (requested_fields.Has(ContactField::Organization) &&
      [cn_contact isKeyAvailable:CNContactOrganizationNameKey]) {
    Organization org;
    org.company = FromNSString(cn_contact.organizationName);
    org.department = FromNSString(cn_contact.departmentName);
    org.job_title = FromNSString(cn_contact.jobTitle);
    if (!org.Empty()) {
      out.organization = std::move(org);
    }
    out.populated_fields = out.populated_fields | ContactField::Organization;
  }

  if (requested_fields.Has(ContactField::Birthday) &&
      [cn_contact isKeyAvailable:CNContactBirthdayKey]) {
    NSDateComponents* comps = cn_contact.birthday;
    if (comps && comps.month != NSDateComponentUndefined && comps.day != NSDateComponentUndefined) {
      PartialDate date;
      if (comps.year != NSDateComponentUndefined && comps.year > 0) {
        date.year = static_cast<int>(comps.year);
      }
      date.month = static_cast<int>(comps.month);
      date.day = static_cast<int>(comps.day);
      out.birthday = date;
    }
    out.populated_fields = out.populated_fields | ContactField::Birthday;
  }

  if (requested_fields.Has(ContactField::Urls) &&
      [cn_contact isKeyAvailable:CNContactUrlAddressesKey]) {
    for (CNLabeledValue<NSString*>* item in cn_contact.urlAddresses) {
      ContactUrl url;
      url.value = FromNSString(item.value);
      if (url.value.empty()) continue;
      url.label = ConvertLabel(item.label);
      out.urls.push_back(std::move(url));
    }
    out.populated_fields = out.populated_fields | ContactField::Urls;
  }

  if (requested_fields.Has(ContactField::Note) &&
      [cn_contact isKeyAvailable:CNContactNoteKey]) {
    const std::string text = FromNSString(cn_contact.note);
    if (!text.empty()) {
      out.note = text;
    }
    out.populated_fields = out.populated_fields | ContactField::Note;
  }

  if ([cn_contact isKeyAvailable:CNContactImageDataAvailableKey]) {
    out.has_thumbnail = cn_contact.imageDataAvailable == YES;
  }
  if (include_inline_thumbnail && requested_fields.Has(ContactField::Thumbnail)) {
    out.thumbnail = ExtractThumbnail(cn_contact);
    if (out.thumbnail) {
      out.has_thumbnail = true;
    }
    out.populated_fields = out.populated_fields | ContactField::Thumbnail;
  }

  return out;
}

ContactsResult<AccessScope> CheckAppleAuthorization() {
  const CNAuthorizationStatus status = [CNContactStore authorizationStatusForEntityType:CNEntityTypeContacts];
  switch (status) {
    case CNAuthorizationStatusAuthorized:
      return ContactsResult<AccessScope>::Success(AccessScope::Full);
    case CNAuthorizationStatusNotDetermined:
      return Failure<AccessScope>(
          ContactsErrorCode::PermissionRequired,
          "ContactsRead permission has not been requested yet");
    case CNAuthorizationStatusDenied:
      return Failure<AccessScope>(
          ContactsErrorCode::PermissionDenied,
          "ContactsRead permission was denied by the user");
    case CNAuthorizationStatusRestricted:
      return Failure<AccessScope>(
          ContactsErrorCode::PermissionDenied,
          "ContactsRead permission is restricted by system policy");
    default:
#if defined(__IPHONE_18_0) && __IPHONE_OS_VERSION_MAX_ALLOWED >= __IPHONE_18_0
      if (@available(iOS 18.0, *)) {
        if (status == CNAuthorizationStatusLimited) {
          return ContactsResult<AccessScope>::Success(AccessScope::Limited);
        }
      }
#endif
      // Fallback for iOS 18+ runtime value (CNAuthorizationStatusLimited == 4) if built with older SDK headers.
      if (static_cast<NSInteger>(status) == 4) {
        return ContactsResult<AccessScope>::Success(AccessScope::Limited);
      }
      return Failure<AccessScope>(
          ContactsErrorCode::PermissionDenied,
          "ContactsRead permission is not authorized");
  }
}

Task<ContactsResult<ContactPage>> QueryAppleContactsAsync(ContactQuery query) {
  auto auth = CheckAppleAuthorization();
  if (!auth.Succeeded()) {
    co_return ContactsResult<ContactPage>::Failure(std::move(auth).Error());
  }
  const AccessScope scope = auth.Value();

  WorkerSequence worker;
  co_return co_await worker.Run([query = std::move(query), scope](std::stop_token) -> ContactsResult<ContactPage> {
    @autoreleasepool {
      CNContactStore* store = [[CNContactStore alloc] init];
      const bool need_filter_keys = !query.query_text.empty() ||
                                    (query.phone_filter && !query.phone_filter->empty()) ||
                                    (query.email_filter && !query.email_filter->empty()) ||
                                    query.require_phone || query.require_email;
      const bool inline_thumb = query.fields.Has(ContactField::Thumbnail);
      NSArray<id<CNKeyDescriptor>>* keys = BuildKeysToFetch(query.fields, need_filter_keys, inline_thumb);

      CNContactFetchRequest* request = [[CNContactFetchRequest alloc] initWithKeysToFetch:keys];
      request.unifyResults = YES;
      request.sortOrder = MapAppleSortOrder(query.sort_order);

      // Use native predicates for targeted single-criterion lookups when safe.
      if (query.query_text.empty() && !query.email_filter && query.phone_filter && !query.phone_filter->empty()) {
        CNPhoneNumber* phone = [CNPhoneNumber phoneNumberWithStringValue:ToNSString(*query.phone_filter)];
        request.predicate = [CNContact predicateForContactsMatchingPhoneNumber:phone];
      } else if (query.query_text.empty() && !query.phone_filter && query.email_filter && !query.email_filter->empty()) {
        request.predicate = [CNContact predicateForContactsMatchingEmailAddress:ToNSString(*query.email_filter)];
      }

      __block std::vector<Contact> candidates;
      NSError* error = nil;
      const ContactFieldMask match_fields =
          need_filter_keys ? (query.fields | ContactFields::DefaultQuery) : query.fields;

      const BOOL ok = [store enumerateContactsWithFetchRequest:request
                                                         error:&error
                                                    usingBlock:^(CNContact* cn_contact, BOOL* stop) {
                                                      (void)stop;
                                                      Contact full = ConvertAppleContact(cn_contact, match_fields, inline_thumb);
                                                      if (!MatchesQuery(full, query)) {
                                                        return;
                                                      }
                                                      // Project down to the caller's exact requested fields.
                                                      if (match_fields != query.fields) {
                                                        candidates.push_back(ConvertAppleContact(cn_contact, query.fields, inline_thumb));
                                                      } else {
                                                        candidates.push_back(std::move(full));
                                                      }
                                                    }];
      if (!ok) {
        return ContactsResult<ContactPage>::Failure(
            MapStoreError(error, query.fields, "Failed to enumerate contacts from CNContactStore"));
      }

      // Preserve Apple user-default ordering when PlatformDefault was requested; otherwise use shared pagination.
      if (query.sort_order == ContactSortOrder::PlatformDefault) {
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
        ContactPage page;
        page.total_count = candidates.size();
        page.access_scope = scope;
        if (offset < candidates.size()) {
          const std::size_t end = std::min(candidates.size(), offset + query.page_size);
          page.contacts.reserve(end - offset);
          for (std::size_t i = offset; i < end; ++i) {
            page.contacts.push_back(std::move(candidates[i]));
          }
          if (end < candidates.size()) {
            page.has_more = true;
            page.next_cursor = EncodeCursor(end, fp);
          }
        }
        return ContactsResult<ContactPage>::Success(std::move(page));
      }

      return PaginateContacts(std::move(candidates), query, scope);
    }
  });
}

Task<ContactsResult<Contact>> GetAppleContactAsync(ContactId contact_id, ContactFieldMask fields) {
  auto auth = CheckAppleAuthorization();
  if (!auth.Succeeded()) {
    co_return ContactsResult<Contact>::Failure(std::move(auth).Error());
  }

  WorkerSequence worker;
  co_return co_await worker.Run([contact_id = std::move(contact_id), fields](std::stop_token) -> ContactsResult<Contact> {
    @autoreleasepool {
      CNContactStore* store = [[CNContactStore alloc] init];
      NSArray<id<CNKeyDescriptor>>* keys = BuildKeysToFetch(fields, false, fields.Has(ContactField::Thumbnail));
      NSError* error = nil;
      CNContact* found = [store unifiedContactWithIdentifier:ToNSString(contact_id.value) keysToFetch:keys error:&error];
      if (!found) {
        return ContactsResult<Contact>::Failure(MapStoreError(error, fields, "Failed to fetch contact by identifier"));
      }
      return ContactsResult<Contact>::Success(
          ConvertAppleContact(found, fields, fields.Has(ContactField::Thumbnail)));
    }
  });
}

Task<ContactsResult<std::optional<ContactPhoto>>> LoadAppleThumbnailAsync(ContactId contact_id) {
  auto auth = CheckAppleAuthorization();
  if (!auth.Succeeded()) {
    co_return ContactsResult<std::optional<ContactPhoto>>::Failure(std::move(auth).Error());
  }

  WorkerSequence worker;
  co_return co_await worker.Run([contact_id = std::move(contact_id)](std::stop_token) -> ContactsResult<std::optional<ContactPhoto>> {
    @autoreleasepool {
      CNContactStore* store = [[CNContactStore alloc] init];
      NSArray<id<CNKeyDescriptor>>* keys = @[CNContactImageDataAvailableKey, CNContactThumbnailImageDataKey];
      NSError* error = nil;
      CNContact* found = [store unifiedContactWithIdentifier:ToNSString(contact_id.value) keysToFetch:keys error:&error];
      if (!found) {
        return ContactsResult<std::optional<ContactPhoto>>::Failure(
            MapStoreError(error, ContactField::Thumbnail, "Failed to fetch contact thumbnail"));
      }
      return ContactsResult<std::optional<ContactPhoto>>::Success(ExtractThumbnail(found));
    }
  });
}

ContactsResult<std::function<void()>> StartAppleChangeObservation(std::function<void()> on_changed) {
  id token = [[NSNotificationCenter defaultCenter]
      addObserverForName:CNContactStoreDidChangeNotification
                  object:nil
                   queue:nil
              usingBlock:^(NSNotification* notification) {
                (void)notification;
                if (on_changed) on_changed();
              }];
  return ContactsResult<std::function<void()>>::Success([token] {
    [[NSNotificationCenter defaultCenter] removeObserver:token];
  });
}

} // namespace huxerui::systemcontacts::detail
