// The tab strip of a VeyraWindow: order, pinned tabs, groups, the tab
// context menu operations, favicons, mute, lazy restore and moving tabs to a
// new window (a VeyraWindow part, kept out of veyra_window.cc).
//
// The order lives in strip_ (tabs::TabStripModel, CEF-free and unit tested);
// tabs_ is kept in the same order by SyncTabOrder() so the existing code that
// walks tabs_ (MakeTabInfo indices, the sidebar state, Ctrl+Tab) sees it.
//
// Collapsed groups (GRP-002): their tabs are hidden in the sidebar. The active
// tab is never hidden: collapsing its group activates the nearest tab outside
// it (a new tab page if there is none, like Chrome), and activating a hidden
// tab (tab search, Ctrl+Tab, a feature) expands its group.
//
// Moving tabs to a new window (TAB-002): every tab is a native child window,
// so on Windows its window is reparented into the new window's container and
// the page keeps running (no reload, same history and state). CEF does not
// let a browser change its CefClient, so the window that created the browser
// keeps receiving its callbacks and forwards them (MovedTabOwner()). Where
// reparenting is not available (macOS for now) the tabs are reopened by URL.
//
// Favicons (TAB-004): CefDisplayHandler::OnFaviconURLChange, then
// CefBrowserHost::DownloadImage(is_favicon: no cookies sent or stored, max
// 16 DIP) in the tab's own request context (private windows stay in memory);
// the image is re-encoded as a PNG data URL, capped at kMaxFaviconPngBytes.
// Pages without icon links get /favicon.ico (http/https only), as in Chrome.
// Only http(s) and data:image icon URLs are fetched.
//
// Audio (TAB-005): mute uses CefBrowserHost::SetAudioMuted. CEF 158 reports
// no "audible" state for Chrome-style browsers (CefAudioHandler is Alloy-only
// and captures the audio instead of playing it), so state.tabs[].audible
// comes from watching the tab's documents (app/core/veyra_window_audio.cc).
//
// Covers: TAB-001, TAB-002 (partial), TAB-004 (favicon, muted), TAB-005,
// TAB-006, TAB-014 (tab names), PIN-001, PIN-002, GRP-001, GRP-002, GRP-003, GRP-005, VT-003,
// MEM-006

#include <algorithm>
#include <cctype>
#include <cmath>
#include <map>

#include "app/core/internal_pages.h"
#include "app/core/profile_hub.h"
#include "app/core/ui_scheme.h"
#include "app/core/veyra_window.h"
#include "app/features/settings/core/settings_schema.h"
#include "app/services/prefs/prefs.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_image.h"
#include "include/cef_parser.h"
#include "include/views/cef_window.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra {
namespace {

// Group ids are unique across windows for the process lifetime.
int g_next_group_id = 1;

constexpr size_t kMaxFaviconPngBytes = 5 * 1024;   // ~6.8 KB as a data URL.
constexpr size_t kMaxFaviconUrlLength = 64 * 1024;  // data: icons included.
constexpr int kMaxIdsPerCommand = 500;
constexpr size_t kMaxGroupTitleArg = 1024;
constexpr size_t kMaxTabNameArg = 1024;  // Bytes; cut to 100 characters.

bool StartsWith(const std::string& s, const char* prefix) {
  return s.rfind(prefix, 0) == 0;
}

bool IsFetchableFaviconUrl(const std::string& url) {
  if (url.empty() || url.size() > kMaxFaviconUrlLength) return false;
  return StartsWith(url, "https://") || StartsWith(url, "http://") ||
         StartsWith(url, "data:image/");
}

// "https://host:port/favicon.ico" for an http(s) page, else "".
std::string DefaultFaviconUrl(const std::string& page_url) {
  if (!StartsWith(page_url, "https://") && !StartsWith(page_url, "http://")) {
    return {};
  }
  const size_t host = page_url.find("://") + 3;
  const size_t end = page_url.find_first_of("/?#", host);
  if (end == host) return {};
  return page_url.substr(0, end == std::string::npos ? page_url.size() : end) +
         "/favicon.ico";
}

// Integer argument: JSON numbers may arrive as int or integral double.
std::optional<int> IntArg(CefRefPtr<CefDictionaryValue> args, const char* key) {
  switch (args->GetType(key)) {
    case VTYPE_INT:
      return args->GetInt(key);
    case VTYPE_DOUBLE: {
      const double d = args->GetDouble(key);
      if (std::isfinite(d) && std::floor(d) == d && std::fabs(d) < 2.0e9) {
        return static_cast<int>(d);
      }
      return std::nullopt;
    }
    default:
      return std::nullopt;
  }
}

std::optional<bool> BoolArg(CefRefPtr<CefDictionaryValue> args, const char* key) {
  if (args->GetType(key) != VTYPE_BOOL) return std::nullopt;
  return args->GetBool(key);
}

}  // namespace

// Receives one favicon download (UI thread).
class FaviconDownload : public CefDownloadImageCallback {
 public:
  FaviconDownload(CefRefPtr<VeyraWindow> window, int tab_id, int seq)
      : window_(window), tab_id_(tab_id), seq_(seq) {}

  void OnDownloadImageFinished(const CefString& image_url, int http_status_code,
                               CefRefPtr<CefImage> image) override {
    const bool ok = (http_status_code == 0 ||
                     (http_status_code >= 200 && http_status_code < 300)) &&
                    image && !image->IsEmpty();
    window_->OnFaviconDownloaded(tab_id_, seq_, ok ? image : nullptr);
  }

 private:
  CefRefPtr<VeyraWindow> window_;
  const int tab_id_;
  const int seq_;
  IMPLEMENT_REFCOUNTING(FaviconDownload);
};

// static
std::vector<VeyraWindow*>& VeyraWindow::LiveWindows() {
  static std::vector<VeyraWindow*> windows;
  return windows;
}

// static
int VeyraWindow::CreateRestored(const RestoredWindow& window, bool is_private,
                                int64_t profile_id, int moved_from_window,
                                bool in_background) {
  CEF_REQUIRE_UI_THREAD();
  CefRefPtr<VeyraWindow> w =
      new VeyraWindow({}, window.active_index, is_private, profile_id);
  w->initial_tabs_ = window.tabs;
  w->initial_groups_ = window.groups;
  w->lazy_restore_ = true;
  w->moved_from_window_ = moved_from_window;  // TAB-016.
  w->in_background_ = in_background;
  // WIN-004: where it was (moved onto a monitor if that one is gone).
  const WindowPlacement& p = window.placement;
  w->initial_sidebar_hidden_ = p.sidebar_hidden;  // SES-001.
  if (p.valid()) {
    w->initial_system_fullscreen_ = p.state == 2 && p.system_fullscreen;
    w->initial_placement_ = window::Placement{
        {p.x, p.y, p.width, p.height},
        window::ShowStateFromInt(p.state).value_or(window::ShowState::kNormal)};
  }
  CefWindow::CreateTopLevelWindow(w);
  return w->window_id_;
}

// static
int VeyraWindow::AllocateGroupId() { return g_next_group_id++; }  // TAB-016.

// ---------------------------------------------------------------------------
// Strip bookkeeping

