// Tabs pack: hover card pictures (TAB-008), actions on several selected tabs
// (TAB-011), the duplicate tab notice (TAB-012), "Close tabs above" (TAB-006)
// and focus mode (WIN-007). Bridge: ui/BRIDGE.md 3.1 (tabs.preview,
// tabs.thumbHint, tabs.closeMany / pinMany / muteMany / sleepMany / moveMany,
// tabs.closeAbove, tabs.switchToDuplicate; the "tabs.duplicate" event and
// the layout event's "zen").
//
// Hover card pictures: only the tab the user sees is captured (app/core/tabs/
// tab_preview.h says when), with the platform capture (app/platform/
// thumbnail.h): the window's pixels are read on the UI thread, scaled and
// encoded as a small JPEG on a CEF file thread, kept in memory with the tab
// (never on disk) and handed to the sidebar by tabs.preview as a data URL.
// The sidebar learns that a new picture exists from the tab's "thumb" number
// in the state event. A tab put to sleep keeps its last picture.
//
// Duplicate notice: a page the user opened (address field, a new foreground
// tab, a link opened in a new foreground tab) that is already open in another
// tab of the same profile and kind (private or not; never across them) gets a
// quiet notice: the sidebar's toast "Already open in another tab" with Switch
// / Keep both, or the notice bar while the sidebar cannot show one (hidden,
// icon rail, focus mode). Switch shows the other tab and closes this one if
// it was opened for the page (else goes back). Pref "tabs.duplicateNotice".
//
// Focus mode: per window, never saved. The tab panel shrinks to a thin edge
// (window::kFocusEdgeWidth) that opens it over the page while hovered (the
// peek of the icon rail), the bookmarks bar hides; the title strip stays
// (window buttons). Esc (when the page does not use it) or the shortcut
// again leaves.
//
// Covers: TAB-006, TAB-008, TAB-011, TAB-012, WIN-007

#include <algorithm>
#include <chrono>
#include <cmath>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "app/core/error_pages.h"
#include "app/core/internal_pages.h"
#include "app/core/profile_hub.h"
#include "app/core/tabs/tab_preview.h"
#include "app/core/veyra_window.h"
#include "app/core/window_layout.h"
#include "app/features/settings/core/settings_schema.h"
#include "app/platform/thumbnail.h"
#include "app/services/prefs/prefs.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_parser.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"
#include "veyra_build_config.h"

namespace veyra {
namespace {

constexpr int kMaxIds = 500;  // Like the other tabs.* commands.
// The notice bar's duplicate notice goes away on its own after this long.
constexpr int kDuplicateNoticeMs = 15000;
constexpr char kDuplicateNoticePrefix[] = "tabs.dup.";

int64_t SteadyMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

double ElapsedMs(std::chrono::steady_clock::time_point since) {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - since).count();
}

// A pref of the settings feature; on when nobody registered it (tests
// without that feature).
bool PrefOn(prefs::Prefs& prefs, const char* key) {
  return !prefs.IsRegistered(key) || prefs.GetBool(key);
}

std::optional<int> IntArgOf(CefRefPtr<CefDictionaryValue> args, const char* key) {
  if (args->GetType(key) == VTYPE_INT) return args->GetInt(key);
  if (args->GetType(key) == VTYPE_DOUBLE) {
    const double d = args->GetDouble(key);
    if (std::floor(d) == d && std::fabs(d) < 2.0e9) return static_cast<int>(d);
  }
  return std::nullopt;
}

std::optional<bool> BoolArgOf(CefRefPtr<CefDictionaryValue> args, const char* key) {
  if (args->GetType(key) != VTYPE_BOOL) return std::nullopt;
  return args->GetBool(key);
}

}  // namespace

// ---------------------------------------------------------------------------
// Bridge commands

