// Test builds only (VEYRA_TEST_HOOKS): the menu bar's test hook, "menubar.test" (tests/mac/menubar_e2e_mac.sh,
// docs/bridge/menubar.md). It reads and uses NSApp.mainMenu as AppKit would, inside Veyra: no AppleScript, no
// system-wide input. Key presses are NSEvents posted to Veyra's own queue.
//
//   {action:"dump", path?:["History"]}  every item of the menus (or of one menu): title, command or selector, key
//                                       (as the palette shows it), enabled after validation, state, submenu
//   {action:"open", path:[...]}         the menu's menuWillOpen: (fills its dynamic sections; read them with dump)
//   {action:"invoke", path:[..., title]} validates, then performActionForItemAtIndex: (as a click would)
//   {action:"key", key:"t", mods:["cmd","shift"]}  a key press: posted to Veyra's own queue when Veyra is the active
//                                       app with a key window; otherwise (a test Mac whose screen is asleep or
//                                       locked cannot activate apps) handed to the front Veyra window as AppKit
//                                       would: the window's performKeyEquivalent:, then the main menu's
//   {action:"keys"}                     {menu: {id: "⌘T"}, registry: {id: ["⌘T", ...]}} for every command item
//
// Covers: UI-051, OSM-001

#include "veyra_build_config.h"

#if VEYRA_TEST_HOOKS

#import <Cocoa/Cocoa.h>

#include <string>
#include <vector>

#include "app/core/veyra_window.h"
#include "app/features/feature.h"
#include "app/features/menubar/menu_bar_mac.h"
#include "include/base/cef_callback.h"
#include "include/cef_parser.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_message_router.h"

