// Custom keyboard shortcuts and the address bar's commands of a VeyraWindow
// (kept out of veyra_window.cc and veyra_window_commands.cc).
//
// KEY-002: Settings > Keyboard shortcuts edits the profile's custom shortcuts
// (app/services/commands/custom_shortcuts.h) through the shortcuts.* bridge
// commands below; every window rebuilds its command registry when they change
// (live, no restart) and the focused window publishes it for the macOS menu
// bar (app/services/commands/shortcut_table.h). A new key combination is
// recorded here, in the browser process, before any page or Chrome sees it
// (the settings page asks with shortcuts.record and gets the keys back).
//
// OMN-011: the sidebar's address bar lists the registry's commands
// (commands.list) and runs them (commands.run {record: true} also makes them
// recent commands, like the palette), and opens Settings sections
// (commands.openSettings). Page and site actions it offers that had no command
// yet are window commands here: copy the page's link (with or without
// tracking parameters), open the page in a private window, clear the site's
// cookies and data.
//
// Contracts: docs/bridge/commands.md. Covers: KEY-002, KEY-005, OMN-011

#include <algorithm>
#include <set>
#include <string>
#include <vector>

#include "app/core/profile_hub.h"
#include "app/core/veyra_window.h"
#include "app/features/shields/core/tracking_params.h"
#include "app/features/vault/clipboard.h"
#include "app/services/commands/custom_shortcuts.h"
#include "app/services/commands/recent_commands.h"
#include "app/services/commands/shortcut_table.h"
#include "app/services/prefs/prefs.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_command_line.h"
#include "include/cef_parser.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"

#if VEYRA_TEST_HOOKS
#include "app/platform/page_test.h"  // commands.testKey on macOS
#endif

namespace veyra {
namespace {

// A recorder waits this long for keys before it gives up (the page asked and
// then went away without cancelling).
constexpr int kRecordTimeoutMs = 60 * 1000;

std::string ToJson(CefRefPtr<CefDictionaryValue> dict) {
  CefRefPtr<CefValue> value = CefValue::Create();
  value->SetDictionary(dict);
  return CefWriteJSON(value, JSON_WRITER_DEFAULT).ToString();
}

std::string StringArg(CefRefPtr<CefDictionaryValue> args, const char* key, size_t max = 256) {
  if (args->GetType(key) != VTYPE_STRING) return {};
  std::string s = args->GetString(key).ToString();
  return s.size() <= max ? s : std::string();
}

bool IsSettingsSection(const std::string& section) {
  return section.size() <= 40 && std::all_of(section.begin(), section.end(), [](char c) {
           return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
         });
}

// One key for the pages: its key string, display text and aria form.
CefRefPtr<CefDictionaryValue> KeyDict(const commands::Chord& chord, commands::Platform platform) {
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  d->SetString("spec", commands::ChordSpec(chord, platform));
  d->SetString("text", commands::FormatChord(chord, platform));
  d->SetString("aria", commands::AriaChord(chord, platform));
  return d;
}

CefRefPtr<CefListValue> KeyList(const std::vector<commands::Chord>& chords, commands::Platform platform) {
  CefRefPtr<CefListValue> list = CefListValue::Create();
  for (const commands::Chord& c : chords) list->SetDictionary(list->GetSize(), KeyDict(c, platform));
  return list;
}

const char* ProblemName(commands::ChordCheck check) {
  switch (check) {
    case commands::ChordCheck::kOk: return "";
    case commands::ChordCheck::kUnsupportedKey: return "unsupported";
    case commands::ChordCheck::kNeedsModifier: return "needsModifier";
    case commands::ChordCheck::kReserved: return "reserved";
  }
  return "unsupported";
}

class FeatureReply : public CefMessageRouterBrowserSide::Callback {
 public:
  explicit FeatureReply(std::function<void(bool)> done) : done_(std::move(done)) {}
  void Success(const CefString&) override { Finish(true); }
  void Success(const void*, size_t) override { Finish(true); }
  void Failure(int, const CefString&) override { Finish(false); }

