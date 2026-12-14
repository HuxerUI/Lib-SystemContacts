#include "android_contacts_codec.h"

#include <huxerui/android/platform_registry.h>

#include <memory>
#include <utility>

namespace huxerui::systemcontacts::detail {
namespace {

constexpr char kWindowModule[] = "huxerui.systemcontacts.android.window";
constexpr char kAppModule[] = "huxerui.systemcontacts.android.app";

using Payload = PlatformPayload;
using Reply = ContactsResult<Payload>;

constexpr ContactFieldMask AndroidSupportedFields() noexcept {
  return ContactFields::Standard | ContactField::Note | ContactField::Thumbnail;
}

struct ChannelLifetime {
  PlatformChannel channel;
  ~ChannelLifetime() { channel.Close(); }
};

Task<Reply> Invoke(PlatformChannel channel, std::string method, Payload args = {}) {
  co_return co_await AwaitCallback<Reply>(
      [channel, method = std::move(method), args = std::move(args)](
          CallbackCompletion<Reply> completion) -> std::function<void()> {
        if (!channel.IsOpen()) {
          completion.Complete(Failure<Payload>(
              ContactsErrorCode::Unavailable, "The Android contacts channel is unavailable"));
          return {};
        }
        const auto request = channel.Invoke(method, args, [completion](PlatformResult<Payload> result) {
          if (const auto* err = std::get_if<PlatformError>(&result)) {
            completion.Complete(Reply::Failure(MapAndroidPlatformError(*err)));
          } else {
            completion.Complete(Reply::Success(std::get<Payload>(std::move(result))));
          }
        });
        return [channel, request] { (void)channel.Cancel(request); };
      });
}

class AndroidBackend final : public Backend {
public:
  void Register(ApplicationContext& context) override {
    context.RegisterPlatformModule<PlatformChannel>(
        kWindowModule,
        android::JavaWindowPlatformModuleFactory<PlatformChannel>{
            .class_name = "org.huxerui.lib.systemcontacts.SystemContactsModule$WindowFactory",
            .create = [](PlatformChannel channel) { return channel; },
        });
    android::JavaPlatformModuleFactory<PlatformChannel> app_factory;
    app_factory.class_name = "org.huxerui.lib.systemcontacts.SystemContactsModule$AppFactory";
    app_factory.create = [](PlatformChannel channel) { return channel; };
    context.RegisterPlatformModule<PlatformChannel>(kAppModule, std::move(app_factory));
  }

  Task<ContactsResult<ContactsCapabilities>> QueryCapabilitiesAsync() override {
    ContactsCapabilities caps;
    caps.can_pick_single = true;
    caps.can_pick_multiple = false;
    caps.can_query_store = true;
    caps.can_load_thumbnails = true;
    caps.can_observe_changes = true;
    caps.can_expand_limited_access = false;
    caps.picker_requires_user_activation = false;
    caps.picker_supported_fields = AndroidSupportedFields();
    caps.query_supported_fields = AndroidSupportedFields();
    co_return ContactsResult<ContactsCapabilities>::Success(caps);
  }

  Task<ContactsResult<ContactPickResult>> PickContactAsync(
      WindowHandle owner, ContactPickOptions options) override {
    (void)owner;
    ChannelLifetime window{OpenPlatformModule<PlatformChannel>(kWindowModule)};
    Payload::Object args{{"fields", static_cast<std::int64_t>(options.fields.bits)}};
    auto reply = co_await Invoke(window.channel, "pick", Payload(std::move(args)));
    if (!reply.Succeeded()) {
      co_return ContactsResult<ContactPickResult>::Failure(std::move(reply).Error());
    }
    const auto& obj = reply->AsObject();
    ContactPickResult out;
    out.cancelled = AndroidOptionalBool(obj, "cancelled", false);
    if (const auto it = obj.find("contacts"); it != obj.end() && it->second.Kind() == PlatformPayloadKind::List) {
      for (const auto& item : it->second.AsList()) {
        out.contacts.push_back(DecodeAndroidContact(item));
      }
    }
    co_return ContactsResult<ContactPickResult>::Success(std::move(out));
  }

