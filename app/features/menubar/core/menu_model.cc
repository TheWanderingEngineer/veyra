#include "app/features/menubar/core/menu_model.h"

#include <functional>

namespace veyra::menubar {
namespace {

Item Cmd(std::string title, std::string command, std::string key = {}) {
  return Item{ItemType::kCommand, std::move(title), std::move(command), std::move(key), {}};
}
Item Sel(std::string title, std::string selector, std::string key = {}) {
  return Item{ItemType::kSelector, std::move(title), std::move(selector), std::move(key), {}};
}
Item Sub(std::string title, std::vector<Item> children) {
  return Item{ItemType::kSubmenu, std::move(title), {}, {}, std::move(children)};
}
Item Dyn(std::string section) { return Item{ItemType::kDynamic, {}, std::move(section), {}, {}}; }
Item Sep() { return Item{ItemType::kSeparator, {}, {}, {}, {}}; }

std::vector<Menu> Build() {
  return {
      {"Veyra",
       {Sel("About Veyra", "showAbout:"), Sep(), Cmd("Settings…", "settings.open", "Cmd+,"), Sep(),
        Dyn("app.services"), Sep(), Sel("Hide Veyra", "hide:", "Cmd+H"),
        Sel("Hide Others", "hideOtherApplications:", "Cmd+Alt+H"), Sel("Show All", "unhideAllApplications:"), Sep(),
        Sel("Quit Veyra", "terminate:", "Cmd+Q")}},
      {"File",
       {Cmd("New Tab", "tab.new", "Cmd+T"), Cmd("New Window", "window.new", "Cmd+N"),
        Cmd("New Private Window", "window.newPrivate", "Cmd+Shift+N"),
        Cmd("New Ghost Tab", "tab.newGhost", "Cmd+Alt+N"), Cmd("Open Location…", "location.focus", "Cmd+L"), Sep(),
        Cmd("Close Tab", "tab.close", "Cmd+W"), Cmd("Close Window", "window.close", "Cmd+Shift+W"),
        Cmd("Reopen Closed Tab", "session.reopenClosed", "Cmd+Shift+T"), Sep(),
        Cmd("Save Page As…", "page.saveAs", "Cmd+S"), Dyn("file.share"), Sep(),
        Cmd("Print…", "page.print", "Cmd+P")}},
      {"Edit",
       {Sel("Undo", "undo:", "Cmd+Z"), Sel("Redo", "redo:", "Cmd+Shift+Z"), Sep(), Sel("Cut", "cut:", "Cmd+X"),
        Sel("Copy", "copy:", "Cmd+C"), Sel("Paste", "paste:", "Cmd+V"),
        Sel("Paste and Match Style", "pasteAndMatchStyle:", "Cmd+Alt+Shift+V"), Sel("Delete", "delete:"),
        Sel("Select All", "selectAll:", "Cmd+A"), Sep(),
        Sub("Find", {Cmd("Find…", "page.find", "Cmd+F"), Cmd("Find Next", "page.findNext", "Cmd+G"),
                     Cmd("Find Previous", "page.findPrevious", "Cmd+Shift+G")}),
        Sel("Saved Passwords…", "openPasswords:"), Sep(),
        // AppKit adds its own AutoFill, Writing Tools, Start Dictation and Emoji & Symbols items after these.
        Sub("Speech", {Sel("Start Speaking", "startSpeaking:"), Sel("Stop Speaking", "stopSpeaking:")})}},
      {"View",
       {Cmd("Hide Sidebar", "sidebar.toggle", "Cmd+Shift+E"),
        Cmd("Show Bookmarks Bar", "bookmarksBar.toggle", "Cmd+Shift+B"),
        Cmd("Focus Mode", "window.focusMode", "Cmd+Shift+F"), Sep(), Cmd("Reload Page", "page.reload", "Cmd+R"),
        Cmd("Force Reload Page", "page.hardReload", "Cmd+Shift+R"), Sep(),
        Cmd("Actual Size", "page.zoomReset", "Cmd+0"), Cmd("Zoom In", "page.zoomIn", "Cmd+="),
        Cmd("Zoom Out", "page.zoomOut", "Cmd+-"), Sep(), Cmd("Reader View", "readinglist.reader", "Cmd+Alt+R"),
        Cmd("Translate Page", "translate.page", "Cmd+Shift+Y"), Sep(),
        Cmd("Enter Full Screen", "window.fullscreen", "Ctrl+Cmd+F"), Sep(),
        Cmd("Developer Tools", "devtools.toggle", "Cmd+Alt+I")}},
      {"History",
       {Cmd("Back", "nav.back", "Cmd+["), Cmd("Forward", "nav.forward", "Cmd+]"),
        Cmd("Home", "nav.home", "Cmd+Shift+H"), Sep(), Cmd("Show All History", "history.open", "Cmd+Y"), Sep(),
        Sub("Recently Closed", {Dyn("history.closed")}), Sep(), Dyn("history.recent")}},
      {"Bookmarks",
       {Cmd("Bookmark This Page…", "bookmarks.add", "Cmd+D"),
        Cmd("Show All Bookmarks", "bookmarks.manager", "Cmd+Alt+B"), Sep(),
        Cmd("Add to Reading List", "readinglist.add", "Cmd+Shift+D"),
        Cmd("Show Reading List", "readinglist.show", "Cmd+Shift+L"), Sep(), Dyn("bookmarks.tree")}},
      {"Profiles", {Dyn("profiles.list")}},
      {"Tab",
       {Cmd("Pin Tab", "tab.togglePin"), Cmd("Mute Tab", "tab.toggleMute"), Cmd("Duplicate Tab", "tab.duplicate"),
        Cmd("Rename Tab…", "tab.rename"), Sep(), Cmd("Move Tab to New Window", "tab.moveToNewWindow"),
        Cmd("Add Tab to New Group", "tab.addToNewGroup"), Cmd("Remove Tab from Group", "tab.removeFromGroup"),
        Sep(), Cmd("Sleep Tab", "tab.sleep"), Cmd("Sleep Other Tabs", "tab.sleepOthers"), Sep(),
        Cmd("Close Other Tabs", "tab.closeOthers"), Cmd("Close Tabs Below", "tab.closeBelow"),
        Cmd("Close Duplicate Tabs", "tab.closeDuplicates"), Sep(), Cmd("Search Tabs…", "tab.search", "Cmd+Shift+A")}},
      {"Window",
       {Sel("Minimize", "performMiniaturize:", "Cmd+M"), Sel("Zoom", "performZoom:"), Sep(),
        Cmd("Select Next Tab", "tab.next", "Ctrl+Tab"), Cmd("Select Previous Tab", "tab.previous", "Ctrl+Shift+Tab"),
        Sep(), Dyn("window.tabs"), Sep(), Cmd("Task Manager", "taskmanager.open"),
        Cmd("Downloads", "downloads.open", "Cmd+Shift+J"), Cmd("Extensions", "extensions.manage"), Sep(),
        Sel("Bring All to Front", "arrangeInFront:")}},
      {"Help",
       {Cmd("Keyboard Shortcuts", "palette.shortcuts"), Cmd("Command Palette", "palette.open", "Cmd+Shift+P")}},
  };
}

void Walk(const std::vector<Item>& items, const std::function<void(const Item&)>& fn) {
  for (const Item& item : items) {
    fn(item);
    if (item.type == ItemType::kSubmenu) Walk(item.children, fn);
  }
}

bool StartsWith(std::string_view s, std::string_view prefix) { return s.substr(0, prefix.size()) == prefix; }

}  // namespace

const std::vector<Menu>& MainMenu() {
  static const std::vector<Menu>* const menus = new std::vector<Menu>(Build());
  return *menus;
}

bool OpensWindow(std::string_view command) {
  return command == "tab.new" || command == "window.new" || command == "window.newPrivate";
}

bool IsEnabled(std::string_view c, const State& s) {
  if (OpensWindow(c)) return true;
  if (!s.has_window) return false;
  // The page of the active tab.
  if (c == "nav.back") return s.has_tab && s.can_go_back;
  if (c == "nav.forward") return s.has_tab && s.can_go_forward;
  if (c == "page.zoomIn") return s.has_tab && s.can_zoom_in;
  if (c == "page.zoomOut") return s.has_tab && s.can_zoom_out;
  if (c == "page.zoomReset") return s.has_tab && s.can_zoom_reset;
  if (c == "page.saveAs" || c == "bookmarks.add" || c == "readinglist.reader" || c == "readinglist.add" ||
      c == "translate.page") {
    return s.has_tab && s.web_page;
  }
  if (c == "page.reload" || c == "page.hardReload" || c == "page.print" || c == "page.find" ||
      c == "page.findNext" || c == "page.findPrevious" || c == "devtools.toggle" || c == "nav.home") {
    return s.has_tab;
  }
  // Tabs.
  if (c == "tab.next" || c == "tab.previous" || c == "tab.closeOthers" || c == "tab.sleepOthers") {
    return s.tab_count > 1;
  }
  if (StartsWith(c, "tab.select")) {
    if (c == "tab.selectLast") return s.tab_count > 0;
    const std::string_view n = c.substr(10);
    return n.size() == 1 && n[0] >= '1' && n[0] <= '8' && s.tab_count >= n[0] - '0';
  }
  if (c == "tab.close" || c == "tab.togglePin" || c == "tab.toggleMute" || c == "tab.duplicate" ||
      c == "tab.rename" || c == "tab.moveToNewWindow" || c == "tab.addToNewGroup" || c == "tab.removeFromGroup" ||
      c == "tab.sleep" || c == "tab.closeBelow" || c == "tab.closeDuplicates") {
    return s.tab_count > 0;
  }
  // The recently-closed list holds the normal windows' tabs.
  if (c == "session.reopenClosed") return !s.is_private;
  return true;
}

std::string TitleFor(const Item& item, const State& s) {
  if (item.type != ItemType::kCommand) return item.title;
  if (item.command == "sidebar.toggle") return s.sidebar_visible ? "Hide Sidebar" : "Show Sidebar";
  if (item.command == "window.fullscreen") return s.fullscreen ? "Exit Full Screen" : "Enter Full Screen";
  if (item.command == "bookmarksBar.toggle") return s.bookmarks_bar ? "Hide Bookmarks Bar" : "Show Bookmarks Bar";
  if (item.command == "tab.togglePin") return s.tab_pinned ? "Unpin Tab" : "Pin Tab";
  if (item.command == "tab.toggleMute") return s.tab_muted ? "Unmute Tab" : "Mute Tab";
  if (item.command == "window.focusMode") return s.focus_mode ? "Exit Focus Mode" : "Focus Mode";
  return item.title;
}

std::string DefaultShortcut(std::string_view command) {
  std::string key;
  for (const Menu& menu : MainMenu()) {
    Walk(menu.items, [&](const Item& item) {
      if (item.type == ItemType::kCommand && item.command == command && key.empty()) key = item.key;
    });
  }
  return key;
}

std::vector<const Item*> CommandItems() {
  std::vector<const Item*> out;
  for (const Menu& menu : MainMenu()) {
    Walk(menu.items, [&](const Item& item) {
      if (item.type == ItemType::kCommand) out.push_back(&item);
    });
  }
  return out;
}

std::string MenuTitleForPage(std::string_view title, std::string_view url, size_t max_chars) {
  std::string_view text = title.empty() ? url : title;
  // Count UTF-8 code points; cut at a code point boundary.
  size_t chars = 0;
  size_t cut = text.size();
  for (size_t i = 0; i < text.size(); ++i) {
    if ((static_cast<unsigned char>(text[i]) & 0xC0) == 0x80) continue;  // continuation byte
    if (chars == max_chars) {
      cut = i;
      break;
    }
    ++chars;
  }
  std::string out(text.substr(0, cut));
  // Menus are one line: newlines and tabs become spaces.
  for (char& ch : out) {
    if (ch == '\n' || ch == '\r' || ch == '\t') ch = ' ';
  }
  if (cut < text.size()) out += "\xE2\x80\xA6";  // …
  return out;
}

}  // namespace veyra::menubar
