// Covers: TB-004, BMK-002, UI-009, A11Y-002 (see bookmarks_bar_view.h).

#include "app/core/bookmarks_bar_view.h"

#include <algorithm>

#include "app/core/window_layout.h"
#include "app/platform/window_frame.h"
#include "include/base/cef_callback.h"
#include "include/cef_image.h"
#include "include/views/cef_box_layout.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra {
namespace {

using bookmarks_bar::Glyph;
using bookmarks_bar::Item;

// View ids of the bar's own buttons (only looked up here).
constexpr int kChevronId = 6999;
constexpr int kItemIdBase = 7000;
// Menu command ids: kMenuIdBase + index into menu_entries_.
constexpr int kMenuIdBase = 1000;
constexpr size_t kMaxMenuEntries = 3000;
constexpr size_t kMaxOpenAll = 50;
constexpr int kInset = 6;  // Left/right padding of the row (DIP).
// Same face and size as the title strip (UI-003: 12 px is --text-sm).
constexpr char kFont[] = "Segoe UI Variable Text, Segoe UI, system-ui, 12px";
constexpr float kScales[] = {1.0f, 1.25f, 1.5f, 1.75f, 2.0f, 2.5f, 3.0f};
constexpr char kHint[] = "Bookmarks you add to the bookmarks bar appear here";

CefRefPtr<CefImage> GlyphImage(Glyph glyph, uint32_t argb) {
  struct Entry {
    Glyph glyph;
    uint32_t argb;
    CefRefPtr<CefImage> image;
  };
  // Never destroyed: CEF objects must not be released after CefShutdown.
  static auto* const cache = new std::vector<Entry>();
  for (const Entry& e : *cache) {
    if (e.glyph == glyph && e.argb == argb) return e.image;
  }
  CefRefPtr<CefImage> image = CefImage::CreateImage();
  for (float scale : kScales) {
    const int size = static_cast<int>(bookmarks_bar::kIconSize * scale + 0.5f);
    const std::vector<uint32_t> pixels = bookmarks_bar::DrawGlyph(glyph, size, argb);
    image->AddBitmap(scale, size, size, CEF_COLOR_TYPE_BGRA_8888, CEF_ALPHA_TYPE_PREMULTIPLIED,
                     pixels.data(), pixels.size() * 4);
  }
  if (cache->size() >= 12) cache->erase(cache->begin());
  cache->push_back({glyph, argb, image});
  return image;
}

// Menu labels treat '&' as a mnemonic marker.
std::string MenuLabel(const Item& item) {
  std::string out;
  for (char c : bookmarks_bar::Label(item)) {
    out.push_back(c);
    if (c == '&') out.push_back('&');
  }
  return out;
}

int CountUrls(const std::vector<Item>& items) {
  int n = 0;
  for (const Item& i : items) n += i.folder ? 0 : 1;
  return n;
}

}  // namespace

// The row: preferred height only (its width never widens the window), and
// re-fits the items whenever its bounds change.
class BookmarksBarView::RowDelegate : public CefPanelDelegate {
 public:
  RowDelegate(std::weak_ptr<BookmarksBarView> bar, int height, bool fits)
      : bar_(std::move(bar)), height_(height), fits_(fits) {}
  // Width 1, not 0: CEF treats a size with a zero side as "no preference".
  CefSize GetPreferredSize(CefRefPtr<CefView> view) override { return CefSize(1, height_); }
  void OnLayoutChanged(CefRefPtr<CefView> view, const CefRect& new_bounds) override {
    if (!fits_) return;
    if (auto bar = bar_.lock()) bar->Fit();
  }

 private:
  std::weak_ptr<BookmarksBarView> bar_;
  const int height_;
  const bool fits_;
  IMPLEMENT_REFCOUNTING(RowDelegate);
};

