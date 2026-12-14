#pragma once

#include "../../../../../src/system_contacts_internal.h"

#include <huxerui/platform_registry.h>

#include <charconv>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace huxerui::systemcontacts::detail {

inline ContactsError MapAndroidPlatformError(const PlatformError& error) {
  if (error.code == "contacts/permission_required") {
    return {ContactsErrorCode::PermissionRequired, error.message};
  }
  if (error.code == "contacts/permission_denied") {
    return {ContactsErrorCode::PermissionDenied, error.message};
  }
  if (error.code == "contacts/not_found") {
    return {ContactsErrorCode::NotFound, error.message};
  }
  if (error.code == "contacts/unavailable") {
    return {ContactsErrorCode::Unavailable, error.message};
  }
  if (error.code == "contacts/unsupported") {
    return {ContactsErrorCode::Unsupported, error.message};
  }
  return {ContactsErrorCode::PlatformFailure, error.message};
}

inline std::string AndroidOptionalString(const PlatformPayload::Object& obj, const char* key) {
  const auto it = obj.find(key);
  if (it == obj.end() || it->second.Kind() != PlatformPayloadKind::String) return {};
  return std::string(it->second.AsString());
}

inline std::int64_t AndroidOptionalInt64(
    const PlatformPayload::Object& obj, const char* key, std::int64_t fallback = 0) {
  const auto it = obj.find(key);
  if (it == obj.end() || it->second.Kind() != PlatformPayloadKind::Integer) return fallback;
  return it->second.AsInteger();
}

inline bool AndroidOptionalBool(const PlatformPayload::Object& obj, const char* key, bool fallback = false) {
  const auto it = obj.find(key);
  if (it == obj.end() || it->second.Kind() != PlatformPayloadKind::Boolean) return fallback;
  return it->second.AsBoolean();
}

inline ContactLabel DecodeAndroidLabel(const PlatformPayload::Object& obj) {
  const auto raw = AndroidOptionalInt64(obj, "labelKind", 0);
  ContactLabel label;
  if (raw >= 0 && raw <= static_cast<std::int64_t>(ContactLabelKind::Custom)) {
    label.kind = static_cast<ContactLabelKind>(raw);
  }
  label.custom_label = AndroidOptionalString(obj, "customLabel");
  return label;
}

inline std::optional<PartialDate> ParseAndroidIsoDate(std::string_view text) {
  if (text.size() >= 7 && text.substr(0, 2) == "--") {
    int month = 0;
    int day = 0;
    if (std::from_chars(text.data() + 2, text.data() + 4, month).ec == std::errc{} &&
        text[4] == '-' &&
        std::from_chars(text.data() + 5, text.data() + 7, day).ec == std::errc{} &&
        month >= 1 && month <= 12 && day >= 1 && day <= 31) {
      return PartialDate{std::nullopt, month, day};
    }
    return std::nullopt;
  }
  if (text.size() >= 10 && text[4] == '-' && text[7] == '-') {
    int year = 0;
    int month = 0;
    int day = 0;
    if (std::from_chars(text.data(), text.data() + 4, year).ec == std::errc{} &&
        std::from_chars(text.data() + 5, text.data() + 7, month).ec == std::errc{} &&
        std::from_chars(text.data() + 8, text.data() + 10, day).ec == std::errc{} &&
        month >= 1 && month <= 12 && day >= 1 && day <= 31) {
      return PartialDate{year > 0 ? std::optional<int>(year) : std::nullopt, month, day};
    }
  }
  return std::nullopt;
}