bool VeyraWindow::HandleTabsPlusCommand(const std::string& cmd,
                                        CefRefPtr<CefDictionaryValue> args,
                                        CefRefPtr<Callback> callback) {
  auto fail = [&](int code, const char* message) {
    callback->Failure(code, message);
    return true;
  };
  auto reply_count = [&](int count) {
    callback->Success("{\"ok\":true,\"count\":" + std::to_string(count) + "}");
    return true;
  };
  auto tab_arg = [&](const char* key, int* out) {
    const std::optional<int> id = IntArgOf(args, key);
    if (!id || *id <= 0 || !strip_.Contains(*id)) return false;
    *out = *id;
    return true;
  };
  // A non-empty list of tab ids of this window, duplicates dropped.
  auto ids_arg = [&](std::vector<int>* out) {
    if (args->GetType("ids") != VTYPE_LIST) return false;
    CefRefPtr<CefListValue> list = args->GetList("ids");
    const size_t n = list->GetSize();
    if (n == 0 || n > static_cast<size_t>(kMaxIds)) return false;
    std::set<int> seen;
    for (size_t i = 0; i < n; ++i) {
      int id = 0;
      if (list->GetType(i) == VTYPE_INT) {
        id = list->GetInt(i);
      } else if (list->GetType(i) == VTYPE_DOUBLE && std::floor(list->GetDouble(i)) == list->GetDouble(i) &&
                 std::fabs(list->GetDouble(i)) < 2.0e9) {
        id = static_cast<int>(list->GetDouble(i));
      }
      if (id <= 0 || !strip_.Contains(id)) return false;
      if (seen.insert(id).second) out->push_back(id);
    }
    return true;
  };

  int id = 0;
  if (cmd == "tabs.preview") {
    // {id} -> {thumb: data URL | null, seq, cards, thumbnails}
    if (!tab_arg("id", &id)) return fail(404, "unknown tab");
    const Tab* tab = FindTabById(id);
    prefs::Prefs& prefs = profile_->prefs();
    CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
    out->SetBool("ok", true);
    out->SetInt("id", id);
    out->SetBool("cards", PrefOn(prefs, settings::kHoverCardsKey));
    out->SetBool("thumbnails", ThumbnailsEnabled());
    if (tab && !tab->thumb.empty() && ThumbnailsEnabled()) {
      out->SetString("thumb", "data:image/jpeg;base64," +
                                  CefBase64Encode(tab->thumb.data(), tab->thumb.size()).ToString());
      out->SetInt("seq", tab->thumb_seq);
    } else {
      out->SetNull("thumb");
      out->SetInt("seq", 0);
    }
#if VEYRA_TEST_HOOKS
    // Measurements for tests/tabs/tabsplus_e2e.ps1 (dev builds only).
    CefRefPtr<CefDictionaryValue> stats = CefDictionaryValue::Create();
    stats->SetInt("captures", thumb_captures_);
    stats->SetDouble("totalMs", thumb_capture_ms_);
    stats->SetDouble("lastMs", thumb_last_ms_);
    stats->SetInt("lastBytes", static_cast<int>(thumb_last_bytes_));
    size_t held = 0;
    for (const auto& t : tabs_) held += t->thumb.size();
    stats->SetInt("heldBytes", static_cast<int>(held));
    stats->SetInt("duplicateNotices", dup_notices_);
    stats->SetBool("focusMode", focus_mode_);
    out->SetDictionary("stats", stats);
#endif
    CefRefPtr<CefValue> value = CefValue::Create();
    value->SetDictionary(out);
    callback->Success(CefWriteJSON(value, JSON_WRITER_DEFAULT));
    return true;
  }
  if (cmd == "tabs.thumbHint") {
    // The pointer entered the tab list: the tab on screen gets a fresh
    // picture unless it has a recent one.
    CaptureThumbnail(active_tab_id_, tabs::kThumbnailHintMinAgeMs);
    callback->Success("{\"ok\":true}");
    return true;
  }
  if (cmd == "tabs.closeMany") {
    std::vector<int> ids;
    if (!ids_arg(&ids)) return fail(400, "expected {ids: tab id[1..500]}");
    CloseTabs(ids);
    return reply_count(static_cast<int>(ids.size()));
  }
  if (cmd == "tabs.pinMany") {
    std::vector<int> ids;
    const std::optional<bool> pinned = BoolArgOf(args, "pinned");
    if (!ids_arg(&ids) || !pinned) return fail(400, "expected {ids: tab id[1..500], pinned: boolean}");
    PinTabs(ids, *pinned);
    return reply_count(static_cast<int>(ids.size()));
  }
  if (cmd == "tabs.muteMany") {
    std::vector<int> ids;
    const std::optional<bool> muted = BoolArgOf(args, "muted");
    if (!ids_arg(&ids) || !muted) return fail(400, "expected {ids: tab id[1..500], muted: boolean}");
    MuteTabs(ids, *muted);
    return reply_count(static_cast<int>(ids.size()));
  }
  if (cmd == "tabs.sleepMany") {
    std::vector<int> ids;
    if (!ids_arg(&ids)) return fail(400, "expected {ids: tab id[1..500]}");
    return reply_count(SleepTabs(ids));
  }
  if (cmd == "tabs.moveMany") {
    // {ids, index, group?: id | 0 | null, pinned?: boolean}: like tabs.move,
    // |index| in the list without the moved tabs.
    std::vector<int> ids;
    const std::optional<int> index = IntArgOf(args, "index");
    if (!ids_arg(&ids) || !index || *index < 0) {
      return fail(400, "expected {ids: tab id[1..500], index >= 0, group?, pinned?}");
    }
    int group = 0;
    if (args->HasKey("group") && args->GetType("group") != VTYPE_NULL) {
      const std::optional<int> g = IntArgOf(args, "group");
      if (!g || *g < 0) return fail(400, "group must be a group id, 0 or null");
      if (*g != 0 && !strip_.FindGroup(*g)) return fail(404, "unknown group");
      group = *g;
    }
    std::optional<bool> pinned;
    if (args->HasKey("pinned")) {
      pinned = BoolArgOf(args, "pinned");
      if (!pinned) return fail(400, "pinned must be a boolean");
    }
    MoveTabsTogether(ids, *index, group, pinned);
    callback->Success("{\"ok\":true}");
    return true;
  }
  if (cmd == "tabs.closeAbove") {
    if (!tab_arg("id", &id)) return fail(404, "unknown tab");
    return reply_count(CloseTabsAbove(id));
  }
  if (cmd == "tabs.switchToDuplicate") {
    // {id: the tab that showed the notice, other: the tab already open}
    const std::optional<int> other = IntArgOf(args, "other");
    const std::optional<int> tab_id = IntArgOf(args, "id");
    if (!tab_id || !other || *other <= 0) return fail(400, "expected {id, other}");
    SwitchToDuplicate(*tab_id, *other);
    callback->Success("{\"ok\":true}");
    return true;
  }
  if (cmd == "tabs.focusMode") {
    // {on?: boolean} (toggles without it).
    if (args->HasKey("on") && !BoolArgOf(args, "on")) return fail(400, "on must be a boolean");
    SetFocusMode(BoolArgOf(args, "on").value_or(!focus_mode_));
    callback->Success(std::string("{\"ok\":true,\"on\":") + (focus_mode_ ? "true" : "false") + "}");
    return true;
  }
  return false;
}