int VeyraWindow::InsertNewTab(const std::string& url,
                              const NewTabOptions& options) {
  if (closing_) return 0;
  auto tab = std::make_unique<Tab>();
  tab->id = AllocateTabId();
  tab->url = url;
  tab->title = options.title.empty() ? "New Tab" : options.title;
  tab->custom_title = tabs::SanitizeTabName(options.custom_title);
  tab->mirror_id = options.mirror_id;
  tab->muted = options.muted;  // Applied once the browser exists.
  tab->keep_awake = options.keep_awake;  // MEM-009.
  if (StartsWith(options.favicon, "data:image/png;base64,") &&
      options.favicon.size() <= 8 * 1024) {
    tab->favicon = options.favicon;
  }
  // A new tab page opened in the background waits for its first activation
  // (EnsureTabCreated), like a lazily restored tab: loading it hidden gains
  // nothing (it is local) and its hidden renderer runs at idle priority, so a
  // busy machine kept it "loading" for up to a minute (IsNewTabPageUrl).
  // WS-002: the space it opens in: a known group's, the one asked for, else the shown one. A tab of a space that
  // is not shown waits as a placeholder (created when its space is shown and it is activated).
  std::string space = options.space.empty() ? active_space_ : ResolveSpace(options.space);
  if (options.group) {
    if (const tabs::TabStripModel* in = StripOfGroup(options.group)) space = SpaceOfStrip(in);
  }
  const bool shown = space == active_space_;
  tab->space = space;
  tab->last_used_ms = options.last_used_ms > 0 ? options.last_used_ms : WallNowMs();  // TAB-013.
  const bool lazy = options.lazy || !shown || (!options.activate && !options.batch && IsNewTabPageUrl(url));
  tab->lazy = lazy;
  tab->dup_check = tab->dup_fresh = options.check_duplicate;  // TAB-012.
  if (options.ghost) StartGhost(*tab, options.ghost_minutes, options.ghost_idle_ms);  // TAB-017.
  tab->moved_from_window = moved_from_window_;  // TAB-016 (a window opened for a move).
  const int id = tab->id;
  tabs_.push_back(std::move(tab));
  StripOfSpace(space).Insert(id, options.index, options.pinned, options.group);
  SyncTabOrder();
  if (!lazy) pending_tab_ids_.push_back(id);
  if (shown && (options.activate || (!options.batch && active_tab_id_ == 0))) {
    active_tab_id_ = id;
  } else if (!shown && options.activate && !options.batch) {
    if (const Tab* created = FindTabById(id)) {
      const TabInfo info = MakeTabInfo(*created);
      NotifyFeatures([&](Feature& f) { f.OnTabCreated(info); });
    }
    SwitchSpace(space, id);  // Opened to be shown: its space comes forward (a reopened closed tab).
    return id;
  }
  if (const Tab* created = FindTabById(id)) {
    const TabInfo info = MakeTabInfo(*created);
    NotifyFeatures([&](Feature& f) { f.OnTabCreated(info); });
  }
  if (options.batch) return id;
  StartNextTabCreation();
  ActivateTab(active_tab_id_);
  // A tab inserted between others or into a group changes the strip.
  if (options.pinned || options.group || options.index >= 0) NotifyStripChanged();
  return id;
}

void VeyraWindow::OpenInitialTabs() {
  LoadSpaceList();       // WS-002.
  ScheduleAutoClose();   // TAB-013 (only when the setting is on).
  if (adopting_) {
    // Tabs moved from another window (MoveTabsToNewWindow): already in tabs_
    // and strip_; their native windows join this window's container now.
    adopting_ = false;
    for (const auto& tab : tabs_) {
      if (!tab->browser || !tab_container_) continue;
      if (!platform::ReparentTabWindow(tab->browser->GetHost()->GetWindowHandle(),
                                       *tab_container_)) {
        LOG(ERROR) << "Moving tab " << tab->id << " to a new window failed";
      }
    }
    const int active = adopted_active_id_ ? adopted_active_id_
                                          : (tabs_.empty() ? 0 : tabs_.front()->id);
    active_tab_id_ = 0;  // ActivateTab notifies the features (shields, ...).
    NotifyStripChanged();
    ActivateTab(active);
    StartNextTabCreation();
    return;
  }
  active_space_ = NewWindowSpace();  // WS-002 (a restored window: its active tab's, below).
  if (initial_tabs_.empty()) {
    for (const std::string& url : initial_urls_) {
      RestoredTab tab;
      tab.url = url;
      initial_tabs_.push_back(std::move(tab));
    }
  }
  initial_urls_.clear();
  DropExpiredRestoredGhosts();  // TAB-017.
  if (initial_tabs_.empty()) return;
  // WS-002: the space of the tab that was active (a new window: the space of the window used last). A group lives
  // in the space of its first tab.
  const size_t shown_index = static_cast<size_t>(
      std::clamp(initial_active_index_, 0, static_cast<int>(initial_tabs_.size()) - 1));
  if (!initial_tabs_[shown_index].space.empty()) active_space_ = ResolveSpace(initial_tabs_[shown_index].space);
  auto space_of_group = [&](int group_id) {
    for (const RestoredTab& t : initial_tabs_) {
      if (t.group_id == group_id && !t.pinned) return t.space.empty() ? active_space_ : ResolveSpace(t.space);
    }
    return active_space_;
  };
  // Window-local group ids of the session -> new process-wide ids.
  std::map<int, int> group_ids;
  for (const TabGroupInfo& g : initial_groups_) {
    tabs::TabGroup group;
    group.id = g_next_group_id++;
    group.title = g.title;
    group.color = tabs::IsValidGroupColor(g.color) ? g.color
                                                   : std::string(tabs::kDefaultGroupColor);
    group.collapsed = g.collapsed;
    group.mirror_id = is_private_ ? std::string() : g.mirror_id;
    if (StripOfSpace(space_of_group(g.id)).AddGroup(group)) group_ids[g.id] = group.id;
  }
  const int active = std::clamp(initial_active_index_, 0,
                                static_cast<int>(initial_tabs_.size()) - 1);
  for (size_t i = 0; i < initial_tabs_.size(); ++i) {
    const RestoredTab& t = initial_tabs_[i];
    const bool is_active = static_cast<int>(i) == active;
    NewTabOptions options;
    options.batch = true;
    options.activate = is_active;
    options.pinned = t.pinned;
    auto g = group_ids.find(t.group_id);
    options.group = g == group_ids.end() ? 0 : g->second;
    // MEM-006: only the active tab of a restored window loads now.
    options.lazy = lazy_restore_ && !is_active;
    options.title = t.title;
    options.custom_title = t.custom_title;
    options.favicon = t.favicon;
    if (!is_private_) options.mirror_id = t.mirror_id;
    options.ghost = t.ghost;  // TAB-017: idle since it was last used.
    options.muted = t.muted;  // TAB-005.
    options.keep_awake = t.keep_awake;  // MEM-009.
    options.ghost_minutes = t.ghost_minutes;
    options.ghost_idle_ms = t.ghost ? tabs::RestoredIdleMs(t.ghost_last_used_ms, GhostWallMs()) : 0;
    options.space = t.space;              // WS-002 ("": the shown space).
    options.last_used_ms = t.last_used_ms;  // TAB-013.
    const bool internal = t.url.empty() || IsUiUrl(t.url);
    NoteRestoredSplit(InsertNewTab(internal ? std::string(kNewTabPageUrl) : t.url, options), t);  // WS-001.
  }
  initial_tabs_.clear();
  initial_groups_.clear();
  moved_from_window_ = 0;
  if (active_tab_id_ == 0 && strip_.count() > 0) active_tab_id_ = strip_.tabs().front().id;
  if (active_tab_id_ == 0 && !tabs_.empty()) active_tab_id_ = tabs_.front()->id;
  EnsureActiveTabVisible();
  RestoreSplits();  // WS-001: split view pairs (NotifyStripChanged puts them together).
  NotifyStripChanged();
  StartNextTabCreation();
  ActivateTab(active_tab_id_);
}

