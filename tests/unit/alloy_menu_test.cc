// Covers: CTX-001 (macOS), PRF-005, INC-001, UI-032, KNOWN_GAPS #14
//
// app/core/alloy_menu.h: the context menu Veyra builds for Alloy-style tabs
// (every tab on macOS), where CEF's default menu has only Back, Forward,
// Print and View Page Source.

#include "app/core/alloy_menu.h"

#include "tests/gtest/include/gtest/gtest.h"

#include <string>
#include <vector>

namespace veyra::alloy_menu {
namespace {

// "id:label" per item ("-" for separators, "!" before a disabled item,
// submenus as "id:label[...]").
std::string Describe(const std::vector<Item>& items) {
  std::string out;
  for (const Item& item : items) {
    if (!out.empty()) out += ",";
    if (item.kind == Item::Kind::kSeparator) {
      out += "-";
      continue;
    }
    if (!item.enabled) out += "!";
    out += std::to_string(item.id) + ":" + item.label;
    if (item.kind == Item::Kind::kSubMenu) out += "[" + Describe(item.items) + "]";
  }
  return out;
}

std::vector<Item> Menu(const Input& in) {
  std::vector<Item> items;
  EXPECT_TRUE(Build(in, &items));
  return items;
}

bool HasId(const std::vector<Item>& items, int id) {
  for (const Item& item : items) {
    if (item.id == id || HasId(item.items, id)) return true;
  }
  return false;
}

TEST(AlloyMenu, PageMenuHasNavigationPrintSourceAndInspect) {
  Input in;
  in.can_go_back = true;
  EXPECT_EQ(Describe(Menu(in)),
            "100:&Back,!101:&Forward,102:&Reload,-,131:&Print\xE2\x80\xA6,-,26501:&View Page Source,-,26608:I&nspect");
}

TEST(AlloyMenu, FrameAddsViewFrameSource) {
  Input in;
  in.in_frame = true;
  EXPECT_TRUE(HasId(Menu(in), page_basics::kCmdViewFrameSource));
}

TEST(AlloyMenu, LinkMenu) {
  Input in;
  in.link_url = "https://example.com/a";
  EXPECT_EQ(Describe(Menu(in)),
            "26600:Open Link in New &Tab,26601:Open Link in New &Window,26602:Open Link in &Private Window,-,"
            "26603:Save Lin&k As\xE2\x80\xA6,26604:Copy Link A&ddress,-,26608:I&nspect");
}

TEST(AlloyMenu, PrivateWindowHasNoPrivateWindowItem) {
  Input in;
  in.link_url = "https://example.com/a";
  in.is_private = true;
  const std::vector<Item> m = Menu(in);
  EXPECT_FALSE(HasId(m, kOpenLinkInPrivateWindow));
  EXPECT_TRUE(HasId(m, kOpenLinkInNewTab));
}

TEST(AlloyMenu, UnopenableLinkOnlyCopies) {
  Input in;
  in.link_url = "javascript:void(0)";
  EXPECT_EQ(Describe(Menu(in)), "26604:Copy Link A&ddress,-,26608:I&nspect");
  in.link_url = "mailto:someone@example.com";
  EXPECT_EQ(Describe(Menu(in)), "26604:Copy Link A&ddress,-,26608:I&nspect");
}

TEST(AlloyMenu, ProfilesAndFeatureSubmenusAfterLinkItems) {
  Input in;
  in.link_url = "https://example.com/a";
  in.profiles = {{7, "Work & play"}, {9, "Home"}};
  in.feature_menu_label = "Send link to device";
  in.feature_menu_items = {"Phone"};
  EXPECT_EQ(Describe(Menu(in)),
            "26600:Open Link in New &Tab,26601:Open Link in New &Window,26602:Open Link in &Private Window,"
            "26503:Open Link in P&rofile[26510:Work && play,26511:Home],26506:Send link to device[26550:Phone],-,"
            "26603:Save Lin&k As\xE2\x80\xA6,26604:Copy Link A&ddress,-,26608:I&nspect");
}

TEST(AlloyMenu, ImageMenu) {
  Input in;
  in.media = Media::kImage;
  in.media_url = "https://example.com/i.png";
  EXPECT_EQ(Describe(Menu(in)),
            "26605:Open Image in New Tab,26606:Save Image As\xE2\x80\xA6,26607:Copy Image Address,-,26608:I&nspect");
}

TEST(AlloyMenu, LinkedImageHasBoth) {
  Input in;
  in.link_url = "https://example.com/a";
  in.media = Media::kImage;
  in.media_url = "https://example.com/i.png";
  const std::vector<Item> m = Menu(in);
  EXPECT_TRUE(HasId(m, kOpenLinkInNewTab));
  EXPECT_TRUE(HasId(m, kCopyMediaAddress));
}

TEST(AlloyMenu, StreamedVideoHasNoSourceItems) {
  // YouTube plays from blob: URLs: nothing to open or save, so the menu is
  // the page menu (back, forward, reload, ...).
  Input in;
  in.media = Media::kVideo;
  in.media_url = "blob:https://www.youtube.com/0b1c";
  EXPECT_TRUE(HasId(Menu(in), kCefReload));
  EXPECT_FALSE(HasId(Menu(in), kCopyMediaAddress));
  in.media_url = "https://example.com/v.webm";
  EXPECT_EQ(Describe(Menu(in)),
            "26605:Open Video in New Tab,26606:Save Video As\xE2\x80\xA6,26607:Copy Video Address,-,26608:I&nspect");
}

TEST(AlloyMenu, SelectionCopiesAndSearches) {
  Input in;
  in.selection = "hello  world";
  in.engine_name = "DuckDuckGo";
  EXPECT_EQ(Describe(Menu(in)),
            "113:&Copy,26500:&Search DuckDuckGo for \xE2\x80\x9Chello world\xE2\x80\x9D,-,26608:I&nspect");
  in.selection = "  \n ";
  EXPECT_TRUE(HasId(Menu(in), kCefBack));  // Whitespace only: the page menu.
}

TEST(AlloyMenu, TextFieldsKeepCefMenu) {
  Input in;
  in.editable = true;
  in.selection = "x";
  std::vector<Item> items = {Item()};
  EXPECT_FALSE(Build(in, &items));
  EXPECT_TRUE(items.empty());
}

TEST(AlloyMenu, DialogSwitchAndFeatureOnPageMenu) {
  Input in;
  in.page_had_dialog = true;
  in.feature_menu_label = "Send page to device";
  in.feature_menu_items = {"Laptop"};
  std::string d = Describe(Menu(in));
  EXPECT_NE(d.find("-,26504:Block dialogs from this page,-,26506:Send page to device[26550:Laptop],-,26608:I&nspect"),
            std::string::npos)
      << d;
  in.dialogs_blocked = true;
  d = Describe(Menu(in));
  EXPECT_NE(d.find("26505:Allow dialogs from this page"), std::string::npos) << d;
}

}  // namespace
}  // namespace veyra::alloy_menu
