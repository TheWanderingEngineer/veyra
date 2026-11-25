// The bookmarks bar of a browser window (TB-004, BMK-002): a thin native
// Views row between the title strip and the page, showing the "Bookmarks bar"
// folder's items (favicon + title; folders as dropdown menus; the items that
// do not fit behind an overflow chevron). A click opens the bookmark in the
// current tab; Ctrl+click or a middle click in a background tab, Ctrl+Shift
// in a foreground tab, Shift in a new window; the right-click menu opens it
// in a new tab, window or private window, edits (bookmark manager) or
// deletes it (Recently deleted, restorable).
//
// Native rather than HTML: a second browser view per window would add a
// renderer process (about 15-20 MB each); this costs a few Views objects
// (docs/adr/0001-browser-ui-technology.md, "Bookmarks bar"). The window
// (app/core/veyra_window_bookmarks_bar.cc) owns it, feeds it the items and
// colors, and forwards middle/right clicks from its window procedure (Views
// buttons only report left clicks).
//
// Covers: TB-004, BMK-002, UI-009 (empty bar hint), A11Y-002 (focusable
// buttons with the Views focus ring)

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "app/core/bookmarks_bar.h"
#include "include/cef_menu_model.h"
#include "include/views/cef_label_button.h"
#include "include/views/cef_menu_button.h"
#include "include/views/cef_panel.h"
#include "veyra_build_config.h"

namespace veyra {

class BookmarksBarView : public std::enable_shared_from_this<BookmarksBarView> {
 public:
  enum class Open { kCurrentTab, kForegroundTab, kBackgroundTab, kNewWindow, kPrivateWindow };

  struct Callbacks {
    std::function<void(const std::string& url, Open where)> open;
    // Edit: open the bookmark manager at the item's folder.
    std::function<void(const bookmarks_bar::Item& item)> edit;
    // Delete: move the item to Recently deleted.
    std::function<void(int64_t id)> remove;
    // A tab's favicon for |url| (PNG data URL) or "".
    std::function<std::string(const std::string& url)> favicon;
  };

  // |private_window|: "Open in new window" already opens a private window,
  // so the menu has no separate private entry.
  static std::shared_ptr<BookmarksBarView> Create(Callbacks callbacks, bool private_window);
  ~BookmarksBarView();

  // The view to put in the window layout (bar row plus a 1 DIP rule below).
  CefRefPtr<CefPanel> panel() const { return panel_; }

  void SetItems(std::vector<bookmarks_bar::Item> items);
  // Window chrome colors (ARGB): the bar matches the title strip.
  void SetColors(uint32_t background, uint32_t text);
  // Favicons may have changed (a tab loaded one).
  void RefreshIcons();

  // A middle (1) or right (2) mouse button went up at |screen_dip|. Returns
  // true if that was over one of the bar's items (then it is handled here).
  bool OnMouseUp(int button, const CefPoint& screen_dip);

  // ------------------------------------------------------------- tests
  // Labels of the items shown (not behind the chevron), in order.
  std::vector<std::string> VisibleLabels() const;
  bool ChevronVisible() const;
  bool HintVisible() const;
  size_t ItemCount() const { return items_.size(); }
  // Item |index| in screen DIP (empty if hidden or out of range).
  CefRect ItemBoundsInScreen(size_t index) const;
#if VEYRA_TEST_HOOKS  // Self-tests only (app/core/bookmarks_bar_selftest.cc).
  // A left click on item |index| with |modifiers| (EVENTFLAG_*) held.
  void ClickItemForTest(size_t index, uint32_t modifiers);
  // The menu a folder item (or the chevron, index = ItemCount()) or the
  // right-click menu would show, built but not shown; run one of its
  // entries with ExecuteForTest.
  CefRefPtr<CefMenuModel> MenuForTest(size_t index, bool context);
  void ExecuteForTest(int command_id, uint32_t event_flags);
  // Gives item |index| the keyboard focus (screenshots of the focus ring).
  void FocusItemForTest(size_t index);
#endif

 private:
  class RowDelegate;
  class ButtonDelegate;
  class MenuDelegate;

  enum class Action { kOpen, kOpenNewTab, kOpenNewWindow, kOpenPrivate, kOpenAll, kEdit, kDelete };
  struct MenuEntry {
    Action action;
    bookmarks_bar::Item item;  // Children dropped for bookmarks.
  };

  BookmarksBarView(Callbacks callbacks, bool private_window);
  void Build();
  void Rebuild();
  void Fit();
  void ApplyColors();
  CefRefPtr<CefImage> IconFor(const bookmarks_bar::Item& item, std::string* favicon_out);
  void OnPressed(int view_id, const CefPoint& screen_point);
  void OnMenuCommand(int command_id, uint32_t event_flags);
  int AddEntry(Action action, const bookmarks_bar::Item& item);
  void AddFolderEntries(CefRefPtr<CefMenuModel> menu, const std::vector<bookmarks_bar::Item>& items,
                        int depth);
  CefRefPtr<CefMenuModel> BuildFolderMenu(const std::vector<bookmarks_bar::Item>& items);
  CefRefPtr<CefMenuModel> BuildContextMenu(const bookmarks_bar::Item& item);
  CefRefPtr<CefMenuButton> ButtonAt(size_t index) const;
  void OpenItem(const bookmarks_bar::Item& item, uint32_t event_flags);

  Callbacks callbacks_;
  const bool private_window_;
  std::vector<bookmarks_bar::Item> items_;
  CefRefPtr<CefPanel> panel_;
  CefRefPtr<CefPanel> row_;
  CefRefPtr<CefPanel> rule_;
  CefRefPtr<CefPanel> spacer_;
  CefRefPtr<CefLabelButton> hint_;
  CefRefPtr<CefMenuButton> chevron_;
  std::vector<CefRefPtr<CefMenuButton>> buttons_;
  std::vector<std::string> button_favicons_;  // What each button's icon shows.
  CefRefPtr<CefMenuButtonDelegate> button_delegate_;
  CefRefPtr<CefMenuModelDelegate> menu_delegate_;
  std::vector<MenuEntry> menu_entries_;
  size_t first_hidden_ = 0;    // Items from here on are behind the chevron.
  int pending_context_ = -1;   // Right-clicked item waiting for its menu.
  CefPoint pending_point_;     // Where it was right-clicked (screen DIP).
  bool fitting_ = false;
  uint32_t background_ = 0xFFF7F7FA;
  uint32_t text_ = 0xFF13121A;
};

}  // namespace veyra
