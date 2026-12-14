#include "../../../src/system_contacts_internal.h"

#include <emscripten.h>
#include <emscripten/val.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>

namespace huxerui::systemcontacts::detail {
namespace {

using CapCallback = std::function<void(std::uint32_t supported_bits, bool supported)>;
using PickCallback = std::function<void(int status, emscripten::val result_or_error)>;

struct WebRegistry {
  std::uint32_t next_id = 1;
  std::unordered_map<std::uint32_t, CapCallback> cap_callbacks;
  std::unordered_map<std::uint32_t, PickCallback> pick_callbacks;
};

WebRegistry& Registry() {
  static WebRegistry reg;
  return reg;
}

std::string ValToString(const emscripten::val& v) {
  if (v.isUndefined() || v.isNull()) return {};
  return v.as<std::string>();
}

Contact DecodeWebContact(const emscripten::val& item, ContactFieldMask requested_mask) {
  Contact c;
  ContactFieldMask populated{};

  if (requested_mask.Has(ContactField::DisplayName) && !item["name"].isUndefined() && !item["name"].isNull()) {
    const auto names = item["name"];
    const auto len = names["length"].as<unsigned>();
    if (len > 0) {
      c.display_name = ValToString(names[0]);
    }
    populated = populated | ContactField::DisplayName;
  }

  if (requested_mask.Has(ContactField::Phones) && !item["tel"].isUndefined() && !item["tel"].isNull()) {
    const auto tels = item["tel"];
    const auto len = tels["length"].as<unsigned>();
    for (unsigned i = 0; i < len; ++i) {
      const std::string num = ValToString(tels[i]);
      if (!num.empty()) {
        c.phones.push_back(PhoneNumber{.value = num});
      }
    }
    populated = populated | ContactField::Phones;
  }

  if (requested_mask.Has(ContactField::Emails) && !item["email"].isUndefined() && !item["email"].isNull()) {
    const auto emails = item["email"];
    const auto len = emails["length"].as<unsigned>();
    for (unsigned i = 0; i < len; ++i) {
      const std::string addr = ValToString(emails[i]);
      if (!addr.empty()) {
        c.emails.push_back(ContactEmail{.value = addr});
      }
    }
    populated = populated | ContactField::Emails;
  }

  if (requested_mask.Has(ContactField::PostalAddresses) &&
      !item["address"].isUndefined() && !item["address"].isNull()) {
    const auto addrs = item["address"];
    const auto len = addrs["length"].as<unsigned>();
    for (unsigned i = 0; i < len; ++i) {
      const auto a = addrs[i];
      PostalAddress out;
      out.city = ValToString(a["city"]);
      out.region = ValToString(a["region"]);
      out.postal_code = ValToString(a["postalCode"]);
      out.country = ValToString(a["country"]);
      if (!a["addressLine"].isUndefined() && !a["addressLine"].isNull()) {
        const auto lines = a["addressLine"];
        const auto line_len = lines["length"].as<unsigned>();
        for (unsigned j = 0; j < line_len; ++j) {
          const std::string line = ValToString(lines[j]);
          if (line.empty()) continue;
          if (!out.street.empty()) out.street += ", ";
          out.street += line;
        }
      }
      out.formatted = out.street;
      c.addresses.push_back(std::move(out));
    }
    populated = populated | ContactField::PostalAddresses;
  }

  if (requested_mask.Has(ContactField::Thumbnail) && !item["iconBytes"].isUndefined() && !item["iconBytes"].isNull()) {
    const auto arr = item["iconBytes"];
    const auto len = arr["length"].as<std::size_t>();
    if (len > 0) {
      ContactPhoto photo;
      photo.bytes.resize(len);
      auto memory_view = emscripten::val(emscripten::typed_memory_view(
          len, reinterpret_cast<std::uint8_t*>(photo.bytes.data())));
      memory_view.call<void>("set", arr);
      photo.mime_type = ValToString(item["iconMime"]);
      c.thumbnail = std::move(photo);
      c.has_thumbnail = true;
    }
    populated = populated | ContactField::Thumbnail;
  }

  c.populated_fields = populated;
  return c;
}

EM_JS(void, QueryWebContactsCapabilitiesJs, (std::uint32_t id), {
  (async () => {
    try {
      const supported = !!(typeof navigator !== "undefined" &&
                           navigator.contacts &&
                           typeof navigator.contacts.select === "function" &&
                           typeof window !== "undefined" &&
                           "ContactsManager" in window);
      if (!supported) {
        Module._huxeruiSystemContactsWebCaps(id, 0, 0);
        return;
      }
      let bits = 0;
      let props = ["name", "tel", "email"];
      if (typeof navigator.contacts.getProperties === "function") {
        props = await navigator.contacts.getProperties();
      }
      for (const p of props) {
        if (p === "name") bits |= (1 << 0);
        else if (p === "tel") bits |= (1 << 2);
        else if (p === "email") bits |= (1 << 3);
        else if (p === "address") bits |= (1 << 4);
        else if (p === "icon") bits |= (1 << 9);
      }
      Module._huxeruiSystemContactsWebCaps(id, 1, bits);
    } catch (_err) {
      Module._huxeruiSystemContactsWebCaps(id, 0, 0);
    }
  })();
});

EM_JS(void, PickWebContactsJs, (std::uint32_t id, std::uint32_t mask, int multiple), {
  const store = Module.huxeruiSystemContactsResults || (Module.huxeruiSystemContactsResults = new Map());
  (async () => {
    try {
      if (typeof navigator === "undefined" || !navigator.contacts ||
          typeof navigator.contacts.select !== "function") {
        store.set(id, "Web Contact Picker API is not supported in this browser");
        Module._huxeruiSystemContactsWebPick(id, -1);
        return;
      }
      const supported = typeof navigator.contacts.getProperties === "function"
          ? new Set(await navigator.contacts.getProperties())
          : new Set(["name", "tel", "email"]);
      const props = [];
      if ((mask & (1 << 0)) && supported.has("name")) props.push("name");
      if ((mask & (1 << 2)) && supported.has("tel")) props.push("tel");
      if ((mask & (1 << 3)) && supported.has("email")) props.push("email");
      if ((mask & (1 << 4)) && supported.has("address")) props.push("address");
      if ((mask & (1 << 9)) && supported.has("icon")) props.push("icon");
      if (props.length === 0 && supported.has("name")) props.push("name");

      const selected = await navigator.contacts.select(props, { multiple: !!multiple });
      const normalized = [];
      for (const entry of selected || []) {
        const copy = {
          name: entry.name || undefined,
          tel: entry.tel || undefined,
          email: entry.email || undefined,
          address: entry.address || undefined,
        };
        if (entry.icon && entry.icon.length > 0 && entry.icon[0]) {
          try {
            const blob = entry.icon[0];
            const buf = await blob.arrayBuffer();
            copy.iconBytes = new Uint8Array(buf);
            copy.iconMime = blob.type || "";
          } catch (_iconErr) {
          }
        }
        normalized.push(copy);
      }
      store.set(id, normalized);
      Module._huxeruiSystemContactsWebPick(id, 0);
    } catch (err) {
      const name = err && err.name ? String(err.name) : "";
      const msg = err && err.message ? String(err.message) : "Contact picker failed";
      store.set(id, msg);
      if (name === "SecurityError") {
        Module._huxeruiSystemContactsWebPick(id, -2);
      } else if (name === "InvalidStateError") {
        Module._huxeruiSystemContactsWebPick(id, -3);
      } else if (name === "AbortError") {
        Module._huxeruiSystemContactsWebPick(id, 1);
      } else {
        Module._huxeruiSystemContactsWebPick(id, -4);
      }
    }
  })();
});

EM_JS(emscripten::EM_VAL, TakeWebResultJs, (std::uint32_t id), {
  const store = Module.huxeruiSystemContactsResults;
  if (!store || !store.has(id)) return Emval.toHandle(null);
  const val = store.get(id);
  store.delete(id);
  return Emval.toHandle(val);
});

class WebBackend final : public Backend {
public:
  Task<ContactsResult<ContactsCapabilities>> QueryCapabilitiesAsync() override {
    co_return co_await AwaitCallback<ContactsResult<ContactsCapabilities>>(
        [](CallbackCompletion<ContactsResult<ContactsCapabilities>> completion) -> std::function<void()> {
          const auto id = Registry().next_id++;
          Registry().cap_callbacks.emplace(
              id, [completion](std::uint32_t bits, bool supported) {
                ContactsCapabilities caps;
                caps.can_pick_single = supported;
                caps.can_pick_multiple = supported;
                caps.can_query_store = false;
                caps.can_load_thumbnails = false;
                caps.can_observe_changes = false;
                caps.can_expand_limited_access = false;
                caps.picker_requires_user_activation = supported;
                caps.picker_supported_fields = ContactFieldMask{bits};
                completion.Complete(ContactsResult<ContactsCapabilities>::Success(caps));
              });
          QueryWebContactsCapabilitiesJs(id);
          return [id] { Registry().cap_callbacks.erase(id); };
        });
  }