// ---------------------------------------------------------------------------
// Hover card pictures (TAB-008)

bool VeyraWindow::ThumbnailsEnabled() const {
  prefs::Prefs& prefs = profile_->prefs();
  return platform::CanCaptureThumbnails() && PrefOn(prefs, settings::kHoverCardsKey) &&
         PrefOn(prefs, settings::kHoverThumbnailsKey);
}

void VeyraWindow::ScheduleThumbnail(int tab_id, int delay_ms) {
  if (!ThumbnailsEnabled() || closing_) return;
  const int seq = ++thumb_timer_seq_;
  CefPostDelayedTask(TID_UI,
                     base::BindOnce(
                         [](CefRefPtr<VeyraWindow> self, int seq, int tab_id) {
                           if (self->thumb_timer_seq_ != seq) return;  // A newer one.
                           self->CaptureThumbnail(tab_id, 0);
                         },
                         CefRefPtr<VeyraWindow>(this), seq, tab_id),
                     delay_ms);
}

void VeyraWindow::CaptureThumbnail(int tab_id, int64_t min_age_ms) {
  Tab* tab = FindTabById(tab_id);
  if (!tab || tab->closing || closing_ || !window_ || !tab_area_ || tab_id != active_tab_id_ ||
      !tab->browser) {
    return;
  }
  tabs::ThumbnailState state;
  state.enabled = ThumbnailsEnabled();
  // What the window shows is the page alone: not minimized, no panel over
  // it (peek), no page in full screen.
  state.visible = window_->IsVisible() && !window_->IsMinimized() && (TabOverlayPx() == 0 || (AutoHideActive() && !autohide_shown_ && !autohide_anim_start_)) &&
                  !page_fullscreen_tab_;
  state.loading = tab->loading;
  state.last_ms = tab->thumb_ms;
  const int64_t now = SteadyMs();
  if (!tabs::ThumbnailWanted(state, now, min_age_ms)) return;
  const CefRect area = ClientRectPx(tab_area_);
  const tabs::CropRect crop = tabs::ThumbnailCrop(area.width, area.height);
  if (crop.width <= 0) return;
  const auto started = std::chrono::steady_clock::now();
  const int64_t last_ms = tab->thumb_ms;
  tab->thumb_ms = now;  // No second capture while this one runs.
  const std::string url = tab->url;
  CefRefPtr<VeyraWindow> self(this);
  // Windows answers at once, macOS later (both on this thread).
  platform::CaptureWindowRegionAsync(
      window_->GetWindowHandle(), CefRect(area.x + crop.x, area.y + crop.y, crop.width, crop.height),
      tabs::kThumbnailMaxWidth, tabs::kThumbnailMaxHeight,
      [self, tab_id, url, started, now, last_ms](std::shared_ptr<platform::CapturedPixels> pixels) {
        // Not captured, or (macOS answers later) another tab shown by now:
        // the tab may try again as if this never ran.
        if (!pixels || self->active_tab_id_ != tab_id) {
          Tab* tab = self->FindTabById(tab_id);
          if (tab && tab->thumb_ms == now) tab->thumb_ms = last_ms;
          return;
        }
        self->EncodeThumbnail(std::move(pixels), tab_id, url, ElapsedMs(started));
      });
}