  Task<ContactsResult<ContactPage>> QueryContactsAsync(ContactQuery query) override {
    const std::uint64_t fp = QueryFingerprint(query);
    std::size_t offset = 0;
    if (query.cursor) {
      const auto decoded = DecodeCursor(*query.cursor, fp);
      if (!decoded) {
        co_return Failure<ContactPage>(
            ContactsErrorCode::InvalidArgument,
            "ContactQuery::cursor is malformed or does not match the current query parameters");
      }
      offset = *decoded;
    }

    ChannelLifetime app{OpenPlatformModule<PlatformChannel>(kAppModule)};
    Payload::Object args{
        {"queryText", query.query_text},
        {"requirePhone", query.require_phone},
        {"requireEmail", query.require_email},
        {"sortOrder", static_cast<std::int64_t>(query.sort_order)},
        {"fields", static_cast<std::int64_t>(query.fields.bits)},
        {"pageSize", static_cast<std::int64_t>(query.page_size)},
        {"offset", static_cast<std::int64_t>(offset)},
    };
    if (query.phone_filter) args.emplace("phoneFilter", *query.phone_filter);
    if (query.email_filter) args.emplace("emailFilter", *query.email_filter);

    auto reply = co_await Invoke(app.channel, "query", Payload(std::move(args)));
    if (!reply.Succeeded()) {
      co_return ContactsResult<ContactPage>::Failure(std::move(reply).Error());
    }
    const auto& obj = reply->AsObject();
    ContactPage page;
    page.access_scope = AccessScope::Full;
    page.has_more = AndroidOptionalBool(obj, "hasMore", false);
    page.total_count = static_cast<std::size_t>(AndroidOptionalInt64(obj, "totalCount", 0));
    if (page.has_more) {
      const auto next_offset = static_cast<std::size_t>(AndroidOptionalInt64(obj, "nextOffset", 0));
      page.next_cursor = EncodeCursor(next_offset, fp);
    }
    if (const auto it = obj.find("contacts"); it != obj.end() && it->second.Kind() == PlatformPayloadKind::List) {
      for (const auto& item : it->second.AsList()) {
        page.contacts.push_back(DecodeAndroidContact(item));
      }
    }
    co_return ContactsResult<ContactPage>::Success(std::move(page));
  }

  Task<ContactsResult<Contact>> GetContactAsync(ContactId id, ContactFieldMask fields) override {
    ChannelLifetime app{OpenPlatformModule<PlatformChannel>(kAppModule)};
    Payload::Object args{
        {"id", id.value},
        {"fields", static_cast<std::int64_t>(fields.bits)},
    };
    auto reply = co_await Invoke(app.channel, "get", Payload(std::move(args)));
    if (!reply.Succeeded()) {
      co_return ContactsResult<Contact>::Failure(std::move(reply).Error());
    }
    co_return ContactsResult<Contact>::Success(DecodeAndroidContact(reply.Value()));
  }

  Task<ContactsResult<std::optional<ContactPhoto>>> LoadThumbnailAsync(ContactId id) override {
    ChannelLifetime app{OpenPlatformModule<PlatformChannel>(kAppModule)};
    Payload::Object args{{"id", id.value}};
    auto reply = co_await Invoke(app.channel, "thumbnail", Payload(std::move(args)));
    if (!reply.Succeeded()) {
      co_return ContactsResult<std::optional<ContactPhoto>>::Failure(std::move(reply).Error());
    }
    if (reply->IsNull() || reply->Kind() != PlatformPayloadKind::Bytes) {
      co_return ContactsResult<std::optional<ContactPhoto>>::Success(std::nullopt);
    }
    const auto span = reply->AsBytes();
    if (span.empty()) {
      co_return ContactsResult<std::optional<ContactPhoto>>::Success(std::nullopt);
    }
    ContactPhoto photo;
    photo.bytes.assign(span.begin(), span.end());
    photo.mime_type = DetectAndroidImageMimeType(photo.bytes);
    co_return ContactsResult<std::optional<ContactPhoto>>::Success(std::move(photo));
  }

  ContactsResult<std::function<void()>> StartChangeObservation(std::function<void()> on_changed) override {
    auto channel = std::make_shared<PlatformChannel>(OpenPlatformModule<PlatformChannel>(kAppModule));
    if (!channel->IsOpen()) {
      return Failure<std::function<void()>>(
          ContactsErrorCode::Unavailable, "The Android contacts observation channel is unavailable");
    }
    channel->On("changed", [on_changed = std::move(on_changed)](const Payload&) {
      if (on_changed) {
        on_changed();
      }
    });
    (void)channel->Invoke("observeStart", {}, [](PlatformResult<Payload>) {});
    return ContactsResult<std::function<void()>>::Success([channel] {
      if (channel->IsOpen()) {
        (void)channel->Invoke("observeStop", {}, [channel](PlatformResult<Payload>) {
          channel->Close();
        });
      }
    });
  }
};

} // namespace

std::shared_ptr<Backend> CreateBackend() {
  return std::make_shared<AndroidBackend>();
}

} // namespace huxerui::systemcontacts::detail
