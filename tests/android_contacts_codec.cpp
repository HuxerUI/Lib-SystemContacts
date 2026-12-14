#include "android_contacts_codec.h"

#include <iostream>
#include <stdexcept>
#include <string>

namespace {

using namespace huxerui;
using namespace huxerui::systemcontacts;
namespace sc_detail = huxerui::systemcontacts::detail;

void Check(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

void VerifyErrorMapping() {
  Check(sc_detail::MapAndroidPlatformError({"contacts/permission_required", "a", {}}).code ==
            ContactsErrorCode::PermissionRequired,
        "permission_required mapping mismatch");
  Check(sc_detail::MapAndroidPlatformError({"contacts/permission_denied", "a", {}}).code ==
            ContactsErrorCode::PermissionDenied,
        "permission_denied mapping mismatch");
  Check(sc_detail::MapAndroidPlatformError({"contacts/not_found", "a", {}}).code == ContactsErrorCode::NotFound,
        "not_found mapping mismatch");
  Check(sc_detail::MapAndroidPlatformError({"contacts/unavailable", "a", {}}).code == ContactsErrorCode::Unavailable,
        "unavailable mapping mismatch");
  Check(sc_detail::MapAndroidPlatformError({"contacts/unsupported", "a", {}}).code == ContactsErrorCode::Unsupported,
        "unsupported mapping mismatch");
  Check(sc_detail::MapAndroidPlatformError({"contacts/other", "a", {}}).code == ContactsErrorCode::PlatformFailure,
        "fallback platform error mapping mismatch");
}

void VerifyIsoDateParsing() {
  const auto full = sc_detail::ParseAndroidIsoDate("1995-07-19");
  Check(full.has_value() && full->year == 1995 && full->month == 7 && full->day == 19,
        "Full ISO date should parse year/month/day");

  const auto yearless = sc_detail::ParseAndroidIsoDate("--05-20");
  Check(yearless.has_value() && !yearless->year.has_value() && yearless->month == 5 && yearless->day == 20,
        "Yearless ISO date should omit year");

  Check(!sc_detail::ParseAndroidIsoDate("1995-13-01").has_value(), "Invalid month must be rejected");
  Check(!sc_detail::ParseAndroidIsoDate("--00-10").has_value(), "Zero month must be rejected");
  Check(!sc_detail::ParseAndroidIsoDate("bad").has_value(), "Malformed date must be rejected");
}

void VerifyMimeDetection() {
  const Bytes png{std::byte{0x89}, std::byte{0x50}, std::byte{0x4E}, std::byte{0x47},
                  std::byte{0x0D}, std::byte{0x0A}, std::byte{0x1A}, std::byte{0x0A}};
  Check(sc_detail::DetectAndroidImageMimeType(png) == "image/png", "PNG magic must detect image/png");

  const Bytes jpeg{std::byte{0xFF}, std::byte{0xD8}, std::byte{0xFF}, std::byte{0xE0}};
  Check(sc_detail::DetectAndroidImageMimeType(jpeg) == "image/jpeg", "JPEG magic must detect image/jpeg");

  const Bytes unknown{std::byte{0x01}, std::byte{0x02}};
  Check(sc_detail::DetectAndroidImageMimeType(unknown).empty(), "Unknown bytes must yield empty MIME type");
}

void VerifyContactPayloadDecoding() {
  PlatformPayload::Object name_obj{
      {"prefix", "Dr."},
      {"given", "Lin"},
      {"middle", "M."},
      {"family", "Chen"},
      {"suffix", "PhD"},
      {"nickname", "LinC"},
      {"phoneticGiven", "lin"},
      {"phoneticMiddle", ""},
      {"phoneticFamily", "chen"},
  };
  PlatformPayload::Object phone_obj{
      {"value", "+86 138-0013-8000"},
      {"normalized", "+8613800138000"},
      {"labelKind", static_cast<std::int64_t>(ContactLabelKind::Mobile)},
      {"customLabel", ""},
      {"primary", true},
  };
  PlatformPayload::Object email_obj{
      {"value", "lin@example.com"},
      {"labelKind", static_cast<std::int64_t>(ContactLabelKind::Custom)},
      {"customLabel", "Research"},
      {"primary", true},
  };
  PlatformPayload::Object addr_obj{
      {"formatted", "100 Science Way, Shanghai"},
      {"street", "100 Science Way"},
      {"city", "Shanghai"},
      {"region", "SH"},
      {"postalCode", "200000"},
      {"country", "China"},
      {"labelKind", static_cast<std::int64_t>(ContactLabelKind::Work)},
      {"customLabel", ""},
  };
  PlatformPayload::Object org_obj{
      {"company", "Huxer Labs"},
      {"department", "Core"},
      {"jobTitle", "Engineer"},
  };
  PlatformPayload::Object url_obj{
      {"value", "https://huxerui.org"},
      {"labelKind", static_cast<std::int64_t>(ContactLabelKind::Home)},
      {"customLabel", ""},
  };
  const Bytes thumb_bytes{std::byte{0xFF}, std::byte{0xD8}, std::byte{0xFF}, std::byte{0xE0}};

  const ContactFieldMask full_mask = ContactFields::Standard | ContactField::Note | ContactField::Thumbnail;
  PlatformPayload::Object root{
      {"id", "lookup:0r1-ABC"},
      {"displayName", "Dr. Lin Chen"},
      {"populatedFields", static_cast<std::int64_t>(full_mask.bits)},
      {"name", PlatformPayload(std::move(name_obj))},
      {"phones", PlatformPayload(PlatformPayload::List{PlatformPayload(std::move(phone_obj))})},
      {"emails", PlatformPayload(PlatformPayload::List{PlatformPayload(std::move(email_obj))})},
      {"addresses", PlatformPayload(PlatformPayload::List{PlatformPayload(std::move(addr_obj))})},
      {"organization", PlatformPayload(std::move(org_obj))},
      {"birthday", "--08-15"},
      {"urls", PlatformPayload(PlatformPayload::List{PlatformPayload(std::move(url_obj))})},
      {"note", "Key ecosystem partner"},
      {"hasThumbnail", true},
      {"thumbnail", PlatformPayload(thumb_bytes)},
  };

  const Contact decoded = sc_detail::DecodeAndroidContact(PlatformPayload(std::move(root)));
  Check(decoded.id.has_value() && decoded.id->value == "lookup:0r1-ABC", "Lookup ContactId mismatch");
  Check(decoded.display_name == "Dr. Lin Chen", "Display name mismatch");
  Check(decoded.populated_fields == full_mask, "Populated field mask mismatch");
  Check(decoded.name.has_value() && decoded.name->given_name == "Lin" && decoded.name->family_name == "Chen" &&
            decoded.name->phonetic_family_name == "chen",
        "StructuredName decode mismatch");
  Check(decoded.phones.size() == 1 && decoded.phones[0].normalized_value == "+8613800138000" &&
            decoded.phones[0].label.kind == ContactLabelKind::Mobile && decoded.phones[0].is_primary,
        "Phone decode mismatch");
  Check(decoded.emails.size() == 1 && decoded.emails[0].value == "lin@example.com" &&
            decoded.emails[0].label.kind == ContactLabelKind::Custom &&
            decoded.emails[0].label.custom_label == "Research",
        "Email decode mismatch");
  Check(decoded.addresses.size() == 1 && decoded.addresses[0].city == "Shanghai" &&
            decoded.addresses[0].postal_code == "200000",
        "PostalAddress decode mismatch");
  Check(decoded.organization.has_value() && decoded.organization->company == "Huxer Labs" &&
            decoded.organization->job_title == "Engineer",
        "Organization decode mismatch");
  Check(decoded.birthday.has_value() && !decoded.birthday->year.has_value() &&
            decoded.birthday->month == 8 && decoded.birthday->day == 15,
        "Birthday decode mismatch");
  Check(decoded.urls.size() == 1 && decoded.urls[0].value == "https://huxerui.org", "URL decode mismatch");
  Check(decoded.note == "Key ecosystem partner", "Note decode mismatch");
  Check(decoded.has_thumbnail && decoded.thumbnail.has_value() && decoded.thumbnail->mime_type == "image/jpeg" &&
            decoded.thumbnail->bytes == thumb_bytes,
        "Thumbnail decode mismatch");
}

} // namespace

int main() {
  try {
    VerifyErrorMapping();
    VerifyIsoDateParsing();
    VerifyMimeDetection();
    VerifyContactPayloadDecoding();
    std::cout << "All Android contacts codec tests passed.\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "Android contacts codec test failed: " << error.what() << "\n";
    return 1;
  }
}
