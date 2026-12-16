// The macOS menu bar (UI-051, OSM-001; docs/bridge/menubar.md). What it holds and its rules: core/menu_model.h.
// Command items run in the most recently active Veyra window (VeyraWindow::RunCommandInActiveWindow), also when a
// palette or another window of Veyra's has the keys; AppKit actions (Edit, Hide, Minimize, Speech; AppKit's own AutoFill,
// Writing Tools, Dictation and Emoji & Symbols items, which it adds to the Edit menu itself)
// go down the responder chain. Items are validated from the key window's state (VeyraWindow::MenuBarState) each
// time a menu opens or a key equivalent is looked up. The dynamic sections (recent pages, recently closed, bookmarks,
// the window's tabs, Share, profiles) are filled when their menu opens, never in the background.
//
// Covers: UI-051, OSM-001

#import <Cocoa/Cocoa.h>

#include "app/features/menubar/menu_bar_mac.h"

#include <set>
#include <string>
#include <vector>

#include "app/core/internal_pages.h"
#include "app/core/profile_hub.h"
#include "app/core/veyra_window.h"
#include "app/features/menubar/core/menu_model.h"
#include "app/services/commands/shortcut_table.h"
#include "include/cef_parser.h"
#include "include/wrapper/cef_helpers.h"

namespace {

using veyra::menubar::Item;
using veyra::menubar::ItemType;
using veyra::menubar::State;

// Items a dynamic section put into a menu (removed and rebuilt the next time the menu opens).
constexpr NSInteger kDynamicTag = 0x5eed;
// The hidden marker item where a dynamic section starts (its representedObject names the section).
constexpr NSInteger kSectionTag = 0x5ec7;

NSString* Ns(const std::string& s) {
  NSString* out = [[NSString alloc] initWithBytes:s.data() length:s.size() encoding:NSUTF8StringEncoding];
  return out ?: @"";
}

// A chord as an NSMenuItem key equivalent and modifier mask; false if AppKit cannot show it.
bool KeyEquivalent(const veyra::commands::Chord& chord, NSString** key, NSEventModifierFlags* mask) {
  namespace vk = veyra::commands::vk;
  const int k = chord.key;
  unichar c = 0;
  if (k >= 'A' && k <= 'Z') c = static_cast<unichar>(k - 'A' + 'a');
  else if (k >= '0' && k <= '9') c = static_cast<unichar>(k);
  else if (k >= vk::kF1 && k <= vk::kF1 + 23) c = static_cast<unichar>(NSF1FunctionKey + (k - vk::kF1));
  else {
    switch (k) {
      case vk::kTab: c = '\t'; break;
      case vk::kReturn: c = '\r'; break;
      case vk::kEscape: c = 0x1b; break;
      case vk::kSpace: c = ' '; break;
      case vk::kBack: c = 0x08; break;
      case vk::kDelete: c = NSDeleteFunctionKey; break;
      case vk::kHome: c = NSHomeFunctionKey; break;
      case vk::kEnd: c = NSEndFunctionKey; break;
      case vk::kPageUp: c = NSPageUpFunctionKey; break;
      case vk::kPageDown: c = NSPageDownFunctionKey; break;
      case vk::kLeft: c = NSLeftArrowFunctionKey; break;
      case vk::kRight: c = NSRightArrowFunctionKey; break;
      case vk::kUp: c = NSUpArrowFunctionKey; break;
      case vk::kDown: c = NSDownArrowFunctionKey; break;
      case vk::kOemPlus: c = '='; break;
      case vk::kOemMinus: c = '-'; break;
      case vk::kOemComma: c = ','; break;
      case vk::kOemPeriod: c = '.'; break;
      case vk::kOem2: c = '/'; break;
      case vk::kOem4: c = '['; break;
      case vk::kOem6: c = ']'; break;
      default: return false;
    }
  }
  *key = [NSString stringWithCharacters:&c length:1];
  NSEventModifierFlags m = 0;
  if (chord.mods & veyra::commands::kMeta) m |= NSEventModifierFlagCommand;
  if (chord.mods & veyra::commands::kCtrl) m |= NSEventModifierFlagControl;
  if (chord.mods & veyra::commands::kAlt) m |= NSEventModifierFlagOption;
  if (chord.mods & veyra::commands::kShift) m |= NSEventModifierFlagShift;
  *mask = m;
  return true;
}

void ApplyKey(NSMenuItem* item, const std::optional<veyra::commands::Chord>& chord) {
  NSString* key = @"";
  NSEventModifierFlags mask = 0;
  if (!chord || !KeyEquivalent(*chord, &key, &mask)) {
    key = @"";
    mask = 0;
  }
  item.keyEquivalent = key;
  item.keyEquivalentModifierMask = mask;
}

CefRefPtr<CefDictionaryValue> ParseDict(const std::string& json) {
  CefRefPtr<CefValue> v = CefParseJSON(json, JSON_PARSER_RFC);
  return v && v->GetType() == VTYPE_DICTIONARY ? v->GetDictionary() : nullptr;
}

std::string Str(CefRefPtr<CefDictionaryValue> d, const char* key) {
  return d && d->GetType(key) == VTYPE_STRING ? d->GetString(key).ToString() : std::string();
}
int64_t Num(CefRefPtr<CefDictionaryValue> d, const char* key) {
  if (!d) return 0;
  if (d->GetType(key) == VTYPE_INT) return d->GetInt(key);
  if (d->GetType(key) == VTYPE_DOUBLE) return static_cast<int64_t>(d->GetDouble(key));
  return 0;
}

}  // namespace

