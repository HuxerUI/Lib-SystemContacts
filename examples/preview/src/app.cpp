#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include <huxerui/huxerui.h>
#include <huxerui/systemcontacts.h>

using namespace huxerui;
using namespace huxerui::systemcontacts;

namespace {

std::string PermissionLabel(PermissionStatus status) {
  switch (status) {
    case PermissionStatus::NotDetermined: return "NotDetermined";
    case PermissionStatus::Granted: return "Granted";
    case PermissionStatus::Denied: return "Denied";
    case PermissionStatus::PermanentlyDenied: return "PermanentlyDenied";
    case PermissionStatus::Restricted: return "Restricted";
    case PermissionStatus::Unavailable: return "Unavailable";
    case PermissionStatus::Provisional: return "Provisional";
    case PermissionStatus::Limited: return "Limited";
    case PermissionStatus::SystemDisabled: return "SystemDisabled";
  }
  return "Unknown";
}

std::string FormatCapabilities(const ContactsCapabilities& c) {
  std::ostringstream out;
  out << "pick_single=" << (c.can_pick_single ? "yes" : "no")
      << " | pick_multi=" << (c.can_pick_multiple ? "yes" : "no")
      << " | query_store=" << (c.can_query_store ? "yes" : "no")
      << "\nthumbnails=" << (c.can_load_thumbnails ? "yes" : "no")
      << " | changes=" << (c.can_observe_changes ? "yes" : "no")
      << " | expand_limited=" << (c.can_expand_limited_access ? "yes" : "no");
  return out.str();
}

std::string FormatContactLine(const Contact& c) {
  std::ostringstream out;
  out << (c.display_name.empty() ? "(Unnamed)" : c.display_name);
  if (!c.phones.empty()) out << "  |  " << c.phones.front().value;
  if (!c.emails.empty()) out << "  |  " << c.emails.front().value;
  if (c.organization && !c.organization->company.empty()) out << "  (" << c.organization->company << ")";
  return out.str();
}

struct PreviewRow {
  std::string key;
  std::string line;
  bool operator==(const PreviewRow&) const = default;
};

} // namespace