 private:
  void Finish(bool ok) {
    if (!done_) return;
    auto done = std::move(done_);
    done_ = nullptr;
    done(ok);
  }
  std::function<void(bool)> done_;
  IMPLEMENT_REFCOUNTING(FeatureReply);
};

#if VEYRA_TEST_HOOKS
// --veyra-commands-test (tests/commands): the clipboard is recorded instead of
// written (test runs never touch the desktop's clipboard), and the sidebar
// may send keys through the real key path (commands.testKey).
struct CommandsTestState {
  bool active = false;
  std::string clipboard;
};
CommandsTestState& CommandsTest() {
  static CommandsTestState state = [] {
    CommandsTestState s;
    s.active = CefCommandLine::GetGlobalCommandLine()->HasSwitch("veyra-commands-test");
    return s;
  }();
  return state;
}
#endif

bool CopyText(const std::string& text) {
#if VEYRA_TEST_HOOKS
  if (CommandsTest().active) {
    CommandsTest().clipboard = text;
    return true;
  }
#endif
  return vault::clipboard::WriteText(text);
}

#if VEYRA_TEST_HOOKS && defined(OS_MAC)
// commands.testKey on macOS: the character page_test_mac.mm posts for a
// Windows key code (lower case; Shift comes with the modifiers), "" for keys
// the test does not use.
std::string MacTestKeyText(int vk) {
  if (vk >= 'A' && vk <= 'Z') return std::string(1, static_cast<char>(vk - 'A' + 'a'));
  if (vk >= '0' && vk <= '9') return std::string(1, static_cast<char>(vk));
  if (vk == commands::vk::kEscape) return "\x1b";
  if (vk == commands::vk::kReturn) return "\n";
  return std::string();
}
#endif

}  // namespace

// ---------------------------------------------------------------------------
// Registry life cycle

// The window whose shortcuts the menu bar's table shows (compared, never
// dereferenced: it may be closed by now).
namespace {
const VeyraWindow* g_shortcuts_window = nullptr;
}  // namespace

void VeyraWindow::OnShortcutsChanged() {
  // The registry is rebuilt at its next use (CommandRegistry), not now: the
  // change may come from code that still holds a pointer into it. The menu
  // bar's table follows in a fresh task: the focused window's, or the one
  // shown so far, or the first window's (before any window had the focus).
  shortcuts_dirty_ = true;
  const auto shows = [](const VeyraWindow* w) {
    return w->family_active_ || g_shortcuts_window == w || g_shortcuts_window == nullptr;
  };
  if (!shows(this)) return;
  CefPostTask(TID_UI, base::BindOnce(
                          [](CefRefPtr<VeyraWindow> self, bool (*shows)(const VeyraWindow*)) {
                            if (!self->closing_ && shows(self.get())) self->PublishShortcuts();
                          },
                          CefRefPtr<VeyraWindow>(this), +shows));
}

void VeyraWindow::OnShortcutsActivation(bool active) {
  if (active) {
    PublishShortcuts();
  } else if (shortcut_recorder_.callback) {
    EndShortcutRecording("{\"cancelled\":true}");
  }
}

void VeyraWindow::PublishShortcuts() {
  if (closing_ || !profile_) return;
  g_shortcuts_window = this;
  commands::PublishShortcuts(CommandRegistry());
}

commands::CustomShortcuts VeyraWindow::CustomShortcutsNow() {
  const commands::Platform platform = commands::CurrentPlatform();
  return commands::CustomShortcuts::Parse(profile_->prefs().GetString(commands::ShortcutsPrefFor(platform)),
                                          platform);
}

// ---------------------------------------------------------------------------
// Page and site actions (OMN-011; window commands in veyra_window_commands.cc)

bool VeyraWindow::CopyPageLink(bool clean) {
  const Tab* tab = ActiveTab();
  if (!tab || tab->url.empty() || tab->url.size() > 8192) return false;
  std::string url = tab->url;
  if (clean) {
    if (url.rfind("http://", 0) != 0 && url.rfind("https://", 0) != 0) return false;
    if (std::optional<std::string> stripped = shields::StripTrackingParams(url)) url = *stripped;
  }
  return CopyText(url);
}

bool VeyraWindow::OpenPageInPrivateWindow() {
  const Tab* tab = ActiveTab();
  if (!tab || is_private_) return false;
  if (tab->url.rfind("http://", 0) != 0 && tab->url.rfind("https://", 0) != 0) return false;
  OpenUrlInPrivateWindow(tab->url);
  return true;
}

bool VeyraWindow::ClearActiveSiteData() {
  const Tab* tab = ActiveTab();
  if (!tab || is_private_ || tab->lazy || !tab->browser) return false;
  if (tab->url.rfind("http://", 0) != 0 && tab->url.rfind("https://", 0) != 0) return false;
  // The privacy feature's own command (Settings > Sites "Delete data"), as this
  // window's sidebar, for the active tab (its browser clears the storage).
  Feature* feature = Features().FindForCommand("privacy.clearSiteData");
  if (!feature) return false;
  BridgeRequest request;
  request.cmd = "privacy.clearSiteData";
  request.args = CefDictionaryValue::Create();
  request.args->SetString("origin", tab->url);
  request.page_host = "ui";
  request.window_id = window_id_;
  request.tab_id = tab->id;
  request.is_private = is_private_;
  const int tab_id = tab->id;
  feature->HandleCommand(request, new FeatureReply([tab_id](bool ok) {
                           LOG(INFO) << "commands: cleared the site data of tab " << tab_id << (ok ? "" : " (failed)");
                         }));
  return true;
}

// ---------------------------------------------------------------------------
// Sidebar: the address bar's commands (OMN-011)

CefRefPtr<CefDictionaryValue> VeyraWindow::CommandListData() {
  const commands::Registry& registry = CommandRegistry();
  const commands::Platform platform = registry.platform();
  CefRefPtr<CefListValue> list = CefListValue::Create();
  for (const commands::Command& c : registry.commands()) {
    CefRefPtr<CefDictionaryValue> item = CefDictionaryValue::Create();
    item->SetString("id", c.spec.id);
    item->SetString("title", c.spec.title);
    item->SetString("category", c.spec.category);
    item->SetString("keywords", c.spec.keywords);
    item->SetList("keys", KeyList(c.chords, platform));
    item->SetBool("palette", c.spec.in_palette);
    list->SetDictionary(list->GetSize(), item);
  }
  CefRefPtr<CefListValue> recent = CefListValue::Create();
  prefs::Prefs& prefs = profile_->prefs();
  if (prefs.IsRegistered(commands::kRecentCommandsPref)) {
    // A named object: a range-for over a temporary's ids() would read a destroyed vector (C++20).
    const commands::RecentCommands recents = commands::RecentCommands::Parse(prefs.GetString(commands::kRecentCommandsPref));
    for (const std::string& id : recents.ids()) {
      if (registry.Find(id)) recent->SetString(recent->GetSize(), id);
    }
  }
  CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
  out->SetString("platform", platform == commands::Platform::kMac ? "mac" : "win");
  out->SetBool("private", is_private_);
  out->SetList("commands", list);
  out->SetList("recent", recent);
  return out;
}

bool VeyraWindow::HandleCommandListBridge(const std::string& cmd, CefRefPtr<CefDictionaryValue> args,
                                          CefRefPtr<Callback> callback) {
  if (cmd == "commands.list") {
    callback->Success(ToJson(CommandListData()));
    return true;
  }
  if (cmd == "commands.openSettings") {
    const std::string section = StringArg(args, "section", 64);
    if (!IsSettingsSection(section)) {
      callback->Failure(400, "expected {section: [a-z0-9-]{0,40}}");
      return true;
    }
    NewTab(section.empty() ? std::string("veyra://settings/") : "veyra://settings/#" + section, /*activate=*/true);
    callback->Success("{\"ok\":true}");
    return true;
  }
#if VEYRA_TEST_HOOKS
  if (CommandsTest().active && cmd == "commands.testState") {
    CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
    out->SetString("clipboard", CommandsTest().clipboard);
    out->SetBool("recording", shortcut_recorder_.callback != nullptr);
    CefRefPtr<CefListValue> table = CefListValue::Create();
    for (const char* id : {"tab.new", "tab.duplicate", "tab.close", "page.find"}) {
      CefRefPtr<CefDictionaryValue> e = CefDictionaryValue::Create();
      e->SetString("id", id);
      e->SetString("text", commands::ShortcutFor(id));
      table->SetDictionary(table->GetSize(), e);
    }
    out->SetList("published", table);
    // Default keys two commands claim (the registry keeps the first): "<key> <kept id> <ignored id>".
    CefRefPtr<CefListValue> clashes = CefListValue::Create();
    const commands::Registry& registry = CommandRegistry();
    for (const commands::Conflict& c : registry.conflicts()) {
      clashes->SetString(clashes->GetSize(),
                         commands::ChordSpec(c.chord, registry.platform()) + " " + c.first + " " + c.second);
    }
    out->SetList("clashes", clashes);
    callback->Success(ToJson(out));
    return true;
  }
  if (CommandsTest().active && cmd == "commands.testKey") {
    // {key: "<key string>", target: "ui" | "tab"}: a key down and up sent to the sidebar's or the active tab's
    // browser (OnPreKeyEvent, the page, OnKeyEvent: the real path).
    const std::string spec = StringArg(args, "key", 64);
    const std::optional<commands::Chord> chord = commands::ParseChord(spec, commands::CurrentPlatform());
    Tab* active = ActiveTab();
    CefRefPtr<CefBrowser> target = StringArg(args, "target") == "tab" ? (active ? active->browser : nullptr)
                                                                       : ui_browser_;
    if (!chord || !target) {
      callback->Failure(400, "expected {key: a key string, target?: ui|tab}");
      return true;
    }
    uint32_t m = 0;
    if (chord->mods & commands::kCtrl) m |= EVENTFLAG_CONTROL_DOWN;
    if (chord->mods & commands::kShift) m |= EVENTFLAG_SHIFT_DOWN;
    if (chord->mods & commands::kAlt) m |= EVENTFLAG_ALT_DOWN;
    if (chord->mods & commands::kMeta) m |= EVENTFLAG_COMMAND_DOWN;
#if defined(OS_MAC)
    // macOS: CefBrowserHost::SendKeyEvent does not reach the key handlers of a windowed browser; the key goes to
    // Veyra's own event queue instead (app/platform/page_test.h, never global input), to the focused browser.
    const CefWindowHandle handle = window_ ? window_->GetWindowHandle() : CefWindowHandle();
    const std::string text = MacTestKeyText(chord->key);
    if (!handle || text.empty()) {
      callback->Failure(400, "no Mac key for this key in the test hook");
      return true;
    }
    platform::ActivateOwnWindowForTest(handle);
    target->GetHost()->SetFocus(true);
    platform::PostKeysToOwnWindow(handle, text, m);
#else
    // Windows: CefBrowserHost::SendKeyEvent.
    CefKeyEvent e;
    e.type = KEYEVENT_RAWKEYDOWN;
    e.windows_key_code = chord->key;
    e.native_key_code = 0;
    e.modifiers = m;
    target->GetHost()->SendKeyEvent(e);
    e.type = KEYEVENT_KEYUP;
    target->GetHost()->SendKeyEvent(e);
#endif
    callback->Success("{\"ok\":true}");
    return true;
  }
#endif
  return false;
}

// ---------------------------------------------------------------------------
// Settings > Keyboard shortcuts (KEY-002)

CefRefPtr<CefDictionaryValue> VeyraWindow::ShortcutCheckData(const std::string& id, const commands::Chord& chord) {
  const commands::Registry& registry = CommandRegistry();
  const commands::Platform platform = registry.platform();
  CefRefPtr<CefDictionaryValue> out = KeyDict(chord, platform);
  const commands::Command* self = registry.Find(id);
  const bool own_default = self && std::find(self->default_chords.begin(), self->default_chords.end(), chord) !=
                                       self->default_chords.end();
  const commands::ChordCheck check = own_default ? commands::ChordCheck::kOk : commands::CheckUserChord(chord, platform);
  out->SetString("problem", ProblemName(check));
  out->SetString("reason", check == commands::ChordCheck::kReserved ? commands::ReservedReason(chord, platform) : "");
  const commands::Command* holder = registry.Match(chord);
  if (holder && holder->spec.id != id && check == commands::ChordCheck::kOk) {
    CefRefPtr<CefDictionaryValue> conflict = CefDictionaryValue::Create();
    conflict->SetString("id", holder->spec.id);
    conflict->SetString("title", holder->spec.title);
    out->SetDictionary("conflict", conflict);
  } else {
    out->SetNull("conflict");
  }
  return out;
}

void VeyraWindow::EndShortcutRecording(const std::string& reply) {
  CefRefPtr<Callback> callback = shortcut_recorder_.callback;
  shortcut_recorder_ = {};
  shortcut_recorder_.generation = ++shortcut_record_generation_;
  commands::SetShortcutRecordingActive(false);
  if (callback) callback->Success(reply);
}

bool VeyraWindow::RecordShortcutKey(CefRefPtr<CefBrowser> browser, const CefKeyEvent& event) {
  if (!shortcut_recorder_.callback || !browser) return false;
  Tab* tab = FindTabById(shortcut_recorder_.tab_id);
  if (!tab || tab->closing || !tab->browser || !tab->browser->IsSame(browser)) return false;
  // The key down decides; its character event never comes (consumed), the key up is harmless.
  if (event.type == KEYEVENT_CHAR) return true;
  if (event.type != KEYEVENT_RAWKEYDOWN) return false;
  const int key = event.windows_key_code;
  const uint32_t m = event.modifiers;
  if (commands::IsModifierKey(key)) return true;  // Waits for the key that comes with them.
  const bool ctrl = (m & EVENTFLAG_CONTROL_DOWN) != 0;
  const bool shift = (m & EVENTFLAG_SHIFT_DOWN) != 0;
  const bool alt = (m & EVENTFLAG_ALT_DOWN) != 0;
  const bool meta = (m & EVENTFLAG_COMMAND_DOWN) != 0;
  const bool plain = !ctrl && !shift && !alt && !meta;
  if (plain && key == commands::vk::kEscape) {
    EndShortcutRecording("{\"cancelled\":true}");
    return true;
  }
  // Tab (and Shift+Tab) leave the recorder like any other control: the focus moves on (KEY-005).
  if (key == commands::vk::kTab && !ctrl && !alt && !meta) {
    EndShortcutRecording("{\"cancelled\":true}");
    return false;
  }
  const commands::Chord chord = commands::ChordFromEvent(key, ctrl, shift, alt, meta);
  CefRefPtr<CefDictionaryValue> out;
  if ((m & EVENTFLAG_ALTGR_DOWN) || !commands::IsBindableKey(key) ||
      commands::ChordSpec(chord, commands::CurrentPlatform()).empty()) {
    // AltGr types characters (never a shortcut); keys without a name (Insert, `, media keys).
    out = CefDictionaryValue::Create();
    out->SetString("spec", "");
    out->SetString("text", "");
    out->SetString("aria", "");
    out->SetString("problem", "unsupported");
    out->SetString("reason", "");
    out->SetNull("conflict");
  } else {
    out = ShortcutCheckData(shortcut_recorder_.command_id, chord);
  }
  EndShortcutRecording(ToJson(out));
  return true;
}

bool VeyraWindow::HandleShortcutsBridge(const std::string& cmd, CefRefPtr<CefDictionaryValue> args, int tab_id,
                                        CefRefPtr<Callback> callback) {
  const commands::Registry& registry = CommandRegistry();
  const commands::Platform platform = registry.platform();
  prefs::Prefs& prefs = profile_->prefs();
  const char* pref = commands::ShortcutsPrefFor(platform);
  const auto save = [&](const commands::CustomShortcuts& custom) {
    const std::string value = custom.Serialize(platform);
    // Every window of the profile (this one too) rebuilds its registry on the change (OnShortcutsChanged): the
    // next key press or bridge call already has the new keys. |registry| stays valid until this call returns.
    return value.size() <= commands::kMaxShortcutsPrefBytes && prefs.Set(pref, value);
  };

  if (cmd == "shortcuts.list") {
    CefRefPtr<CefListValue> list = CefListValue::Create();
    for (const commands::Command& c : registry.commands()) {
      CefRefPtr<CefDictionaryValue> item = CefDictionaryValue::Create();
      item->SetString("id", c.spec.id);
      item->SetString("title", c.spec.title);
      item->SetString("category", c.spec.category);
      item->SetString("keywords", c.spec.keywords);
      item->SetList("keys", KeyList(c.chords, platform));
      item->SetList("defaults", KeyList(c.default_chords, platform));
      item->SetBool("custom", c.custom);
      item->SetBool("palette", c.spec.in_palette);
      list->SetDictionary(list->GetSize(), item);
    }
    CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
    out->SetString("platform", platform == commands::Platform::kMac ? "mac" : "win");
    out->SetList("commands", list);
    callback->Success(ToJson(out));
    return true;
  }

  if (cmd == "shortcuts.check") {
    const std::string id = StringArg(args, "id", 64);
    const std::optional<commands::Chord> chord = commands::ParseChord(StringArg(args, "key", 64), platform);
    if (!registry.Find(id) || !chord) {
      callback->Failure(400, "expected {id: a command, key: a key string}");
      return true;
    }
    callback->Success(ToJson(ShortcutCheckData(id, *chord)));
    return true;
  }

  if (cmd == "shortcuts.set") {
    // {id, keys: [key string], resolve?: "replace" | "swap"}: the command's keys from now on (primary first). A key
    // another command uses fails with 409 unless |resolve| says what happens to that command: "replace" takes the
    // key away from it, "swap" also gives it the keys |id| gives up.
    const std::string id = StringArg(args, "id", 64);
    const commands::Command* self = registry.Find(id);
    const std::string resolve = StringArg(args, "resolve", 16);
    if (!self || args->GetType("keys") != VTYPE_LIST || (!resolve.empty() && resolve != "replace" && resolve != "swap")) {
      callback->Failure(400, "expected {id, keys: string[], resolve?: replace|swap}");
      return true;
    }
    CefRefPtr<CefListValue> keys = args->GetList("keys");
    if (keys->GetSize() > commands::kMaxKeysPerCommand) {
      callback->Failure(400, "too many keys");
      return true;
    }
    std::vector<commands::Chord> chords;
    for (size_t i = 0; i < keys->GetSize(); ++i) {
      const std::optional<commands::Chord> chord =
          keys->GetType(i) == VTYPE_STRING ? commands::ParseChord(keys->GetString(i).ToString(), platform)
                                           : std::nullopt;
      if (!chord) {
        callback->Failure(400, "a key does not parse");
        return true;
      }
      const bool own_default = std::find(self->default_chords.begin(), self->default_chords.end(), *chord) !=
                               self->default_chords.end();
      if (!own_default && commands::CheckUserChord(*chord, platform) != commands::ChordCheck::kOk) {
        callback->Failure(422, "this key combination cannot be a shortcut");
        return true;
      }
      if (std::find(chords.begin(), chords.end(), *chord) == chords.end()) chords.push_back(*chord);
    }
    // Other commands holding one of the keys.
    std::vector<const commands::Command*> others;
    for (const commands::Chord& chord : chords) {
      const commands::Command* holder = registry.Match(chord);
      if (holder && holder != self && std::find(others.begin(), others.end(), holder) == others.end()) {
        others.push_back(holder);
      }
    }
    if (!others.empty() && resolve.empty()) {
      callback->Failure(409, "used by " + others.front()->spec.id);
      return true;
    }
    commands::CustomShortcuts custom = CustomShortcutsNow();
    // The keys |id| gives up (for a swap).
    std::vector<commands::Chord> given_up;
    for (const commands::Chord& c : self->chords) {
      if (std::find(chords.begin(), chords.end(), c) == chords.end()) given_up.push_back(c);
    }
    for (const commands::Command* other : others) {
      std::vector<commands::Chord> keep;
      for (const commands::Chord& c : other->chords) {
        if (std::find(chords.begin(), chords.end(), c) == chords.end()) keep.push_back(c);
      }
      if (resolve == "swap") {
        for (const commands::Chord& c : given_up) {
          const bool fits = std::find(other->default_chords.begin(), other->default_chords.end(), c) !=
                                other->default_chords.end() ||
                            commands::CheckUserChord(c, platform) == commands::ChordCheck::kOk;
          if (fits && keep.size() < commands::kMaxKeysPerCommand &&
              std::find(keep.begin(), keep.end(), c) == keep.end()) {
            keep.push_back(c);
          }
        }
        given_up.clear();  // One command takes them.
      }
      if (keep == other->default_chords) {
        custom.Reset(other->spec.id);
      } else {
        custom.Set(other->spec.id, keep);
      }
    }
    if (chords == self->default_chords) {
      custom.Reset(id);
    } else if (!custom.Set(id, chords)) {
      callback->Failure(400, "too many custom shortcuts");
      return true;
    }
    if (!save(custom)) {
      callback->Failure(500, "could not save");
      return true;
    }
    LOG(INFO) << "shortcuts: " << id << " has " << chords.size() << " key(s) now"
              << (others.empty() ? "" : (" (" + resolve + " with " + others.front()->spec.id + ")"));
    callback->Success("{\"ok\":true}");
    return true;
  }

  if (cmd == "shortcuts.reset") {
    const std::string id = StringArg(args, "id", 64);
    if (!registry.Find(id)) {
      callback->Failure(404, "unknown command");
      return true;
    }
    commands::CustomShortcuts custom = CustomShortcutsNow();
    custom.Reset(id);
    if (!save(custom)) {
      callback->Failure(500, "could not save");
      return true;
    }
    callback->Success("{\"ok\":true}");
    return true;
  }

  if (cmd == "shortcuts.resetAll") {
    if (!save(commands::CustomShortcuts())) {
      callback->Failure(500, "could not save");
      return true;
    }
    callback->Success("{\"ok\":true}");
    return true;
  }

  if (cmd == "shortcuts.record") {
    // Replies once: the next key combination pressed in this tab, or {cancelled: true} (Esc, Tab, another
    // recording, shortcuts.cancel, the time limit).
    const std::string id = StringArg(args, "id", 64);
    if (!registry.Find(id)) {
      callback->Failure(404, "unknown command");
      return true;
    }
    if (shortcut_recorder_.callback) EndShortcutRecording("{\"cancelled\":true}");
    shortcut_recorder_.callback = callback;
    shortcut_recorder_.tab_id = tab_id;
    shortcut_recorder_.command_id = id;
    shortcut_recorder_.generation = ++shortcut_record_generation_;
    commands::SetShortcutRecordingActive(true);
    CefPostDelayedTask(TID_UI,
                       base::BindOnce(
                           [](CefRefPtr<VeyraWindow> self, uint64_t generation) {
                             if (self->shortcut_recorder_.callback &&
                                 self->shortcut_recorder_.generation == generation) {
                               self->EndShortcutRecording("{\"cancelled\":true}");
                             }
                           },
                           CefRefPtr<VeyraWindow>(this), shortcut_recorder_.generation),
                       kRecordTimeoutMs);
    return true;  // Replies later.
  }

  if (cmd == "shortcuts.cancel") {
    if (shortcut_recorder_.callback && shortcut_recorder_.tab_id == tab_id) {
      EndShortcutRecording("{\"cancelled\":true}");
    }
    callback->Success("{\"ok\":true}");
    return true;
  }

  callback->Failure(404, "unknown command");
  return true;
}

}  // namespace veyra