void VeyraWindow::SyncTabOrder() {
  std::vector<std::unique_ptr<Tab>> ordered;
  ordered.reserve(tabs_.size());
  std::map<int, size_t> at;
  for (size_t i = 0; i < tabs_.size(); ++i) {
    if (tabs_[i]) at[tabs_[i]->id] = i;
  }
  auto take = [&](const tabs::TabStripModel& strip, const std::string& space) {
    for (const tabs::TabEntry& e : strip.tabs()) {
      auto it = at.find(e.id);
      if (it == at.end() || !tabs_[it->second]) continue;
      std::unique_ptr<Tab>& t = tabs_[it->second];
      t->pinned = e.pinned;
      t->group = e.group;
      t->space = space;
      ordered.push_back(std::move(t));
    }
  };
  // WS-002: every space's tabs, in the list's order (the shown space's are strip_).
  if (parked_spaces_.empty()) {
    take(strip_, active_space_);
  } else {
    for (const spaces::Space& s : space_list_) {
      if (s.id == active_space_) {
        take(strip_, s.id);
      } else if (auto p = parked_spaces_.find(s.id); p != parked_spaces_.end()) {
        take(p->second.strip, s.id);
      }
    }
    if (!spaces::FindSpace(space_list_, active_space_)) take(strip_, active_space_);
    for (const auto& [id, p] : parked_spaces_) {
      if (!spaces::FindSpace(space_list_, id)) take(p.strip, id);
    }
  }
  // Tabs that left the strip (closing) stay at the end until erased.
  for (auto& t : tabs_) {
    if (t) ordered.push_back(std::move(t));
  }
  tabs_ = std::move(ordered);
}

void VeyraWindow::EnsureActiveTabVisible() {
  if (strip_.IsHidden(active_tab_id_)) {
    strip_.UpdateGroup(strip_.Find(active_tab_id_)->group, std::nullopt,
                       std::nullopt, false);
  }
}

void VeyraWindow::NotifyStripChanged() {
  OnSplitStripChanged();  // WS-001: split view pairs back together (or ended).
  EnsureActiveTabVisible();
  SyncTabOrder();
  if (closing_) return;
  std::vector<TabInfo> infos;
  for (const auto& tab : tabs_) {
    if (!tab->closing) infos.push_back(MakeTabInfo(*tab));
  }
  const std::vector<TabGroupInfo> groups = GroupInfos();
  NotifyFeatures([&](Feature& f) { f.OnTabStripChanged(window_id_, infos, groups); });
  PushSpacesState();  // WS-002 (sent only when it changed).
  PushState();
}

std::vector<TabGroupInfo> VeyraWindow::GroupInfos() const {
  std::vector<TabGroupInfo> out;
  // WS-002: the groups of every space (the session keeps them all; GroupsState has the shown space's only).
  std::vector<tabs::TabGroup> all = strip_.OrderedGroups();
  for (const auto& [space, parked] : parked_spaces_) {
    const std::vector<tabs::TabGroup> more = parked.strip.OrderedGroups();
    all.insert(all.end(), more.begin(), more.end());
  }
  for (const tabs::TabGroup& g : all) {
    TabGroupInfo info;
    info.id = g.id;
    info.title = g.title;
    info.color = g.color;
    info.collapsed = g.collapsed;
    info.mirror_id = g.mirror_id;
    out.push_back(std::move(info));
  }
  return out;
}

void VeyraWindow::EnsureTabCreated(Tab* tab) {
  if (!tab || tab->browser || !tab->lazy || tab->closing) return;
  tab->lazy = false;
  pending_tab_ids_.push_back(tab->id);
  StartNextTabCreation();
}

void VeyraWindow::PrepareActivation(Tab* tab) {
  if (strip_.IsHidden(tab->id)) {
    strip_.UpdateGroup(strip_.Find(tab->id)->group, std::nullopt, std::nullopt,
                       false);
    // The sidebar learns it from the state pushed by ActivateTab; features
    // (session) from the strip notification.
    CefPostTask(TID_UI, base::BindOnce(&VeyraWindow::NotifyStripChanged,
                                       CefRefPtr<VeyraWindow>(this)));
  }
  EnsureTabCreated(tab);
}

int VeyraWindow::NeighbourOf(int id, const std::set<int>& leaving) const {
  const int i = strip_.IndexOf(id);
  if (i < 0) return 0;
  const auto& entries = strip_.tabs();
  auto usable = [&](int k, bool visible_only) {
    const int other = entries[static_cast<size_t>(k)].id;
    return !leaving.count(other) && other != id &&
           (!visible_only || !strip_.IsHidden(other));
  };
  for (bool visible_only : {true, false}) {
    for (int k = i + 1; k < strip_.count(); ++k) {
      if (usable(k, visible_only)) return entries[static_cast<size_t>(k)].id;
    }
    for (int k = i - 1; k >= 0; --k) {
      if (usable(k, visible_only)) return entries[static_cast<size_t>(k)].id;
    }
  }
  return 0;
}

bool VeyraWindow::KeepWindowOpenFor(const std::vector<int>& closing_ids) {
  if (!window_ || closing_) return false;
  const std::set<int> leaving(closing_ids.begin(), closing_ids.end());
  for (const auto& t : tabs_) {
    // Another tab of the shown space stays (pinned ones too). WS-002: other spaces' tabs do not count.
    if (!t->closing && !leaving.count(t->id) && t->space == active_space_) return false;
  }
  // WS-002: only tabs of other spaces go: the shown space keeps its tabs.
  if (std::none_of(closing_ids.begin(), closing_ids.end(), [&](int id) { return strip_.Contains(id); })) return false;
  // TAB-001 (0.3.2, the owner: "closing all tabs does NOT close the
  // browser"): the last tab never takes the window with it, on every path
  // (Ctrl/Cmd+W, the row's X, middle click, the tab menu, "Close other
  // tabs", "Delete group", tabs.close, a page closing itself). A new tab
  // page takes its place and is shown; closing the window itself (its close
  // button, Alt+F4, Ctrl/Cmd+Shift+W) still closes it.
  NewTabOptions options;
  options.activate = true;
  return InsertNewTab(kNewTabPageUrl, options) != 0;
}

int VeyraWindow::CloseSuccessor(int id, const std::set<int>& leaving) const {
  prefs::Prefs& prefs = profile_->prefs();
  const bool recent = !prefs.IsRegistered(settings::kAfterCloseKey) ||
                      prefs.GetString(settings::kAfterCloseKey) != "next";
  if (recent) {
    // TAB-019: the tab used before this one; one in a collapsed group only
    // if no visible one was used.
    for (bool visible_only : {true, false}) {
      for (auto it = recent_tabs_.rbegin(); it != recent_tabs_.rend(); ++it) {
        const int other = *it;
        if (other == id || leaving.count(other) || !strip_.Contains(other)) continue;
        const auto t = std::find_if(tabs_.begin(), tabs_.end(),
                                    [other](const auto& tab) { return tab->id == other; });
        if (t == tabs_.end() || (*t)->closing) continue;
        if (visible_only && strip_.IsHidden(other)) continue;
        return other;
      }
    }
  }
  return NeighbourOf(id, leaving);
}

void VeyraWindow::NoteTabShown(int id) {
  std::erase(recent_tabs_, id);
  recent_tabs_.push_back(id);
  // Bounded (a window rarely has more): the oldest entries go first.
  constexpr size_t kMaxRecent = 512;
  if (recent_tabs_.size() > kMaxRecent) recent_tabs_.erase(recent_tabs_.begin());
}

