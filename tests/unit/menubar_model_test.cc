// Covers: UI-051, OSM-001 (the macOS menu bar): what the bar holds, its default shortcuts, which items are enabled in
// a window state, toggle titles and page titles in menus.

#include <set>
#include <string>

#include "app/features/menubar/core/menu_model.h"
#include "app/services/commands/shortcut.h"
#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::menubar {
namespace {

const Item* FindCommand(std::string_view id) {
  for (const Item* item : CommandItems()) {
    if (item->command == id) return item;
  }
  return nullptr;
}

TEST(MenuBar, MenusInOrder) {
  std::vector<std::string> titles;
  for (const Menu& m : MainMenu()) titles.push_back(m.title);
  EXPECT_EQ(titles, (std::vector<std::string>{"Veyra", "File", "Edit", "View", "History", "Bookmarks", "Profiles",
                                              "Tab", "Window", "Help"}));
}

TEST(MenuBar, RequiredItemsAndKeys) {
  // The brief's list (UI-051): command and expected macOS shortcut.
  const std::pair<const char*, const char*> expected[] = {
      {"settings.open", "Cmd+,"},          {"tab.new", "Cmd+T"},
      {"window.new", "Cmd+N"},             {"window.newPrivate", "Cmd+Shift+N"},
      {"location.focus", "Cmd+L"},         {"tab.close", "Cmd+W"},
      {"window.close", "Cmd+Shift+W"},     {"session.reopenClosed", "Cmd+Shift+T"},
      {"page.saveAs", "Cmd+S"},            {"page.print", "Cmd+P"},
      {"page.find", "Cmd+F"},              {"page.findNext", "Cmd+G"},
      {"page.findPrevious", "Cmd+Shift+G"}, {"sidebar.toggle", "Cmd+Shift+E"},
      {"page.reload", "Cmd+R"},            {"page.hardReload", "Cmd+Shift+R"},
      {"page.zoomReset", "Cmd+0"},         {"page.zoomIn", "Cmd+="},
      {"page.zoomOut", "Cmd+-"},           {"readinglist.reader", "Cmd+Alt+R"},
      {"window.fullscreen", "Ctrl+Cmd+F"}, {"devtools.toggle", "Cmd+Alt+I"},
      {"nav.back", "Cmd+["},               {"nav.forward", "Cmd+]"},
      {"nav.home", "Cmd+Shift+H"},         {"history.open", "Cmd+Y"},
      {"bookmarks.add", "Cmd+D"},          {"bookmarks.manager", "Cmd+Alt+B"},
      {"taskmanager.open", ""},
  };
  for (const auto& [id, key] : expected) {
    const Item* item = FindCommand(id);
    ASSERT_NE(item, nullptr) << id;
    EXPECT_EQ(item->key, key) << id;
    EXPECT_EQ(DefaultShortcut(id), key) << id;
  }
  EXPECT_EQ(DefaultShortcut("no.such"), "");
}

TEST(MenuBar, EveryKeyParsesAndNoKeyIsUsedTwice) {
  std::set<std::string> seen;
  auto check = [&](const Item& item) {
    if (item.key.empty()) return;
    const std::optional<commands::Chord> chord = commands::ParseChord(item.key, commands::Platform::kMac);
    ASSERT_TRUE(chord.has_value()) << item.key;
    const std::string text = commands::FormatChord(*chord, commands::Platform::kMac);
    EXPECT_TRUE(seen.insert(text).second) << "used twice: " << item.key;
  };
  for (const Menu& m : MainMenu()) {
    for (const Item& item : m.items) {
      check(item);
      for (const Item& child : item.children) check(child);
    }
  }
  EXPECT_GT(seen.size(), 40u);
}

TEST(MenuBar, StandardActionsAndSections) {
  std::set<std::string> selectors, sections;
  std::function<void(const std::vector<Item>&)> walk = [&](const std::vector<Item>& items) {
    for (const Item& i : items) {
      if (i.type == ItemType::kSelector) selectors.insert(i.command);
      if (i.type == ItemType::kDynamic) sections.insert(i.command);
      walk(i.children);
    }
  };
  for (const Menu& m : MainMenu()) walk(m.items);
  for (const char* sel : {"undo:", "redo:", "cut:", "copy:", "paste:", "pasteAndMatchStyle:", "selectAll:",
                          "hide:", "hideOtherApplications:", "unhideAllApplications:", "terminate:",
                          "performMiniaturize:", "performZoom:", "arrangeInFront:", "orderFrontCharacterPalette:",
                          "startSpeaking:", "stopSpeaking:", "showAbout:"}) {
    EXPECT_TRUE(selectors.count(sel)) << sel;
  }
  for (const char* sec : {"app.services", "file.share", "history.recent", "history.closed", "bookmarks.tree",
                          "window.tabs", "profiles.list"}) {
    EXPECT_TRUE(sections.count(sec)) << sec;
  }
}

TEST(MenuBar, NoWindow) {
  const State none;
  EXPECT_TRUE(IsEnabled("tab.new", none));
  EXPECT_TRUE(IsEnabled("window.new", none));
  EXPECT_TRUE(IsEnabled("window.newPrivate", none));
  EXPECT_FALSE(IsEnabled("tab.close", none));
  EXPECT_FALSE(IsEnabled("page.reload", none));
  EXPECT_FALSE(IsEnabled("history.open", none));
  EXPECT_FALSE(IsEnabled("settings.open", none));
}

TEST(MenuBar, PageState) {
  State s;
  s.has_window = true;
  s.has_tab = true;
  s.tab_count = 3;
  EXPECT_FALSE(IsEnabled("nav.back", s));
  EXPECT_FALSE(IsEnabled("nav.forward", s));
  s.can_go_back = true;
  EXPECT_TRUE(IsEnabled("nav.back", s));
  EXPECT_FALSE(IsEnabled("page.zoomIn", s));
  s.can_zoom_in = true;
  EXPECT_TRUE(IsEnabled("page.zoomIn", s));
  EXPECT_FALSE(IsEnabled("page.zoomReset", s));
  // veyra:// pages: no bookmark, save or reader view.
  EXPECT_FALSE(IsEnabled("bookmarks.add", s));
  EXPECT_FALSE(IsEnabled("page.saveAs", s));
  EXPECT_TRUE(IsEnabled("page.reload", s));
  s.web_page = true;
  EXPECT_TRUE(IsEnabled("bookmarks.add", s));
  EXPECT_TRUE(IsEnabled("page.saveAs", s));
  EXPECT_TRUE(IsEnabled("readinglist.reader", s));
  // Tab selection by number follows the tab count.
  EXPECT_TRUE(IsEnabled("tab.select3", s));
  EXPECT_FALSE(IsEnabled("tab.select4", s));
  EXPECT_TRUE(IsEnabled("tab.selectLast", s));
  EXPECT_TRUE(IsEnabled("tab.next", s));
  s.tab_count = 1;
  EXPECT_FALSE(IsEnabled("tab.next", s));
  EXPECT_FALSE(IsEnabled("tab.closeOthers", s));
  // An asleep or missing active tab.
  s.has_tab = false;
  EXPECT_FALSE(IsEnabled("page.reload", s));
  EXPECT_FALSE(IsEnabled("devtools.toggle", s));
  EXPECT_TRUE(IsEnabled("tab.close", s));
  // Private windows keep no recently closed tabs.
  EXPECT_TRUE(IsEnabled("session.reopenClosed", s));
  s.is_private = true;
  EXPECT_FALSE(IsEnabled("session.reopenClosed", s));
  EXPECT_TRUE(IsEnabled("some.featureCommand", s));
}

TEST(MenuBar, ToggleTitles) {
  State s;
  const Item* sidebar = FindCommand("sidebar.toggle");
  const Item* full = FindCommand("window.fullscreen");
  const Item* pin = FindCommand("tab.togglePin");
  const Item* mute = FindCommand("tab.toggleMute");
  const Item* bar = FindCommand("bookmarksBar.toggle");
  ASSERT_TRUE(sidebar && full && pin && mute && bar);
  EXPECT_EQ(TitleFor(*sidebar, s), "Hide Sidebar");
  s.sidebar_visible = false;
  EXPECT_EQ(TitleFor(*sidebar, s), "Show Sidebar");
  EXPECT_EQ(TitleFor(*full, s), "Enter Full Screen");
  s.fullscreen = true;
  EXPECT_EQ(TitleFor(*full, s), "Exit Full Screen");
  EXPECT_EQ(TitleFor(*pin, s), "Pin Tab");
  s.tab_pinned = true;
  EXPECT_EQ(TitleFor(*pin, s), "Unpin Tab");
  s.tab_muted = true;
  EXPECT_EQ(TitleFor(*mute, s), "Unmute Tab");
  EXPECT_EQ(TitleFor(*bar, s), "Show Bookmarks Bar");
  s.bookmarks_bar = true;
  EXPECT_EQ(TitleFor(*bar, s), "Hide Bookmarks Bar");
  EXPECT_EQ(TitleFor(*FindCommand("tab.new"), s), "New Tab");
}

TEST(MenuBar, PageTitles) {
  EXPECT_EQ(MenuTitleForPage("Hello", "https://a.example/"), "Hello");
  EXPECT_EQ(MenuTitleForPage("", "https://a.example/"), "https://a.example/");
  EXPECT_EQ(MenuTitleForPage("abcdef", "", 3), "abc\xE2\x80\xA6");
  EXPECT_EQ(MenuTitleForPage("abc", "", 3), "abc");
  // UTF-8: cut between characters, never inside one ("é" is two bytes).
  EXPECT_EQ(MenuTitleForPage("\xC3\xA9\xC3\xA9\xC3\xA9", "", 2), "\xC3\xA9\xC3\xA9\xE2\x80\xA6");
  EXPECT_EQ(MenuTitleForPage("a\nb\tc", ""), "a b c");
}

}  // namespace
}  // namespace veyra::menubar