// ---------------------------------------------------------------------------------------------------------------

// The main menu (KEY-002). Command items match their key exactly: AppKit's own lookup can take ⌘T for an earlier item
// on ⇧⌘T (Reopen Closed Tab) when the user gave ⌘T to a later one (Duplicate Tab). No key equivalents while
// Settings > Keyboard shortcuts records a key, so ⌘T, ⌘C and the other keys the menu holds reach the recorder.
@interface VeyraMainMenu : NSMenu
@end

namespace {

constexpr NSEventModifierFlags kKeyMods =
    NSEventModifierFlagCommand | NSEventModifierFlagShift | NSEventModifierFlagOption | NSEventModifierFlagControl;

// The command item (runCommand:) whose key and modifiers are exactly |event|'s; |other_mods| is set when a command
// item has the same key with other modifiers.
NSMenuItem* ExactCommandItem(NSMenu* menu, NSEvent* event, bool* other_mods) {
  NSString* chars = event.charactersIgnoringModifiers.lowercaseString;
  if (chars.length == 0) return nil;
  for (NSMenuItem* item in menu.itemArray) {
    if (item.submenu) {
      if (NSMenuItem* found = ExactCommandItem(item.submenu, event, other_mods)) return found;
      continue;
    }
    if (item.action != @selector(runCommand:) || item.keyEquivalent.length == 0) continue;
    if (![item.keyEquivalent.lowercaseString isEqualToString:chars]) continue;
    NSEventModifierFlags want = item.keyEquivalentModifierMask & kKeyMods;
    if (![item.keyEquivalent isEqualToString:item.keyEquivalent.lowercaseString]) want |= NSEventModifierFlagShift;
    if ((event.modifierFlags & kKeyMods) == want) return item;
    *other_mods = true;
  }
  return nil;
}

}  // namespace

