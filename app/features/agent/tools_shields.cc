// Agent tools: Shields (tracker and ad blocking; docs/bridge/shields.md). Reads are free; turning Shields off for
// a site or a filter list off lowers a protection, so the user approves those first.

#include <string>

#include "app/features/agent/agent_tool.h"
#include "app/features/agent/tools_util.h"

namespace veyra::agent {
namespace {

using json::Value;
using tools::FailWith;

Value TabView(const Value& v) {
  return tools::Pick(v, {"tabId:tab_id", "host", "applicable", "blocked", "siteEnabled:site_enabled",
                         "siteLevel:site_level", "level", "globalLevel:global_level", "popups:popups_blocked",
                         "popupsAllowed:popups_allowed"});
}

Value SettingsView(const Value& v) {
  Value out = tools::Pick(v, {"level", "stripTrackingParams:strip_tracking_params", "gpc:global_privacy_control",
                              "autoUpdate:auto_update", "updating", "allowlist:sites_with_shields_off",
                              "blocklist:always_blocked_hosts", "siteLevels:site_levels",
                              "popupAllow:sites_allowed_popups"});
  out.object.emplace_back("last_list_check", [&] {
    Value t;
    t.type = Value::Type::kString;
    t.string = tools::IsoTime(tools::GetNumber(v, "lastCheck"));
    return t;
  }());
  Value lists;
  lists.type = Value::Type::kArray;
  for (const char* key : {"lists", "userLists"}) {
    if (const Value* l = tools::Get(v, key); l && l->type == Value::Type::kArray) {
      for (const Value& x : l->array) {
        Value item = tools::Pick(x, {"id", "title", "name", "url", "enabled", "rules"});
        item.object.emplace_back("added_by_user", [&] {
          Value b;
          b.type = Value::Type::kBool;
          b.boolean = std::string(key) == "userLists";
          return b;
        }());
        lists.array.push_back(std::move(item));
      }
    }
  }
  out.object.emplace_back("filter_lists", std::move(lists));
  return out;
}

void RegisterShieldsTools(ToolRegistry& r) {
  r.Add({
      .name = "shields_status",
      .title = "Shields on a tab",
      .description =
          "Veyra Shields (tracker and ad blocking) for a tab's page: host, applicable (false on non-web pages), "
          "blocked (requests blocked since the page loaded), site_enabled (false: the user turned Shields off for "
          "this site), site_level, level (effective: off | standard | aggressive), global_level, popups_blocked. "
          "tab_id from list_tabs; default your working tab.",
      .input_schema = R"({"type":"object","properties":{"tab_id":{"type":"integer","minimum":1}}})",
      .risk = Risk::kRead,
      .group = "shields",
      .run =
          [](std::shared_ptr<ToolCall> call) {
            TabInfo tab;
            if (!tools::TabFor(call, &tab)) return;
            CefRefPtr<CefDictionaryValue> a = CefDictionaryValue::Create();
            a->SetInt("tabId", tab.tab_id);
            call->Bridge("shields.get", a, [call](BridgeResult res) {
              if (!res.ok) return FailWith(call, "Reading Shields", res);
              call->Reply(tools::JsonResult(TabView(tools::ValueOf(res))));
            });
          },
      .idempotent = true,
  });

  r.Add({
      .name = "shields_settings",
      .title = "Shields settings and lists",
      .description = "Veyra Shields' global settings: level, strip_tracking_params, global_privacy_control, "
                     "auto_update, the filter lists (id, title, enabled, rules, added_by_user), "
                     "sites_with_shields_off, always_blocked_hosts, site_levels, sites_allowed_popups.",
      .input_schema = R"({"type":"object","properties":{}})",
      .risk = Risk::kRead,
      .group = "shields",
      .run =
          [](std::shared_ptr<ToolCall> call) {
            call->Bridge("shields.getSettings", CefDictionaryValue::Create(), [call](BridgeResult res) {
              if (!res.ok) return FailWith(call, "Reading Shields settings", res);
              call->Reply(tools::JsonResult(SettingsView(tools::ValueOf(res))));
            });
          },
      .idempotent = true,
  });

  r.Add({
      .name = "shields_set_site",
      .title = "Shields for a site",
      .description =
          "Turns Shields on or off for one site (enabled), and/or sets its level (default | standard | "
          "aggressive). Pass tab_id (that tab's site, which reloads) or host (e.g. example.com); neither: your "
          "working tab. Turning Shields off lets the site's trackers and ads through: the user approves first.",
      .input_schema = R"({"type":"object","properties":{
          "tab_id":{"type":"integer","minimum":1},
          "host":{"type":"string","minLength":1,"maxLength":253},
          "enabled":{"type":"boolean"},
          "level":{"type":"string","enum":["default","standard","aggressive"]}}})",
      .risk = Risk::kSensitive,
      .group = "shields",
      .describe =
          [](const ToolCall& c) {
            std::string site = c.Has("host") ? c.String("host") : std::string("the tab's site");
            std::string what;
            if (c.Has("enabled")) what = c.Bool("enabled") ? "Turn Shields on" : "Turn Shields OFF (trackers and ads allowed)";
            if (c.Has("level")) what += std::string(what.empty() ? "Set" : ", set") + " the level to " + c.String("level");
            return ApprovalAsk{"Change Shields for a site", what + " for " + site + ".",
                               c.Has("host") ? c.String("host") : std::string()};
          },
      .prepare =
          [](std::shared_ptr<ToolCall> call, std::function<void(ApprovalAsk)> ready) {
            if (call->Has("host")) return ready(ApprovalAsk{});  // describe() names the host already.
            TabInfo tab;
            std::string error;
            if (!call->ctx()->ResolveTab(*call, &tab, &error)) return ready(ApprovalAsk{});
            const std::string host = tools::HostOf(tab.url);
            std::string what;
            if (call->Has("enabled")) {
              what = call->Bool("enabled") ? "Turn Shields on" : "Turn Shields OFF (trackers and ads allowed)";
            }
            if (call->Has("level")) {
              what += std::string(what.empty() ? "Set" : ", set") + " the level to " + call->String("level");
            }
            ready(ApprovalAsk{"Change Shields for a site", what + " for " + (host.empty() ? tab.url : host) + ".", host});
          },
      .run =
          [](std::shared_ptr<ToolCall> call) {
            if (!call->Has("enabled") && !call->Has("level")) return call->Fail("Pass enabled and/or level.");
            CefRefPtr<CefDictionaryValue> a = CefDictionaryValue::Create();
            if (call->Has("host")) {
              a->SetString("host", call->String("host"));
            } else {
              TabInfo tab;
              if (!tools::TabFor(call, &tab)) return;
              a->SetInt("tabId", tab.tab_id);
            }
            if (call->Has("enabled")) a->SetBool("enabled", call->Bool("enabled"));
            if (call->Has("level")) a->SetString("level", call->String("level"));
            const bool for_tab = !call->Has("host");
            call->Bridge("shields.setSite", a, [call, for_tab](BridgeResult res) {
              if (!res.ok) return FailWith(call, "Changing Shields", res);
              const Value v = tools::ValueOf(res);
              call->Reply(tools::JsonResult(for_tab ? TabView(v) : SettingsView(v)));
            });
          },
      .idempotent = true,
  });

  r.Add({
      .name = "shields_set_list",
      .title = "Turn a filter list on or off",
      .description = "Turns one Shields filter list on or off (list_id from shields_settings). Turning one off "
                     "blocks less: the user approves first.",
      .input_schema = R"({"type":"object","properties":{"list_id":{"type":"string","minLength":1,"maxLength":64},
          "enabled":{"type":"boolean"}},"required":["list_id","enabled"]})",
      .risk = Risk::kAct,
      .group = "shields",
      .risk_of = [](const ToolCall& c) { return c.Bool("enabled") ? Risk::kAct : Risk::kSensitive; },
      .describe =
          [](const ToolCall& c) {
            return ApprovalAsk{"Turn off a filter list",
                               "Turns the Shields filter list \"" + c.String("list_id") + "\" off (blocks less)."};
          },
      .run =
          [](std::shared_ptr<ToolCall> call) {
            CefRefPtr<CefDictionaryValue> a = CefDictionaryValue::Create();
            a->SetString("id", call->String("list_id"));
            a->SetBool("enabled", call->Bool("enabled"));
            call->Bridge("shields.setList", a, [call](BridgeResult res) {
              if (!res.ok) return FailWith(call, "Changing the list", res);
              call->Reply(tools::JsonResult(SettingsView(tools::ValueOf(res))));
            });
          },
      .idempotent = true,
  });
}

VEYRA_AGENT_TOOLS(190, RegisterShieldsTools);

}  // namespace
}  // namespace veyra::agent