class BookmarksBarView::ButtonDelegate : public CefMenuButtonDelegate {
 public:
  explicit ButtonDelegate(std::weak_ptr<BookmarksBarView> bar) : bar_(std::move(bar)) {}
  void OnButtonPressed(CefRefPtr<CefButton> button) override {}
  void OnMenuButtonPressed(CefRefPtr<CefMenuButton> button, const CefPoint& screen_point,
                           CefRefPtr<CefMenuButtonPressedLock> lock) override {
    if (auto bar = bar_.lock()) bar->OnPressed(button->GetID(), screen_point);
  }

 private:
  std::weak_ptr<BookmarksBarView> bar_;
  IMPLEMENT_REFCOUNTING(ButtonDelegate);
};

class BookmarksBarView::MenuDelegate : public CefMenuModelDelegate {
 public:
  explicit MenuDelegate(std::weak_ptr<BookmarksBarView> bar) : bar_(std::move(bar)) {}
  void ExecuteCommand(CefRefPtr<CefMenuModel> menu_model, int command_id,
                      cef_event_flags_t event_flags) override {
    if (auto bar = bar_.lock()) bar->OnMenuCommand(command_id, event_flags);
  }

 private:
  std::weak_ptr<BookmarksBarView> bar_;
  IMPLEMENT_REFCOUNTING(MenuDelegate);
};

// static
std::shared_ptr<BookmarksBarView> BookmarksBarView::Create(Callbacks callbacks,
                                                           bool private_window) {
  std::shared_ptr<BookmarksBarView> bar(new BookmarksBarView(std::move(callbacks), private_window));
  bar->Build();
  return bar;
}

BookmarksBarView::BookmarksBarView(Callbacks callbacks, bool private_window)
    : callbacks_(std::move(callbacks)), private_window_(private_window) {}

BookmarksBarView::~BookmarksBarView() = default;

void BookmarksBarView::Build() {
  CEF_REQUIRE_UI_THREAD();
  const std::weak_ptr<BookmarksBarView> weak = weak_from_this();
  button_delegate_ = new ButtonDelegate(weak);
  menu_delegate_ = new MenuDelegate(weak);

  panel_ = CefPanel::CreatePanel(nullptr);
  CefBoxLayoutSettings column;
  column.horizontal = false;
  column.cross_axis_alignment = CEF_AXIS_ALIGNMENT_STRETCH;
  panel_->SetToBoxLayout(column);

  row_ = CefPanel::CreatePanel(new RowDelegate(weak, bookmarks_bar::kBarHeight - 1, true));
  CefBoxLayoutSettings row;
  row.horizontal = true;
  row.cross_axis_alignment = CEF_AXIS_ALIGNMENT_CENTER;
  row.between_child_spacing = bookmarks_bar::kItemSpacing;
  row.inside_border_insets = {0, kInset, 0, kInset};
  row_->SetToBoxLayout(row);
  // The rule between the bar and the page (UI-005: one hairline, like the
  // sidebar's edge).
  rule_ = CefPanel::CreatePanel(new RowDelegate(weak, 1, false));
  panel_->AddChildView(row_);
  panel_->AddChildView(rule_);

  hint_ = CefLabelButton::CreateLabelButton(button_delegate_, kHint);
  hint_->SetEnabled(false);
  hint_->SetFocusable(false);
  hint_->SetInkDropEnabled(false);
  spacer_ = CefPanel::CreatePanel(nullptr);
  chevron_ = CefMenuButton::CreateMenuButton(button_delegate_, CefString());
  chevron_->SetID(kChevronId);
  chevron_->SetAccessibleName("More bookmarks");
  chevron_->SetTooltipText("More bookmarks");
  chevron_->SetMinimumSize(CefSize(bookmarks_bar::kItemHeight, bookmarks_bar::kItemHeight));
  chevron_->SetHorizontalAlignment(CEF_HORIZONTAL_ALIGNMENT_CENTER);
  chevron_->SetFocusable(true);
  Rebuild();
}

void BookmarksBarView::SetItems(std::vector<Item> items) {
  if (items == items_) return;
  items_ = std::move(items);
  Rebuild();
}