View App() {
  const auto service = UseService<SystemContacts>();
  const auto app = UseApplication();
  const auto window = UseWindow();
  const auto tasks = UseTaskScope();

  const auto capabilities_text = UseState(std::string("Checking platform capabilities..."));
  const auto permission_text = UseState(std::string("Checking ContactsRead..."));
  const auto status_text = UseState(std::string("Ready"));
  const auto scope_banner = UseState(std::string{});
  const auto search_query = UseState(TextEditingValue{});
  const auto rows = UseState(std::vector<PreviewRow>{});
  const auto next_cursor = UseState(std::optional<std::string>{});
  const auto change_events = UseState(std::uint64_t{0});

  Lifecycle([service, app, tasks, capabilities_text, permission_text, change_events] {
    auto subscription = std::make_shared<ChangeSubscription>();

    tasks.Launch([service, app, capabilities_text, permission_text]() -> Task<void> {
      const auto caps = co_await service->QueryCapabilitiesAsync();
      if (caps.Succeeded()) {
        capabilities_text = FormatCapabilities(caps.Value());
      } else {
        capabilities_text = "Capability query failed: " + caps.Error().message;
      }
      const auto perm = co_await app.CheckPermissionAsync(Permission::ContactsRead);
      permission_text = "ContactsRead: " + PermissionLabel(perm);
    });

    auto observed = service->SubscribeChanges([change_events](ContactsChangedEvent event) {
      change_events = event.sequence;
    });
    if (observed.Succeeded()) {
      *subscription = std::move(observed).Value();
    }

    return [subscription] { subscription->Stop(); };
  });

  auto run_query = [service, tasks, search_query, rows, next_cursor, scope_banner, status_text](bool append_next_page) {
    tasks.Launch([service, search_query, rows, next_cursor, scope_banner, status_text, append_next_page]() -> Task<void> {
      ContactQuery query;
      const TextEditingValue search_val = search_query;
      query.query_text = search_val.text;
      query.fields = ContactFields::DefaultQuery;
      query.page_size = 25;
      if (append_next_page) {
        const std::optional<std::string> cur = next_cursor;
        query.cursor = cur;
      }

      const auto res = co_await service->QueryContactsAsync(std::move(query));
      if (!res.Succeeded()) {
        status_text = "Query failed: " + res.Error().message;
        co_return;
      }

      const auto& page = res.Value();
      std::vector<PreviewRow> items = append_next_page ? std::vector<PreviewRow>(rows)
                                                       : std::vector<PreviewRow>{};
      for (const auto& c : page.contacts) {
        const std::string key = c.id ? c.id->value : ("row-" + std::to_string(items.size()));
        items.push_back(PreviewRow{key, FormatContactLine(c)});
      }
      rows = std::move(items);
      next_cursor = page.next_cursor;
      scope_banner = page.access_scope == AccessScope::Limited
                         ? "Limited access active: only user-selected contacts are visible."
                         : "";
      status_text = "Loaded " + std::to_string(page.contacts.size()) + " contacts" +
                    (page.has_more ? " (more available)" : " (end of list)");
    });
  };

  const std::string caps_line = capabilities_text;
  const std::string perm_line = permission_text;
  const std::string status_line = status_text;
  const std::string banner = scope_banner;
  const std::vector<PreviewRow> items = rows;
  const std::optional<std::string> cursor = next_cursor;
  const std::uint64_t changes = change_events;
  const auto& colors = UseTheme().colors;

  return Column {
    TopAppBar("SystemContacts Preview"),
    ScrollView(
      Column {
        Column {
          Text(caps_line, TextRole::Label).With(Foreground(colors.on_surface_variant)),
          Text(perm_line + "  |  Changes: " + std::to_string(changes), TextRole::Label),
          Text(status_line, TextRole::Body),
        }.With(Padding(12.0F), Spacing(6.0F), CrossAlign(CrossAxisAlignment::Stretch),
               Background(colors.surface_container)),

        Row {
          Button("Pick 1 Contact").OnClick([service, window, tasks, rows, next_cursor, status_text] {
            tasks.Launch([service, window, rows, next_cursor, status_text]() -> Task<void> {
              const auto res = co_await service->PickContactAsync(
                  window, {.fields = ContactFields::Communication | ContactField::Organization});
              if (!res.Succeeded()) {
                status_text = "Pick failed: " + res.Error().message;
              } else if (res->cancelled) {
                status_text = "Contact picker dismissed";
              } else {
                std::vector<PreviewRow> picked;
                for (std::size_t i = 0; i < res->contacts.size(); ++i) {
                  picked.push_back(PreviewRow{"picked-" + std::to_string(i),
                                              "[Picked] " + FormatContactLine(res->contacts[i])});
                }
                rows = std::move(picked);
                next_cursor = std::nullopt;
                status_text = "Picked " + std::to_string(res->contacts.size()) + " contact";
              }
            });
          }).With(Grow()),
          Button("Pick Multiple").OnClick([service, window, tasks, rows, next_cursor, status_text] {
            tasks.Launch([service, window, rows, next_cursor, status_text]() -> Task<void> {
              const auto res = co_await service->PickContactsAsync(
                  window, {.fields = ContactFields::Communication});
              if (!res.Succeeded()) {
                status_text = "Multi-pick failed: " + res.Error().message;
              } else if (res->cancelled) {
                status_text = "Multi-contact picker dismissed";
              } else {
                std::vector<PreviewRow> picked;
                for (std::size_t i = 0; i < res->contacts.size(); ++i) {
                  picked.push_back(PreviewRow{"picked-" + std::to_string(i),
                                              "[Picked] " + FormatContactLine(res->contacts[i])});
                }
                rows = std::move(picked);
                next_cursor = std::nullopt;
                status_text = "Picked " + std::to_string(res->contacts.size()) + " contacts";
              }
            });
          }).With(Grow()),
        }.With(Spacing(8.0F)),

        Row {
          Button("Request Permission").OnClick([app, tasks, permission_text] {
            tasks.Launch([app, permission_text]() -> Task<void> {
              const auto perm = co_await app.RequestPermissionAsync(Permission::ContactsRead);
              permission_text = "ContactsRead: " + PermissionLabel(perm);
            });
          }).With(Grow()),
          Button("Open Settings").OnClick([app, tasks] {
            tasks.Launch([app]() -> Task<void> {
              (void)co_await app.OpenPermissionSettingsAsync(Permission::ContactsRead);
            });
          }).With(Grow()),
        }.With(Spacing(8.0F)),

        Button("Expand Limited Access (iOS 18+)").OnClick([service, window, tasks, permission_text, status_text] {
          tasks.Launch([service, window, permission_text, status_text]() -> Task<void> {
            const auto res = co_await service->ExpandLimitedAccessAsync(window);
            if (!res.Succeeded()) {
              status_text = "Expand limited failed: " + res.Error().message;
            } else {
              permission_text = "ContactsRead: " + PermissionLabel(res->permission_status);
              status_text = "Newly authorized contacts: " +
                            std::to_string(res->newly_authorized_ids.size());
            }
          });
        }),

        TextField(search_query)
            .Placeholder("Search contacts...")
            .OnChanged([search_query](const TextEditingValue& val) { search_query = val; }),

        Row {
          Button("Query Store").OnClick([run_query] { run_query(false); }).With(Grow()),
          Button("Next Page")
              .OnClick([run_query] { run_query(true); })
              .With(Grow(), Enabled{cursor.has_value()}),
        }.With(Spacing(8.0F)),

        banner.empty() ? View{} : Text(banner, TextRole::Label),

        Column {
          ForEach(items, [&colors](const PreviewRow& row) {
            return Text(row.line, TextRole::Body)
                .With(Padding(10.0F), Background(colors.surface_container))
                .Key(row.key);
          }),
        }.With(Spacing(6.0F), CrossAlign(CrossAxisAlignment::Stretch)),
      }.With(Padding(16.0F), Spacing(10.0F), CrossAlign(CrossAxisAlignment::Stretch))
    ).With(Grow()),
  }.With(CrossAlign(CrossAxisAlignment::Stretch), Background(colors.background));
}

const Application application{
    App,
    {
        .window = {
            .title = "SystemContacts Preview",
        },
        .application_hooks = {huxerui::systemcontacts::Install},
    },
};