@implementation VeyraMainMenu
- (BOOL)performKeyEquivalent:(NSEvent*)event {
  if (veyra::commands::ShortcutRecordingActive()) return NO;
  if (event.type == NSEventTypeKeyDown) {
    bool other_mods = false;
    if (NSMenuItem* item = ExactCommandItem(self, event, &other_mods)) {
      id target = item.target;
      if ([target respondsToSelector:@selector(validateMenuItem:)] && ![target validateMenuItem:item]) return NO;
      [item.menu performActionForItemAtIndex:[item.menu indexOfItem:item]];
      return YES;
    }
    if (other_mods) return NO;  // Only a command on this key with other modifiers: not this key.
  }
  return [super performKeyEquivalent:event];
}
@end

@interface VeyraMenuController : NSObject <NSMenuDelegate, NSMenuItemValidation>
@property(nonatomic, strong) NSMutableArray<NSMenuItem*>* commandItems;
- (void)runCommand:(id)sender;
- (void)showAbout:(id)sender;
- (void)openPasswords:(id)sender;
- (void)openURLItem:(id)sender;
- (void)reopenClosed:(id)sender;
- (void)selectTabItem:(id)sender;
- (void)openProfile:(id)sender;
- (void)manageProfiles:(id)sender;
- (NSMenuItem*)markerFor:(NSString*)section;
- (void)forgetState;
- (void)fillMenu:(NSMenu*)menu;
- (const State&)state;
@end

@implementation VeyraMenuController {
  State state_;
  std::vector<veyra::VeyraWindow::MenuTab> tabs_;
  NSEvent* stateEvent_;     // the event the cached state was read for
  NSTimeInterval stateAt_;  // and when
  // Per section marker: bumped each time its menu opens; a late reply for an older opening is dropped.
  NSMapTable<NSMenuItem*, NSNumber*>* generations_;
}

- (instancetype)init {
  if ((self = [super init])) {
    _commandItems = [NSMutableArray array];
    generations_ = [NSMapTable weakToStrongObjectsMapTable];
  }
  return self;
}

- (void)forgetState {
  stateEvent_ = nil;
  stateAt_ = 0;
}

// The key window's state, read once per event (a menu validates all of its items in one go).
- (const State&)state {
  NSEvent* now = NSApp.currentEvent;
  const NSTimeInterval t = [NSProcessInfo processInfo].systemUptime;
  if (now != stateEvent_ || t - stateAt_ > 0.25) {
    veyra::VeyraWindow::MenuBarState(&state_, &tabs_);
    stateEvent_ = now;
    stateAt_ = t;
  }
  return state_;
}

- (void)runCommand:(id)sender {
  NSString* command = [sender representedObject];
  if (![command isKindOfClass:[NSString class]]) return;
  const std::string id(command.UTF8String);
  stateEvent_ = nil;  // The command changes the state.
  if (!veyra::VeyraWindow::HasActiveWindow()) {
    if (id == "window.newPrivate") {
      veyra::VeyraWindow::Create({}, 0, /*is_private=*/true);
    } else if (veyra::menubar::OpensWindow(id)) {
      veyra::VeyraWindow::Create();
    }
    return;
  }
  veyra::VeyraWindow::RunCommandInActiveWindow(id);
}

- (void)showAbout:(id)sender {
  [NSApp orderFrontStandardAboutPanelWithOptions:@{
    NSAboutPanelOptionCredits : [[NSAttributedString alloc] initWithString:@"The web, quietly."],
  }];
}

- (void)openPasswords:(id)sender {
  if (!veyra::VeyraWindow::OpenInActiveWindow("veyra://settings/#passwords", /*new_tab=*/true)) {
    veyra::VeyraWindow::Create({"veyra://settings/#passwords"});
  }
}

// History and bookmark items: in the active tab, or a new tab with Command held (as Safari and Chrome do).
- (void)openURLItem:(id)sender {
  NSString* url = [sender representedObject];
  if (![url isKindOfClass:[NSString class]]) return;
  const bool new_tab = (NSApp.currentEvent.modifierFlags & NSEventModifierFlagCommand) != 0;
  if (!veyra::VeyraWindow::OpenInActiveWindow(url.UTF8String, new_tab)) veyra::VeyraWindow::Create({url.UTF8String});
}