void BookmarksBarView::Rebuild() {
  CEF_REQUIRE_UI_THREAD();
  row_->RemoveAllChildViews();
  buttons_.clear();
  button_favicons_.clear();
  for (size_t i = 0; i < items_.size(); ++i) {
    const Item& item = items_[i];
    CefRefPtr<CefMenuButton> b =
        CefMenuButton::CreateMenuButton(button_delegate_, bookmarks_bar::Label(item));
    b->SetID(kItemIdBase + static_cast<int>(i));
    b->SetHorizontalAlignment(CEF_HORIZONTAL_ALIGNMENT_LEFT);
    b->SetFocusable(true);  // A11Y-002: reachable by keyboard, with the Views focus ring.
    b->SetMinimumSize(CefSize(0, bookmarks_bar::kItemHeight));
    b->SetMaximumSize(CefSize(bookmarks_bar::kItemMaxWidth, bookmarks_bar::kItemHeight));
    b->SetAccessibleName(bookmarks_bar::Label(item) + (item.folder ? ", folder" : ""));
    b->SetTooltipText(item.folder ? bookmarks_bar::Label(item, 200)
                                  : bookmarks_bar::Label(item, 200) + "\n" + item.url.substr(0, 300));
    std::string favicon;
    b->SetImage(CEF_BUTTON_STATE_NORMAL, IconFor(item, &favicon));
    row_->AddChildView(b);
    buttons_.push_back(b);
    button_favicons_.push_back(std::move(favicon));
  }
  // UI-009: an empty bar says what it is for instead of being a blank strip.
  hint_->SetVisible(items_.empty());
  row_->AddChildView(hint_);
  row_->AddChildView(spacer_);
  row_->AddChildView(chevron_);
  if (CefRefPtr<CefLayout> layout = row_->GetLayout()) {
    if (CefRefPtr<CefBoxLayout> box = layout->AsBoxLayout()) box->SetFlexForView(spacer_, 1);
  }
  chevron_->SetVisible(false);
  first_hidden_ = items_.size();
  ApplyColors();
  row_->Layout();
  Fit();
}

void BookmarksBarView::SetColors(uint32_t background, uint32_t text) {
  background_ = background;
  text_ = text;
  // Always re-applied: a theme change resets every view's colors and fonts.
  ApplyColors();
}

void BookmarksBarView::ApplyColors() {
  if (!panel_) return;
  panel_->SetBackgroundColor(background_);
  row_->SetBackgroundColor(background_);
  rule_->SetBackgroundColor(window::WithAlpha(text_, 0x1F));
  const uint32_t transparent = window::WithAlpha(background_, 0);
  auto style = [&](CefRefPtr<CefLabelButton> b) {
    b->SetFontList(kFont);
    b->SetBackgroundColor(transparent);
    b->SetEnabledTextColors(text_);
    b->SetTextColor(CEF_BUTTON_STATE_DISABLED, window::WithAlpha(text_, 0xA6));
  };
  for (size_t i = 0; i < buttons_.size(); ++i) {
    style(buttons_[i]);
    // The hover/press highlight is derived from the background at this point.
    buttons_[i]->SetInkDropEnabled(true);
    if (items_[i].folder || button_favicons_[i].empty()) {
      buttons_[i]->SetImage(CEF_BUTTON_STATE_NORMAL, IconFor(items_[i], nullptr));
    }
  }
  style(hint_);
  style(chevron_);
  chevron_->SetInkDropEnabled(true);
  chevron_->SetImage(CEF_BUTTON_STATE_NORMAL,
                     GlyphImage(Glyph::kChevron, window::WithAlpha(text_, 0xCC)));
}