void VeyraWindow::CloseTab(int id) {
  Tab* tab = FindTabById(id);
  if (!tab || tab->closing) return;
  if (IsNewTabPageUrl(tab->url) && !tab->can_go_back && !tab->ghost && !tab->pinned && strip_.Contains(id) &&
      std::none_of(tabs_.begin(), tabs_.end(),
                   [&](const auto& t) { return t->id != id && !t->closing && t->space == active_space_; })) {
    return;  // The only tab is a fresh new tab page: it would be replaced by one.
  }
  KeepWindowOpenFor({id});  // The last tab: a new tab page first (TAB-001).
  tab = FindTabById(id);    // (InsertNewTab may have moved tabs_ around.)
  if (!tab || tab->closing) return;
  {
    const TabInfo info = MakeTabInfo(*tab);
    NotifyFeatures([&](Feature& f) { f.OnTabClosing(info); });
  }
  // WS-001: a closed pane ends its split view; the other pane stays, and shows next.
  const int split_partner = EndSplitOf(id);
  if (id == active_tab_id_) {
    // A tab a link click opened goes back to its opener (TAB-015, unless the
    // user switched tabs since); else the tab used before it (TAB-019), else
    // the next visible tab, else the previous one (not closing).
    if (split_partner) {
      ActivateTab(split_partner);
    } else if (const int opener_id = LinkCloseSuccessor(id)) {
      ActivateTab(opener_id);
    } else if (const int next_id = CloseSuccessor(id, {})) {
      ActivateTab(next_id);
    }
  }
  NoteUndoClose(*tab);  // TAB-016: an undo reopens it.
  tab->closing = true;
  // Leaves the strip now (its group may go away); the features hear about
  // it in EraseTab (OnTabClosed), not as a strip change.
  if (tabs::TabStripModel* strip = StripOfTab(id)) strip->Remove(id);  // WS-002: maybe another space's.
  SyncTabOrder();
  if (tab->browser) {
    // Runs unload handlers; OnBeforeClose finishes the job. Waits for a
    // dropdown popup of the page to close first (2026-11-26 crash).
    CloseTabBrowser(id, 0);
  } else if (tab->id != creating_tab_id_) {
    EraseTab(id);  // Never created (lazy or still queued).
  }
  PushState();
}

void VeyraWindow::CloseTabBrowser(int id, int waited_ms) {
  Tab* tab = FindTabById(id);
  // A window close (closing_) closes every browser itself (CanClose).
  if (!tab || !tab->browser || closing_) return;
  const CefWindowHandle handle = tab->browser->GetHost()->GetWindowHandle();
  // CEF closes the tab's widget right after the page; a Chromium dropdown
  // popup of the page (<datalist>, form suggestions) still fading out would
  // then touch the freed widget (app/platform/tab_host.h). Usually there is
  // none and the browser closes at once; otherwise the tab's window is
  // hidden (the popup closes) and the close waits for it, at most
  // kPagePopupWaitLimitMs.
  if (waited_ms < platform::kPagePopupWaitLimitMs && platform::PagePopupsOpen(handle)) {
    if (waited_ms == 0) platform::HideTabWindowForClose(handle);
    CefPostDelayedTask(TID_UI,
                       base::BindOnce(&VeyraWindow::CloseTabBrowser, CefRefPtr<VeyraWindow>(this),
                                      id, waited_ms + platform::kPagePopupPollMs),
                       platform::kPagePopupPollMs);
    return;
  }
  if (waited_ms >= platform::kPagePopupWaitLimitMs) {
    LOG(WARNING) << "Tab " << id << " closes with a page popup still open";
  }
  tab->browser->GetHost()->CloseBrowser(/*force_close=*/false);
}

void VeyraWindow::CloseTabs(const std::vector<int>& ids) {
  if (ids.empty()) return;
  // Every tab goes (e.g. "Delete group" on a window that is one group): a
  // new tab page stays and is shown (TAB-001); pinned tabs that stay keep
  // the window as it is.
  KeepWindowOpenFor(ids);
  const std::set<int> leaving(ids.begin(), ids.end());
  if (leaving.count(active_tab_id_)) {
    // Before the hand-over (CloseTab tells the others).
    if (const Tab* tab = FindTabById(active_tab_id_); tab && !tab->closing) {
      const TabInfo info = MakeTabInfo(*tab);
      NotifyFeatures([&](Feature& f) { f.OnTabClosing(info); });
    }
    if (const int next = CloseSuccessor(active_tab_id_, leaving)) ActivateTab(next);
  }
  for (int id : ids) CloseTab(id);
}

// ---------------------------------------------------------------------------
// Operations (public, see veyra_window.h)

std::vector<int> VeyraWindow::TabIdsInOrder() const {
  std::vector<int> out;
  for (const tabs::TabEntry& e : strip_.tabs()) out.push_back(e.id);
  return out;
}

bool VeyraWindow::IsTabPinned(int id) const {
  const tabs::TabEntry* e = strip_.Find(id);
  return e && e->pinned;
}

bool VeyraWindow::IsTabMuted(int id) const {
  for (const auto& tab : tabs_) {
    if (tab->id == id) return tab->muted;
  }
  return false;
}

bool VeyraWindow::PinTab(int id, bool pinned) {
  tabs::TabStripModel* strip = StripOfTab(id);  // WS-002: any space (pinned tabs in sync).
  if (!strip || !strip->SetPinned(id, pinned)) return false;
  NotifyStripChanged();
  return true;
}

bool VeyraWindow::MuteTab(int id, bool muted) {
  Tab* tab = FindTabById(id);
  if (!tab || tab->closing) return false;
  tab->muted = muted;
  if (tab->browser) {
    CefRefPtr<CefBrowserHost> host = tab->browser->GetHost();
    host->SetAudioMuted(muted);
    tab->muted = host->IsAudioMuted();
  }
  NotifyTabAudio(tab);
  PushState();
  return tab->muted == muted;
}

bool VeyraWindow::RenameTab(int id, const std::string& name) {
  Tab* tab = FindTabById(id);
  if (!tab || tab->closing || !strip_.Contains(id)) return false;
  std::string clean = tabs::SanitizeTabName(name);
  if (clean == tab->custom_title) return true;
  tab->custom_title = std::move(clean);
  if (id == active_tab_id_) UpdateWindowTitle();
  NotifyStripChanged();  // The sidebar and the session (saved with it).
  return true;
}

bool VeyraWindow::RenameTabCommand(int id) {
  Tab* tab = FindTabById(id);
  if (!tab || tab->closing || !strip_.Contains(id) || !ui_browser_) return false;
  ExitPageFullscreen();  // The field is in the sidebar (no-op if none).
  // The name field is in the tab panel: show it if Ctrl/Cmd+Shift+E or full
  // screen hid it, open a collapsed one over the page (as the address field).
  if (sidebar_hidden_ || fullscreen_) {
    sidebar_hidden_ = false;
    SetSidebarVisible(true);
  }
  if (sidebar_collapsed_ || focus_mode_) SetSidebarPeek(true);
  FocusSidebar();
  CefRefPtr<CefDictionaryValue> data = CefDictionaryValue::Create();
  data->SetInt("id", id);
  PushEvent("tabs.rename", data);
  // From the palette, the window just became active again and (macOS) may
  // hand the keys back to the page a moment later: once more when the field
  // is open (ui.focus {field: true}).
  CefPostDelayedTask(TID_UI,
                     base::BindOnce(
                         [](CefRefPtr<VeyraWindow> self) {
                           if (self->sidebar_field_open_ && !self->closing_) self->FocusSidebar();
                         },
                         CefRefPtr<VeyraWindow>(this)),
                     300);
  return true;
}