- (void)reopenClosed:(id)sender {
  NSNumber* id = [sender representedObject];
  if (![id isKindOfClass:[NSNumber class]]) return;
  CefRefPtr<CefDictionaryValue> args = CefDictionaryValue::Create();
  args->SetInt("id", id.intValue);
  veyra::VeyraWindow::CallFeatureInActiveWindow("session.reopen", args, [](bool, const std::string&) {});
}

- (void)selectTabItem:(id)sender {
  NSNumber* id = [sender representedObject];
  if ([id isKindOfClass:[NSNumber class]]) veyra::VeyraWindow::ActivateTabAnywhere(id.intValue);
}

- (void)openProfile:(id)sender {
  NSNumber* id = [sender representedObject];
  if (![id isKindOfClass:[NSNumber class]]) return;
  // As the profile switcher does: its most recent window, else the profile loads and restores its windows.
  if (veyra::ProfileHub::Get().store().Find(id.longLongValue)) veyra::ProfileHub::Get().OpenProfile(id.longLongValue);
}

- (void)manageProfiles:(id)sender {
  if (!veyra::VeyraWindow::OpenInActiveWindow("veyra://profiles/", /*new_tab=*/true)) {
    veyra::VeyraWindow::Create({"veyra://profiles/"});
  }
}

- (BOOL)validateMenuItem:(NSMenuItem*)item {
  if (item.action != @selector(runCommand:)) return YES;
  NSString* command = item.representedObject;
  if (![command isKindOfClass:[NSString class]]) return NO;
  const State& s = [self state];
  const std::string id(command.UTF8String);
  // Toggles say what they will do.
  if (id == "sidebar.toggle" || id == "window.fullscreen" || id == "bookmarksBar.toggle" ||
      id == "window.focusMode" || id == "tab.togglePin" || id == "tab.toggleMute") {
    Item model;
    model.type = ItemType::kCommand;
    model.command = id;
    item.title = Ns(veyra::menubar::TitleFor(model, s));
  }
  return veyra::menubar::IsEnabled(id, s);
}

// ---- Dynamic sections: the items after a hidden marker, tagged kDynamicTag; data in representedObject.

- (NSMenuItem*)markerFor:(NSString*)section {
  NSMenuItem* marker = [NSMenuItem separatorItem];
  marker.hidden = YES;
  marker.tag = kSectionTag;
  marker.representedObject = section;
  return marker;
}

- (void)setItems:(NSArray<NSMenuItem*>*)items after:(NSMenuItem*)marker {
  NSMenu* menu = marker.menu;
  if (!menu) return;
  NSInteger i = [menu indexOfItem:marker] + 1;
  while (i < menu.numberOfItems && [menu itemAtIndex:i].tag == kDynamicTag) [menu removeItemAtIndex:i];
  for (NSMenuItem* item in items) {
    item.tag = kDynamicTag;
    [menu insertItem:item atIndex:i++];
  }
}

- (NSMenuItem*)item:(NSString*)title action:(SEL)action data:(id)data {
  NSMenuItem* item = [[NSMenuItem alloc] initWithTitle:title action:action keyEquivalent:@""];
  if (action) item.target = self;
  item.representedObject = data;
  item.tag = kDynamicTag;
  return item;
}

- (NSMenuItem*)placeholder:(NSString*)title {
  NSMenuItem* item = [self item:title action:nil data:nil];
  item.enabled = NO;
  return item;
}

- (NSMenuItem*)separator {
  NSMenuItem* sep = [NSMenuItem separatorItem];
  sep.tag = kDynamicTag;
  return sep;
}

