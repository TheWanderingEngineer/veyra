// Page basics without CEF: what Veyra changes in Chromium's own context menu,
// where links opened in a special way go, and when JavaScript dialogs of a
// page are suppressed. The CEF glue is app/core/veyra_window_page.cc.
//
// Chrome-style tabs (ADR-0002) show Chromium's native context menu, but each
// tab is a CEF browser in a native child window, not a tab of a Chrome
// window. Verified with CEF 158 (--veyra-basics-test): "Open link in new tab"
// worked only through a stray Chrome window that Veyra adopted, "Open link in
// new window" landed in the same window, "Open link in incognito window" was
// lost, "Search Google for ..." and "Search image with Google" went to Google
// whatever the profile's engine, and "View page source" opened the page
// itself. Everything else of the menu (copy/paste, save, print, inspect,
// spell-check suggestions, back/forward/reload) works as in Chrome.
//
// Unit tested in tests/unit/page_basics_test.cc.
//
// Covers: CTX-001, CTX-002, PRF-005, INC-001, UI-032

#pragma once

#include <cstdint>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace veyra::page_basics {

// ---------------------------------------------------------------------------
// Context menus (CTX-001, CTX-002, PRF-005)

// Veyra's own menu commands (CEF's user range, MENU_ID_USER_FIRST = 26500).
enum Command : int {
  kCmdSearchSelection = 26500,  // Replaces "Search Google for ...".
  kCmdViewSource = 26501,       // Replaces "View page source".
  kCmdViewFrameSource = 26502,  // Replaces "View frame source".
  kCmdOpenLinkInProfile = 26503,  // The submenu.
  kCmdBlockDialogs = 26504,     // UI-032: "Block dialogs from this page".
  kCmdAllowDialogs = 26505,     // UI-032: undo it.
  kCmdFeatureMenu = 26506,      // A feature's submenu (FeatureHost PageMenu).
  kCmdOpenLinkInSplit = 26507,  // WS-001: "Open link in split view" (ContextMenuInput::link_split).
  // One per profile of ContextMenuInput::profiles, in that order.
  kCmdOpenLinkInProfileFirst = 26510,
  kCmdOpenLinkInProfileLast = 26549,
  // One per item of ContextMenuInput::feature_menu_items, in that order.
  kCmdFeatureMenuFirst = 26550,
  kCmdFeatureMenuLast = 26569,
  // One per item of ContextMenuInput::feature_items (RL-001), in that order.
  kCmdFeatureItemFirst = 26570,
  kCmdFeatureItemLast = 26579,
  // One per item of ContextMenuInput::selection_items then page_items
  // (Feature::PageMenuItems, TRN-004/006), in that order.
  kCmdFeatureExtraFirst = 26580,
  kCmdFeatureExtraLast = 26589,
};

// A menu as far as these rules need it. Implemented over CefMenuModel by the
// glue and over a plain vector by the unit tests. Insert*At(Count()) appends.
class MenuModel {
 public:
  enum class Kind { kCommand, kCheck, kRadio, kSeparator, kSubMenu };
  virtual ~MenuModel() = default;
  virtual size_t Count() const = 0;
  virtual int IdAt(size_t index) const = 0;
  virtual Kind KindAt(size_t index) const = 0;
  // The submenu at |index| (null if it is not one).
  virtual std::unique_ptr<MenuModel> SubMenuAt(size_t index) = 0;
  virtual void RemoveAt(size_t index) = 0;
  virtual void InsertItemAt(size_t index, int id, const std::string& label) = 0;
  virtual void InsertSeparatorAt(size_t index) = 0;
  // Inserts an empty submenu and returns it.
  virtual std::unique_ptr<MenuModel> InsertSubMenuAt(size_t index, int id,
                                                     const std::string& label) = 0;
  virtual std::string LabelAt(size_t index) const = 0;
  // Relabels an item (its command stays). CEF ignores new command ids for
  // Chromium's own items, so items Veyra takes over are removed and
  // inserted again instead.
  virtual void SetLabelAt(size_t index, const std::string& label) = 0;
};

struct ProfileChoice {
  int64_t id = 0;
  std::string name;
};

// What the menu is for (from CefContextMenuParams and the window).
struct ContextMenuInput {
  bool has_link = false;
  // The link can be opened elsewhere (http, https, ftp, file, data and
  // blob are not; javascript: never).
  bool link_openable = false;
  std::string selection;      // Selected text (empty: none).
  std::string engine_name;    // The profile's default engine, for labels.
  bool in_frame = false;      // Right-clicked inside a subframe.
  bool is_private = false;    // A private window (INC-001).
  // Profiles a link can be opened in (the window's own profile is not
  // listed for normal windows; every profile is for private windows).
  std::vector<ProfileChoice> profiles;
  // UI-032: the page showed a JavaScript dialog / its dialogs are blocked.
  bool page_had_dialog = false;
  bool dialogs_blocked = false;
  // A feature's submenu (SYNC-012 "Send page / link to device"): at the end
  // of the page menu, or after the link items of a link menu; shown when the
  // label and at least one item are set.
  std::string feature_menu_label;
  std::vector<std::string> feature_menu_items;
  // Plain feature items (Feature::PageContextItems, e.g. "Add page to reading
  // list"): before the feature submenu, in the page menu or after the link
  // items of a link menu.
  std::vector<std::string> feature_items;
  // Features' selection and page items (Feature::PageMenuItems, TRN-004/006):
  // after the selection's search item, and at the end of the page menu.
  std::vector<std::string> selection_items;
  std::vector<std::string> page_items;
  // WS-001: "Open link in split view" after "Open link in new tab" (an
  // openable link in a tab that can be split).
  bool link_split = false;
};