CefRefPtr<CefImage> BookmarksBarView::IconFor(const Item& item, std::string* favicon_out) {
  const uint32_t tint = window::WithAlpha(text_, 0xB3);
  if (item.folder) return GlyphImage(Glyph::kFolder, tint);
  const std::string favicon = callbacks_.favicon ? callbacks_.favicon(item.url) : std::string();
  if (std::optional<std::string> png = bookmarks_bar::PngFromDataUrl(favicon)) {
    // A 32 px favicon is the 2x representation of a 16 DIP icon.
    const float scale = static_cast<float>(bookmarks_bar::PngWidth(*png)) / bookmarks_bar::kIconSize;
    CefRefPtr<CefImage> image = CefImage::CreateImage();
    if (image->AddPNG(std::max(scale, 0.25f), png->data(), png->size())) {
      if (favicon_out) *favicon_out = favicon;
      return image;
    }
  }
  return GlyphImage(Glyph::kPage, tint);
}

void BookmarksBarView::RefreshIcons() {
  for (size_t i = 0; i < buttons_.size(); ++i) {
    if (items_[i].folder) continue;
    const std::string favicon = callbacks_.favicon ? callbacks_.favicon(items_[i].url) : std::string();
    if (favicon == button_favicons_[i]) continue;
    std::string shown;
    buttons_[i]->SetImage(CEF_BUTTON_STATE_NORMAL, IconFor(items_[i], &shown));
    button_favicons_[i] = std::move(shown);
  }
}

void BookmarksBarView::Fit() {
  if (fitting_ || !row_ || buttons_.empty()) return;
  const CefRect bounds = row_->GetBounds();
  if (bounds.width <= 0) return;
  fitting_ = true;
  std::vector<int> widths;
  widths.reserve(buttons_.size());
  for (const auto& b : buttons_) widths.push_back(b->GetPreferredSize().width);
  const size_t n = bookmarks_bar::FitCount(widths, bounds.width - 2 * kInset,
                                           bookmarks_bar::kItemSpacing,
                                           chevron_->GetPreferredSize().width);
  bool changed = false;
  for (size_t i = 0; i < buttons_.size(); ++i) {
    const bool visible = i < n;
    if (buttons_[i]->IsVisible() != visible) {
      buttons_[i]->SetVisible(visible);
      changed = true;
    }
  }
  const bool more = n < buttons_.size();
  if (chevron_->IsVisible() != more) {
    chevron_->SetVisible(more);
    changed = true;
  }
  first_hidden_ = n;
  if (changed) row_->Layout();
  fitting_ = false;
}

CefRefPtr<CefMenuButton> BookmarksBarView::ButtonAt(size_t index) const {
  return index < buttons_.size() ? buttons_[index] : nullptr;
}

void BookmarksBarView::OnPressed(int view_id, const CefPoint& screen_point) {
  if (view_id == kChevronId) {
    const std::vector<Item> rest(items_.begin() + std::min(first_hidden_, items_.size()), items_.end());
    chevron_->ShowMenu(BuildFolderMenu(rest), screen_point, CEF_MENU_ANCHOR_TOPRIGHT);
    return;
  }
  const int index = view_id - kItemIdBase;
  CefRefPtr<CefMenuButton> button = index >= 0 ? ButtonAt(static_cast<size_t>(index)) : nullptr;
  if (!button) return;
  const Item& item = items_[static_cast<size_t>(index)];
  if (pending_context_ == index) {
    pending_context_ = -1;
    button->ShowMenu(BuildContextMenu(item), pending_point_, CEF_MENU_ANCHOR_TOPLEFT);
    return;
  }
  pending_context_ = -1;
  if (item.folder) {
    button->ShowMenu(BuildFolderMenu(item.children), screen_point, CEF_MENU_ANCHOR_TOPLEFT);
    return;
  }
  OpenItem(item, platform::CurrentEventModifiers());
}

void BookmarksBarView::OpenItem(const Item& item, uint32_t flags) {
  if (item.folder || item.url.empty() || !callbacks_.open) return;
  const bool primary = (flags & (EVENTFLAG_CONTROL_DOWN | EVENTFLAG_COMMAND_DOWN)) != 0;
  const bool shift = (flags & EVENTFLAG_SHIFT_DOWN) != 0;
  Open where = Open::kCurrentTab;
  if (primary) {
    where = shift ? Open::kForegroundTab : Open::kBackgroundTab;
  } else if (shift) {
    where = Open::kNewWindow;
  } else if (flags & EVENTFLAG_MIDDLE_MOUSE_BUTTON) {
    where = Open::kBackgroundTab;
  }
  callbacks_.open(item.url, where);
}

