// Covers: CTX-001, CTX-002, PRF-005, INC-001, UI-032
//
// app/core/page_basics.h: the edits Veyra makes to Chromium's context menu
// (built here from the menus CEF 158 really showed, see the
// --veyra-basics-test log), link routing and the dialog block.

#include "app/core/page_basics.h"

#include "tests/gtest/include/gtest/gtest.h"

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

#include "include/cef_command_ids.h"

namespace veyra::page_basics {
namespace {

struct Item {
  int id = 0;
  MenuModel::Kind kind = MenuModel::Kind::kCommand;
  std::string label;
  std::shared_ptr<std::vector<Item>> sub;
};

Item Cmd(int id, std::string label) { return {id, MenuModel::Kind::kCommand, std::move(label), nullptr}; }
Item Sep() { return {0, MenuModel::Kind::kSeparator, "", nullptr}; }
Item Sub(int id, std::string label, std::vector<Item> items) {
  return {id, MenuModel::Kind::kSubMenu, std::move(label),
          std::make_shared<std::vector<Item>>(std::move(items))};
}

class VectorMenu : public MenuModel {
 public:
  explicit VectorMenu(std::shared_ptr<std::vector<Item>> items) : items_(std::move(items)) {}
  size_t Count() const override { return items_->size(); }
  int IdAt(size_t i) const override { return (*items_)[i].id; }
  Kind KindAt(size_t i) const override { return (*items_)[i].kind; }
  std::unique_ptr<MenuModel> SubMenuAt(size_t i) override {
    return (*items_)[i].sub ? std::make_unique<VectorMenu>((*items_)[i].sub) : nullptr;
  }
  void RemoveAt(size_t i) override { items_->erase(items_->begin() + i); }
  void InsertItemAt(size_t i, int id, const std::string& label) override {
    items_->insert(items_->begin() + i, Cmd(id, label));
  }
  void InsertSeparatorAt(size_t i) override { items_->insert(items_->begin() + i, Sep()); }
  std::unique_ptr<MenuModel> InsertSubMenuAt(size_t i, int id, const std::string& label) override {
    items_->insert(items_->begin() + i, Sub(id, label, {}));
    return std::make_unique<VectorMenu>((*items_)[i].sub);
  }
  std::string LabelAt(size_t i) const override { return (*items_)[i].label; }
  void SetLabelAt(size_t i, const std::string& label) override { (*items_)[i].label = label; }

