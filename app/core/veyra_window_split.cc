// Split view (WS-001): two tabs of a window side by side (or one above the
// other), each a real page in its own tab browser. Bridge:
// docs/bridge/splitview.md.
//
// Model: a pair of tabs (app/core/tabs/split_pairs.h) next to each other in
// the strip, the higher one on the left (top). Whenever the active tab is in
// a pair, the window shows both: the active tab is the focused pane, so
// everything that acts on the active tab (address field, reload, back and
// forward, find, zoom, Shields, devtools, the tab menu's page commands) acts
// on the focused pane. A click into the other pane makes it the active tab
// (OnGotFocus). The pair shows as one joined item in the tab list (the
// sidebar's "split" field of each tab; ui/src/styles/split.css).
//
// Layout: window::LayoutSplit (app/core/window_layout.h) cuts the page area
// into the two panes and the divider between them; each tab window is placed
// over its pane (platform::SetTabWindowRect) and the backdrop below them
// (platform::SplitBackdrop) draws the page area's background, the focused
// pane's accent ring, the divider's handle and, while a tab from the tab list
// is dragged over the page area, the drop zone. The backdrop reports divider
// drags (the ratio, saved with the session) and double-clicks (halves).
//
// A page's own full screen shows that pane alone over the whole window (the
// pair comes back when it leaves: Esc). Closing, pinning or moving one tab of
// a pair out of its place ends the pair; moving one row of it moves both (the
// partner follows), dragging one row above the other swaps the panes.
// Session schema v13 keeps the pairs across a restart (app/features/session).
//
// Covers: WS-001

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "app/core/internal_pages.h"
#include "app/core/tabs/split_pairs.h"
#include "app/core/veyra_window.h"
#include "app/core/window_layout.h"
#include "app/platform/split_host.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_parser.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"
#include "veyra_build_config.h"
#if VEYRA_TEST_HOOKS
#include "app/platform/page_test.h"  // split.clickTest (macOS)
#endif