  Task<ContactsResult<ContactPickResult>> PickContactAsync(
      WindowHandle owner, ContactPickOptions options) override {
    (void)owner;
    co_return co_await PickImpl(options, false);
  }

  Task<ContactsResult<ContactPickResult>> PickContactsAsync(
      WindowHandle owner, ContactPickOptions options) override {
    (void)owner;
    co_return co_await PickImpl(options, true);
  }

private:
  Task<ContactsResult<ContactPickResult>> PickImpl(ContactPickOptions options, bool multiple) {
    co_return co_await AwaitCallback<ContactsResult<ContactPickResult>>(
        [options, multiple](
            CallbackCompletion<ContactsResult<ContactPickResult>> completion) -> std::function<void()> {
          const auto id = Registry().next_id++;
          Registry().pick_callbacks.emplace(
              id, [completion, mask = options.fields](int status, emscripten::val value) {
                if (status == 1) {
                  completion.Complete(ContactsResult<ContactPickResult>::Success(
                      ContactPickResult{.cancelled = true}));
                  return;
                }
                if (status < 0) {
                  const std::string msg = ValToString(value);
                  const auto code = status == -1 ? ContactsErrorCode::Unsupported
                                  : status == -2 ? ContactsErrorCode::UserActivationRequired
                                  : status == -3 ? ContactsErrorCode::Busy
                                                 : ContactsErrorCode::PlatformFailure;
                  completion.Complete(Failure<ContactPickResult>(code, msg.empty() ? "Contact picker failed" : msg));
                  return;
                }
                ContactPickResult out;
                const auto len = value["length"].as<unsigned>();
                if (len == 0) {
                  out.cancelled = true;
                } else {
                  out.contacts.reserve(len);
                  for (unsigned i = 0; i < len; ++i) {
                    out.contacts.push_back(DecodeWebContact(value[i], mask));
                  }
                }
                completion.Complete(ContactsResult<ContactPickResult>::Success(std::move(out)));
              });
          PickWebContactsJs(id, options.fields.bits, multiple ? 1 : 0);
          return [id] { Registry().pick_callbacks.erase(id); };
        });
  }
};

} // namespace

std::shared_ptr<Backend> CreateBackend() {
  return std::make_shared<WebBackend>();
}

} // namespace huxerui::systemcontacts::detail

extern "C" {

EMSCRIPTEN_KEEPALIVE void huxeruiSystemContactsWebCaps(std::uint32_t id, int supported, std::uint32_t bits) {
  auto& map = huxerui::systemcontacts::detail::Registry().cap_callbacks;
  const auto it = map.find(id);
  if (it == map.end()) return;
  auto cb = std::move(it->second);
  map.erase(it);
  cb(bits, supported != 0);
}

EMSCRIPTEN_KEEPALIVE void huxeruiSystemContactsWebPick(std::uint32_t id, int status) {
  auto value = emscripten::val::take_ownership(huxerui::systemcontacts::detail::TakeWebResultJs(id));
  auto& map = huxerui::systemcontacts::detail::Registry().pick_callbacks;
  const auto it = map.find(id);
  if (it == map.end()) return;
  auto cb = std::move(it->second);
  map.erase(it);
  cb(status, std::move(value));
}

} // extern "C"