// A bookmark (opens) or a folder (a submenu filled when it opens).
- (NSMenuItem*)bookmarkItem:(CefRefPtr<CefDictionaryValue>)node {
  const std::string url = Str(node, "url");
  const std::string title = Str(node, "title");
  if (Str(node, "type") == "folder") {
    NSMenuItem* item = [self item:Ns(veyra::menubar::MenuTitleForPage(title, "Folder")) action:nil data:nil];
    NSMenu* sub = [[NSMenu alloc] initWithTitle:item.title];
    sub.delegate = self;
    [sub addItem:[self markerFor:[NSString stringWithFormat:@"folder:%lld", static_cast<long long>(Num(node, "id"))]]];
    item.submenu = sub;
    return item;
  }
  NSMenuItem* item = [self item:Ns(veyra::menubar::MenuTitleForPage(title, url)) action:@selector(openURLItem:)
                           data:Ns(url)];
  item.toolTip = Ns(url);
  return item;
}

// Asks a feature (as the key window's sidebar would) and fills |marker|'s section from the reply, if the menu is
// still in the same opening. Without a window: |empty| at once.
- (void)ask:(const std::string&)cmd
       args:(CefRefPtr<CefDictionaryValue>)args
     marker:(NSMenuItem*)marker
      empty:(NSArray<NSMenuItem*>*)empty
      build:(NSArray<NSMenuItem*>* (^)(CefRefPtr<CefDictionaryValue> reply))build {
  const int generation = [generations_ objectForKey:marker].intValue;
  __weak VeyraMenuController* weakSelf = self;
  __weak NSMenuItem* weakMarker = marker;
  const bool asked = veyra::VeyraWindow::CallFeatureInActiveWindow(
      cmd, args, [weakSelf, weakMarker, generation, build](bool ok, const std::string& json) {
        VeyraMenuController* me = weakSelf;
        NSMenuItem* m = weakMarker;
        if (!me || !m || [me->generations_ objectForKey:m].intValue != generation) return;
        [me setItems:build(ok ? ParseDict(json) : nullptr) after:m];
      });
  if (!asked) [self setItems:empty after:marker];
}