inline std::string DetectAndroidImageMimeType(const huxerui::Bytes& bytes) {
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

inline Contact DecodeAndroidContact(const PlatformPayload& payload) {
  const auto& obj = payload.AsObject();
  Contact c;
  const std::string id = AndroidOptionalString(obj, "id");
  if (!id.empty()) c.id = ContactId{id};
  c.display_name = AndroidOptionalString(obj, "displayName");
  c.populated_fields = ContactFieldMask{static_cast<std::uint32_t>(AndroidOptionalInt64(obj, "populatedFields", 0))};
  c.has_thumbnail = AndroidOptionalBool(obj, "hasThumbnail", false);

  if (const auto it = obj.find("name"); it != obj.end() && it->second.Kind() == PlatformPayloadKind::Object) {
    const auto& n = it->second.AsObject();
    StructuredName sn;
    sn.prefix = AndroidOptionalString(n, "prefix");
    sn.given_name = AndroidOptionalString(n, "given");
    sn.middle_name = AndroidOptionalString(n, "middle");
    sn.family_name = AndroidOptionalString(n, "family");
    sn.suffix = AndroidOptionalString(n, "suffix");
    sn.nickname = AndroidOptionalString(n, "nickname");
    sn.phonetic_given_name = AndroidOptionalString(n, "phoneticGiven");
    sn.phonetic_middle_name = AndroidOptionalString(n, "phoneticMiddle");
    sn.phonetic_family_name = AndroidOptionalString(n, "phoneticFamily");
    c.name = std::move(sn);
  }

  if (const auto it = obj.find("phones"); it != obj.end() && it->second.Kind() == PlatformPayloadKind::List) {
    for (const auto& entry : it->second.AsList()) {
      const auto& p = entry.AsObject();
      PhoneNumber phone;
      phone.value = AndroidOptionalString(p, "value");
      const std::string norm = AndroidOptionalString(p, "normalized");
      if (!norm.empty()) phone.normalized_value = norm;
      phone.label = DecodeAndroidLabel(p);
      phone.is_primary = AndroidOptionalBool(p, "primary", false);
      c.phones.push_back(std::move(phone));
    }
  }

  if (const auto it = obj.find("emails"); it != obj.end() && it->second.Kind() == PlatformPayloadKind::List) {
    for (const auto& entry : it->second.AsList()) {
      const auto& e = entry.AsObject();
      ContactEmail email;
      email.value = AndroidOptionalString(e, "value");
      email.label = DecodeAndroidLabel(e);
      email.is_primary = AndroidOptionalBool(e, "primary", false);
      c.emails.push_back(std::move(email));
    }
  }

  if (const auto it = obj.find("addresses"); it != obj.end() && it->second.Kind() == PlatformPayloadKind::List) {
    for (const auto& entry : it->second.AsList()) {
      const auto& a = entry.AsObject();
      PostalAddress addr;
      addr.formatted = AndroidOptionalString(a, "formatted");
      addr.street = AndroidOptionalString(a, "street");
      addr.city = AndroidOptionalString(a, "city");
      addr.region = AndroidOptionalString(a, "region");
      addr.postal_code = AndroidOptionalString(a, "postalCode");
      addr.country = AndroidOptionalString(a, "country");
      addr.label = DecodeAndroidLabel(a);
      c.addresses.push_back(std::move(addr));
    }
  }

  if (const auto it = obj.find("organization"); it != obj.end() && it->second.Kind() == PlatformPayloadKind::Object) {
    const auto& o = it->second.AsObject();
    Organization org;
    org.company = AndroidOptionalString(o, "company");
    org.department = AndroidOptionalString(o, "department");
    org.job_title = AndroidOptionalString(o, "jobTitle");
    if (!org.Empty()) c.organization = std::move(org);
  }

  const std::string bday = AndroidOptionalString(obj, "birthday");
  if (!bday.empty()) {
    c.birthday = ParseAndroidIsoDate(bday);
  }

  if (const auto it = obj.find("urls"); it != obj.end() && it->second.Kind() == PlatformPayloadKind::List) {
    for (const auto& entry : it->second.AsList()) {
      const auto& u = entry.AsObject();
      ContactUrl url;
      url.value = AndroidOptionalString(u, "value");
      url.label = DecodeAndroidLabel(u);
      c.urls.push_back(std::move(url));
    }
  }

  const std::string note = AndroidOptionalString(obj, "note");
  if (!note.empty()) c.note = note;

  if (const auto it = obj.find("thumbnail"); it != obj.end() && it->second.Kind() == PlatformPayloadKind::Bytes) {
    const auto span = it->second.AsBytes();
    if (!span.empty()) {
      ContactPhoto photo;
      photo.bytes.assign(span.begin(), span.end());
      photo.mime_type = DetectAndroidImageMimeType(photo.bytes);
      c.thumbnail = std::move(photo);
      c.has_thumbnail = true;
    }
  }

  return c;
}

} // namespace huxerui::systemcontacts::detail