// Chromium items removed from the menu: they reach Google (Lens, Google
// image search, translate, enhanced spell check, Google image
// descriptions), need Chrome UI Veyra does not have (reading list, side
// panel, split view, send to devices, Chrome's profile list, web apps,
// Chrome settings), or are replaced by Veyra's own item.
bool IsRemovedChromeCommand(int id);

// Edits Chromium's menu |model| in place (submenus included):
//  - removes IsRemovedChromeCommand items;
//  - "Search Google for ..." becomes kCmdSearchSelection "Search <engine>
//    for “<selection>”" (removed without a selection or engine);
//  - "View page source" / "View frame source" become kCmdViewSource /
//    kCmdViewFrameSource (Veyra opens view-source: as one of its tabs);
//  - "Open link in incognito window" reads "Open link in private window"
//    (gone in a private window, where every link stays private anyway);
//  - a "Open link in profile" submenu after the link items when there are
//    other profiles (PRF-005);
//  - "Block dialogs from this page" / "Allow dialogs from this page" on the
//    page menu once the page showed a dialog (UI-032);
//  - a feature's submenu (feature_menu_label, e.g. "Send page to device",
//    SYNC-012) at the end of the page menu, or after the link items (and the
//    profile submenu) of a link menu;
//  - no leading, trailing or doubled separators.
void AdjustContextMenu(MenuModel& model, const ContextMenuInput& input);

// "Search <engine> for “<text>”": whitespace collapsed, at most
// kMaxSelectionLabel characters of the selection (UTF-8 aware, "…" after a
// cut). |engine_name| empty: "Search the web for “…”".
inline constexpr size_t kMaxSelectionLabel = 32;
std::string SearchSelectionLabel(std::string_view engine_name, std::string_view selection);

// A short engine name from a search template ("https://duckduckgo.com/?q=
// {q}" -> "DuckDuckGo" for engines Veyra knows, else the host without
// "www."). Empty for an empty or malformed template.
std::string EngineNameFromTemplate(std::string_view search_template);

// True if a link with this URL may be opened in another tab / window /
// profile from the menu (http, https, ftp, file, data:, blob: never
// javascript:, chrome:, veyra: ...).
bool IsOpenableLinkUrl(std::string_view url);

// The profile id for a kCmdOpenLinkInProfileFirst.. command, or 0.
int64_t ProfileForCommand(int command_id, const std::vector<ProfileChoice>& profiles);

// The item index for a kCmdFeatureMenuFirst.. command (-1 for other ids).
int FeatureMenuIndex(int command_id);
// The item index for a kCmdFeatureItemFirst.. command (-1 for other ids).
int FeatureItemIndex(int command_id);
// The item index (selection_items then page_items) for a
// kCmdFeatureExtraFirst.. command (-1 for other ids).
int FeatureExtraIndex(int command_id);

// ---------------------------------------------------------------------------
// Links opened in a special way (middle click, Shift+click, Chromium's
// "Open link in ..." items, files dropped on a page).

// Chromium's WindowOpenDisposition values that matter here (same numbers as
// cef_window_open_disposition_t).
enum class Disposition : int {
  kUnknown = 0,
  kCurrentTab = 1,
  kSingletonTab = 2,
  kNewForegroundTab = 3,
  kNewBackgroundTab = 4,
  kNewPopup = 5,
  kNewWindow = 6,
  kSaveToDisk = 7,
  kOffTheRecord = 8,
  kIgnoreAction = 9,
  kSwitchToTab = 10,
  kNewPictureInPicture = 11,
  kNewSplitView = 12,
};

enum class LinkTarget {
  kDefault,          // Let Chromium handle it (current tab, popups, ...).
  kForegroundTab,    // A tab of this window, activated.
  kBackgroundTab,    // A tab of this window, not activated.
  kNewWindow,        // A new window of the same kind (private stays private).
  kPrivateWindow,    // The profile's private window (new one if none).
};

// Where a link opened with |disposition| goes. Never a Chrome window: a tab
// Chromium would put into a tab strip of its own lands in this window.
LinkTarget RouteDisposition(Disposition disposition);

// ---------------------------------------------------------------------------
// JavaScript dialogs (UI-032)

// Per tab: which origin's dialogs the user blocked ("Block dialogs from
// this page"). A block lasts while the tab stays on that origin (reloads
// and same-site navigation included, so a page cannot reload its way out)
// and ends when the tab navigates to another origin.
class DialogGuard {
 public:
  // A main-frame navigation of the tab committed |origin|.
  void OnNavigated(const std::string& origin);
  // A dialog from the tab (main frame or any subframe): true if it must be
  // suppressed (the page sees alert() return at once, confirm() false,
  // prompt() null).
  bool ShouldSuppress();
  // The page showed a dialog since the tab arrived on its origin.
  bool page_had_dialog() const { return dialogs_ > 0; }
  void Block();    // The current origin.
  void Allow();
  bool blocked() const { return blocked_; }
  int suppressed() const { return suppressed_; }  // Tests.

 private:
  std::string origin_;
  bool blocked_ = false;
  int dialogs_ = 0;
  int suppressed_ = 0;
};

// "scheme://host[:port]" of an http(s)/file URL ("file://" for files),
// empty otherwise.
std::string OriginOf(std::string_view url);

}  // namespace veyra::page_basics