- (void)fillSection:(NSMenuItem*)marker {
  NSString* section = marker.representedObject;
  if (![section isKindOfClass:[NSString class]]) return;
  const std::string name(section.UTF8String);
  [generations_ setObject:@([generations_ objectForKey:marker].intValue + 1) forKey:marker];
  __weak VeyraMenuController* weakSelf = self;

  if (name == "window.tabs") {
    [self state];
    NSMutableArray<NSMenuItem*>* items = [NSMutableArray array];
    int n = 0;
    for (const auto& t : tabs_) {
      ++n;
      NSMenuItem* item;
      if (n <= 8) {
        // Go to tab 1..8 (tab.select1..8, Cmd+1..8): the command, so the key always means "tab n".
        const std::string id = "tab.select" + std::to_string(n);
        item = [self item:Ns(t.title) action:@selector(runCommand:) data:Ns(id)];
        ApplyKey(item, veyra::menubar::MenuShortcutFor(id));
      } else {
        item = [self item:Ns(t.title) action:@selector(selectTabItem:) data:@(t.id)];
      }
      if (t.active) item.state = NSControlStateValueOn;
      [items addObject:item];
      if (n >= 40) break;  // A very long window: the palette's tab search lists them all.
    }
    [self setItems:items after:marker];
  } else if (name == "file.share") {
    NSMenuItem* share = nil;
    const State& s = [self state];
    std::string url;
    for (const auto& t : tabs_) {
      if (t.active) url = t.url;
    }
    if (@available(macOS 13.0, *)) {
      NSURL* page = s.has_tab && s.web_page && !url.empty() ? [NSURL URLWithString:Ns(url)] : nil;
      if (page) share = [[NSSharingServicePicker alloc] initWithItems:@[ page ]].standardShareMenuItem;
    }
    if (!share) {
      share = [[NSMenuItem alloc] initWithTitle:@"Share" action:nil keyEquivalent:@""];
      share.enabled = NO;
    }
    [self setItems:@[ share ] after:marker];
  } else if (name == "profiles.list") {
    const State& s = [self state];
    NSMutableArray<NSMenuItem*>* items = [NSMutableArray array];
    for (const veyra::profiles::Profile& p : veyra::ProfileHub::Get().store().profiles()) {
      NSMenuItem* item = [self item:Ns(p.name) action:@selector(openProfile:) data:@(p.id)];
      if (s.has_window && p.id == s.profile_id) item.state = NSControlStateValueOn;
      [items addObject:item];
    }
    [items addObject:[self separator]];
    [items addObject:[self item:@"Manage Profiles…" action:@selector(manageProfiles:) data:nil]];
    [self setItems:items after:marker];
  } else if (name == "history.recent") {
    CefRefPtr<CefDictionaryValue> args = CefDictionaryValue::Create();
    args->SetInt("limit", 40);
    [self ask:"history.search" args:args marker:marker empty:@[] build:^(CefRefPtr<CefDictionaryValue> d) {
      VeyraMenuController* me = weakSelf;
      NSMutableArray<NSMenuItem*>* items = [NSMutableArray array];
      CefRefPtr<CefListValue> list = d && d->GetType("items") == VTYPE_LIST ? d->GetList("items") : nullptr;
      std::set<std::string> seen;
      for (size_t i = 0; me && list && i < list->GetSize() && items.count < 15; ++i) {
        CefRefPtr<CefDictionaryValue> v = list->GetDictionary(i);
        const std::string url = Str(v, "url");
        if (url.empty() || url.rfind("veyra://", 0) == 0 || !seen.insert(url).second) continue;
        NSMenuItem* item = [me item:Ns(veyra::menubar::MenuTitleForPage(Str(v, "title"), url))
                             action:@selector(openURLItem:)
                               data:Ns(url)];
        item.toolTip = Ns(url);
        [items addObject:item];
      }
      return items;
    }];
  } else if (name == "history.closed") {
    CefRefPtr<CefDictionaryValue> args = CefDictionaryValue::Create();
    args->SetInt("limit", 15);
    [self ask:"session.recentlyClosed"
         args:args
       marker:marker
        empty:@[ [self placeholder:@"No Recently Closed Tabs"] ]
        build:^(CefRefPtr<CefDictionaryValue> d) {
          VeyraMenuController* me = weakSelf;
          NSMutableArray<NSMenuItem*>* items = [NSMutableArray array];
          CefRefPtr<CefListValue> list = d && d->GetType("items") == VTYPE_LIST ? d->GetList("items") : nullptr;
          for (size_t i = 0; me && list && i < list->GetSize(); ++i) {
            CefRefPtr<CefDictionaryValue> v = list->GetDictionary(i);
            const int64_t id = Num(v, "id");
            if (id <= 0) continue;
            const std::string title = Str(v, "kind") == "window"
                                          ? "Window (" + std::to_string(Num(v, "tabs")) + " tabs)"
                                          : veyra::menubar::MenuTitleForPage(Str(v, "title"), Str(v, "url"));
            [items addObject:[me item:Ns(title) action:@selector(reopenClosed:) data:@(id)]];
          }
          if (me && !items.count) [items addObject:[me placeholder:@"No Recently Closed Tabs"]];
          return items;
        }];
  } else if (name == "bookmarks.tree") {
    CefRefPtr<CefDictionaryValue> args = CefDictionaryValue::Create();
    args->SetInt("depth", 1);
    [self ask:"bookmarks.tree" args:args marker:marker empty:@[] build:^(CefRefPtr<CefDictionaryValue> d) {
      VeyraMenuController* me = weakSelf;
      NSMutableArray<NSMenuItem*>* items = [NSMutableArray array];
      CefRefPtr<CefListValue> roots = d && d->GetType("roots") == VTYPE_LIST ? d->GetList("roots") : nullptr;
      // The bookmarks bar's contents inline; the other roots as submenus when they hold anything.
      for (size_t i = 0; me && roots && i < roots->GetSize(); ++i) {
        CefRefPtr<CefDictionaryValue> r = roots->GetDictionary(i);
        if (Str(r, "root") != "bar" || r->GetType("children") != VTYPE_LIST) continue;
        CefRefPtr<CefListValue> kids = r->GetList("children");
        for (size_t j = 0; j < kids->GetSize() && items.count < 200; ++j) {
          [items addObject:[me bookmarkItem:kids->GetDictionary(j)]];
        }
      }
      bool sep = false;
      for (size_t i = 0; me && roots && i < roots->GetSize(); ++i) {
        CefRefPtr<CefDictionaryValue> r = roots->GetDictionary(i);
        if (Str(r, "root") == "bar" || Num(r, "childCount") <= 0) continue;
        if (!sep && items.count) [items addObject:[me separator]];
        sep = true;
        [items addObject:[me bookmarkItem:r]];
      }
      if (me && !items.count) [items addObject:[me placeholder:@"No Bookmarks"]];
      return items;
    }];
  } else if ([section hasPrefix:@"folder:"]) {
    CefRefPtr<CefDictionaryValue> args = CefDictionaryValue::Create();
    args->SetInt("id", [[section substringFromIndex:7] intValue]);
    [self ask:"bookmarks.children" args:args marker:marker empty:@[] build:^(CefRefPtr<CefDictionaryValue> d) {
      VeyraMenuController* me = weakSelf;
      NSMutableArray<NSMenuItem*>* items = [NSMutableArray array];
      CefRefPtr<CefListValue> list = d && d->GetType("items") == VTYPE_LIST ? d->GetList("items") : nullptr;
      for (size_t i = 0; me && list && i < list->GetSize() && items.count < 200; ++i) {
        [items addObject:[me bookmarkItem:list->GetDictionary(i)]];
      }
      if (me && !items.count) [items addObject:[me placeholder:@"(Empty)"]];
      return items;
    }];
  }
}