namespace veyra {
namespace {

std::optional<int> SplitIntArg(CefRefPtr<CefDictionaryValue> args, const char* key) {
  if (!args) return std::nullopt;
  if (args->GetType(key) == VTYPE_INT) return args->GetInt(key);
  if (args->GetType(key) == VTYPE_DOUBLE) {
    const double v = args->GetDouble(key);
    if (std::isfinite(v) && std::fabs(v) < 2.0e9) return static_cast<int>(std::lround(v));
  }
  return std::nullopt;
}

CefRect ToCef(const window::Rect& r) { return CefRect(r.x, r.y, r.width, r.height); }

// The drop zone card inside the empty pane: a little room around it.
window::Rect DropCard(const window::Rect& slot, float scale) {
  const int pad = static_cast<int>(std::lround(10 * scale));
  return window::Rect{slot.x + pad, slot.y + pad, std::max(0, slot.width - 2 * pad),
                      std::max(0, slot.height - 2 * pad)};
}

}  // namespace

// ---------------------------------------------------------------------------
// Queries

const tabs::SplitPair* VeyraWindow::ShownSplitPair() const {
  if (!tab_container_ || closing_ || page_fullscreen_tab_) return nullptr;
  const tabs::SplitPair* pair = split_.Find(active_tab_id_);
  if (!pair) return nullptr;
  for (int id : {pair->first, pair->second}) {
    const auto it = std::find_if(tabs_.begin(), tabs_.end(), [id](const auto& t) { return t && t->id == id; });
    if (it == tabs_.end() || (*it)->closing) return nullptr;
  }
  return pair;
}

int VeyraWindow::SplitPartnerShown() const {
  const tabs::SplitPair* pair = ShownSplitPair();
  return pair ? pair->Other(active_tab_id_) : 0;
}

void VeyraWindow::FillSplitState(CefRefPtr<CefDictionaryValue> out, const Tab& tab) const {
  const tabs::SplitPair* pair = split_.Find(tab.id);
  if (!pair) return;
  out->SetString("split", pair->first == tab.id ? "first" : "second");
  if (pair->vertical) out->SetBool("splitVertical", true);
}

std::vector<const tabs::TabStripModel*> VeyraWindow::SplitStrips() const {
  std::vector<const tabs::TabStripModel*> out{&strip_};
  for (const auto& [space, parked] : parked_spaces_) out.push_back(&parked.strip);
  return out;
}

void VeyraWindow::FillSplitInfo(TabInfo& info) const {
  const tabs::SplitPair* pair = split_.Find(info.tab_id);
  if (!pair) return;
  info.split = split_.SavedNumber(SplitStrips(), info.tab_id);
  info.split_ratio = pair->ratio;
  info.split_vertical = pair->vertical;
}

uint32_t VeyraWindow::SplitAccent() const {
  if (split_accent_) return split_accent_;
  // The theme's --accent (ui/src/styles/tokens.css) until the sidebar reports
  // the palette's own (split.colors).
  const int r = (chrome_bg_ >> 16) & 0xFF;
  const int g = (chrome_bg_ >> 8) & 0xFF;
  const int b = chrome_bg_ & 0xFF;
  const bool dark = (r * 299 + g * 587 + b * 114) / 1000 < 128;
  return dark ? 0xFFA49BFF : 0xFF4B3FD1;
}

CefRect VeyraWindow::SplitActivePaneClientPx() const {
  const tabs::SplitPair* pair = ShownSplitPair();
  if (!pair || !tab_container_ || !tab_area_) return CefRect();
  const CefSize size = tab_container_->size();
  const int overlay = TabOverlayPx();
  const window::SplitGeometry g = window::LayoutSplit(window::Rect{-overlay, 0, size.width + overlay, size.height},
                                                      pair->ratio, pair->vertical, DeviceScale());
  const window::Rect& pane = active_tab_id_ == pair->first ? g.first : g.second;
  const CefRect area = ClientRectPx(tab_area_);
  return CefRect(area.x + pane.x, area.y + pane.y, pane.width, pane.height);
}

// ---------------------------------------------------------------------------
// Layout

bool VeyraWindow::LayoutSplitPanes() {
  if (!tab_container_) return false;
  int first = 0;
  int second = 0;
  int ratio = window::kSplitRatioDefault;
  bool vertical = false;
  int empty_side = -1;  // A drop preview: the pane (0 / 1) the dragged tab would take.
  if (const tabs::SplitPair* pair = ShownSplitPair()) {
    first = pair->first;
    second = pair->second;
    ratio = pair->ratio;
    vertical = pair->vertical;
  }
  if (split_drop_tab_ && split_drop_zone_ != 0 && !page_fullscreen_tab_ && !closing_) {
    // A tab of the list is dragged over an edge of the page area: the active
    // page makes room on the other side.
    if (const Tab* active = FindTabById(active_tab_id_); active && !active->closing) {
      first = split_drop_zone_ < 0 ? 0 : active_tab_id_;
      second = split_drop_zone_ < 0 ? active_tab_id_ : 0;
      empty_side = split_drop_zone_ < 0 ? 0 : 1;
      ratio = window::kSplitRatioDefault;
      vertical = false;
    }
  }
  if (!first && !second) {
    if (split_shown_) {
      split_shown_ = false;
      if (split_backdrop_) split_backdrop_->Hide();
      // The partner shown until now goes; the caller shows the active tab.
      for (const auto& tab : tabs_) {
        if (!tab->browser || tab->closing || tab->id == active_tab_id_) continue;
        platform::SetTabWindowVisible(tab->browser->GetHost()->GetWindowHandle(), false, TabWindowSize());
      }
    }
    return false;
  }
  const CefSize size = tab_container_->size();
  if (size.width <= 0 || size.height <= 0) return false;
  const int overlay = TabOverlayPx();
  const window::Rect area{-overlay, 0, size.width + overlay, size.height};
  const float scale = DeviceScale();
  const window::SplitGeometry g = window::LayoutSplit(area, ratio, vertical, scale);
  // Every other tab hidden first, then the panes placed (no flash of a page
  // at the old size: the tab windows only move).
  for (const auto& tab : tabs_) {
    if (!tab->browser || tab->closing || tab->id == first || tab->id == second) continue;
    platform::SetTabWindowVisible(tab->browser->GetHost()->GetWindowHandle(), false, TabWindowSize());
  }
  auto place = [&](int id, const window::Rect& r) {
    Tab* tab = FindTabById(id);
    if (!tab || tab->closing) return;
    if (!tab->browser) {
      // A restored or sleeping tab: its browser now (OnAfterCreated lays out again).
      if (tab->lazy) EnsureTabCreated(tab);
      return;
    }
    platform::SetTabWindowRect(tab->browser->GetHost()->GetWindowHandle(), ToCef(r));
  };
  if (first) place(first, g.first);
  if (second) place(second, g.second);
  if (!split_backdrop_) {
    platform::SplitBackdrop::Callbacks callbacks;
    const int window_id = window_id_;
    callbacks.drag = [window_id](int pos_px, bool done) {
      if (VeyraWindow* w = FromId(window_id)) w->OnSplitDividerDrag(pos_px, done);
    };
    callbacks.reset = [window_id]() {
      if (VeyraWindow* w = FromId(window_id)) w->SetSplitRatio(w->active_tab_id_, window::kSplitRatioDefault, true);
    };
    callbacks.focus = [window_id](int pane) {
      if (VeyraWindow* w = FromId(window_id)) w->FocusSplitPane(pane);
    };
    callbacks.pressed = [window_id](int pane) {
      // Not while the link preview's card lies over the panes (the press is in the card).
      VeyraWindow* w = FromId(window_id);
      if (!w || w->closing_ || w->link_preview_) return;
      const tabs::SplitPair* pair = w->ShownSplitPair();
      const int id = !pair ? 0 : pane == 0 ? pair->first : pair->second;
      if (id && id != w->active_tab_id_) w->ActivateTab(id);
    };
    split_backdrop_ = platform::SplitBackdrop::Create(*tab_container_, std::move(callbacks));
  }
  if (split_backdrop_) {
    platform::SplitBackdrop::Look look;
    look.first = ToCef(g.first);
    look.second = ToCef(g.second);
    look.divider = ToCef(g.divider);
    look.vertical = vertical;
    look.scale = scale;
    look.ring_px = std::max(1, static_cast<int>(std::lround(window::kSplitRingDip * scale)));
    look.background = chrome_bg_;
    look.accent = SplitAccent();
    look.grip = window::WithAlpha(chrome_text_, 0x40);
    if (empty_side >= 0) {
      look.focused = -1;
      look.drop = ToCef(DropCard(empty_side == 0 ? g.first_slot : g.second_slot, scale));
    } else {
      look.focused = active_tab_id_ == first ? 0 : 1;
    }
    split_backdrop_->Show(look);
  }
  split_shown_ = true;
  return true;
}

void VeyraWindow::OnSplitDividerDrag(int pos_px, bool done) {
  const tabs::SplitPair* pair = ShownSplitPair();
  if (!pair || !tab_container_) return;
  const CefSize size = tab_container_->size();
  const int overlay = TabOverlayPx();
  const window::Rect area{-overlay, 0, size.width + overlay, size.height};
  const int rel = pair->vertical ? pos_px - area.y : pos_px - area.x;
  const int ratio = window::SplitRatioAt(rel, area, pair->vertical, DeviceScale());
  SetSplitRatio(active_tab_id_, ratio, done);
}

bool VeyraWindow::SetSplitRatio(int tab_id, int ratio, bool save) {
  const tabs::SplitPair* pair = split_.Find(tab_id);
  if (!pair) return false;
  if (tab_container_) {
    const CefSize size = tab_container_->size();
    const int extent = pair->vertical ? size.height : size.width + TabOverlayPx();
    ratio = window::ClampSplitRatio(ratio, extent, pair->vertical, DeviceScale());
  }
  const bool changed = split_.SetRatio(tab_id, ratio);
  if (changed && SplitPartnerShown()) LayoutSplitPanes();
  if (save && (changed || split_ratio_dirty_)) {
    split_ratio_dirty_ = false;
    NotifyStripChanged();  // The session keeps the ratio.
  } else if (changed) {
    split_ratio_dirty_ = true;
  }
  return changed;
}

void VeyraWindow::FocusSplitPane(int pane) {
  const tabs::SplitPair* pair = ShownSplitPair();
  if (!pair) return;
  const int id = pane == 0 ? pair->first : pair->second;
  if (id == active_tab_id_) {
    FocusActiveTab();
    return;
  }
  ActivateTab(id);
}

void VeyraWindow::OnSplitPaneFocused(CefRefPtr<CefBrowser> browser) {
  // A click (or the keyboard) moved the focus into the other pane's page: it
  // becomes the active tab. Posted: Chromium is in the middle of a focus change.
  const int partner = SplitPartnerShown();
  if (!partner || !browser) return;
  const Tab* tab = FindTabById(partner);
  if (!tab || !tab->browser || !tab->browser->IsSame(browser)) return;
  CefPostTask(TID_UI, base::BindOnce(
                          [](CefRefPtr<VeyraWindow> self, int id) {
                            if (self->closing_ || self->SplitPartnerShown() != id) return;
                            self->ActivateTab(id);
                          },
                          CefRefPtr<VeyraWindow>(this), partner));
}

// ---------------------------------------------------------------------------
// Pairs

void VeyraWindow::OnSplitStripChanged() {
  if (split_.empty()) {
    split_last_index_.clear();
    PushSplitState();
    return;
  }
  // The tab the user moved: of a pair pulled apart, the one whose place
  // changed more (moving another tab shifts both alike).
  int anchor = 0;
  int moved = -1;
  for (const tabs::SplitPair& p : split_.pairs()) {
    for (int id : {p.first, p.second}) {
      const auto it = split_last_index_.find(id);
      const int now = strip_.IndexOf(id);
      if (it == split_last_index_.end() || now < 0) continue;
      const int delta = std::abs(now - it->second);
      if (delta > moved) {
        moved = delta;
        anchor = id;
      }
    }
  }
  if (split_anchor_) anchor = split_anchor_;
  split_anchor_ = 0;
  std::vector<int> ended;
  // WS-002: pairs of another space (both tabs parked in its strip) wait for it; a pair split across spaces ends.
  auto kept = [this](const tabs::SplitPair& p) {
    for (const auto& [space, parked] : parked_spaces_) {
      const tabs::TabEntry* a = parked.strip.Find(p.first);
      const tabs::TabEntry* b = parked.strip.Find(p.second);
      if (a || b) return a && b && !a->pinned && !b->pinned;
    }
    return false;
  };
  split_.Normalize(strip_, anchor, &ended, kept);
  split_last_index_.clear();
  for (const tabs::SplitPair& p : split_.pairs()) {
    split_last_index_[p.first] = strip_.IndexOf(p.first);
    split_last_index_[p.second] = strip_.IndexOf(p.second);
  }
  if (!ended.empty() && !closing_) {
    // A pair ended (a tab closed, pinned, moved away): the active tab alone again.
    CefPostTask(TID_UI, base::BindOnce(&VeyraWindow::ApplyTabVisibility, CefRefPtr<VeyraWindow>(this)));
  }
  PushSplitState();
}

CefRefPtr<CefDictionaryValue> VeyraWindow::SplitStateData() const {
  CefRefPtr<CefListValue> pairs = CefListValue::Create();
  for (const tabs::SplitPair& p : split_.pairs()) {
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetInt("first", p.first);
    d->SetInt("second", p.second);
    d->SetBool("vertical", p.vertical);
    pairs->SetDictionary(pairs->GetSize(), d);
  }
  CefRefPtr<CefDictionaryValue> data = CefDictionaryValue::Create();
  data->SetList("pairs", pairs);
  return data;
}

void VeyraWindow::PushSplitState() {
  if (closing_) return;
  CefRefPtr<CefDictionaryValue> data = SplitStateData();
  CefRefPtr<CefValue> value = CefValue::Create();
  value->SetDictionary(data);
  std::string json = CefWriteJSON(value, JSON_WRITER_DEFAULT).ToString();
  if (json == split_state_sent_) return;
  split_state_sent_ = std::move(json);
  PushEvent("split.state", data);
}

int VeyraWindow::EndSplitOf(int id) {
  const int partner = split_.PartnerOf(id);
  if (!partner) return 0;
  const bool shown = SplitPartnerShown() != 0;
  split_.Remove(id);
  split_last_index_.erase(id);
  split_last_index_.erase(partner);
  // The pane left on screen fills the page area again (when the active tab
  // is the one leaving, the caller activates the partner, which does it).
  if (shown && id != active_tab_id_ && !closing_) ApplyTabVisibility();
  PushSplitState();  // The tab list drops the joined look (a close does not always renotify the strip).
  return partner;
}

bool VeyraWindow::SplitTabs(int first, int second, int focus, int anchor) {
  if (closing_ || first == second) return false;
  const tabs::TabEntry* a = strip_.Find(first);
  const tabs::TabEntry* b = strip_.Find(second);
  if (!a || !b || a->pinned || b->pinned) return false;
  if (page_fullscreen_tab_) ExitPageFullscreen();
  // A tab already in a pair leaves it; its old partner stays a normal tab.
  int ratio = window::kSplitRatioDefault;
  bool vertical = false;
  if (const tabs::SplitPair* old = split_.Find(first)) {
    ratio = old->ratio;
    vertical = old->vertical;
  } else if (const tabs::SplitPair* other = split_.Find(second)) {
    ratio = other->ratio;
    vertical = other->vertical;
  }
  split_.Add(first, second, ratio, vertical);
  split_anchor_ = anchor ? anchor : first;
  ++split_opened_;
  NotifyStripChanged();  // Puts the two next to each other (OnSplitStripChanged).
  if (!split_.Find(first)) return false;  // Could not be put together.
  if (focus && focus != active_tab_id_) {
    ActivateTab(focus);
  } else {
    ApplyTabVisibility();
    FocusActiveTab();
  }
  return true;
}

bool VeyraWindow::SeparateSplit(int tab_id) {
  if (!split_.Remove(tab_id)) return false;
  NotifyStripChanged();
  ApplyTabVisibility();
  FocusActiveTab();
  return true;
}

bool VeyraWindow::SwapSplit(int tab_id) {
  const tabs::SplitPair* pair = split_.Find(tab_id);
  if (!pair) return false;
  const int first = pair->first;
  const int second = pair->second;
  // The strip says which side is which: the second moves above the first
  // (OnSplitStripChanged swaps the pair, each pane keeps its size).
  const tabs::TabEntry* a = strip_.Find(first);
  if (!a) return false;
  strip_.Move(second, strip_.IndexOf(first), a->group);
  split_anchor_ = second;
  NotifyStripChanged();
  ApplyTabVisibility();
  return true;
}

bool VeyraWindow::SetSplitVertical(int tab_id, bool vertical) {
  if (!split_.SetVertical(tab_id, vertical)) return false;
  NotifyStripChanged();
  ApplyTabVisibility();
  return true;
}

int VeyraWindow::SplitPartnerFor(int tab_id) const {
  // The most recently shown other tab that can be split (recent_tabs_: most recent last).
  for (auto it = recent_tabs_.rbegin(); it != recent_tabs_.rend(); ++it) {
    if (*it == tab_id) continue;
    const tabs::TabEntry* e = strip_.Find(*it);
    if (!e || e->pinned) continue;
    const auto t = std::find_if(tabs_.begin(), tabs_.end(), [&](const auto& x) { return x && x->id == *it; });
    if (t != tabs_.end() && !(*t)->closing) return *it;
  }
  for (const tabs::TabEntry& e : strip_.tabs()) {
    if (e.id != tab_id && !e.pinned) return e.id;
  }
  return 0;
}

bool VeyraWindow::OpenSplitFor(int tab_id) {
  const tabs::TabEntry* e = strip_.Find(tab_id);
  if (!e || e->pinned || closing_) return false;
  if (tab_id != active_tab_id_) {
    const tabs::TabEntry* active = strip_.Find(active_tab_id_);
    if (active && !active->pinned) {
      // The tab joins the page on screen, on its right, and takes the focus.
      return SplitTabs(active_tab_id_, tab_id, tab_id, active_tab_id_);
    }
    // The page on screen is pinned: the tab with the most recent other one.
    const int partner = SplitPartnerFor(tab_id);
    if (!partner) return false;
    return SplitTabs(partner, tab_id, tab_id, tab_id);
  }
  // The tab on screen: with the most recently used other tab, else a new tab page on the right.
  int partner = 0;
  for (auto it = recent_tabs_.rbegin(); it != recent_tabs_.rend() && !partner; ++it) {
    const tabs::TabEntry* p = strip_.Find(*it);
    if (*it != tab_id && p && !p->pinned && !split_.Find(*it)) partner = *it;
  }
  if (!partner) {
    NewTabOptions options;
    options.activate = false;
    options.group = e->group;
    options.index = strip_.IndexOf(tab_id) + 1;
    partner = InsertNewTab(std::string(kNewTabPageUrl), options);
    if (!partner) return false;
    if (!SplitTabs(tab_id, partner, partner, tab_id)) return false;
    FocusAddressField();  // A new tab page: the address field takes the keys.
    return true;
  }
  return SplitTabs(tab_id, partner, tab_id, tab_id);
}

bool VeyraWindow::ToggleSplit() {
  if (split_.Find(active_tab_id_)) return SeparateSplit(active_tab_id_);
  return OpenSplitFor(active_tab_id_);
}

bool VeyraWindow::OpenLinkInSplit(int opener_id, const std::string& url) {
  const tabs::TabEntry* opener = strip_.Find(opener_id);
  if (!opener || opener->pinned || closing_ || url.empty()) return false;
  NewTabOptions options;
  options.activate = false;
  options.group = opener->group;
  options.index = strip_.IndexOf(opener_id) + 1;
  const int id = InsertNewTab(url, options);
  if (!id) return false;
  // The link takes the other pane: a pair the opener was in gives way.
  return SplitTabs(opener_id, id, id, opener_id);
}

void VeyraWindow::NoteRestoredSplit(int tab_id, const RestoredTab& restored) {
  if (!tab_id || restored.split <= 0 || restored.pinned) return;
  split_restored_.push_back({tab_id, restored.split, restored.split_ratio, restored.split_vertical});
}

void VeyraWindow::RestoreSplits() {
  if (split_restored_.empty()) return;
  split_.Restore(split_restored_);
  split_restored_.clear();
  split_anchor_ = 0;
  // NotifyStripChanged (the caller's) puts each pair back together.
}

// ---------------------------------------------------------------------------
// A tab dragged from the tab list over the page area

int VeyraWindow::SplitDragOver(int tab_id, int x_dip, int y_dip) {
  int zone = 0;
  const tabs::TabEntry* dragged = strip_.Find(tab_id);
  const tabs::TabEntry* active = strip_.Find(active_tab_id_);
  if (dragged && active && !dragged->pinned && !active->pinned && tab_id != active_tab_id_ && tab_area_ &&
      !page_fullscreen_tab_ && x_dip >= 0) {
    const CefRect area = ClientRectPx(tab_area_);
    const float s = DeviceScale();
    // The pointer comes in the sidebar page's coordinates (DIP from its view's corner).
    const CefRect ui = ui_view_ ? ClientRectPx(ui_view_) : CefRect();
    const int x = ui.x + static_cast<int>(std::lround(x_dip * s));
    const int y = ui.y + static_cast<int>(std::lround(y_dip * s));
    const window::SplitZone z = window::SplitDropZoneAt(x, y, window::Rect{area.x, area.y, area.width, area.height});
    zone = z == window::SplitZone::kLeft ? -1 : z == window::SplitZone::kRight ? 1 : 0;
  }
  const int was_tab = split_drop_tab_;
  const int was_zone = split_drop_zone_;
  split_drop_tab_ = zone ? tab_id : 0;
  split_drop_zone_ = zone;
  if (was_tab != split_drop_tab_ || was_zone != split_drop_zone_) ApplyTabVisibility();
  return zone;
}

bool VeyraWindow::SplitDragEnd(int tab_id, bool drop) {
  const int zone = split_drop_tab_ == tab_id ? split_drop_zone_ : 0;
  const bool previewing = split_drop_tab_ != 0;
  split_drop_tab_ = 0;
  split_drop_zone_ = 0;
  if (drop && zone) {
    const int active = active_tab_id_;
    if (zone < 0 ? SplitTabs(tab_id, active, tab_id, active) : SplitTabs(active, tab_id, tab_id, active)) return true;
  }
  if (previewing) ApplyTabVisibility();
  return false;
}

// ---------------------------------------------------------------------------
// Bridge (docs/bridge/splitview.md)

bool VeyraWindow::HandleSplitCommand(const std::string& cmd, CefRefPtr<CefDictionaryValue> args,
                                     CefRefPtr<Callback> callback) {
  auto fail = [&](int code, const char* message) {
    callback->Failure(code, message);
    return true;
  };
  auto ok = [&](bool done) {
    callback->Success(done ? "{\"ok\":true}" : "{\"ok\":false}");
    return true;
  };
  auto tab_arg = [&](const char* key, int* out) {
    const std::optional<int> id = SplitIntArg(args, key);
    if (!id || *id <= 0 || !strip_.Contains(*id)) return false;
    *out = *id;
    return true;
  };
  int id = 0;
  if (cmd == "split.open") {
    // {id, with?}: |id| in a split view with |with|, else with the tab on screen (or the most recent one).
    if (!tab_arg("id", &id)) return fail(404, "unknown tab");
    int with = 0;
    if (args->HasKey("with")) {
      if (!tab_arg("with", &with) || with == id) return fail(404, "unknown tab");
      return ok(SplitTabs(id, with, id, id));
    }
    return ok(OpenSplitFor(id));
  }
  if (cmd == "split.separate") {
    if (!tab_arg("id", &id)) return fail(404, "unknown tab");
    return ok(SeparateSplit(id));
  }
  if (cmd == "split.swap") {
    if (!tab_arg("id", &id)) return fail(404, "unknown tab");
    return ok(SwapSplit(id));
  }
  if (cmd == "split.orientation") {
    if (!tab_arg("id", &id) || args->GetType("vertical") != VTYPE_BOOL) return fail(400, "id and vertical");
    return ok(SetSplitVertical(id, args->GetBool("vertical")));
  }
  if (cmd == "split.setRatio") {
    // {id, ratio: permille}
    const std::optional<int> ratio = SplitIntArg(args, "ratio");
    if (!tab_arg("id", &id) || !ratio || *ratio < 0 || *ratio > 1000) return fail(400, "id and ratio 0..1000");
    if (!split_.Find(id)) return ok(false);
    SetSplitRatio(id, *ratio, true);
    return ok(true);
  }
  if (cmd == "split.dragOver") {
    // {id, x, y}: sidebar pointer position (client DIP); x < 0: back over the list. -> {zone}
    const std::optional<int> x = SplitIntArg(args, "x");
    const std::optional<int> y = SplitIntArg(args, "y");
    if (!tab_arg("id", &id) || !x || !y) return fail(400, "id, x and y");
    const int zone = SplitDragOver(id, *x, *y);
    callback->Success(std::string("{\"ok\":true,\"zone\":\"") +
                      (zone < 0 ? "left" : zone > 0 ? "right" : "none") + "\"}");
    return true;
  }
  if (cmd == "split.dragEnd") {
    // {id, drop}: the pointer was released (drop) or the drag ended elsewhere.
    if (!tab_arg("id", &id)) {
      split_drop_tab_ = 0;
      split_drop_zone_ = 0;
      ApplyTabVisibility();
      return ok(false);
    }
    return ok(SplitDragEnd(id, args->GetType("drop") == VTYPE_BOOL && args->GetBool("drop")));
  }
  if (cmd == "split.state") {
    // The pairs, as the "split.state" event has them (the sidebar asks once at start).
    CefRefPtr<CefValue> value = CefValue::Create();
    value->SetDictionary(SplitStateData());
    callback->Success(CefWriteJSON(value, JSON_WRITER_DEFAULT));
    return true;
  }
  if (cmd == "split.colors") {
    // {accent: "#rrggbb"}: the theme's accent (the focused pane's ring).
    const auto accent = args->GetType("accent") == VTYPE_STRING
                            ? window::ParseHexColor(args->GetString("accent").ToString())
                            : std::nullopt;
    if (!accent) return fail(400, "accent must be #rrggbb");
    if (*accent != split_accent_) {
      split_accent_ = *accent;
      if (split_shown_) LayoutSplitPanes();
    }
    return ok(true);
  }
#if VEYRA_TEST_HOOKS
  if (cmd == "split.stateTest") {
    // Tests: the pairs, what is on screen and where (container pixels).
    CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
    out->SetBool("ok", true);
    out->SetInt("active", active_tab_id_);
    out->SetInt("partner", SplitPartnerShown());
    out->SetBool("shown", split_shown_);
    out->SetBool("backdrop", split_backdrop_ && split_backdrop_->IsVisible());
    out->SetInt("opened", split_opened_);
    out->SetInt("dropTab", split_drop_tab_);
    out->SetInt("dropZone", split_drop_zone_);
    CefRefPtr<CefListValue> pairs = CefListValue::Create();
    for (const tabs::SplitPair& p : split_.pairs()) {
      CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
      d->SetInt("first", p.first);
      d->SetInt("second", p.second);
      d->SetInt("ratio", p.ratio);
      d->SetBool("vertical", p.vertical);
      pairs->SetDictionary(pairs->GetSize(), d);
    }
    out->SetList("pairs", pairs);
    CefRefPtr<CefListValue> windows = CefListValue::Create();
    for (const auto& tab : tabs_) {
      if (!tab->browser || tab->closing) continue;
      const CefWindowHandle h = tab->browser->GetHost()->GetWindowHandle();
      CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
      d->SetInt("id", tab->id);
      d->SetBool("visible", platform::IsTabWindowVisible(h));
      const CefRect r = platform::TabWindowRect(h);
      CefRefPtr<CefListValue> rect = CefListValue::Create();
      rect->SetInt(0, r.x);
      rect->SetInt(1, r.y);
      rect->SetInt(2, r.width);
      rect->SetInt(3, r.height);
      d->SetList("rect", rect);
      windows->SetDictionary(windows->GetSize(), d);
    }
    out->SetList("tabs", windows);
    const CefSize size = tab_container_ ? tab_container_->size() : CefSize();
    out->SetInt("areaWidth", size.width);
    out->SetInt("areaHeight", size.height);
    out->SetDouble("scale", DeviceScale());
    out->SetInt("lastFocusedBrowser", last_focused_browser_id_);
    CefRefPtr<CefValue> value = CefValue::Create();
    value->SetDictionary(out);
    callback->Success(CefWriteJSON(value, JSON_WRITER_DEFAULT));
    return true;
  }
  if (cmd == "split.dividerTest") {
    // Tests: a divider drag to |pos| (container pixels) as the backdrop reports it; "reset": its double-click.
    if (args->GetType("reset") == VTYPE_BOOL && args->GetBool("reset")) {
      SetSplitRatio(active_tab_id_, window::kSplitRatioDefault, true);
      return ok(true);
    }
    const std::optional<int> pos = SplitIntArg(args, "pos");
    if (!pos) return fail(400, "pos");
    OnSplitDividerDrag(*pos, true);
    return ok(true);
  }
  if (cmd == "split.clickTest") {
    // Tests: input posted to the page of pane |pane| (0 / 1) as a click would arrive (this process's own
    // windows only); "backdrop": a click on the pane's ring instead.
    const tabs::SplitPair* pair = ShownSplitPair();
    const std::optional<int> pane = SplitIntArg(args, "pane");
    if (!pair || !pane || (*pane != 0 && *pane != 1)) return fail(400, "no split shown or pane not 0 / 1");
    if (args->GetType("backdrop") == VTYPE_BOOL && args->GetBool("backdrop")) {
      FocusSplitPane(*pane);
      return ok(true);
    }
    const Tab* tab = FindTabById(*pane == 0 ? pair->first : pair->second);
    if (!tab || !tab->browser) return fail(409, "pane has no page");
#if defined(OS_MAC)
    // macOS: a click (posted NSEvents) at the middle of the pane, as mac_input / linkopen do; it lands
    // in the pane's view (Alloy) or the pane's own child window (Chrome style).
    if (!tab_container_ || !tab_area_ || !window_) return fail(409, "no window");
    const CefSize size = tab_container_->size();
    const int overlay = TabOverlayPx();
    const window::SplitGeometry g = window::LayoutSplit(window::Rect{-overlay, 0, size.width + overlay, size.height},
                                                        pair->ratio, pair->vertical, DeviceScale());
    const window::Rect& r = *pane == 0 ? g.first : g.second;
    const CefRect area = ClientRectPx(tab_area_);
    const CefWindowHandle top = window_->GetWindowHandle();
    platform::ActivateOwnWindowForTest(top);
    platform::PostClickToOwnWindow(top, CefPoint(area.x + r.x + r.width / 2, area.y + r.y + r.height / 2));
    return ok(true);
#else
    return ok(platform::PostTestInputToTabWindow(tab->browser->GetHost()->GetWindowHandle()));
#endif
  }
#endif
  return false;
}

}  // namespace veyra
