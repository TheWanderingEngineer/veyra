// Agent tools: the rest of Veyra's features: page translation, reader view, ambient sounds, the Quick Wheel's
// configuration, and a short allow-list of command palette commands. Sounds settings are in set_setting.

#include <string>

#include "app/features/agent/agent_tool.h"
#include "app/features/agent/tools_util.h"

namespace veyra::agent {
namespace {

using json::Value;
using tools::FailWith;

// Palette commands an agent may run (commands.run in the user's active window). Not here on purpose: quitting,
// closing windows, private windows, developer tools, extensions, settings changes (theme, finish, sounds, the
// favorites bar: use set_setting, which asks the user), closing tabs (the tabs tools).
struct PaletteCommand {
  const char* id;
  const char* title;
};
constexpr PaletteCommand kPaletteCommands[] = {
    {"page.zoomIn", "Zoom in (the active tab)"},
    {"page.zoomOut", "Zoom out (the active tab)"},
    {"page.zoomReset", "Reset zoom (the active tab)"},
    {"page.find", "Open the find bar on the active tab"},
    {"window.fullscreen", "Full screen on or off"},
    {"window.focusMode", "Focus mode on or off (hides the browser around the page)"},
    {"window.maximize", "Maximize or restore the window"},
    {"window.minimize", "Minimize the window"},
    {"sidebar.toggle", "Show or hide the sidebar"},
    {"tabPanel.toggle", "Expand or collapse the tab panel"},
    {"palette.shortcuts", "Show the keyboard shortcuts list"},
    {"tab.undo", "Undo the last tab action (close, move, ...)"},
    {"tab.sleepOthers", "Put the window's other tabs to sleep (saves memory)"},
    {"session.reopenClosed", "Reopen the last closed tab"},
    {"readinglist.show", "Show the reading list"},
    {"readinglist.reader", "Reader view on or off for the active tab"},
    {"translate.page", "Translate the active tab / show the original"},
    {"synctabs.show", "Show tabs from other devices"},
    {"history.open", "Open the history page"},
    {"downloads.open", "Open the downloads page"},
    {"bookmarks.manager", "Open the favorites manager"},
    {"settings.open", "Open Settings"},
    {"vault.open", "Open the Vault"},
    {"stash.open", "Open the Stash"},
    {"ambient.toggle", "Play or pause ambient sounds"},
    {"workspace.newKanban", "New Kanban board (opens a tab)"},
    {"workspace.newCanvas", "New canvas (opens a tab)"},
    {"workspace.newMindmap", "New mind map (opens a tab)"},
    {"workspace.newDashboard", "New dashboard (opens a tab)"},
    {"workspace.newPomodoro", "New Pomodoro timer (opens a tab)"},
};

Value AmbientView(const Value& v) {
  Value out = tools::Pick(v, {"playing", "pausedBy:paused_by", "name", "source", "ducked", "error"});
  if (const Value* t = tools::Get(v, "timer"); t && t->is_object()) {
    Value timer;
    timer.type = Value::Type::kObject;
    Value ends;
    ends.type = Value::Type::kString;
    ends.string = tools::IsoTime(tools::GetNumber(*t, "endsAt"));
    timer.object.emplace_back("ends", ends);
    if (const Value* m = t->Find("minutes")) timer.object.emplace_back("minutes", *m);
    out.object.emplace_back("sleep_timer", std::move(timer));
  }
  return out;
}

void RegisterOtherTools(ToolRegistry& r) {
  // ---- Translation

  r.Add({
      .name = "translate_page",
      .title = "Translate a page",
      .description =
          "Translates a tab's page in place with Veyra's translator (on-device models, or the AI engine the user "
          "set up), into to (a language code like \"en\", \"de\"; default the user's language). show_original: true "
          "reverts it. Returns the tab's translation state (detected language, status). tab_id from list_tabs; "
          "default your working tab.",
      .input_schema = R"({"type":"object","properties":{
          "tab_id":{"type":"integer","minimum":1},
          "to":{"type":"string","minLength":2,"maxLength":16},
          "show_original":{"type":"boolean"}}})",
      .risk = Risk::kAct,
      .group = "other",
      .run =
          [](std::shared_ptr<ToolCall> call) {
            TabInfo tab;
            if (!tools::TabFor(call, &tab)) return;
            CefRefPtr<CefDictionaryValue> a = CefDictionaryValue::Create();
            a->SetInt("tabId", tab.tab_id);
            const bool original = call->Bool("show_original");
            if (!original && call->Has("to")) a->SetString("to", call->String("to"));
            call->Bridge(original ? "translate.showOriginal" : "translate.translatePage", a, [call](BridgeResult res) {
              if (!res.ok) return FailWith(call, "Translating", res);
              call->Reply(ToolResult::JsonText(res.json));
            });
          },
      .open_world = true,
  });

  r.Add({
      .name = "translation_state",
      .title = "Translation state of a tab",
      .description = "Whether a tab's page is translated: detected language, target, status. Default your working tab.",
      .input_schema = R"({"type":"object","properties":{"tab_id":{"type":"integer","minimum":1}}})",
      .risk = Risk::kRead,
      .group = "other",
      .run =
          [](std::shared_ptr<ToolCall> call) {
            TabInfo tab;
            if (!tools::TabFor(call, &tab)) return;
            CefRefPtr<CefDictionaryValue> a = CefDictionaryValue::Create();
            a->SetInt("tabId", tab.tab_id);
            call->Bridge("translate.tabState", a, [call](BridgeResult res) {
              if (!res.ok) return FailWith(call, "Reading the translation state", res);
              call->Reply(ToolResult::JsonText(res.json));
            });
          },
      .idempotent = true,
  });

  // ---- Reader view

  r.Add({
      .name = "reader_view",
      .title = "Reader view",
      .description = "Switches a tab between its web page and Veyra's reader view (clean text, no ads). on: true / "
                     "false (default: switch). Returns whether the tab is now in reader view. Default your working "
                     "tab.",
      .input_schema = R"({"type":"object","properties":{"tab_id":{"type":"integer","minimum":1},"on":{"type":"boolean"}}})",
      .risk = Risk::kAct,
      .group = "other",
      .run =
          [](std::shared_ptr<ToolCall> call) {
            TabInfo tab;
            if (!tools::TabFor(call, &tab)) return;
            const int tab_id = tab.tab_id;
            CefRefPtr<CefDictionaryValue> a = CefDictionaryValue::Create();
            a->SetInt("tabId", tab_id);
            call->Bridge("readinglist.tabState", a, [call, tab_id](BridgeResult st) {
              if (!st.ok) return FailWith(call, "Reading the tab", st);
              const bool reader = tools::GetBool(tools::ValueOf(st), "reader");
              if (call->Has("on") && call->Bool("on") == reader) {
                return call->Reply(ToolResult::Text(reader ? "Already in reader view." : "Already showing the page."));
              }
              CefRefPtr<CefDictionaryValue> t = CefDictionaryValue::Create();
              t->SetInt("tabId", tab_id);
              call->Bridge("readinglist.toggleReader", t, [call, reader](BridgeResult res) {
                if (!res.ok) return FailWith(call, "Switching reader view", res);
                call->Reply(ToolResult::Text(reader ? "Back to the web page." : "Now in reader view."));
              });
            });
          },
  });

  // ---- Ambient sounds

  r.Add({
      .name = "ambient_status",
      .title = "Ambient sounds",
      .description = "Veyra's ambient sounds (rain, fireplace, ... mixes): playing, name of the mix, paused_by, "
                     "sleep_timer; and the presets and saved mixes play_ambient can start.",
      .input_schema = R"({"type":"object","properties":{}})",
      .risk = Risk::kRead,
      .group = "other",
      .run =
          [](std::shared_ptr<ToolCall> call) {
            tools::BridgeAll(call, {{"ambient.getState", "{}"}, {"ambient.getLibrary", "{}"}},
                             [call](std::vector<BridgeResult> r) {
                               if (!r[0].ok) return FailWith(call, "Reading ambient sounds", r[0]);
                               Value out = AmbientView(tools::ValueOf(r[0]));
                               const Value lib = tools::ValueOf(r[1]);
                               for (const char* key : {"presets", "mixes"}) {
                                 Value list;
                                 list.type = Value::Type::kArray;
                                 if (const Value* l = tools::Get(lib, key); l && l->type == Value::Type::kArray) {
                                   for (const Value& x : l->array) list.array.push_back(tools::Pick(x, {"id", "name"}));
                                 }
                                 out.object.emplace_back(key, std::move(list));
                               }
                               call->Reply(tools::JsonResult(out));
                             });
          },
      .idempotent = true,
  });

  r.Add({
      .name = "play_ambient",
      .title = "Play ambient sounds",
      .description = "Plays ambient sounds: preset (focus, rainy-night, deep-sleep, cozy-fireplace, thunderstorm, "
                     "summer-night, seaside), or mix_id (a saved mix from ambient_status), or neither (the last mix). "
                     "Optional sleep_minutes stops it later (0 cancels a timer).",
      .input_schema = R"({"type":"object","properties":{
          "preset":{"type":"string","minLength":1,"maxLength":64},
          "mix_id":{"type":"integer","minimum":1},
          "sleep_minutes":{"type":"integer","minimum":0,"maximum":720}}})",
      .risk = Risk::kAct,
      .group = "other",
      .run =
          [](std::shared_ptr<ToolCall> call) {
            CefRefPtr<CefDictionaryValue> a = CefDictionaryValue::Create();
            if (call->Has("preset")) a->SetString("preset", call->String("preset"));
            if (call->Has("mix_id")) a->SetInt("mixId", call->Int("mix_id"));
            call->Bridge("ambient.play", a, [call](BridgeResult res) {
              if (!res.ok) return FailWith(call, "Playing", res);
              if (!call->Has("sleep_minutes")) return call->Reply(tools::JsonResult(AmbientView(tools::ValueOf(res))));
              CefRefPtr<CefDictionaryValue> t = CefDictionaryValue::Create();
              t->SetInt("minutes", call->Int("sleep_minutes"));
              call->Bridge("ambient.setTimer", t, [call](BridgeResult tr) {
                if (!tr.ok) return FailWith(call, "Setting the sleep timer", tr);
                call->Reply(tools::JsonResult(AmbientView(tools::ValueOf(tr))));
              });
            });
          },
  });

  r.Add({
      .name = "pause_ambient",
      .title = "Pause ambient sounds",
      .description = "Pauses Veyra's ambient sounds.",
      .input_schema = R"({"type":"object","properties":{}})",
      .risk = Risk::kAct,
      .group = "other",
      .run =
          [](std::shared_ptr<ToolCall> call) {
            call->Bridge("ambient.pause", CefDictionaryValue::Create(), [call](BridgeResult res) {
              if (!res.ok) return FailWith(call, "Pausing", res);
              call->Reply(tools::JsonResult(AmbientView(tools::ValueOf(res))));
            });
          },
      .idempotent = true,
  });

  // ---- Quick Wheel

  r.Add({
      .name = "quick_wheel_config",
      .title = "Quick Wheel configuration",
      .description = "The Quick Wheel (a ring of actions opened by holding the right mouse button): whether it is on, "
                     "hold time, activation, and each context's actions in ring order (on/off). Change its settings "
                     "with set_setting (keys wheel.*).",
      .input_schema = R"({"type":"object","properties":{}})",
      .risk = Risk::kRead,
      .group = "other",
      .run =
          [](std::shared_ptr<ToolCall> call) {
            call->Bridge("wheel.get", CefDictionaryValue::Create(), [call](BridgeResult res) {
              if (!res.ok) return FailWith(call, "Reading the Quick Wheel", res);
              call->Reply(ToolResult::JsonText(res.json));
            });
          },
      .idempotent = true,
  });

  // ---- Command palette

  r.Add({
      .name = "list_palette_commands",
      .title = "Commands an agent can run",
      .description = "Veyra commands (from the command palette) that run_palette_command can run in the user's "
                     "active window: id and what it does.",
      .input_schema = R"({"type":"object","properties":{}})",
      .risk = Risk::kRead,
      .group = "other",
      .run =
          [](std::shared_ptr<ToolCall> call) {
            CefRefPtr<CefListValue> list = CefListValue::Create();
            size_t i = 0;
            for (const PaletteCommand& c : kPaletteCommands) {
              CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
              d->SetString("id", c.id);
              d->SetString("title", c.title);
              list->SetDictionary(i++, d);
            }
            CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
            out->SetList("commands", list);
            call->Reply(ToolResult::Json(out));
          },
      .idempotent = true,
  });

  std::string ids = "[";
  for (const PaletteCommand& c : kPaletteCommands) ids += std::string(ids.size() > 1 ? "," : "") + "\"" + c.id + "\"";
  ids += "]";
  r.Add({
      .name = "run_palette_command",
      .title = "Run a Veyra command",
      .description = "Runs one command from list_palette_commands in the user's active window (as if picked in "
                     "the command palette). ran: false when it could not act there.",
      .input_schema = std::string(R"({"type":"object","properties":{"id":{"type":"string","enum":)") + ids +
                      R"(}},"required":["id"]})",
      .risk = Risk::kAct,
      .group = "other",
      .run =
          [](std::shared_ptr<ToolCall> call) {
            CefRefPtr<CefDictionaryValue> a = CefDictionaryValue::Create();
            a->SetString("id", call->String("id"));
            call->Bridge("commands.run", a, [call](BridgeResult res) {
              if (!res.ok) return FailWith(call, "Running the command", res);
              call->Reply(ToolResult::JsonText(res.json));
            });
          },
  });
}

VEYRA_AGENT_TOOLS(210, RegisterOtherTools);

}  // namespace
}  // namespace veyra::agent