int BookmarksBarView::AddEntry(Action action, const Item& item) {
  Item copy = item;
  if (action != Action::kOpenAll) copy.children.clear();
  menu_entries_.push_back({action, std::move(copy)});
  return kMenuIdBase + static_cast<int>(menu_entries_.size() - 1);
}

void BookmarksBarView::AddFolderEntries(CefRefPtr<CefMenuModel> menu, const std::vector<Item>& items,
                                        int depth) {
  for (const Item& child : items) {
    if (menu_entries_.size() >= kMaxMenuEntries) return;
    if (child.folder) {
      CefRefPtr<CefMenuModel> sub = menu->AddSubMenu(AddEntry(Action::kEdit, child), MenuLabel(child));
      if (!sub) continue;
      if (depth + 1 < bookmarks_bar::kMaxDepth) AddFolderEntries(sub, child.children, depth + 1);
      if (sub->GetCount() == 0) {
        const int id = AddEntry(Action::kEdit, child);
        sub->AddItem(id, "(empty)");
        sub->SetEnabled(id, false);
      }
    } else {
      menu->AddItem(AddEntry(Action::kOpen, child), MenuLabel(child));
    }
  }
}

CefRefPtr<CefMenuModel> BookmarksBarView::BuildFolderMenu(const std::vector<Item>& items) {
  menu_entries_.clear();
  CefRefPtr<CefMenuModel> menu = CefMenuModel::CreateMenuModel(menu_delegate_);
  AddFolderEntries(menu, items, 0);
  if (menu->GetCount() == 0) {
    const int id = AddEntry(Action::kEdit, Item{});
    menu->AddItem(id, "(empty)");
    menu->SetEnabled(id, false);
  }
  return menu;
}

CefRefPtr<CefMenuModel> BookmarksBarView::BuildContextMenu(const Item& item) {
  menu_entries_.clear();
  CefRefPtr<CefMenuModel> menu = CefMenuModel::CreateMenuModel(menu_delegate_);
  if (item.folder) {
    const int urls = CountUrls(item.children);
    const int id = AddEntry(Action::kOpenAll, item);
    menu->AddItem(id, "Open all in new tabs (" + std::to_string(urls) + ")");
    menu->SetEnabled(id, urls > 0);
  } else {
    menu->AddItem(AddEntry(Action::kOpenNewTab, item), "Open in new tab");
    menu->AddItem(AddEntry(Action::kOpenNewWindow, item),
                  private_window_ ? "Open in new private window" : "Open in new window");
    if (!private_window_) menu->AddItem(AddEntry(Action::kOpenPrivate, item), "Open in private window");
  }
  menu->AddSeparator();
  menu->AddItem(AddEntry(Action::kEdit, item), "Edit...");
  menu->AddItem(AddEntry(Action::kDelete, item), "Delete");
  return menu;
}

void BookmarksBarView::OnMenuCommand(int command_id, uint32_t event_flags) {
  const int index = command_id - kMenuIdBase;
  if (index < 0 || static_cast<size_t>(index) >= menu_entries_.size()) return;
  const MenuEntry entry = menu_entries_[static_cast<size_t>(index)];
  const Item& item = entry.item;
  auto open = [&](Open where) {
    if (!item.folder && !item.url.empty() && callbacks_.open) callbacks_.open(item.url, where);
  };
  switch (entry.action) {
    case Action::kOpen:
      OpenItem(item, event_flags);
      break;
    case Action::kOpenNewTab:
      open(Open::kForegroundTab);
      break;
    case Action::kOpenNewWindow:
      open(Open::kNewWindow);
      break;
    case Action::kOpenPrivate:
      open(Open::kPrivateWindow);
      break;
    case Action::kOpenAll: {
      size_t opened = 0;
      for (const Item& child : item.children) {
        if (child.folder || child.url.empty() || !callbacks_.open) continue;
        callbacks_.open(child.url, opened == 0 ? Open::kForegroundTab : Open::kBackgroundTab);
        if (++opened >= kMaxOpenAll) break;
      }
      break;
    }
    case Action::kEdit:
      if (item.id && callbacks_.edit) callbacks_.edit(item);
      break;
    case Action::kDelete:
      if (item.id && callbacks_.remove) callbacks_.remove(item.id);
      break;
  }
}