void VeyraWindow::EncodeThumbnail(std::shared_ptr<platform::CapturedPixels> pixels, int tab_id,
                                  const std::string& url, double capture_ms) {
  // Scaling and JPEG off the UI thread; the result comes back here.
  CefRefPtr<VeyraWindow> self(this);
  CefPostTask(
      TID_FILE_USER_VISIBLE,
      base::BindOnce(
          [](CefRefPtr<VeyraWindow> self, std::shared_ptr<platform::CapturedPixels> pixels, int tab_id,
             std::string url, double capture_ms) {
            const auto started = std::chrono::steady_clock::now();
            std::string jpeg = platform::EncodeThumbnailJpeg(*pixels, tabs::kThumbnailMaxWidth,
                                                             tabs::kThumbnailMaxHeight,
                                                             tabs::kThumbnailQuality);
            const double encode_ms = ElapsedMs(started);
            pixels.reset();
            CefPostTask(
                TID_UI,
                base::BindOnce(
                    [](CefRefPtr<VeyraWindow> self, int tab_id, std::string url, std::string jpeg,
                       double capture_ms, double encode_ms) {
                      // The tab may have moved to another window meanwhile.
                      VeyraWindow* owner = nullptr;
                      for (VeyraWindow* w : LiveWindows()) {
                        if (w->FindTabById(tab_id)) owner = w;
                      }
                      Tab* tab = owner ? owner->FindTabById(tab_id) : nullptr;
                      ++self->thumb_captures_;
                      self->thumb_capture_ms_ += capture_ms + encode_ms;
                      self->thumb_last_ms_ = capture_ms + encode_ms;
                      self->thumb_last_bytes_ = jpeg.size();
                      LOG(INFO) << "TABSPLUS thumb tab=" << tab_id << " capture_ms=" << capture_ms
                                << " encode_ms=" << encode_ms << " bytes=" << jpeg.size();
                      // Another page by now: the picture would be wrong.
                      if (!tab || tab->closing || jpeg.empty() || tab->url != url ||
                          !owner->ThumbnailsEnabled()) {
                        return;
                      }
                      tab->thumb = std::move(jpeg);
                      ++tab->thumb_seq;
                      owner->PushState();
                    },
                    self, tab_id, std::move(url), std::move(jpeg), capture_ms, encode_ms));
          },
          self, pixels, tab_id, url, capture_ms));
}

void VeyraWindow::OnHoverPrefsChanged() {
  if (ThumbnailsEnabled()) return;
  bool dropped = false;
  for (auto& tab : tabs_) {
    if (tab->thumb.empty()) continue;
    std::string().swap(tab->thumb);  // Frees the memory.
    tab->thumb_ms = 0;
    ++tab->thumb_seq;
    dropped = true;
  }
  ++thumb_timer_seq_;  // A pending capture is not needed any more.
  if (dropped) PushState();
}

// ---------------------------------------------------------------------------
// Several tabs at once (TAB-011) and "Close tabs above" (TAB-006)