namespace veyra::menubar {
namespace {

NSString* Ns(const std::string& s) { return [NSString stringWithUTF8String:s.c_str()] ?: @""; }
std::string Std(NSString* s) { return s ? std::string(s.UTF8String) : std::string(); }

std::vector<std::string> Strings(CefRefPtr<CefDictionaryValue> args, const char* key) {
  std::vector<std::string> out;
  if (args->GetType(key) != VTYPE_LIST) return out;
  CefRefPtr<CefListValue> l = args->GetList(key);
  for (size_t i = 0; i < l->GetSize(); ++i) out.push_back(l->GetString(i).ToString());
  return out;
}

// The menu at |path| (titles from the menu bar down), nil if none.
NSMenu* MenuAt(const std::vector<std::string>& path, size_t count) {
  NSMenu* menu = NSApp.mainMenu;
  for (size_t i = 0; i < count && menu; ++i) {
    NSMenuItem* item = [menu itemWithTitle:Ns(path[i])];
    menu = item.submenu;
  }
  return menu;
}

std::string Selector(NSMenuItem* item) { return item.action ? Std(NSStringFromSelector(item.action)) : ""; }

CefRefPtr<CefListValue> Dump(NSMenu* menu, int depth) {
  ForgetState();  // a new look, as a new event would be
  [menu update];  // validation, as when the menu opens
  CefRefPtr<CefListValue> out = CefListValue::Create();
  for (NSMenuItem* item in menu.itemArray) {
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    if (item.isSeparatorItem) {
      if (item.hidden) continue;  // a section marker
      d->SetString("type", "separator");
    } else {
      d->SetString("title", Std(item.title));
      d->SetString("selector", Selector(item));
      if ([item.representedObject isKindOfClass:[NSString class]]) d->SetString("data", Std(item.representedObject));
      if ([item.representedObject isKindOfClass:[NSNumber class]]) {
        d->SetDouble("data", [item.representedObject doubleValue]);
      }
      d->SetBool("enabled", item.enabled);
      d->SetBool("hidden", item.hidden);
      d->SetBool("alternate", item.alternate);
      d->SetBool("checked", item.state == NSControlStateValueOn);
      d->SetBool("dynamic", item.tag == 0x5eed);
      d->SetString("keyEquivalent", Std(item.keyEquivalent));
      d->SetInt("keyMask", static_cast<int>(item.keyEquivalentModifierMask));
      if (item.action == NSSelectorFromString(@"runCommand:")) {
        const std::string id = Std(item.representedObject);
        d->SetString("command", id);
        std::optional<commands::Chord> chord = MenuShortcutFor(id);
        d->SetString("key", chord ? commands::FormatChord(*chord, commands::Platform::kMac) : "");
      }
      if (item.submenu) {
        d->SetString("submenuTitle", Std(item.submenu.title));
        if (depth < 3) d->SetList("items", Dump(item.submenu, depth + 1));
      }
    }
    out->SetDictionary(out->GetSize(), d);
  }
  return out;
}

void CommandKeys(NSMenu* menu, CefRefPtr<CefDictionaryValue> out) {
  for (NSMenuItem* item in menu.itemArray) {
    if (item.submenu) CommandKeys(item.submenu, out);
    if (item.action != NSSelectorFromString(@"runCommand:")) continue;
    const std::string id = Std(item.representedObject);
    std::optional<commands::Chord> chord = MenuShortcutFor(id);
    out->SetString(id, chord ? commands::FormatChord(*chord, commands::Platform::kMac) : "");
  }
}

struct KeyCode {
  const char* name;
  unsigned short code;
  const char* chars;
};
constexpr KeyCode kKeys[] = {
    {"a", 0, "a"},   {"s", 1, "s"},   {"d", 2, "d"},   {"f", 3, "f"},   {"h", 4, "h"},   {"g", 5, "g"},
    {"z", 6, "z"},   {"x", 7, "x"},   {"c", 8, "c"},   {"v", 9, "v"},   {"b", 11, "b"},  {"q", 12, "q"},
    {"w", 13, "w"},  {"e", 14, "e"},  {"r", 15, "r"},  {"y", 16, "y"},  {"t", 17, "t"},  {"1", 18, "1"},
    {"2", 19, "2"},  {"3", 20, "3"},  {"4", 21, "4"},  {"6", 22, "6"},  {"5", 23, "5"},  {"=", 24, "="},
    {"9", 25, "9"},  {"7", 26, "7"},  {"-", 27, "-"},  {"8", 28, "8"},  {"0", 29, "0"},  {"]", 30, "]"},
    {"o", 31, "o"},  {"u", 32, "u"},  {"[", 33, "["},  {"i", 34, "i"},  {"p", 35, "p"},  {"l", 37, "l"},
    {"j", 38, "j"},  {"k", 40, "k"},  {",", 43, ","},  {"n", 45, "n"},  {"m", 46, "m"},  {"tab", 48, "\t"},
    {"esc", 53, "\x1b"},
};

// Returns "", or how the key went: "posted" (the real path) or "dispatched".
std::string PostKey(const std::string& name, const std::vector<std::string>& mods) {
  const KeyCode* key = nullptr;
  for (const KeyCode& k : kKeys) {
    if (name == k.name) key = &k;
  }
  NSWindow* w = NSApp.keyWindow;
  const bool real = NSApp.isActive && w;
  if (!w) {
    for (NSWindow* o in NSApp.orderedWindows) {  // front to back: the palette when it is open
      if (o.visible && o.canBecomeKeyWindow) {
        w = o;
        break;
      }
    }
  }
  if (!key || !w) return "";
  NSEventModifierFlags flags = 0;
  for (const std::string& m : mods) {
    if (m == "cmd") flags |= NSEventModifierFlagCommand;
    if (m == "shift") flags |= NSEventModifierFlagShift;
    if (m == "alt") flags |= NSEventModifierFlagOption;
    if (m == "ctrl") flags |= NSEventModifierFlagControl;
  }
  NSString* plain = Ns(key->chars);
  NSString* chars = (flags & NSEventModifierFlagShift) ? plain.uppercaseString : plain;
  for (NSEventType type : {NSEventTypeKeyDown, NSEventTypeKeyUp}) {
    NSEvent* e = [NSEvent keyEventWithType:type
                                  location:NSZeroPoint
                             modifierFlags:flags
                                 timestamp:[NSProcessInfo processInfo].systemUptime
                              windowNumber:w.windowNumber
                                   context:nil
                                characters:chars
               charactersIgnoringModifiers:plain
                                 isARepeat:NO
                                   keyCode:key->code];
    if (!e) return "";
    if (real) {
      [NSApp postEvent:e atStart:NO];
    } else if (type == NSEventTypeKeyDown && (flags & NSEventModifierFlagCommand)) {
      // NSApplication's order for a Command key: the key window (Chromium takes its own shortcuts there and hands the
      // rest back to the main menu), then the main menu.
      if (![w performKeyEquivalent:e]) [NSApp.mainMenu performKeyEquivalent:e];
    } else {
      [w sendEvent:e];
    }
  }
  return real ? "posted" : "dispatched";
}

// palette.list's reply, for the registry's keys.
class ListCallback : public CefMessageRouterBrowserSide::Callback {
 public:
  using Done = std::function<void(CefRefPtr<CefDictionaryValue>)>;
  explicit ListCallback(Done done) : done_(std::move(done)) {}
  ~ListCallback() override {
    if (done_) done_(nullptr);
  }
  void Success(const CefString& response) override { Deliver(response.ToString()); }
  void Success(const void* data, size_t size) override {
    Deliver(std::string(static_cast<const char*>(data), size));
  }
  void Failure(int, const CefString&) override { Deliver(""); }