bool BookmarksBarView::OnMouseUp(int button, const CefPoint& screen_dip) {
  if (!panel_ || !panel_->IsDrawn()) return false;
  for (size_t i = 0; i < buttons_.size() && i < first_hidden_; ++i) {
    const CefRect r = buttons_[i]->GetBoundsInScreen();
    if (screen_dip.x < r.x || screen_dip.y < r.y || screen_dip.x >= r.x + r.width ||
        screen_dip.y >= r.y + r.height) {
      continue;
    }
    if (button == 1) {
      // Middle click: a background tab (folders: nothing, like a plain click
      // would only open their menu).
      OpenItem(items_[i], EVENTFLAG_MIDDLE_MOUSE_BUTTON);
    } else if (button == 2) {
      // The menu shows through the button's own press path (ShowMenu belongs
      // in OnMenuButtonPressed), after the window procedure returned.
      pending_context_ = static_cast<int>(i);
      pending_point_ = screen_dip;
      CefPostTask(TID_UI, base::BindOnce(
                              [](std::weak_ptr<BookmarksBarView> weak, int index) {
                                auto bar = weak.lock();
                                if (!bar || bar->pending_context_ != index) return;
                                if (auto b = bar->ButtonAt(static_cast<size_t>(index))) b->TriggerMenu();
                              },
                              weak_from_this(), static_cast<int>(i)));
    }
    return true;
  }
  return false;
}

// ------------------------------------------------------------------- tests

std::vector<std::string> BookmarksBarView::VisibleLabels() const {
  std::vector<std::string> out;
  for (size_t i = 0; i < buttons_.size(); ++i) {
    if (buttons_[i]->IsVisible()) out.push_back(buttons_[i]->GetText().ToString());
  }
  return out;
}

bool BookmarksBarView::ChevronVisible() const { return chevron_ && chevron_->IsVisible(); }

bool BookmarksBarView::HintVisible() const { return hint_ && hint_->IsVisible(); }

CefRect BookmarksBarView::ItemBoundsInScreen(size_t index) const {
  CefRefPtr<CefMenuButton> b = ButtonAt(index);
  return b && b->IsDrawn() ? b->GetBoundsInScreen() : CefRect();
}

#if VEYRA_TEST_HOOKS
void BookmarksBarView::ClickItemForTest(size_t index, uint32_t modifiers) {
  if (index < items_.size()) OpenItem(items_[index], modifiers);
}

CefRefPtr<CefMenuModel> BookmarksBarView::MenuForTest(size_t index, bool context) {
  if (index == items_.size() && !context) {
    return BuildFolderMenu(
        std::vector<Item>(items_.begin() + std::min(first_hidden_, items_.size()), items_.end()));
  }
  if (index >= items_.size()) return nullptr;
  if (context) return BuildContextMenu(items_[index]);
  return items_[index].folder ? BuildFolderMenu(items_[index].children) : nullptr;
}

void BookmarksBarView::ExecuteForTest(int command_id, uint32_t event_flags) {
  OnMenuCommand(command_id, event_flags);
}

void BookmarksBarView::FocusItemForTest(size_t index) {
  if (CefRefPtr<CefMenuButton> b = ButtonAt(index)) b->RequestFocus();
}
#endif  // VEYRA_TEST_HOOKS

}  // namespace veyra