bool VeyraWindow::ReloadTab(int id) {
  Tab* tab = FindTabById(id);
  if (!tab || tab->closing) return false;
  if (tab->browser) {
    tab->browser->Reload();
  } else {
    EnsureTabCreated(tab);  // A placeholder loads in the background.
  }
  return true;
}

int VeyraWindow::DuplicateTab(int id) {
  Tab* src = FindTabById(id);
  if (!src || src->closing || !strip_.Contains(id)) return 0;
  // CEF cannot copy a browser's back/forward history: the duplicate loads
  // the same URL as a new page.
  NewTabOptions options;
  options.pinned = src->pinned;
  options.index = src->pinned ? strip_.IndexOf(id) + 1
                              : strip_.IndexBelow(id, &options.group);
  options.title = src->title;
  options.custom_title = src->custom_title;  // TAB-014: same name.
  options.favicon = src->favicon;
  const std::string url = src->url.empty() ? std::string(kNewTabPageUrl) : src->url;
  const int new_id = InsertNewTab(url, options);
  if (Tab* dup = FindTabById(new_id)) dup->muted = src->muted;
  return new_id;
}

int VeyraWindow::NewTabBelow(int id) {
  if (!strip_.Contains(id)) return 0;
  NewTabOptions options;
  options.index = strip_.IndexBelow(id, &options.group);
  const int new_id = InsertNewTab(kNewTabPageUrl, options);
  if (new_id) FocusAddressField();
  return new_id;
}

bool VeyraWindow::MoveTab(int id, int index, int group_id,
                          std::optional<bool> pinned) {
  if (!strip_.Contains(id)) return false;
  bool changed = false;
  if (pinned) changed = strip_.SetPinned(id, *pinned);
  const bool now_pinned = strip_.Find(id)->pinned;
  changed = strip_.Move(id, index, now_pinned ? 0 : group_id) || changed;
  if (changed) NotifyStripChanged();
  return changed;
}

bool VeyraWindow::MoveTabBy(int id, int delta) {
  if (!strip_.MoveBy(id, delta)) return false;
  NotifyStripChanged();
  return true;
}

int VeyraWindow::CloseOtherTabs(int id) {
  const std::vector<int> ids = strip_.OthersOf(id);
  if (ids.empty()) return 0;
  ActivateTab(id);
  CloseTabs(ids);
  return static_cast<int>(ids.size());
}

int VeyraWindow::CloseTabsBelow(int id) {
  const std::vector<int> ids = strip_.Below(id);
  CloseTabs(ids);
  return static_cast<int>(ids.size());
}

int VeyraWindow::CloseDuplicateTabs(int id) {
  const std::vector<int> ids =
      strip_.Duplicates(id, active_tab_id_, [this](int tab_id) {
        const Tab* tab = FindTabById(tab_id);
        return tab ? tab->url : std::string();
      });
  CloseTabs(ids);
  return static_cast<int>(ids.size());
}

int VeyraWindow::CreateGroup(const std::vector<int>& ids,
                             const std::string& title,
                             const std::string& color) {
  std::vector<int> known;
  for (int id : ids) {
    if (strip_.Contains(id)) known.push_back(id);
  }
  if (known.empty()) return 0;
  tabs::TabGroup group;
  group.id = g_next_group_id++;
  group.title = title;
  if (tabs::IsValidGroupColor(color)) {
    group.color = color;
  } else {
    // The first palette color no group of this window uses yet.
    std::set<std::string> used;
    for (const tabs::TabGroup& g : strip_.OrderedGroups()) used.insert(g.color);
    group.color = std::string(tabs::kGroupColors[1]);  // Blue.
    for (size_t i = 0; i < tabs::kGroupColors.size(); ++i) {
      const std::string c(tabs::kGroupColors[(i + 1) % tabs::kGroupColors.size()]);
      if (!used.count(c)) {
        group.color = c;
        break;
      }
    }
  }
  if (!strip_.CreateGroup(group, known)) return 0;
  NotifyStripChanged();
  return group.id;
}

bool VeyraWindow::AddTabsToGroup(int group_id, const std::vector<int>& ids) {
  if (!strip_.AddToGroup(group_id, ids)) return false;
  NotifyStripChanged();
  return true;
}

bool VeyraWindow::RemoveTabsFromGroup(const std::vector<int>& ids) {
  if (!strip_.RemoveFromGroup(ids)) return false;
  NotifyStripChanged();
  return true;
}

bool VeyraWindow::UpdateGroup(int group_id, std::optional<std::string> title,
                              std::optional<std::string> color,
                              std::optional<bool> collapsed) {
  const tabs::TabGroup* group = strip_.FindGroup(group_id);
  if (!group || (color && !tabs::IsValidGroupColor(*color))) return false;
  if (collapsed.value_or(false) && !group->collapsed) {
    const tabs::TabEntry* active = strip_.Find(active_tab_id_);
    if (active && active->group == group_id) {
      // The active tab is never hidden: activate the nearest tab outside the
      // group, or open a new tab page after it if there is none.
      if (const int next = strip_.NearestOutsideGroup(group_id)) {
        ActivateTab(next);
      } else {
        NewTabOptions options;
        options.index = strip_.GroupRange(group_id)->second + 1;
        InsertNewTab(kNewTabPageUrl, options);
      }
    }
  }
  if (!strip_.UpdateGroup(group_id, title, color, collapsed)) return false;
  NotifyStripChanged();
  return true;
}

bool VeyraWindow::UngroupTabs(int group_id) {
  if (!strip_.Ungroup(group_id)) return false;
  NotifyStripChanged();
  return true;
}

bool VeyraWindow::CloseGroup(int group_id) {
  const std::vector<int> ids = strip_.GroupTabs(group_id);
  if (ids.empty()) return false;
  CloseTabs(ids);  // Every tab of the window: a new tab page stays (TAB-001).
  return true;
}

bool VeyraWindow::MoveGroup(int group_id, int index) {
  if (!strip_.MoveGroup(group_id, index)) return false;
  NotifyStripChanged();
  return true;
}

int VeyraWindow::NewTabInGroup(int group_id) {
  const auto range = strip_.GroupRange(group_id);
  if (!range) return 0;
  strip_.UpdateGroup(group_id, std::nullopt, std::nullopt, false);
  NewTabOptions options;
  options.index = range->second + 1;
  options.group = group_id;
  const int id = InsertNewTab(kNewTabPageUrl, options);
  if (id) FocusAddressField();
  return id;
}

bool VeyraWindow::MoveGroupToNewWindow(int group_id) {
  return MoveTabsToNewWindow(strip_.GroupTabs(group_id));
}