- (void)fillMenu:(NSMenu*)menu {
  stateEvent_ = nil;
  for (NSMenuItem* item in [menu.itemArray copy]) {
    if (item.tag == kSectionTag) [self fillSection:item];
  }
}

// NSMenuDelegate: a menu with dynamic sections is about to show (AppKit does not call this for key equivalent
// lookups, so typing never reads history or bookmarks).
- (void)menuWillOpen:(NSMenu*)menu {
  [self fillMenu:menu];
}

@end

// ---------------------------------------------------------------------------------------------------------------

namespace veyra::menubar {
namespace {

VeyraMenuController* g_controller = nil;

void AddItems(NSMenu* menu, const std::vector<Item>& items, bool* has_sections);

NSMenuItem* MakeItem(const Item& item, bool* has_sections) {
  switch (item.type) {
    case ItemType::kSeparator:
      return [NSMenuItem separatorItem];
    case ItemType::kDynamic: {
      *has_sections = true;
      if (item.command == "app.services") {
        NSMenu* services = [[NSMenu alloc] initWithTitle:@"Services"];
        NSMenuItem* holder = [[NSMenuItem alloc] initWithTitle:@"Services" action:nil keyEquivalent:@""];
        holder.submenu = services;
        NSApp.servicesMenu = services;
        return holder;
      }
      return [g_controller markerFor:Ns(item.command)];
    }
    case ItemType::kSubmenu: {
      NSMenuItem* holder = [[NSMenuItem alloc] initWithTitle:Ns(item.title) action:nil keyEquivalent:@""];
      NSMenu* sub = [[NSMenu alloc] initWithTitle:Ns(item.title)];
      bool sections = false;
      AddItems(sub, item.children, &sections);
      if (sections) sub.delegate = g_controller;
      holder.submenu = sub;
      return holder;
    }
    case ItemType::kSelector: {
      const SEL action = NSSelectorFromString(Ns(item.command));
      NSMenuItem* out = [[NSMenuItem alloc] initWithTitle:Ns(item.title) action:action keyEquivalent:@""];
      // Veyra's own actions go to the controller; standard ones down the responder chain.
      if ([g_controller respondsToSelector:action]) out.target = g_controller;
      if (!item.key.empty()) ApplyKey(out, commands::ParseChord(item.key, commands::Platform::kMac));
      return out;
    }
    case ItemType::kCommand: {
      NSMenuItem* out = [[NSMenuItem alloc] initWithTitle:Ns(item.title) action:@selector(runCommand:) keyEquivalent:@""];
      out.target = g_controller;
      out.representedObject = Ns(item.command);
      ApplyKey(out, MenuShortcutFor(item.command));
      [g_controller.commandItems addObject:out];
      return out;
    }
  }
  return [NSMenuItem separatorItem];
}

void AddItems(NSMenu* menu, const std::vector<Item>& items, bool* has_sections) {
  for (const Item& item : items) [menu addItem:MakeItem(item, has_sections)];
}

}  // namespace

std::optional<commands::Chord> MenuShortcutFor(std::string_view command_id) {
  // KEY-002: the keys in effect (the user's own included), from the table the windows publish
  // (app/services/commands/shortcut_table.h); RefreshKeyEquivalents runs when it changes. A command without keys
  // there has none here either. Before the first window published, and for items that are no command: the defaults.
  if (commands::IsPublishedCommand(command_id)) {
    const std::vector<commands::Chord> keys = commands::ShortcutsFor(command_id);
    return keys.empty() ? std::nullopt : std::optional<commands::Chord>(keys.front());
  }
  std::string key = DefaultShortcut(command_id);
  if (key.empty() && command_id.rfind("tab.select", 0) == 0) {
    // Go to tab 1..8 and the last tab: Cmd+1..Cmd+9 (registry: Mod+n).
    const std::string_view n = command_id.substr(10);
    if (n.size() == 1 && n[0] >= '1' && n[0] <= '8') key = "Cmd+" + std::string(n);
    if (n == "Last") key = "Cmd+9";
  }
  if (key.empty()) return std::nullopt;
  return commands::ParseChord(key, commands::Platform::kMac);
}

void ForgetState() { [g_controller forgetState]; }

void RefreshKeyEquivalents() {
  for (NSMenuItem* item in g_controller.commandItems) {
    NSString* id = item.representedObject;
    if ([id isKindOfClass:[NSString class]]) ApplyKey(item, MenuShortcutFor(id.UTF8String));
  }
}

void InstallMainMenu() {
  CEF_REQUIRE_UI_THREAD();
  if (!g_controller) g_controller = [[VeyraMenuController alloc] init];
  [g_controller.commandItems removeAllObjects];
  // KEY-002: the items follow the shortcuts in effect (observers run on the UI thread, the main thread here).
  static const int observer = veyra::commands::AddShortcutsObserver([] { RefreshKeyEquivalents(); });
  (void)observer;
  NSMenu* bar = [[VeyraMainMenu alloc] initWithTitle:@"MainMenu"];
  for (const Menu& m : MainMenu()) {
    NSMenuItem* holder = [bar addItemWithTitle:Ns(m.title) action:nil keyEquivalent:@""];
    NSMenu* menu = [[NSMenu alloc] initWithTitle:Ns(m.title)];
    bool sections = false;
    AddItems(menu, m.items, &sections);
    if (sections) menu.delegate = g_controller;
    holder.submenu = menu;
    if (m.title == "Window") NSApp.windowsMenu = menu;  // AppKit lists the open windows at its end.
    if (m.title == "Help") NSApp.helpMenu = menu;
  }
  NSApp.mainMenu = bar;
}

}  // namespace veyra::menubar