 private:
  void Deliver(const std::string& json) {
    if (!done_) return;
    Done done = std::move(done_);
    done_ = nullptr;
    CefRefPtr<CefValue> v = json.empty() ? nullptr : CefParseJSON(json, JSON_PARSER_RFC);
    CefRefPtr<CefDictionaryValue> d = v && v->GetType() == VTYPE_DICTIONARY ? v->GetDictionary() : nullptr;
    CefPostTask(TID_UI, base::BindOnce([](Done f, CefRefPtr<CefDictionaryValue> r) { f(r); }, std::move(done), d));
  }
  Done done_;
  IMPLEMENT_REFCOUNTING(ListCallback);
};

class MenuBarTestFeature : public Feature {
 public:
  std::string_view name() const override { return "menubar"; }

  void HandleCommand(const BridgeRequest& request, BridgeCallback callback) override {
    if (request.cmd != "menubar.test") return ReplyError(callback, 404, "unknown command");
    CefRefPtr<CefDictionaryValue> args = request.args;
    const std::string action = args->GetType("action") == VTYPE_STRING ? args->GetString("action").ToString() : "";
    const std::vector<std::string> path = Strings(args, "path");
    CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
    if (action == "dump") {
      NSMenu* menu = MenuAt(path, path.size());
      if (!menu) return ReplyError(callback, 404, "no such menu");
      if (path.empty()) {
        CefRefPtr<CefListValue> menus = CefListValue::Create();
        for (NSMenuItem* top in menu.itemArray) {
          CefRefPtr<CefDictionaryValue> m = CefDictionaryValue::Create();
          m->SetString("title", Std(top.title));
          if (top.submenu) m->SetList("items", Dump(top.submenu, 1));
          menus->SetDictionary(menus->GetSize(), m);
        }
        out->SetList("menus", menus);
        out->SetBool("servicesMenu", NSApp.servicesMenu != nil);
        out->SetString("windowsMenu", Std(NSApp.windowsMenu.title));
        out->SetString("helpMenu", Std(NSApp.helpMenu.title));
      } else {
        out->SetList("items", Dump(menu, 1));
      }
      return ReplyDictionary(callback, out);
    }
    if (action == "open") {
      NSMenu* menu = MenuAt(path, path.size());
      if (!menu) return ReplyError(callback, 404, "no such menu");
      if ([menu.delegate respondsToSelector:@selector(menuWillOpen:)]) [menu.delegate menuWillOpen:menu];
      out->SetBool("delegate", menu.delegate != nil);
      return ReplyDictionary(callback, out);
    }
    if (action == "invoke") {
      if (path.size() < 2) return ReplyError(callback, 400, "path needs a menu and an item");
      NSMenu* menu = MenuAt(path, path.size() - 1);
      if (!menu) return ReplyError(callback, 404, "no such menu");
      [menu update];
      const NSInteger i = [menu indexOfItemWithTitle:Ns(path.back())];
      if (i < 0) return ReplyError(callback, 404, "no such item");
      NSMenuItem* item = [menu itemAtIndex:i];
      out->SetBool("enabled", item.enabled);
      if (item.enabled) [menu performActionForItemAtIndex:i];
      return ReplyDictionary(callback, out);
    }
    if (action == "key") {
      const std::string key = args->GetType("key") == VTYPE_STRING ? args->GetString("key").ToString() : "";
      const std::string how = PostKey(key, Strings(args, "mods"));
      if (how.empty()) return ReplyError(callback, 400, "unknown key or no window");
      out->SetString("how", how);
      out->SetString("keyWindow", Std(NSStringFromClass([NSApp.keyWindow ?: NSApp.orderedWindows.firstObject class])));
      return ReplyDictionary(callback, out);
    }
    if (action == "keys") {
      CefRefPtr<CefDictionaryValue> menu = CefDictionaryValue::Create();
      CommandKeys(NSApp.mainMenu, menu);
      VeyraWindow::HandlePaletteQuery(
          request.window_id, "palette.list", CefDictionaryValue::Create(),
          new ListCallback([callback, menu](CefRefPtr<CefDictionaryValue> list) {
            CefRefPtr<CefDictionaryValue> registry = CefDictionaryValue::Create();
            CefRefPtr<CefListValue> commands =
                list && list->GetType("commands") == VTYPE_LIST ? list->GetList("commands") : nullptr;
            for (size_t i = 0; commands && i < commands->GetSize(); ++i) {
              CefRefPtr<CefDictionaryValue> c = commands->GetDictionary(i);
              registry->SetList(c->GetString("id"), c->GetList("keys")->Copy());
            }
            CefRefPtr<CefDictionaryValue> reply = CefDictionaryValue::Create();
            reply->SetDictionary("menu", menu);
            reply->SetDictionary("registry", registry);
            ReplyDictionary(callback, reply);
          }));
      return;
    }
    ReplyError(callback, 400, "unknown action");
  }
};

VEYRA_REGISTER_FEATURE(MenuBarTestFeature);

}  // namespace
}  // namespace veyra::menubar

#endif  // VEYRA_TEST_HOOKS