void VeyraWindow::RestoreTabHere(const RestoredTab& restored,
                                 const TabGroupInfo* group) {
  const std::string url = restored.url.empty() || IsUiUrl(restored.url)
                              ? std::string(kNewTabPageUrl)
                              : restored.url;
  // Into an existing group with the same name and color, if there is one.
  int group_id = 0;
  if (group && !restored.pinned) {
    for (const tabs::TabGroup& g : strip_.OrderedGroups()) {
      if (g.title == tabs::SanitizeGroupTitle(group->title) && g.color == group->color) {
        group_id = g.id;
        break;
      }
    }
  }
  NewTabOptions options;
  options.pinned = restored.pinned;
  options.group = group_id;
  options.title = restored.title;
  options.custom_title = restored.custom_title;
  options.favicon = restored.favicon;
  options.muted = restored.muted;
  options.keep_awake = restored.keep_awake;  // MEM-009.
  // WS-002: back in its space if it still exists (shown then); a group of the shown space is matched above.
  if (!group_id && spaces::FindSpace(space_list_, restored.space)) options.space = restored.space;
  if (group_id) options.index = strip_.GroupRange(group_id)->second + 1;
  const int id = InsertNewTab(url, options);
  if (id && group && !restored.pinned && !group_id) {
    CreateGroup({id}, group->title, group->color);
  }
  if (window_) window_->Activate();
}

// ---------------------------------------------------------------------------
// Moving tabs to a new window (TAB-002)

VeyraWindow* VeyraWindow::MovedTabOwner(CefRefPtr<CefBrowser> browser) {
  if (!browser || moved_out_browsers_.empty() ||
      !moved_out_browsers_.count(browser->GetIdentifier())) {
    return nullptr;
  }
  for (VeyraWindow* w : LiveWindows()) {
    if (w != this && w->HasTabBrowser(browser)) return w;
  }
  return nullptr;
}

bool VeyraWindow::MoveTabsToNewWindow(const std::vector<int>& ids) {
  if (closing_ || !window_) return false;
  const std::set<int> wanted(ids.begin(), ids.end());
  std::vector<int> order;  // Strip order.
  for (const tabs::TabEntry& e : strip_.tabs()) {
    if (wanted.count(e.id)) order.push_back(e.id);
  }
  if (order.empty() || static_cast<int>(order.size()) >= strip_.count()) {
    return false;  // Nothing to move, or nothing would stay here.
  }
  if (std::find(order.begin(), order.end(), creating_tab_id_) != order.end()) {
    return false;  // Its browser is being created right now.
  }
  // Groups come along: a whole group keeps its id, part of a group becomes
  // a copy (same name and color) with a new id.
  std::map<int, int> group_map;
  std::vector<tabs::TabGroup> groups;
  for (int id : order) {
    const int g = strip_.Find(id)->group;
    if (g == 0 || group_map.count(g)) continue;
    const std::vector<int> members = strip_.GroupTabs(g);
    const bool whole = std::all_of(members.begin(), members.end(),
                                   [&](int m) { return wanted.count(m) > 0; });
    tabs::TabGroup copy = *strip_.FindGroup(g);
    copy.id = whole ? g : g_next_group_id++;
    // Part of a mirrored group: the copy is a normal group (its tabs leave
    // the mirrored group, app/features/sharedgroups).
    if (!whole) copy.mirror_id.clear();
    group_map[g] = copy.id;
    groups.push_back(copy);
  }
  const int moved_active =
      wanted.count(active_tab_id_) ? active_tab_id_ : order.front();
  if (wanted.count(active_tab_id_)) {
    std::set<int> leaving(order.begin(), order.end());
    if (const int next = CloseSuccessor(active_tab_id_, leaving)) ActivateTab(next);
  }

  if (!platform::CanReparentTabWindows()) {
    // Fallback: reopen the pages in a new window (reloads them).
    RestoredWindow spec;
    std::map<int, int> local;
    for (const tabs::TabGroup& g : groups) {
      local[g.id] = static_cast<int>(spec.groups.size()) + 1;
      spec.groups.push_back(TabGroupInfo{local[g.id], g.title, g.color, g.collapsed, g.mirror_id});
    }
    for (int id : order) {
      const Tab* tab = FindTabById(id);
      const tabs::TabEntry* e = strip_.Find(id);
      if (id == moved_active) spec.active_index = static_cast<int>(spec.tabs.size());
      RestoredTab t;
      t.url = tab->url;
      t.title = tab->title;
      t.custom_title = tab->custom_title;
      t.favicon = tab->favicon;
      t.pinned = e->pinned;
      t.group_id = e->group ? local[group_map[e->group]] : 0;
      t.mirror_id = tab->mirror_id;
      t.ghost = tab->ghost;  // TAB-017: stays a ghost (idle time starts again).
      t.ghost_minutes = tab->ghost_minutes;
      t.keep_awake = tab->keep_awake;  // MEM-009.
      if (const tabs::SplitPair* p = split_.Find(id)) {  // WS-001: a pair moved together stays one.
        t.split = split_.SavedNumber(strip_, id);
        t.split_ratio = p->ratio;
        t.split_vertical = p->vertical;
      }
      t.space = tab->space;            // WS-002.
      t.last_used_ms = tab->last_used_ms;
      spec.tabs.push_back(std::move(t));
    }
    NoteUndoMove(CreateRestored(spec, is_private_, profile_->id(), window_id_), order);  // TAB-016.
    CloseTabs(order);
    return true;
  }

  CefRefPtr<VeyraWindow> target =
      new VeyraWindow({}, 0, is_private_, profile_->id());
  target->adopting_ = true;
  target->adopted_active_id_ = moved_active;
  target->active_space_ = active_space_;  // WS-002: the tabs keep their space.
  for (const tabs::TabGroup& g : groups) target->strip_.AddGroup(g);
  for (int id : order) {
    auto it = std::find_if(tabs_.begin(), tabs_.end(),
                           [id](const auto& t) { return t->id == id; });
    std::unique_ptr<Tab> tab = std::move(*it);
    tabs_.erase(it);
    const tabs::TabEntry entry = *strip_.Find(id);
    strip_.Remove(id);
    pending_tab_ids_.erase(
        std::remove(pending_tab_ids_.begin(), pending_tab_ids_.end(), id),
        pending_tab_ids_.end());
    if (tab->browser) {
      // Hidden until the new window shows it; its callbacks keep coming
      // here and are forwarded (MovedTabOwner).
      platform::SetTabWindowVisible(tab->browser->GetHost()->GetWindowHandle(),
                                    false, CefSize());
      moved_out_browsers_.insert(tab->browser->GetIdentifier());
    } else {
      tab->lazy = true;  // Created in the new window when activated.
    }
    if (auto sub = page_subscriptions_.find(id); sub != page_subscriptions_.end()) {
      target->page_subscriptions_[id] = sub->second;
      page_subscriptions_.erase(sub);
    }
    tab->moved_from_window = window_id_;  // TAB-016.
    target->tabs_.push_back(std::move(tab));
    target->strip_.Insert(id, -1, entry.pinned,
                          entry.group ? group_map[entry.group] : 0);
  }
  // WS-001: a split view pair moved together stays one in the new window.
  for (const tabs::SplitPair& p : split_.pairs()) {
    if (std::count(order.begin(), order.end(), p.first) && std::count(order.begin(), order.end(), p.second)) {
      target->split_.Add(p.first, p.second, p.ratio, p.vertical);
    }
  }
  for (int id : order) EndSplitOf(id);
  target->SyncTabOrder();
  SyncTabOrder();
  // The new window adopts the tabs in OnWindowCreated (OpenInitialTabs) and
  // tells the features first, so the session moves them instead of seeing
  // them leave this window.
  NoteUndoMove(target->window_id_, order);  // TAB-016.
  CefWindow::CreateTopLevelWindow(target);
  NotifyStripChanged();
  UpdateWindowTitle();
  return true;
}

// ---------------------------------------------------------------------------
// Favicons (TAB-004) and audio (TAB-005)