bool VeyraWindow::PinTabs(const std::vector<int>& ids, bool pinned) {
  // Strip order: each pinned tab goes to the end of the pinned area, so
  // they keep their order; unpinning puts each first after the pinned
  // tabs, so it goes backwards.
  std::vector<int> order;
  const std::set<int> wanted(ids.begin(), ids.end());
  for (const tabs::TabEntry& e : strip_.tabs()) {
    if (wanted.count(e.id)) order.push_back(e.id);
  }
  if (!pinned) std::reverse(order.begin(), order.end());
  bool changed = false;
  for (int id : order) changed = strip_.SetPinned(id, pinned) || changed;
  if (changed) NotifyStripChanged();
  return changed;
}

bool VeyraWindow::MuteTabs(const std::vector<int>& ids, bool muted) {
  bool all = true;
  for (int id : ids) {
    Tab* tab = FindTabById(id);
    if (!tab || tab->closing) continue;
    tab->muted = muted;
    if (tab->browser) {
      CefRefPtr<CefBrowserHost> host = tab->browser->GetHost();
      host->SetAudioMuted(muted);
      tab->muted = host->IsAudioMuted();
    }
    all = all && tab->muted == muted;
    NotifyTabAudio(tab);
  }
  PushState();
  return all;
}

int VeyraWindow::SleepTabs(const std::vector<int>& ids) {
  std::vector<int> asleep;
  for (int id : ids) {
    const Tab* tab = FindTabById(id);
    if (tab && !tab->closing && tab->browser && !tab->lazy) asleep.push_back(id);
  }
  if (asleep.empty()) return 0;
  const std::set<int> leaving(asleep.begin(), asleep.end());
  if (leaving.count(active_tab_id_)) {
    // The active tab never sleeps: a tab outside the selection takes over;
    // if every tab is selected, the active one stays awake.
    if (const int next = NeighbourOf(active_tab_id_, leaving)) {
      ActivateTab(next);
    } else {
      asleep.erase(std::remove(asleep.begin(), asleep.end(), active_tab_id_), asleep.end());
    }
  }
  // One tab chosen alone is like "Sleep tab" (playing media does not keep
  // it awake); several follow the "Sleep other tabs" rules.
  const bool single = asleep.size() == 1;
  for (int id : asleep) SleepTab(id, single);
  return static_cast<int>(asleep.size());
}

bool VeyraWindow::MoveTabsTogether(const std::vector<int>& ids, int index, int group_id,
                                   std::optional<bool> pinned) {
  bool changed = false;
  if (pinned) {
    std::vector<int> order;
    const std::set<int> wanted(ids.begin(), ids.end());
    for (const tabs::TabEntry& e : strip_.tabs()) {
      if (wanted.count(e.id)) order.push_back(e.id);
    }
    if (!*pinned) std::reverse(order.begin(), order.end());
    for (int id : order) changed = strip_.SetPinned(id, *pinned) || changed;
  }
  changed = strip_.MoveMany(ids, index, group_id) || changed;
  if (changed) NotifyStripChanged();
  return changed;
}

int VeyraWindow::CloseTabsAbove(int id) {
  const std::vector<int> ids = strip_.Above(id);
  CloseTabs(ids);
  return static_cast<int>(ids.size());
}

// ---------------------------------------------------------------------------
// Duplicate tab notice (TAB-012)

