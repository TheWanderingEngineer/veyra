// Covers: CTX-001 (macOS), PRF-005, INC-001, UI-032, KNOWN_GAPS #14
//
// app/core/alloy_menu.h: the context menu Veyra builds for Alloy-style tabs
// (every tab on macOS), where CEF's default menu has only Back, Forward,
// Print and View Page Source.

#include "app/core/alloy_menu.h"

#include "tests/gtest/include/gtest/gtest.h"

#include <cmath>
#include <string>
#include <vector>

namespace veyra::alloy_menu {
namespace {

// "id:label" per item ("-" for separators, "!" before a disabled item,
// "(on)" / "(off)" after a check item,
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
    if (item.kind == Item::Kind::kCheck) out += item.checked ? "(on)" : "(off)";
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
  // YouTube plays from blob: URLs: nothing to open or save. Without any
  // player item (no flags) the menu is the page menu (back, forward, ...).
  Input in;
  in.media = Media::kVideo;
  in.media_url = "blob:https://www.youtube.com/0b1c";
  EXPECT_TRUE(HasId(Menu(in), kCefReload));
  EXPECT_FALSE(HasId(Menu(in), kCopyMediaAddress));
  in.media_url = "https://example.com/v.webm";
  EXPECT_EQ(Describe(Menu(in)),
            "26605:Open Video in New Tab,26606:Save Video As\xE2\x80\xA6,26607:Copy Video Address,-,26608:I&nspect");
}

MediaState AllVideoFlags() {
  MediaState s;
  s.can_loop = true;
  s.can_toggle_controls = true;
  s.can_picture_in_picture = true;
  return s;
}

TEST(AlloyMenu, BlobVideoGetsLoopControlsAndPictureInPicture) {
  // YouTube's video (blob: source): the player items, nothing to open or
  // save, and not the page menu.
  Input in;
  in.media = Media::kVideo;
  in.media_url = "blob:https://www.youtube.com/0b1c";
  in.media_state = AllVideoFlags();
  EXPECT_EQ(Describe(Menu(in)),
            "26609:Loop(off),26610:Show Controls(off),26611:Picture in Picture(off),-,26608:I&nspect");
}

TEST(AlloyMenu, VideoWithSourceHasPlayerThenAddressItems) {
  Input in;
  in.media = Media::kVideo;
  in.media_url = "https://example.com/v.webm";
  in.media_state = AllVideoFlags();
  in.media_state.loop = true;
  in.media_state.controls = true;
  in.media_state.picture_in_picture = true;
  EXPECT_EQ(Describe(Menu(in)),
            "26609:Loop(on),26610:Show Controls(on),26611:Picture in Picture(on),-,"
            "26605:Open Video in New Tab,26606:Save Video As\xE2\x80\xA6,26607:Copy Video Address,-,26608:I&nspect");
}

TEST(AlloyMenu, UnsupportedPlayerItemsAreHidden) {
  Input in;
  in.media = Media::kVideo;
  in.media_url = "blob:https://example.com/1";
  in.media_state.can_loop = true;
  // Checked state without the capability shows nothing.
  in.media_state.controls = true;
  in.media_state.picture_in_picture = true;
  EXPECT_EQ(Describe(Menu(in)), "26609:Loop(off),-,26608:I&nspect");
  in.media_state = {};
  in.media_state.can_picture_in_picture = true;
  EXPECT_EQ(Describe(Menu(in)), "26611:Picture in Picture(off),-,26608:I&nspect");
}

TEST(AlloyMenu, VideoInErrorHasNoPlayerItems) {
  Input in;
  in.media = Media::kVideo;
  in.media_url = "https://example.com/broken.webm";
  in.media_state = AllVideoFlags();
  in.media_state.in_error = true;
  EXPECT_EQ(Describe(Menu(in)),
            "26605:Open Video in New Tab,26606:Save Video As\xE2\x80\xA6,26607:Copy Video Address,-,26608:I&nspect");
  in.media_url = "blob:https://example.com/1";  // Nothing left: the page menu.
  EXPECT_TRUE(HasId(Menu(in), kCefBack));
  EXPECT_FALSE(HasId(Menu(in), kMediaLoop));
}

TEST(AlloyMenu, AudioHasLoopAndControlsButNoPictureInPicture) {
  Input in;
  in.media = Media::kAudio;
  in.media_url = "https://example.com/a.mp3";
  in.media_state = AllVideoFlags();  // Picture in Picture is for videos only.
  in.media_state.loop = true;
  EXPECT_EQ(Describe(Menu(in)),
            "26609:Loop(on),26610:Show Controls(off),-,"
            "26605:Open Audio in New Tab,26606:Save Audio As\xE2\x80\xA6,26607:Copy Audio Address,-,26608:I&nspect");
  // Chromium never lets audio hide its controls (no CAN_TOGGLE_CONTROLS).
  in.media_state.can_toggle_controls = false;
  EXPECT_FALSE(HasId(Menu(in), kMediaShowControls));
  EXPECT_TRUE(HasId(Menu(in), kMediaLoop));
}

TEST(AlloyMenu, ImageWithCopyImage) {
  Input in;
  in.media = Media::kImage;
  in.media_url = "https://example.com/i.png";
  in.image_copyable = true;
  in.media_state = AllVideoFlags();  // Never player items on images.
  EXPECT_EQ(Describe(Menu(in)),
            "26605:Open Image in New Tab,26606:Save Image As\xE2\x80\xA6,26612:Copy Image,26607:Copy Image Address,-,"
            "26608:I&nspect");
}

TEST(AlloyMenu, BlobAndDataImagesOnlyCopyImage) {
  Input in;
  in.media = Media::kImage;
  in.media_url = "blob:https://example.com/5f2a";
  in.image_copyable = true;
  EXPECT_EQ(Describe(Menu(in)), "26612:Copy Image,-,26608:I&nspect");
  in.media_url = "data:image/png;base64,iVBORw0KGgo=";
  EXPECT_EQ(Describe(Menu(in)), "26612:Copy Image,-,26608:I&nspect");
  // Nothing Veyra can fetch: the page menu, as before.
  in.image_copyable = false;
  EXPECT_TRUE(HasId(Menu(in), kCefReload));
  EXPECT_FALSE(HasId(Menu(in), kCopyImage));
}

TEST(AlloyMenu, LinkedBlobVideoHasLinkAndPlayerItems) {
  Input in;
  in.link_url = "https://example.com/watch";
  in.media = Media::kVideo;
  in.media_url = "blob:https://example.com/1";
  in.media_state = AllVideoFlags();
  const std::vector<Item> m = Menu(in);
  EXPECT_TRUE(HasId(m, kOpenLinkInNewTab));
  EXPECT_TRUE(HasId(m, kMediaPictureInPicture));
  EXPECT_FALSE(HasId(m, kCefBack));
  EXPECT_FALSE(HasId(m, kCopyMediaAddress));
}

TEST(AlloyMenu, CopyableImageUrls) {
  EXPECT_TRUE(IsCopyableImageUrl("https://example.com/i.png"));
  EXPECT_TRUE(IsCopyableImageUrl("http://example.com/i.png"));
  EXPECT_TRUE(IsCopyableImageUrl("file:///Users/x/i.png"));
  EXPECT_TRUE(IsCopyableImageUrl("DATA:image/png;base64,AAAA"));
  EXPECT_TRUE(IsCopyableImageUrl("blob:https://example.com/5f2a"));
  EXPECT_FALSE(IsCopyableImageUrl(""));
  EXPECT_FALSE(IsCopyableImageUrl("blob:"));
  EXPECT_FALSE(IsCopyableImageUrl("data:text/html,<b>x</b>"));
  EXPECT_FALSE(IsCopyableImageUrl("javascript:alert(1)"));
  EXPECT_FALSE(IsCopyableImageUrl("chrome://favicon/x"));
}

TEST(AlloyMenu, MediaActionsSetTheOppositeOfTheTick) {
  MediaState s;
  EXPECT_TRUE(MediaActionFor(kMediaLoop, s).on);
  EXPECT_TRUE(MediaActionFor(kMediaShowControls, s).on);
  EXPECT_TRUE(MediaActionFor(kMediaPictureInPicture, s).on);
  s.loop = s.controls = s.picture_in_picture = true;
  EXPECT_FALSE(MediaActionFor(kMediaLoop, s).on);
  EXPECT_FALSE(MediaActionFor(kMediaShowControls, s).on);
  EXPECT_FALSE(MediaActionFor(kMediaPictureInPicture, s).on);
  EXPECT_EQ(MediaActionFor(kMediaLoop, s).command, kMediaLoop);
  EXPECT_EQ(MediaActionFor(kInspect, s).command, 0);
}

TEST(AlloyMenu, MediaScriptCarriesActionPointAndEscapedSource) {
  const std::string js = MediaScript({kMediaLoop, true}, 120.5, 40, "blob:https://x/\"a\"\\b\n\xE2\x80\xA8");
  EXPECT_EQ(js.rfind("(()=>{const act='loop',on=true,", 0), 0u) << js;
  EXPECT_NE(js.find("src=\"blob:https://x/\\\"a\\\"\\\\b\\u000a\\u2028\";"), std::string::npos) << js;
  EXPECT_NE(js.find("let x=120.50,y=40.00;"), std::string::npos) << js;
  EXPECT_EQ(js.substr(js.size() - 4), "})()") << js;
  const std::string pip = MediaScript({kMediaPictureInPicture, false}, std::nan(""), std::nan(""), "");
  EXPECT_NE(pip.find("act='pip',on=false,src=\"\";let x=NaN,y=NaN;"), std::string::npos) << pip;
  EXPECT_NE(pip.find("exitPictureInPicture"), std::string::npos);
  EXPECT_NE(MediaScript({kMediaShowControls, true}, 0, 0, "").find("act='controls'"), std::string::npos);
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