 private:
  std::shared_ptr<std::vector<Item>> items_;
};

std::shared_ptr<std::vector<Item>> Menu(std::vector<Item> items) {
  return std::make_shared<std::vector<Item>>(std::move(items));
}

std::vector<int> Ids(const std::vector<Item>& items) {
  std::vector<int> out;
  for (const Item& i : items) out.push_back(i.kind == MenuModel::Kind::kSeparator ? 0 : i.id);
  return out;
}

// Chromium's menus as CEF 158 showed them in a Veyra tab.
std::shared_ptr<std::vector<Item>> LinkMenu() {
  return Menu({Cmd(IDC_CONTENT_CONTEXT_OPENLINKNEWTAB, "Open link in new &tab"),
               Cmd(IDC_CONTENT_CONTEXT_OPENLINKNEWWINDOW, "Open link in new &window"),
               Cmd(IDC_CONTENT_CONTEXT_OPENLINKOFFTHERECORD, "Open link in inco&gnito window"),
               Sep(), Cmd(IDC_CONTENT_CONTEXT_SAVELINKAS, "Save lin&k as..."),
               Cmd(IDC_CONTENT_CONTEXT_COPYLINKLOCATION, "Copy link addr&ess"), Sep(),
               Cmd(IDC_CONTENT_CONTEXT_INSPECTELEMENT, "I&nspect")});
}

std::shared_ptr<std::vector<Item>> ImageMenu() {
  return Menu({Cmd(IDC_CONTENT_CONTEXT_OPENIMAGENEWTAB, "Open &image in new tab"),
               Cmd(IDC_CONTENT_CONTEXT_SAVEIMAGEAS, "Sa&ve image as..."),
               Cmd(IDC_CONTENT_CONTEXT_COPYIMAGE, "Cop&y image"),
               Cmd(IDC_CONTENT_CONTEXT_COPYIMAGELOCATION, "C&opy image address"),
               Cmd(IDC_CONTENT_CONTEXT_GENERATE_QR_CODE, "Create QR Code for this image"),
               Cmd(IDC_CONTENT_CONTEXT_SEARCHLENSFORIMAGE, "Search image with Google"), Sep(),
               Cmd(IDC_CONTENT_CONTEXT_INSPECTELEMENT, "I&nspect")});
}

std::shared_ptr<std::vector<Item>> SelectionMenu() {
  return Menu({Cmd(IDC_CONTENT_CONTEXT_COPY, "&Copy"),
               Cmd(IDC_CONTENT_CONTEXT_COPYLINKTOTEXT, "Copy link to highlight"),
               Cmd(IDC_CONTENT_CONTEXT_SEARCHWEBFOR, "&Search Google for \"x\""),
               Cmd(IDC_PRINT, "&Print..."), Sep(),
               Cmd(IDC_CONTENT_CONTEXT_INSPECTELEMENT, "I&nspect")});
}

std::shared_ptr<std::vector<Item>> EditableMenu() {
  return Menu({Cmd(IDC_CONTENT_CONTEXT_SPELLING_SUGGESTION, "wrong"),
               Cmd(IDC_SPELLCHECK_ADD_TO_DICTIONARY, "&Add to dictionary"), Sep(),
               Cmd(IDC_CONTENT_CONTEXT_EMOJI, "Emoji"), Sep(),
               Cmd(IDC_CONTENT_CONTEXT_UNDO, "&Undo"), Cmd(IDC_CONTENT_CONTEXT_REDO, "&Redo"), Sep(),
               Cmd(IDC_CONTENT_CONTEXT_CUT, "Cu&t"), Cmd(IDC_CONTENT_CONTEXT_COPY, "&Copy"),
               Cmd(IDC_CONTENT_CONTEXT_PASTE, "&Paste"),
               Cmd(IDC_CONTENT_CONTEXT_SELECTALL, "Select &all"), Sep(),
               Sub(IDC_SPELLCHECK_MENU, "&Spell check",
                   {Cmd(IDC_SPELLCHECK_MULTI_LINGUAL, "&All your languages"),
                    Cmd(IDC_SPELLCHECK_LANGUAGES_FIRST, "English (United States)"),
                    Cmd(IDC_CONTENT_CONTEXT_LANGUAGE_SETTINGS, "&Language settings"), Sep(),
                    Cmd(IDC_CHECK_SPELLING_WHILE_TYPING, "&Use basic spell check"),
                    Cmd(IDC_CONTENT_CONTEXT_SPELLING_TOGGLE, "Use enhanced spell check")}),
               Sep(), Cmd(IDC_CONTENT_CONTEXT_INSPECTELEMENT, "I&nspect")});
}

std::shared_ptr<std::vector<Item>> PageMenu() {
  return Menu({Cmd(IDC_BACK, "&Back"), Cmd(IDC_FORWARD, "&Forward"), Cmd(IDC_RELOAD, "&Reload"), Sep(),
               Cmd(IDC_SAVE_PAGE, "Save &as..."), Cmd(IDC_PRINT, "&Print..."), Sep(),
               Cmd(IDC_CONTENT_CONTEXT_GENERATE_QR_CODE, "Create QR Code for this page"), Sep(),
               Cmd(IDC_VIEW_SOURCE, "&View page source"),
               Cmd(IDC_CONTENT_CONTEXT_INSPECTELEMENT, "I&nspect")});
}

// <video controls> (Chromium 158 RenderViewContextMenu::AppendVideoItems, menu
// simplification off): loop and controls, the address items, picture in
// picture, cast and Google's video frame search.
std::vector<Item> VideoItems() {
  return {Cmd(IDC_CONTENT_CONTEXT_LOOP, "&Loop"), Cmd(IDC_CONTENT_CONTEXT_CONTROLS, "Show &controls"), Sep(),
          Cmd(IDC_CONTENT_CONTEXT_OPENAVNEWTAB, "&Open video in new tab"),
          Cmd(IDC_CONTENT_CONTEXT_SAVEVIDEOFRAMEAS, "Save video frame as..."),
          Cmd(IDC_CONTENT_CONTEXT_SAVEAVAS, "Sa&ve video as..."),
          Cmd(IDC_CONTENT_CONTEXT_COPYVIDEOFRAME, "Copy video frame"),
          Cmd(IDC_CONTENT_CONTEXT_COPYAVLOCATION, "C&opy video address"),
          Cmd(IDC_CONTENT_CONTEXT_PICTUREINPICTURE, "Picture in picture"),
          Cmd(IDC_ROUTE_MEDIA, "&Cast..."),
          Cmd(IDC_CONTENT_CONTEXT_SEARCHLENSFORVIDEOFRAME, "Search video frame with Google Lens")};
}

std::shared_ptr<std::vector<Item>> VideoMenu() {
  std::vector<Item> items = VideoItems();
  items.push_back(Sep());
  items.push_back(Cmd(IDC_CONTENT_CONTEXT_INSPECTELEMENT, "I&nspect"));
  return Menu(std::move(items));
}

// A link around an image (a video thumbnail) or around a video: the link
// items, a separator, then the media items (RenderViewContextMenu::InitMenu).
std::shared_ptr<std::vector<Item>> LinkAround(const std::vector<Item>& media) {
  std::vector<Item> items = *LinkMenu();
  items.pop_back();  // Inspect comes last.
  items.insert(items.end(), media.begin(), media.end());
  items.push_back(Sep());
  items.push_back(Cmd(IDC_CONTENT_CONTEXT_INSPECTELEMENT, "I&nspect"));
  return Menu(std::move(items));
}

ContextMenuInput LinkInput() {
  ContextMenuInput in;
  in.has_link = true;
  in.link_openable = true;
  in.engine_name = "DuckDuckGo";
  return in;
}

TEST(PageBasicsMenu, LinkMenuKeepsChromeItemsAndAddsProfiles) {
  auto items = LinkMenu();
  VectorMenu menu(items);
  ContextMenuInput in = LinkInput();
  in.profiles = {{2, "Work"}, {3, "Play"}};
  AdjustContextMenu(menu, in);
  EXPECT_EQ(Ids(*items),
            (std::vector<int>{IDC_CONTENT_CONTEXT_OPENLINKNEWTAB, IDC_CONTENT_CONTEXT_OPENLINKNEWWINDOW,
                              IDC_CONTENT_CONTEXT_OPENLINKOFFTHERECORD, kCmdOpenLinkInProfile, 0,
                              IDC_CONTENT_CONTEXT_SAVELINKAS, IDC_CONTENT_CONTEXT_COPYLINKLOCATION, 0,
                              IDC_CONTENT_CONTEXT_INSPECTELEMENT}));
  EXPECT_EQ((*items)[2].label, "Open link in &private window");
  ASSERT_TRUE((*items)[3].sub);
  EXPECT_EQ(Ids(*(*items)[3].sub),
            (std::vector<int>{kCmdOpenLinkInProfileFirst, kCmdOpenLinkInProfileFirst + 1}));
  EXPECT_EQ((*(*items)[3].sub)[1].label, "Play");
  EXPECT_EQ(ProfileForCommand(kCmdOpenLinkInProfileFirst + 1, in.profiles), 3);
  EXPECT_EQ(ProfileForCommand(kCmdOpenLinkInProfileFirst + 2, in.profiles), 0);
  EXPECT_EQ(ProfileForCommand(IDC_CONTENT_CONTEXT_OPENLINKNEWTAB, in.profiles), 0);
}

TEST(PageBasicsMenu, ProfileNamesKeepTheirAmpersand) {
  auto items = LinkMenu();
  VectorMenu menu(items);
  ContextMenuInput in = LinkInput();
  in.profiles = {{2, "R&D"}};
  AdjustContextMenu(menu, in);
  ASSERT_EQ((*items)[3].id, kCmdOpenLinkInProfile);
  EXPECT_EQ((*(*items)[3].sub)[0].label, "R&&D");
}

TEST(PageBasicsMenu, NoProfileMenuWithOneProfile) {
  auto items = LinkMenu();
  VectorMenu menu(items);
  AdjustContextMenu(menu, LinkInput());
  for (const Item& i : *items) EXPECT_NE(i.id, kCmdOpenLinkInProfile);
}

TEST(PageBasicsMenu, PrivateWindowDropsPrivateLinkItem) {
  // INC-001: links of a private window are private already.
  auto items = LinkMenu();
  VectorMenu menu(items);
  ContextMenuInput in = LinkInput();
  in.is_private = true;
  in.profiles = {{1, "Default"}};
  AdjustContextMenu(menu, in);
  for (const Item& i : *items) EXPECT_NE(i.id, IDC_CONTENT_CONTEXT_OPENLINKOFFTHERECORD);
  // The profile menu follows "Open link in new window" instead.
  EXPECT_EQ((*items)[2].id, kCmdOpenLinkInProfile);
}

TEST(PageBasicsMenu, JavascriptLinksCannotBeOpenedElsewhere) {
  auto items = LinkMenu();
  VectorMenu menu(items);
  ContextMenuInput in = LinkInput();
  in.link_openable = false;  // javascript:...
  in.profiles = {{2, "Work"}};
  AdjustContextMenu(menu, in);
  for (const Item& i : *items) {
    EXPECT_NE(i.id, IDC_CONTENT_CONTEXT_OPENLINKOFFTHERECORD);
    EXPECT_NE(i.id, kCmdOpenLinkInProfile);
  }
}

TEST(PageBasicsMenu, ImageMenuDropsGoogleImageSearch) {
  auto items = ImageMenu();
  VectorMenu menu(items);
  AdjustContextMenu(menu, ContextMenuInput{});
  EXPECT_EQ(Ids(*items),
            (std::vector<int>{IDC_CONTENT_CONTEXT_OPENIMAGENEWTAB, IDC_CONTENT_CONTEXT_SAVEIMAGEAS,
                              IDC_CONTENT_CONTEXT_COPYIMAGE, IDC_CONTENT_CONTEXT_COPYIMAGELOCATION,
                              IDC_CONTENT_CONTEXT_GENERATE_QR_CODE, 0,
                              IDC_CONTENT_CONTEXT_INSPECTELEMENT}));
}

TEST(PageBasicsMenu, VideoMenuKeepsVideoItemsDropsGoogleAndCast) {
  // CTX-001: open / save / copy the video, picture in picture, loop, controls.
  auto items = VideoMenu();
  VectorMenu menu(items);
  AdjustContextMenu(menu, ContextMenuInput{});
  EXPECT_EQ(Ids(*items),
            (std::vector<int>{IDC_CONTENT_CONTEXT_LOOP, IDC_CONTENT_CONTEXT_CONTROLS, 0,
                              IDC_CONTENT_CONTEXT_OPENAVNEWTAB, IDC_CONTENT_CONTEXT_SAVEVIDEOFRAMEAS,
                              IDC_CONTENT_CONTEXT_SAVEAVAS, IDC_CONTENT_CONTEXT_COPYVIDEOFRAME,
                              IDC_CONTENT_CONTEXT_COPYAVLOCATION, IDC_CONTENT_CONTEXT_PICTUREINPICTURE, 0,
                              IDC_CONTENT_CONTEXT_INSPECTELEMENT}));
}

TEST(PageBasicsMenu, VideoFrameSubmenuLosesGoogleSearchOnly) {
  // With Chromium's menu simplification the frame items sit in a submenu.
  auto items = Menu({Cmd(IDC_CONTENT_CONTEXT_PICTUREINPICTURE, "Picture in picture"), Sep(),
                     Cmd(IDC_CONTENT_CONTEXT_LOOP, "&Loop"), Cmd(IDC_CONTENT_CONTEXT_CONTROLS, "Show &controls"),
                     Sep(), Cmd(IDC_CONTENT_CONTEXT_OPENAVNEWTAB, "&Open video in new tab"),
                     Cmd(IDC_CONTENT_CONTEXT_SAVEAVAS, "Sa&ve video as..."),
                     Cmd(IDC_CONTENT_CONTEXT_COPYAVLOCATION, "C&opy video address"),
                     Sub(IDC_CONTENT_CONTEXT_VIDEO_FRAME, "Video frame",
                         {Cmd(IDC_CONTENT_CONTEXT_SAVEVIDEOFRAMEAS, "Save video frame as..."),
                          Cmd(IDC_CONTENT_CONTEXT_COPYVIDEOFRAME, "Copy video frame"),
                          Cmd(IDC_CONTENT_CONTEXT_SEARCHWEBFORVIDEOFRAME, "Search video frame with Google")})});
  VectorMenu menu(items);
  AdjustContextMenu(menu, ContextMenuInput{});
  ASSERT_EQ(items->size(), 9u);
  ASSERT_TRUE(items->back().sub);
  EXPECT_EQ(Ids(*items->back().sub),
            (std::vector<int>{IDC_CONTENT_CONTEXT_SAVEVIDEOFRAMEAS, IDC_CONTENT_CONTEXT_COPYVIDEOFRAME}));
}

TEST(PageBasicsMenu, ThumbnailMenuHasLinkAndImageItems) {
  // A video tile (YouTube thumbnail): a link around an image.
  std::vector<Item> image = *ImageMenu();
  image.resize(6);  // Without "Inspect".
  auto items = LinkAround(image);
  VectorMenu menu(items);
  ContextMenuInput in = LinkInput();
  in.profiles = {{2, "Work"}};
  in.feature_menu_label = "Send link to device";
  in.feature_menu_items = {"Laptop"};
  AdjustContextMenu(menu, in);
  EXPECT_EQ(Ids(*items),
            (std::vector<int>{IDC_CONTENT_CONTEXT_OPENLINKNEWTAB, IDC_CONTENT_CONTEXT_OPENLINKNEWWINDOW,
                              IDC_CONTENT_CONTEXT_OPENLINKOFFTHERECORD, kCmdOpenLinkInProfile, kCmdFeatureMenu, 0,
                              IDC_CONTENT_CONTEXT_SAVELINKAS, IDC_CONTENT_CONTEXT_COPYLINKLOCATION, 0,
                              IDC_CONTENT_CONTEXT_OPENIMAGENEWTAB, IDC_CONTENT_CONTEXT_SAVEIMAGEAS,
                              IDC_CONTENT_CONTEXT_COPYIMAGE, IDC_CONTENT_CONTEXT_COPYIMAGELOCATION,
                              IDC_CONTENT_CONTEXT_GENERATE_QR_CODE, 0, IDC_CONTENT_CONTEXT_INSPECTELEMENT}));
  EXPECT_EQ((*items)[2].label, "Open link in &private window");
}

TEST(PageBasicsMenu, LinkAroundVideoHasLinkAndVideoItems) {
  auto items = LinkAround(VideoItems());
  VectorMenu menu(items);
  ContextMenuInput in = LinkInput();
  in.is_private = true;  // INC-001: no "private window" item there.
  AdjustContextMenu(menu, in);
  EXPECT_EQ(Ids(*items),
            (std::vector<int>{IDC_CONTENT_CONTEXT_OPENLINKNEWTAB, IDC_CONTENT_CONTEXT_OPENLINKNEWWINDOW, 0,
                              IDC_CONTENT_CONTEXT_SAVELINKAS, IDC_CONTENT_CONTEXT_COPYLINKLOCATION, 0,
                              IDC_CONTENT_CONTEXT_LOOP, IDC_CONTENT_CONTEXT_CONTROLS, 0,
                              IDC_CONTENT_CONTEXT_OPENAVNEWTAB, IDC_CONTENT_CONTEXT_SAVEVIDEOFRAMEAS,
                              IDC_CONTENT_CONTEXT_SAVEAVAS, IDC_CONTENT_CONTEXT_COPYVIDEOFRAME,
                              IDC_CONTENT_CONTEXT_COPYAVLOCATION, IDC_CONTENT_CONTEXT_PICTUREINPICTURE, 0,
                              IDC_CONTENT_CONTEXT_INSPECTELEMENT}));
}

TEST(PageBasicsMenu, SelectionSearchUsesProfileEngine) {
  auto items = SelectionMenu();
  VectorMenu menu(items);
  ContextMenuInput in;
  in.selection = "veyra  selection\nwords";
  in.engine_name = "DuckDuckGo";
  AdjustContextMenu(menu, in);
  ASSERT_EQ((*items)[2].id, kCmdSearchSelection);
  EXPECT_EQ((*items)[2].label, "&Search DuckDuckGo for \xE2\x80\x9Cveyra selection words\xE2\x80\x9D");
  for (const Item& i : *items) EXPECT_NE(i.id, IDC_CONTENT_CONTEXT_SEARCHWEBFOR);
}

TEST(PageBasicsMenu, SelectionSearchRemovedWithoutSelection) {
  auto items = SelectionMenu();
  VectorMenu menu(items);
  AdjustContextMenu(menu, ContextMenuInput{});
  for (const Item& i : *items) {
    EXPECT_NE(i.id, IDC_CONTENT_CONTEXT_SEARCHWEBFOR);
    EXPECT_NE(i.id, kCmdSearchSelection);
  }
}

TEST(PageBasicsMenu, EditableMenuKeepsSpellingDropsGoogleSpellService) {
  // CTX-002: suggestions, "Add to dictionary" and the basic (OS) spell check
  // stay; "Use enhanced spell check" (Google) and Chrome's settings go.
  auto items = EditableMenu();
  VectorMenu menu(items);
  AdjustContextMenu(menu, ContextMenuInput{});
  EXPECT_EQ((*items)[0].id, IDC_CONTENT_CONTEXT_SPELLING_SUGGESTION);
  EXPECT_EQ((*items)[1].id, IDC_SPELLCHECK_ADD_TO_DICTIONARY);
  const Item* spell = nullptr;
  for (const Item& i : *items) {
    if (i.id == IDC_SPELLCHECK_MENU) spell = &i;
  }
  ASSERT_NE(spell, nullptr);
  EXPECT_EQ(Ids(*spell->sub), (std::vector<int>{IDC_SPELLCHECK_MULTI_LINGUAL, IDC_SPELLCHECK_LANGUAGES_FIRST,
                                                0, IDC_CHECK_SPELLING_WHILE_TYPING}));
}

TEST(PageBasicsMenu, PageMenuViewSourceAndDialogSwitch) {
  auto items = PageMenu();
  VectorMenu menu(items);
  ContextMenuInput in;
  in.page_had_dialog = true;
  AdjustContextMenu(menu, in);
  std::vector<int> ids = Ids(*items);
  EXPECT_NE(std::find(ids.begin(), ids.end(), kCmdViewSource), ids.end());
  EXPECT_EQ(std::find(ids.begin(), ids.end(), IDC_VIEW_SOURCE), ids.end());
  EXPECT_EQ(ids.back(), kCmdBlockDialogs);
  EXPECT_EQ(ids[ids.size() - 2], 0);

  auto blocked = PageMenu();
  VectorMenu blocked_menu(blocked);
  in.dialogs_blocked = true;
  AdjustContextMenu(blocked_menu, in);
  EXPECT_EQ(blocked->back().id, kCmdAllowDialogs);

  // No dialog yet: no switch.
  auto plain = PageMenu();
  VectorMenu plain_menu(plain);
  AdjustContextMenu(plain_menu, ContextMenuInput{});
  for (const Item& i : *plain) EXPECT_NE(i.id, kCmdBlockDialogs);
}

// SYNC-012: a feature's submenu ("Send page to device") ends the page menu; on a link menu ("Send link to
// device") it follows the link items and the profile submenu; nothing without items or on other menus.
TEST(PageBasicsMenu, FeatureSubmenuOnPageAndLinkMenus) {
  auto items = PageMenu();
  VectorMenu menu(items);
  ContextMenuInput in;
  in.feature_menu_label = "Send page to &device";
  in.feature_menu_items = {"Laptop", "R&D desk"};
  AdjustContextMenu(menu, in);
  ASSERT_EQ(items->back().id, kCmdFeatureMenu);
  EXPECT_EQ((*items)[items->size() - 2].kind, MenuModel::Kind::kSeparator);
  ASSERT_TRUE(items->back().sub);
  EXPECT_EQ(Ids(*items->back().sub), (std::vector<int>{kCmdFeatureMenuFirst, kCmdFeatureMenuFirst + 1}));
  EXPECT_EQ((*items->back().sub)[1].label, "R&&D desk");
  EXPECT_EQ(FeatureMenuIndex(kCmdFeatureMenuFirst + 1), 1);
  EXPECT_EQ(FeatureMenuIndex(kCmdFeatureMenuLast + 1), -1);
  EXPECT_EQ(FeatureMenuIndex(IDC_BACK), -1);

  auto link = LinkMenu();
  VectorMenu link_menu(link);
  ContextMenuInput li = LinkInput();
  li.profiles = {{2, "Work"}};
  li.feature_menu_label = "Send link to &device";
  li.feature_menu_items = {"Laptop"};
  AdjustContextMenu(link_menu, li);
  EXPECT_EQ(Ids(*link),
            (std::vector<int>{IDC_CONTENT_CONTEXT_OPENLINKNEWTAB, IDC_CONTENT_CONTEXT_OPENLINKNEWWINDOW,
                              IDC_CONTENT_CONTEXT_OPENLINKOFFTHERECORD, kCmdOpenLinkInProfile, kCmdFeatureMenu, 0,
                              IDC_CONTENT_CONTEXT_SAVELINKAS, IDC_CONTENT_CONTEXT_COPYLINKLOCATION, 0,
                              IDC_CONTENT_CONTEXT_INSPECTELEMENT}));

  // No items: no submenu. A selection menu (no Back, no link): none either.
  auto empty = PageMenu();
  VectorMenu empty_menu(empty);
  ContextMenuInput none;
  none.feature_menu_label = "Send page to &device";
  AdjustContextMenu(empty_menu, none);
  for (const Item& i : *empty) EXPECT_NE(i.id, kCmdFeatureMenu);
  auto sel = SelectionMenu();
  VectorMenu sel_menu(sel);
  ContextMenuInput si;
  si.selection = "x";
  si.feature_menu_label = "Send page to &device";
  si.feature_menu_items = {"Laptop"};
  AdjustContextMenu(sel_menu, si);
  for (const Item& i : *sel) EXPECT_NE(i.id, kCmdFeatureMenu);
}

TEST(PageBasicsMenu, SeparatorsAreTidied) {
  auto items = Menu({Sep(), Cmd(IDC_CONTENT_CONTEXT_SEARCHLENSFORIMAGE, "Lens"), Sep(),
                     Cmd(IDC_CONTENT_CONTEXT_COPY, "Copy"), Sep(), Sep(),
                     Cmd(IDC_CONTENT_CONTEXT_TRANSLATE, "Translate"), Sep()});
  VectorMenu menu(items);
  AdjustContextMenu(menu, ContextMenuInput{});
  EXPECT_EQ(Ids(*items), (std::vector<int>{IDC_CONTENT_CONTEXT_COPY}));
}

TEST(PageBasicsMenu, RemovedCommandsIncludeRanges) {
  EXPECT_TRUE(IsRemovedChromeCommand(IDC_OPEN_LINK_IN_PROFILE_FIRST + 3));
  EXPECT_TRUE(IsRemovedChromeCommand(IDC_CONTENT_CONTEXT_OPENLINKINPROFILE));
  EXPECT_TRUE(IsRemovedChromeCommand(IDC_CONTENT_CONTEXT_SEND_TAB_TO_SELF_DEVICE1 + 1));
  EXPECT_TRUE(IsRemovedChromeCommand(IDC_CONTENT_CONTEXT_OPEN_WITH1 + 2));
  EXPECT_TRUE(IsRemovedChromeCommand(IDC_CONTENT_CONTEXT_SPELLING_TOGGLE));
  EXPECT_FALSE(IsRemovedChromeCommand(IDC_CONTENT_CONTEXT_EMOJI));
  EXPECT_FALSE(IsRemovedChromeCommand(IDC_CONTENT_CONTEXT_OPENLINKNEWTAB));
  EXPECT_FALSE(IsRemovedChromeCommand(IDC_CONTENT_CONTEXT_COPYIMAGE));
  EXPECT_FALSE(IsRemovedChromeCommand(IDC_SPELLCHECK_ADD_TO_DICTIONARY));
  EXPECT_FALSE(IsRemovedChromeCommand(IDC_CONTENT_CONTEXT_INSPECTELEMENT));
}

TEST(PageBasicsLabels, SearchLabelTruncatesUtf8AndEscapesMnemonics) {
  EXPECT_EQ(SearchSelectionLabel("", "cats"), "&Search the web for \xE2\x80\x9C" "cats\xE2\x80\x9D");
  EXPECT_EQ(SearchSelectionLabel("Bing", "R&D"), "&Search Bing for \xE2\x80\x9CR&&D\xE2\x80\x9D");
  // 40 x "ä" (2 bytes each): cut after 32 characters, never inside one.
  std::string umlauts;
  for (int i = 0; i < 40; ++i) umlauts += "\xC3\xA4";
  const std::string label = SearchSelectionLabel("X", umlauts);
  std::string expected = "&Search X for \xE2\x80\x9C";
  for (int i = 0; i < 32; ++i) expected += "\xC3\xA4";
  expected += "\xE2\x80\xA6\xE2\x80\x9D";
  EXPECT_EQ(label, expected);
}

TEST(PageBasicsLabels, EngineNames) {
  EXPECT_EQ(EngineNameFromTemplate("https://duckduckgo.com/?q={q}"), "DuckDuckGo");
  EXPECT_EQ(EngineNameFromTemplate("https://www.google.com/search?q=%s"), "Google");
  EXPECT_EQ(EngineNameFromTemplate("https://search.example.org/find?q={q}"), "search.example.org");
  EXPECT_EQ(EngineNameFromTemplate("http://127.0.0.1:8080/search?q={q}"), "127.0.0.1");
  EXPECT_EQ(EngineNameFromTemplate("nonsense"), "");
  EXPECT_EQ(EngineNameFromTemplate(""), "");
}

TEST(PageBasicsLinks, OpenableLinks) {
  EXPECT_TRUE(IsOpenableLinkUrl("https://example.org/"));
  EXPECT_TRUE(IsOpenableLinkUrl("HTTP://example.org/"));
  EXPECT_TRUE(IsOpenableLinkUrl("file:///C:/a.pdf"));
  EXPECT_FALSE(IsOpenableLinkUrl("javascript:alert(1)"));
  EXPECT_FALSE(IsOpenableLinkUrl("veyra://settings/"));
  EXPECT_FALSE(IsOpenableLinkUrl("chrome://settings/"));
  EXPECT_FALSE(IsOpenableLinkUrl("data:text/html,x"));
  EXPECT_FALSE(IsOpenableLinkUrl("https://"));
}

TEST(PageBasicsLinks, RoutingNeverCreatesChromeWindows) {
  EXPECT_EQ(RouteDisposition(Disposition::kNewBackgroundTab), LinkTarget::kBackgroundTab);
  EXPECT_EQ(RouteDisposition(Disposition::kNewForegroundTab), LinkTarget::kForegroundTab);
  EXPECT_EQ(RouteDisposition(Disposition::kSingletonTab), LinkTarget::kForegroundTab);
  EXPECT_EQ(RouteDisposition(Disposition::kNewSplitView), LinkTarget::kForegroundTab);
  EXPECT_EQ(RouteDisposition(Disposition::kNewWindow), LinkTarget::kNewWindow);
  EXPECT_EQ(RouteDisposition(Disposition::kOffTheRecord), LinkTarget::kPrivateWindow);
  EXPECT_EQ(RouteDisposition(Disposition::kCurrentTab), LinkTarget::kDefault);
  EXPECT_EQ(RouteDisposition(Disposition::kNewPopup), LinkTarget::kDefault);
  EXPECT_EQ(RouteDisposition(Disposition::kSaveToDisk), LinkTarget::kDefault);
}

TEST(PageBasicsDialogs, BlockLastsWhileOnTheOrigin) {
  DialogGuard guard;
  guard.OnNavigated("https://a.example");
  EXPECT_FALSE(guard.page_had_dialog());
  EXPECT_FALSE(guard.ShouldSuppress());
  EXPECT_TRUE(guard.page_had_dialog());
  guard.Block();
  EXPECT_TRUE(guard.ShouldSuppress());
  EXPECT_TRUE(guard.ShouldSuppress());
  EXPECT_EQ(guard.suppressed(), 2);
  // A reload (same origin) does not lift it.
  guard.OnNavigated("https://a.example");
  EXPECT_TRUE(guard.ShouldSuppress());
  // Another site does.
  guard.OnNavigated("https://b.example");
  EXPECT_FALSE(guard.blocked());
  EXPECT_FALSE(guard.page_had_dialog());
  EXPECT_FALSE(guard.ShouldSuppress());
  guard.Block();
  guard.Allow();
  EXPECT_FALSE(guard.ShouldSuppress());
}

TEST(PageBasicsDialogs, Origins) {
  EXPECT_EQ(OriginOf("https://User@Example.org:8443/a?b#c"), "https://example.org:8443");
  EXPECT_EQ(OriginOf("http://127.0.0.1:5000/menu"), "http://127.0.0.1:5000");
  EXPECT_EQ(OriginOf("file:///C:/x.html"), "file://");
  EXPECT_EQ(OriginOf("veyra://newtab/"), "");
  EXPECT_EQ(OriginOf("about:blank"), "");
}

}  // namespace
}  // namespace veyra::page_basics