void VeyraWindow::CheckDuplicate(Tab* tab) {
  if (!tab || !tab->dup_check) return;
  tab->dup_check = false;
  if (tab->closing || closing_ || !PrefOn(profile_->prefs(), settings::kDuplicateNoticeKey)) return;
  if (!tabs::IsDuplicateCheckUrl(tab->url)) return;
  const std::string key = tabs::DuplicateKey(tab->url);
  VeyraWindow* other_window = nullptr;
  const Tab* other = nullptr;
  // This window first, then the profile's other windows of the same kind.
  std::vector<VeyraWindow*> windows = {this};
  for (VeyraWindow* w : LiveWindows()) {
    if (w != this) windows.push_back(w);
  }
  for (VeyraWindow* w : windows) {
    if (w->closing_ || !w->window_ || w->profile_ != profile_ || w->is_private_ != is_private_) continue;
    for (const auto& t : w->tabs_) {
      if (t->id == tab->id || t->closing || !w->strip_.Contains(t->id)) continue;
      if (tabs::DuplicateKey(t->url) == key) {
        other_window = w;
        other = t.get();
        break;
      }
    }
    if (other) break;
  }
  if (!other) return;
  ++dup_notices_;
  const int tab_id = tab->id;
  const int other_id = other->id;
  const bool toast = events_callback_ && ui_view_ && ui_view_->IsVisible() && !sidebar_collapsed_ &&
                     !focus_mode_ && !fullscreen_ && !page_fullscreen_tab_;
  LOG(INFO) << "TABSPLUS duplicate tab=" << tab_id << " other=" << other_id
            << " via=" << (toast ? "toast" : "notice");
  if (toast) {
    CefRefPtr<CefDictionaryValue> data = CefDictionaryValue::Create();
    data->SetInt("id", tab_id);
    data->SetInt("other", other_id);
    data->SetString("title", other->display_title());
    data->SetBool("otherWindow", other_window != this);
    PushEvent("tabs.duplicate", data);
    return;
  }
  WindowNotice notice;
  notice.id = kDuplicateNoticePrefix + std::to_string(tab_id);
  notice.text = other_window == this ? "This page is already open in another tab."
                                     : "This page is already open in another window.";
  notice.tab_id = tab_id;
  const int window_id = window_id_;
  notice.actions.push_back({"Switch to it", [window_id, tab_id, other_id] {
                              if (VeyraWindow* w = VeyraWindow::FromId(window_id)) {
                                w->SwitchToDuplicate(tab_id, other_id);
                              }
                            }});
  notice.actions.push_back({"Keep both", nullptr});
  const std::string notice_id = notice.id;
  ShowNotice(std::move(notice));
  CefPostDelayedTask(TID_UI,
                     base::BindOnce(
                         [](int window_id, std::string id) {
                           if (VeyraWindow* w = VeyraWindow::FromId(window_id)) w->HideNotice(id);
                         },
                         window_id, notice_id),
                     kDuplicateNoticeMs);
}

void VeyraWindow::SwitchToDuplicate(int tab_id, int other_id) {
  VeyraWindow* owner = nullptr;
  for (VeyraWindow* w : LiveWindows()) {
    if (w->closing_ || w->profile_ != profile_ || w->is_private_ != is_private_) continue;
    if (const Tab* t = w->FindTabById(other_id); t && !t->closing && w->strip_.Contains(other_id)) {
      owner = w;
      break;
    }
  }
  if (!owner || other_id == tab_id) return;
  const Tab* other = owner->FindTabById(other_id);
  Tab* tab = FindTabById(tab_id);
  // Still on the same page (not navigated away since the notice).
  const bool same_page = tab && !tab->closing && strip_.Contains(tab_id) &&
                         tabs::DuplicateKey(tab->url) == tabs::DuplicateKey(other->url);
  const bool fresh = same_page && (tab->dup_fresh || !tab->can_go_back);
  const bool can_back = same_page && tab->browser && tab->can_go_back;
  LOG(INFO) << "TABSPLUS switch tab=" << tab_id << " other=" << other_id
            << " then=" << (!same_page ? "keep" : fresh ? "close" : can_back ? "back" : "keep");
  owner->ActivateTab(other_id);
  if (owner != this && owner->window_) owner->window_->Activate();
  HideNotice(kDuplicateNoticePrefix + std::to_string(tab_id));
  if (!same_page) return;
  if (fresh) {
    // Opened for this page: it goes, unless it would take its window along
    // (then it just stays where it is).
    if (!strip_.ClosingClosesWindow({tab_id})) CloseTab(tab_id);
  } else if (can_back) {
    tab->browser->GoBack();
  }
}

// ---------------------------------------------------------------------------
// Focus mode (WIN-007)

void VeyraWindow::SetFocusMode(bool on) {
  if (!window_ || closing_ || focus_mode_ == on) return;
  focus_mode_ = on;
  LOG(INFO) << "TABSPLUS focus " << (on ? "on" : "off") << " window=" << window_id_;
  DismissSidebarPopups("focus");
  sidebar_peek_ = false;
  popup_peek_ = false;
  // Ctrl+Shift+E had hidden the panel: focus mode brings back its edge.
  if (sidebar_hidden_ && !fullscreen_) {
    sidebar_hidden_ = false;
    SetSidebarVisible(true);
  }
  ApplyBookmarksBarVisibility();
  ApplySidebarLayout();  // Also tells the sidebar (layout event "zen").
  if (on) FocusActiveTab();
}

}  // namespace veyra