void VeyraWindow::OnFaviconURLChange(CefRefPtr<CefBrowser> browser,
                                     const std::vector<CefString>& icon_urls) {
  if (VeyraWindow* owner = MovedTabOwner(browser)) {
    return owner->OnFaviconURLChange(browser, icon_urls);
  }
  Tab* tab = FindTabByBrowser(browser);
  if (!tab || tab->closing) return;
  std::string url;
  for (const CefString& candidate : icon_urls) {
    std::string s = candidate.ToString();
    if (IsFetchableFaviconUrl(s)) {
      url = std::move(s);
      break;
    }
  }
  if (url.empty()) return;  // NoteLoadFinished falls back to /favicon.ico.
  tab->favicon_seen = true;
  if (url == tab->favicon_url && !tab->favicon.empty()) {
    RememberNavIcon(tab);  // Same icon as the previous page (history menus).
    return;
  }
  RequestFavicon(tab, url);
}

void VeyraWindow::NoteMainFrameLoadStart(Tab* tab) {
  ++tab->load_starts;
  tab->favicon_seen = false;
  ++tab->favicon_seq;  // A download for the previous page is stale now.
}

void VeyraWindow::NoteLoadFinished(Tab* tab) {
  if (tab->favicon_seen || tab->closing) return;
  tab->favicon_seen = true;
  const std::string fallback = DefaultFaviconUrl(tab->url);
  if (fallback.empty()) {
    // Internal pages and other schemes: the sidebar's letter placeholder.
    if (!tab->favicon.empty()) {
      tab->favicon.clear();
      tab->favicon_url.clear();
      NotifyStripChanged();
    }
    return;
  }
  if (fallback == tab->favicon_url && !tab->favicon.empty()) {
    RememberNavIcon(tab);
    return;
  }
  RequestFavicon(tab, fallback);
}

void VeyraWindow::RequestFavicon(Tab* tab, const std::string& url) {
  if (!tab->browser) return;
  tab->favicon_url = url;
  const int seq = ++tab->favicon_seq;
  tab->browser->GetHost()->DownloadImage(url, /*is_favicon=*/true,
                                         /*max_image_size=*/16,
                                         /*bypass_cache=*/false,
                                         new FaviconDownload(this, tab->id, seq));
}

void VeyraWindow::OnFaviconDownloaded(int tab_id, int seq,
                                      CefRefPtr<CefImage> image) {
  Tab* tab = FindTabById(tab_id);
  if (!tab || tab->closing || tab->favicon_seq != seq) return;
  std::string data_url;
  if (image) {
    // 32 px for high-DPI sidebars when the icon has it, else 16 px.
    for (float scale : {2.0f, 1.0f}) {
      int w = 0, h = 0;
      CefRefPtr<CefBinaryValue> png = image->GetAsPNG(scale, true, w, h);
      if (!png || png->GetSize() == 0 || png->GetSize() > kMaxFaviconPngBytes) {
        continue;
      }
      std::string bytes(png->GetSize(), '\0');
      png->GetData(bytes.data(), bytes.size(), 0);
      data_url = "data:image/png;base64," +
                 CefBase64Encode(bytes.data(), bytes.size()).ToString();
      break;
    }
  }
  if (data_url == tab->favicon) {
    RememberNavIcon(tab);  // History menus (PG-001).
    return;
  }
  tab->favicon = std::move(data_url);
  RememberNavIcon(tab);
  if (tab->favicon.empty()) tab->favicon_url.clear();
  NotifyStripChanged();  // The session keeps it for lazy restore.
  NoteFaviconForBookmarksBar(tab->url, tab->favicon);  // TB-004.
}

void VeyraWindow::OnTabBrowserCreated(Tab* tab) {
  if (tab->muted) tab->browser->GetHost()->SetAudioMuted(true);
}

// ---------------------------------------------------------------------------
// Sidebar state and commands (ui/BRIDGE.md)

void VeyraWindow::FillTabState(CefRefPtr<CefDictionaryValue> out,
                               const Tab& tab) const {
  if (tab.favicon.empty()) {
    out->SetNull("favicon");
  } else {
    out->SetString("favicon", tab.favicon);
  }
  out->SetBool("pinned", tab.pinned);
  if (tab.group) {
    out->SetInt("group", tab.group);
  } else {
    out->SetNull("group");
  }
  out->SetBool("audible", tab.audible.shown());  // TAB-005 (see top).
  out->SetBool("muted", tab.muted);
  if (tab.keep_awake) out->SetBool("keepAwake", true);  // MEM-009 (tab menu, indicator).
  // A new tab page without a browser (opened in the background, restored)
  // has nothing to wake: it does not look asleep.
  out->SetBool("sleeping", tab.lazy && !tab.browser && !IsNewTabPageUrl(tab.url));
  // TAB-008: the hover card picture's number (0: none; tabs.preview).
  out->SetInt("thumb", tab.thumb.empty() ? 0 : tab.thumb_seq);
  FillTabsPlus2State(out, tab);  // TAB-017/018: ghost, shorter title.
  FillSplitState(out, tab);  // WS-001: "split" (first / second pane).
}

CefRefPtr<CefListValue> VeyraWindow::GroupsState() const {
  CefRefPtr<CefListValue> list = CefListValue::Create();
  size_t i = 0;
  for (const tabs::TabGroup& g : strip_.OrderedGroups()) {
    CefRefPtr<CefDictionaryValue> item = CefDictionaryValue::Create();
    item->SetInt("id", g.id);
    item->SetString("title", g.title);
    item->SetString("color", g.color);
    item->SetBool("collapsed", g.collapsed);
    if (!g.mirror_id.empty()) item->SetBool("mirrored", true);  // docs/bridge/sharedgroups.md
    list->SetDictionary(i++, item);
  }
  return list;
}

bool VeyraWindow::HandleTabStripCommand(const std::string& cmd,
                                        CefRefPtr<CefDictionaryValue> args,
                                        CefRefPtr<Callback> callback) {
  auto fail = [&](int code, const char* message) {
    callback->Failure(code, message);
    return true;
  };
  auto ok = [&]() {
    callback->Success("{\"ok\":true}");
    return true;
  };
  // A tab id of this window (open, not closing).
  auto tab_arg = [&](const char* key, int* out) {
    const std::optional<int> id = IntArg(args, key);
    if (!id || *id <= 0 || !strip_.Contains(*id)) return false;
    *out = *id;
    return true;
  };
  auto group_arg = [&](const char* key, int* out) {
    const std::optional<int> id = IntArg(args, key);
    if (!id || *id <= 0 || !strip_.FindGroup(*id)) return false;
    *out = *id;
    return true;
  };
  // A non-empty list of tab ids of this window.
  auto ids_arg = [&](std::vector<int>* out) {
    if (args->GetType("ids") != VTYPE_LIST) return false;
    CefRefPtr<CefListValue> list = args->GetList("ids");
    const size_t n = list->GetSize();
    if (n == 0 || n > static_cast<size_t>(kMaxIdsPerCommand)) return false;
    for (size_t i = 0; i < n; ++i) {
      int id = 0;
      if (list->GetType(i) == VTYPE_INT) {
        id = list->GetInt(i);
      } else if (list->GetType(i) == VTYPE_DOUBLE &&
                 std::floor(list->GetDouble(i)) == list->GetDouble(i) &&
                 std::fabs(list->GetDouble(i)) < 2.0e9) {
        id = static_cast<int>(list->GetDouble(i));
      }
      if (id <= 0 || !strip_.Contains(id)) return false;
      out->push_back(id);
    }
    return true;
  };
  auto title_arg = [&](std::optional<std::string>* out) {
    if (!args->HasKey("title")) return true;
    if (args->GetType("title") != VTYPE_STRING) return false;
    const std::string title = args->GetString("title").ToString();
    if (title.size() > kMaxGroupTitleArg) return false;
    *out = title;
    return true;
  };
  auto color_arg = [&](std::optional<std::string>* out) {
    if (!args->HasKey("color")) return true;
    if (args->GetType("color") != VTYPE_STRING) return false;
    std::string color = args->GetString("color").ToString();
    // A custom color may come as "#RRGGBB"; it is kept lowercase.
    if (color.size() == 7 && color[0] == '#') {
      for (char& c : color) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    if (!tabs::IsValidGroupColor(color)) return false;
    *out = color;
    return true;
  };

  int id = 0;
  if (cmd == "tabs.pin") {
    const std::optional<bool> pinned = BoolArg(args, "pinned");
    if (!tab_arg("id", &id) || !pinned) return fail(400, "expected {id, pinned: boolean}");
    PinTab(id, *pinned);
    return ok();
  }
  if (cmd == "tabs.rename") {
    // TAB-014: {id, name: string} ("" resets to the page title).
    if (!tab_arg("id", &id)) return fail(404, "unknown tab");
    if (args->GetType("name") != VTYPE_STRING) return fail(400, "expected {id, name: string}");
    const std::string name = args->GetString("name").ToString();
    if (name.size() > kMaxTabNameArg) return fail(400, "name too long");
    RenameTab(id, name);
    return ok();
  }
  if (cmd == "tabs.mute") {
    const std::optional<bool> muted = BoolArg(args, "muted");
    if (!tab_arg("id", &id) || !muted) return fail(400, "expected {id, muted: boolean}");
    if (!MuteTab(id, *muted)) return fail(409, "cannot change the tab's audio");
    return ok();
  }
  if (cmd == "tabs.reload" || cmd == "tabs.duplicate" || cmd == "tabs.newBelow" ||
      cmd == "tabs.closeOthers" || cmd == "tabs.closeBelow" ||
      cmd == "tabs.closeDuplicates") {
    if (!tab_arg("id", &id)) return fail(404, "unknown tab");
    if (cmd == "tabs.reload") {
      ReloadTab(id);
    } else if (cmd == "tabs.duplicate") {
      if (!DuplicateTab(id)) return fail(409, "cannot duplicate this tab");
    } else if (cmd == "tabs.newBelow") {
      if (!NewTabBelow(id)) return fail(409, "cannot open a tab");
    } else if (cmd == "tabs.closeOthers") {
      CloseOtherTabs(id);
    } else if (cmd == "tabs.closeBelow") {
      CloseTabsBelow(id);
    } else {
      CloseDuplicateTabs(id);
    }
    return ok();
  }
  if (cmd == "tabs.sleep" || cmd == "tabs.sleepOthers") {
    // MEM-004 (app/core/veyra_window_memory.cc).
    if (!tab_arg("id", &id)) return fail(404, "unknown tab");
    if (cmd == "tabs.sleep") {
      if (!SleepTabCommand(id)) return fail(409, "this tab cannot sleep");
      return ok();
    }
    callback->Success("{\"ok\":true,\"count\":" + std::to_string(SleepOtherTabs(id)) + "}");
    return true;
  }
  if (cmd == "tabs.keepAwake") {
    // MEM-009 {id, on: boolean}: "Never sleep this tab".
    const std::optional<bool> on = BoolArg(args, "on");
    if (!tab_arg("id", &id) || !on) return fail(400, "expected {id, on: boolean}");
    if (!SetTabKeepAwake(id, *on)) return fail(404, "unknown tab");
    return ok();
  }
  if (cmd == "tabs.move") {
    // {id, index, group?: id | 0 | null, pinned?: boolean}
    const std::optional<int> index = IntArg(args, "index");
    if (!tab_arg("id", &id) || !index || *index < 0) {
      return fail(400, "expected {id, index >= 0, group?, pinned?}");
    }
    int group = 0;
    if (args->HasKey("group") && args->GetType("group") != VTYPE_NULL) {
      const std::optional<int> g = IntArg(args, "group");
      if (!g || *g < 0) return fail(400, "group must be a group id, 0 or null");
      if (*g != 0 && !strip_.FindGroup(*g)) return fail(404, "unknown group");
      group = *g;
    }
    std::optional<bool> pinned;
    if (args->HasKey("pinned")) {
      pinned = BoolArg(args, "pinned");
      if (!pinned) return fail(400, "pinned must be a boolean");
    }
    MoveTab(id, *index, group, pinned);
    return ok();
  }
  if (cmd == "tabs.moveToNewWindow") {
    std::vector<int> ids;
    if (!ids_arg(&ids)) return fail(400, "expected {ids: tab id[1..500]}");
    if (!MoveTabsToNewWindow(ids)) return fail(409, "cannot move these tabs");
    return ok();
  }
  if (cmd == "groups.create") {
    std::vector<int> ids;
    std::optional<std::string> title, color;
    if (!ids_arg(&ids) || !title_arg(&title) || !color_arg(&color)) {
      return fail(400, "expected {ids: tab id[1..500], title?: string, color?: GroupColor}");
    }
    const int group = CreateGroup(ids, title.value_or(""), color.value_or(""));
    if (!group) return fail(409, "cannot create the group");
    callback->Success("{\"ok\":true,\"id\":" + std::to_string(group) + "}");
    return true;
  }
  if (cmd == "groups.update") {
    std::optional<std::string> title, color;
    std::optional<bool> collapsed;
    if (args->HasKey("collapsed")) {
      collapsed = BoolArg(args, "collapsed");
      if (!collapsed) return fail(400, "collapsed must be a boolean");
    }
    if (!group_arg("id", &id)) return fail(404, "unknown group");
    if (!title_arg(&title) || !color_arg(&color)) {
      return fail(400, "expected {id, title?: string, color?: GroupColor, collapsed?: boolean}");
    }
    UpdateGroup(id, title, color, collapsed);
    return ok();
  }
  if (cmd == "groups.addTabs") {
    std::vector<int> ids;
    if (!group_arg("id", &id)) return fail(404, "unknown group");
    if (!ids_arg(&ids)) return fail(400, "expected {id, ids: tab id[1..500]}");
    AddTabsToGroup(id, ids);
    return ok();
  }
  if (cmd == "groups.removeTabs") {
    std::vector<int> ids;
    if (!ids_arg(&ids)) return fail(400, "expected {ids: tab id[1..500]}");
    RemoveTabsFromGroup(ids);
    return ok();
  }
  if (cmd == "groups.move") {
    const std::optional<int> index = IntArg(args, "index");
    if (!group_arg("id", &id)) return fail(404, "unknown group");
    if (!index || *index < 0) return fail(400, "expected {id, index >= 0}");
    MoveGroup(id, *index);
    return ok();
  }
  if (cmd == "groups.ungroup" || cmd == "groups.close" || cmd == "groups.newTab" ||
      cmd == "groups.moveToNewWindow") {
    if (!group_arg("id", &id)) return fail(404, "unknown group");
    if (cmd == "groups.ungroup") {
      UngroupTabs(id);
    } else if (cmd == "groups.close") {
      CloseGroup(id);
    } else if (cmd == "groups.newTab") {
      NewTabInGroup(id);
    } else if (!MoveGroupToNewWindow(id)) {
      return fail(409, "cannot move the group (it holds every tab)");
    }
    return ok();
  }
  return false;
}

}  // namespace veyra
