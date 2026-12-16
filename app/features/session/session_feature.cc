// "session" feature (see session_feature.h).
//
// Bridge (docs/bridge/session.md):
//   session.lastSession {}              -> {available, windows, tabs, savedAt, crashed}
//   session.restoreLast {}              -> {ok}      callers: sidebar, veyra://newtab
//   session.recentlyClosed {limit?}     -> {items}
//   session.reopen {id}                 -> {ok}
//   session.removeClosed {id}           -> {ok}      callers: sidebar, veyra://newtab
//   session.undoRemoveClosed {id}       -> {ok}
//   session.getStartup {}               -> {mode, pages}   callers: sidebar, veyra://settings
//   session.setStartup {mode, pages?}   -> {ok}
//   event session.changed {}

#include "app/features/session/session_feature.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <limits>
#include <utility>

#include "app/features/session/core/session_sync_access.h"
#include "app/features/session/core/session_types.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"

namespace veyra {
namespace {

using session::ClosedItem;
using session::ClosedKind;
using session::SessionData;
using session::StartupMode;

int64_t WallNowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

int64_t MonotonicNowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

void PostDelayedToUi(std::function<void()> task, int64_t delay_ms) {
  CefPostDelayedTask(TID_UI,
                     base::BindOnce([](std::function<void()> t) { t(); },
                                    std::move(task)),
                     delay_ms);
}

session::TabState ToState(const TabInfo& info) {
  session::TabState s;
  s.window_id = info.window_id;
  s.tab_id = info.tab_id;
  s.index = info.index;
  s.url = info.url;
  s.title = info.title;
  s.custom_title = info.custom_title;
  s.active = info.active;
  s.pinned = info.pinned;
  s.group_id = info.group_id;
  s.favicon = info.favicon;
  s.mirror_id = info.mirror_id;
  s.ghost = info.ghost;
  s.ghost_minutes = info.ghost_minutes;
  s.ghost_last_used_ms = info.ghost_last_used_ms;
  s.muted = info.muted;
  s.keep_awake = info.keep_awake;  // MEM-009.
  s.split = info.split;  // WS-001: split view pair.
  s.split_ratio = info.split_ratio;
  s.split_vertical = info.split_vertical;
  s.space = info.space;            // WS-002.
  s.last_used_ms = info.last_used_ms;
  return s;
}

// Integer argument (JSON numbers may arrive as int or integral double).
std::optional<int64_t> GetInteger(const CefRefPtr<CefDictionaryValue>& args,
                                  const char* key) {
  switch (args->GetType(key)) {
    case VTYPE_INT:
      return args->GetInt(key);
    case VTYPE_DOUBLE: {
      const double d = args->GetDouble(key);
      if (std::isfinite(d) && std::floor(d) == d && std::fabs(d) < 9.0e15) {
        return static_cast<int64_t>(d);
      }
      return std::nullopt;
    }
    default:
      return std::nullopt;
  }
}

bool CanReopen(const session::SavedTab& tab) {
  return !session::IsSidebarUrl(tab.url) && session::IsRestorableUrl(tab.url);
}

TabGroupInfo ToGroupInfo(const session::SavedGroup& g) {
  TabGroupInfo info;
  info.id = g.id;
  info.title = g.title;
  info.color = g.color;
  info.collapsed = g.collapsed;
  info.mirror_id = g.mirror_id;  // Snapshot only (recently closed items have none).
  return info;
}

RestoredTab ToRestoredTab(const session::SavedTab& t) {
  RestoredTab out;
  out.url = t.url;
  out.title = t.title;
  out.custom_title = t.custom_title;
  out.favicon = t.favicon;
  out.pinned = t.pinned;
  out.group_id = t.pinned ? 0 : t.group;
  out.mirror_id = t.mirror_id;
  out.ghost = t.ghost;
  out.ghost_minutes = t.ghost_minutes;
  out.ghost_last_used_ms = t.ghost_last_used_ms;
  out.muted = t.muted;
  out.keep_awake = t.keep_awake;  // MEM-009.
  out.split = t.split;  // WS-001: split view pair.
  out.split_ratio = t.split_ratio;
  out.split_vertical = t.split_vertical;
  out.space = t.space;            // WS-002.
  out.last_used_ms = t.last_used_ms;
  return out;
}

// The tabs of |window| that may be reopened, with the active index remapped
// and the groups they use.
RestoredWindow ToRestored(const session::SavedWindow& window) {
  RestoredWindow out;
  for (size_t i = 0; i < window.tabs.size(); ++i) {
    const session::SavedTab& tab = window.tabs[i];
    if (!CanReopen(tab)) continue;
    if (static_cast<int>(i) == window.active_index) {
      out.active_index = static_cast<int>(out.tabs.size());
    }
    out.tabs.push_back(ToRestoredTab(tab));
  }
  for (const session::SavedGroup& g : window.groups) {
    const bool used = std::any_of(out.tabs.begin(), out.tabs.end(),
                                  [&](const RestoredTab& t) { return t.group_id == g.id; });
    if (used) out.groups.push_back(ToGroupInfo(g));
  }
  // WIN-004: the window code moves it onto a monitor if needed.
  const session::SavedPlacement& p = window.placement;
  out.placement = WindowPlacement{p.x, p.y, p.width, p.height, p.state, p.sidebar_hidden,
                                  p.system_fullscreen};
  return out;
}

// |session| without its pinned tabs (they were already reopened at startup,
// PIN-002); windows left without tabs are dropped.
SessionData WithoutPinned(SessionData session) {
  for (session::SavedWindow& w : session.windows) {
    session::SavedWindow kept;
    kept.groups = w.groups;
    for (size_t i = 0; i < w.tabs.size(); ++i) {
      if (w.tabs[i].pinned) continue;
      if (static_cast<int>(i) == w.active_index) {
        kept.active_index = static_cast<int>(kept.tabs.size());
      }
      kept.tabs.push_back(w.tabs[i]);
    }
    session::NormalizeGroups(kept);
    w = std::move(kept);
  }
  std::erase_if(session.windows,
                [](const session::SavedWindow& w) { return w.tabs.empty(); });
  return session;
}

}  // namespace

// Sync's view of this profile's open tabs (session_sync_access.h).
class SessionFeature::SyncAccess : public session::SessionSyncAccess {
 public:
  explicit SyncAccess(SessionFeature* feature) : feature_(feature) {}
  // TAB-017: ghost tabs never leave the device.
  session::SessionData OpenWindows() const override {
    session::SessionData open = feature_->model_.Snapshot();
    session::DropGhostTabs(open);
    return open;
  }
  void SetChangeObserver(std::function<void()> observer) override { feature_->sync_observer_ = std::move(observer); }

 private:
  SessionFeature* feature_;
};

SessionFeature::SessionFeature()
    : self_(std::make_shared<SessionFeature*>(this)) {}

SessionFeature::~SessionFeature() {
  if (sync_access_) {
    auto& registry = session::SessionSyncAccessRegistry();
    auto it = registry.find(sync_key_);
    if (it != registry.end() && it->second == sync_access_.get()) registry.erase(it);
  }
  self_.reset();
  if (worker_) worker_->Shutdown();
}

// ---------------------------------------------------------------------------
// Lifecycle

void SessionFeature::Start(FeatureHost& host) {
  host_ = &host;
  const std::string dir = host.DataDir();
  if (dir.empty()) {
    LOG(ERROR) << "session: no data folder; the session is not saved";
    return;
  }
  worker_ = std::make_unique<db::DbWorker>(
      dir + "/session.db", session::SessionStore::Migrations(),
      [](const std::string& error) { LOG(ERROR) << "session.db: " << error; });
  sync_access_ = std::make_unique<SyncAccess>(this);
  sync_key_ = dir;
  session::SessionSyncAccessRegistry()[sync_key_] = sync_access_.get();
  auto boot = std::make_shared<BootData>();
  const int64_t now = WallNowMs();
  worker_->Post([boot, now](db::Database& db) {
    session::SessionStore store(db);
    // The run row is written with the default synchronous = NORMAL: no fsync
    // while the first window waits (PERF-002; it cost ~25 ms). A power loss
    // in the next seconds may drop it, which only loses one startup-crash
    // count (SES-007).
    boot->run_id = store.BeginRun(now, &boot->previous);
    boot->last = store.LoadLatestSnapshot(boot->run_id);
    boot->last_is_source = boot->last && store.IsRestoreSource(boot->last->run_id, boot->run_id);
    boot->closed = store.LoadClosed();
    boot->startup = store.LoadStartup();
    // Writes after startup are rare (at most every 5 s): pay for fsync on
    // every commit so a power loss keeps the last written session
    // (SES-002/003).
    db.Execute("PRAGMA synchronous = FULL;");
  });
  // One short wait at startup, before any window exists: restore needs the
  // previous session, and the first tab events need the run id.
  worker_->Flush();
  if (!worker_->healthy()) {
    LOG(ERROR) << "session: database unavailable; the session is not saved";
  }
  ApplyBoot(*boot);
  // SES-007: once this run has lived past startup, a later crash no longer
  // counts as a startup crash. One one-shot timer per run.
  if (run_id_ > 0) {
    std::weak_ptr<SessionFeature*> weak = self_;
    PostDelayedToUi(
        [weak]() {
          auto self = weak.lock();
          if (!self || (*self)->shut_down_ || !(*self)->worker_) return;
          (*self)->worker_->Post([run = (*self)->run_id_, now = WallNowMs()](db::Database& db) {
            session::SessionStore(db).MarkSettled(run, now);
          });
        },
        session::kSettleDelayMs);
  }
}

void SessionFeature::ApplyBoot(const BootData& boot) {
  run_id_ = boot.run_id;
  previous_crashed_ = boot.previous.run_id != 0 && boot.previous.crashed;
  last_session_ = boot.last;
  last_is_source_ = last_session_ && boot.last_is_source;
  startup_ = boot.startup;
  model_.AppendLoadedClosed(boot.closed);
  broadcast_closed_version_ = model_.closed_version();
  if (previous_crashed_) {
    LOG(WARNING) << "session: the previous run did not exit cleanly";
  }
  startup_crashes_ = boot.previous.startup_crashes;
  crash_loop_ = startup_crashes_ >= session::kStartupCrashLimit;
  if (crash_loop_) {
    LOG(WARNING) << "session: " << startup_crashes_
                 << " startup crashes in a row; the tabs come back asleep (SES-007)";
  }
  if (last_session_ && !last_is_source_) {
    VLOG(1) << "session: a later run replaced the newest saved session; not restoring it automatically";
  }
  VLOG(1) << "session: run " << run_id_ << ", startup mode "
          << session::StartupModeName(startup_.mode) << ", previous session "
          << (last_session_ ? last_session_->data.windows.size() : 0)
          << " windows / "
          << (last_session_ ? last_session_->data.TabCount() : 0) << " tabs"
          << (last_session_ && !last_is_source_ ? " (replaced)" : "")
          << ", "
          << model_.closed().size() << " recently closed";
}

bool SessionFeature::OpenStartupWindows(FeatureHost& host) {
  host_ = &host;
  const bool can_restore = last_session_ && last_is_source_ && !last_session_used_;
  switch (startup_.mode) {
    case StartupMode::kRestore:
      // Also covers SES-003: after a crash, restore silently in this mode.
      // SES-007/SES-012: after a crash loop the tabs still come back, asleep,
      // so the page that kept crashing Veyra does not load by itself.
      if (can_restore && crash_loop_ && OpenSessionAsleep(last_session_->data) > 0) {
        last_session_used_ = true;
        LOG(WARNING) << "session: restored the previous session asleep after a crash loop";
        return true;
      }
      if (can_restore && !crash_loop_ && OpenSession(last_session_->data) > 0) {
        last_session_used_ = true;
        VLOG(1) << "session: restored the previous session at startup";
        return true;
      }
      return false;
    case StartupMode::kPages:
    case StartupMode::kNewTab:
      break;
  }
  // PIN-002: pinned tabs come back even without "restore": in the first
  // window, before the startup pages or the new tab page (which offers to
  // restore the rest).
  // Pinned tabs never load by themselves here (the new tab page or a startup
  // page is in front), so they come back after a crash loop too.
  RestoredWindow window;
  if (can_restore) {
    for (const session::SavedWindow& w : last_session_->data.windows) {
      for (const session::SavedTab& t : w.tabs) {
        if (t.pinned && CanReopen(t)) window.tabs.push_back(ToRestoredTab(t));
      }
    }
  }
  // SES-007: after a crash loop the startup pages wait (one of them may be
  // what crashes); the new tab page opens instead.
  const bool pages = startup_.mode == StartupMode::kPages && !startup_.pages.empty() && !crash_loop_;
  if (window.tabs.empty() && !pages) {
    return false;  // Veyra opens the new tab page, which offers the restore.
  }
  pinned_reopened_ = !window.tabs.empty();
  const size_t pinned = window.tabs.size();
  window.active_index = static_cast<int>(pinned);
  if (pages) {
    for (const std::string& url : startup_.pages) {
      RestoredTab tab;
      tab.url = url;
      window.tabs.push_back(std::move(tab));
    }
  } else {
    RestoredTab ntp;
    ntp.url = "veyra://newtab/";
    window.tabs.push_back(std::move(ntp));
  }
  host.RestoreWindow(window);
  VLOG(1) << "session: opened " << pinned << " pinned tabs"
          << (pages ? " and the startup pages" : "");
  return true;
}

void SessionFeature::Shutdown() {
  if (shut_down_) return;
  shut_down_ = true;
  if (sync_access_) {
    auto& registry = session::SessionSyncAccessRegistry();
    auto it = registry.find(sync_key_);
    if (it != registry.end() && it->second == sync_access_.get()) registry.erase(it);
    sync_observer_ = nullptr;
  }
  if (!worker_) return;
  model_.SetQuitting();
  WriteNow();  // Final write: the windows open at quit.
  debouncer_.MarkSaved(MonotonicNowMs());
  const int64_t run = run_id_;
  const int64_t now = WallNowMs();
  worker_->Post([run, now](db::Database& db) {
    if (run > 0 && !session::SessionStore(db).MarkCleanExit(run, now)) {
      LOG(ERROR) << "session: cannot record the clean exit";
    }
  });
  worker_->Shutdown();  // Runs the queued writes, then closes the database.
  VLOG(1) << "session: shut down cleanly";
}

void SessionFeature::OnSessionEnding() {
  if (shut_down_ || !worker_) return;
  // Every open window is part of the session (none is "closed"), written now
  // and the run marked clean: the OS ends the process right after this, and
  // a log off is not a crash (no "previous run crashed").
  model_.SetQuitting();
  WriteNow();
  debouncer_.MarkSaved(MonotonicNowMs());
  const int64_t run = run_id_;
  const int64_t now = WallNowMs();
  worker_->Post([run, now](db::Database& db) {
    if (run > 0) session::SessionStore(db).MarkCleanExit(run, now);
  });
  worker_->Flush();  // Synchronous: the process may not live past this call.
  LOG(WARNING) << "session: saved for the end of the OS session";
}

// ---------------------------------------------------------------------------
// Events

// Private windows (INC-001): their tabs never enter the model, so they are
// neither saved nor listed as recently closed, and restore never sees them.

void SessionFeature::OnTabCreated(const TabInfo& info) {
  if (info.is_private) return;
  AfterChange(model_.TabCreated(ToState(info)));
}

void SessionFeature::OnTabClosed(const TabInfo& info, bool window_closing) {
  if (info.is_private) return;
  AfterChange(model_.TabClosed(ToState(info), window_closing, WallNowMs()));
}

void SessionFeature::OnTabActivated(const TabInfo& info) {
  if (info.is_private) return;
  AfterChange(model_.TabActivated(ToState(info)));
}

void SessionFeature::OnTabNavigated(const TabInfo& info, NavigationKind) {
  if (info.is_private) return;
  AfterChange(model_.TabUpdated(ToState(info)));
}

void SessionFeature::OnTabTitleChanged(const TabInfo& info) {
  if (info.is_private) return;
  AfterChange(model_.TabUpdated(ToState(info)));
}

void SessionFeature::OnTabAudioChanged(const TabInfo& info) {
  if (info.is_private) return;
  AfterChange(model_.TabUpdated(ToState(info)));  // Only |muted| matters here.
}

void SessionFeature::OnTabStripChanged(int window_id,
                                       const std::vector<TabInfo>& tabs,
                                       const std::vector<TabGroupInfo>& groups) {
  if (tabs.empty() || tabs.front().is_private) return;
  std::vector<session::TabState> states;
  states.reserve(tabs.size());
  for (const TabInfo& t : tabs) states.push_back(ToState(t));
  std::vector<session::GroupState> group_states;
  for (const TabGroupInfo& g : groups) {
    group_states.push_back(session::GroupState{g.id, g.title, g.color, g.collapsed, g.mirror_id});
  }
  AfterChange(model_.StripChanged(window_id, states, group_states));
}

// A private window is unknown to the model (no tabs), so closing it changes
// nothing beyond |last_window| (the app quits).
void SessionFeature::OnWindowClosed(int window_id, bool last_window) {
  AfterChange(model_.WindowClosed(window_id, last_window, WallNowMs()));
  // On the last window, Shutdown() follows and writes the final snapshot.
}

void SessionFeature::OnWindowClosingKeepsPinnedTabs(int window_id) {
  model_.KeepPinnedTabs(window_id);  // Applied in WindowClosed().
}

void SessionFeature::OnClosedTabsReopened(int window_id, const std::vector<std::string>& urls) {
  model_.ForgetClosedTabs(window_id, urls, WallNowMs());  // TAB-016.
  AfterChange(false);
}

void SessionFeature::OnWindowPlacementChanged(int window_id,
                                              const WindowPlacement& p) {
  AfterChange(model_.PlacementChanged(
      window_id, session::SavedPlacement{p.x, p.y, p.width, p.height, p.state, p.sidebar_hidden,
                                         p.system_fullscreen}));
}

void SessionFeature::AfterChange(bool session_changed) {
  if (shut_down_) return;
  if (session_changed && sync_observer_) sync_observer_();
  const bool closed_changed =
      model_.closed_version() != broadcast_closed_version_;
  if (closed_changed) {
    broadcast_closed_version_ = model_.closed_version();
    BroadcastChanged();
  }
  if (!session_changed && !closed_changed) return;
  const int64_t delay = debouncer_.OnChange(MonotonicNowMs());
  if (delay < 0) return;  // A write is already scheduled.
  std::weak_ptr<SessionFeature*> weak = self_;
  PostDelayedToUi(
      [weak]() {
        if (auto self = weak.lock()) (*self)->OnSaveTimer();
      },
      delay);
}

void SessionFeature::OnSaveTimer() {
  if (shut_down_) return;
  if (debouncer_.OnTimer(MonotonicNowMs())) WriteNow();
}

void SessionFeature::WriteNow() {
  if (!worker_ || run_id_ <= 0) return;
  SessionData data = model_.Snapshot();
  VLOG(1) << "session: saving " << data.windows.size() << " windows / "
          << data.TabCount() << " tabs, " << model_.closed().size()
          << " recently closed";
  // REL-009: one pending snapshot; on a full disk it is retried (and
  // replaced by any newer snapshot) until there is room again. The previous
  // snapshot stays intact meanwhile (SES-002).
  worker_->PostWrite("snapshot", [run = run_id_, data = std::move(data),
                                  closed = model_.ClosedList(),
                                  now = WallNowMs()](db::Database& db) {
    if (session::SessionStore(db).Save(run, data, closed, now)) return true;
    // A full disk is reported once (reliability feature) and retried
    // quietly; anything else is logged every time.
    if (!db.full()) {
      LOG(ERROR) << "session: saving the session failed ("
                 << db::ErrorClassName(db.LastErrorClass()) << ", " << db.LastErrorCode() << ")";
    }
    return false;
  });
}

void SessionFeature::BroadcastChanged() {
  if (!host_) return;
  // The window code adds |data| to one event per window. A dictionary from
  // Create() is detached (invalidated) by the first window, which crashes the
  // browser at the second one; a dictionary owned by |holder| is copied each
  // time instead. Keep this until VeyraWindow::BroadcastEvent copies |data|.
  CefRefPtr<CefDictionaryValue> holder = CefDictionaryValue::Create();
  holder->SetDictionary("data", CefDictionaryValue::Create());
  host_->Broadcast("session.changed", holder->GetDictionary("data"));
}

// ---------------------------------------------------------------------------
// Restore / reopen

int SessionFeature::OpenSession(const SessionData& data) {
  if (!host_) return 0;
  int opened = 0;
  for (const session::SavedWindow& window : data.windows) {
    RestoredWindow restored = ToRestored(window);
    if (restored.tabs.empty()) continue;
    host_->RestoreWindow(restored);
    ++opened;
  }
  return opened;
}

int SessionFeature::OpenSessionAsleep(const SessionData& data) {
  if (!host_) return 0;
  std::vector<session::SavedTab> suspects;
  int opened = 0;
  for (const session::SavedWindow& window : data.windows) {
    session::SavedWindow asleep = session::AsleepWindow(window);
    if (asleep.tabs.empty()) continue;
    // The tab that was in front: it loaded at every start that crashed.
    const session::SavedTab* was_active =
        window.active_index >= 0 && window.active_index < static_cast<int>(window.tabs.size())
            ? &window.tabs[static_cast<size_t>(window.active_index)]
            : nullptr;
    if (was_active && session::IsMeaningfulUrl(was_active->url) && CanReopen(*was_active)) {
      suspects.push_back(*was_active);
    }
    RestoredWindow restored = ToRestored(asleep);
    if (restored.tabs.empty()) continue;
    host_->RestoreWindow(restored);
    ++opened;
  }
  if (opened > 0) ShowCrashLoopNotice(suspects);
  return opened;
}

void SessionFeature::ShowCrashLoopNotice(const std::vector<session::SavedTab>& suspects) {
  if (!host_) return;
  Notice notice;
  notice.id = "session.crashLoop";
  const std::string times = std::to_string(std::max(startup_crashes_, session::kStartupCrashLimit));
  if (suspects.empty()) {
    notice.text = "Veyra closed unexpectedly " + times +
                  " times in a row while starting. Your tabs are back, asleep: each one loads when you open it.";
    host_->ShowNotice(notice);
    return;
  }
  std::string name = session::PageNameForNotice(suspects.front());
  if (suspects.size() > 1) name += " and " + std::to_string(suspects.size() - 1) + " more";
  notice.text = "Veyra closed unexpectedly " + times + " times in a row while opening " + name +
                ". Your tabs are back, asleep: each one loads when you open it.";
  // The restored tabs of those pages, by address (the window code gave them new ids).
  std::vector<int> tab_ids;
  std::vector<TabInfo> all = host_->AllTabs();
  for (const session::SavedTab& t : suspects) {
    for (const TabInfo& info : all) {
      if (info.is_private || info.url != t.url) continue;
      if (std::find(tab_ids.begin(), tab_ids.end(), info.tab_id) != tab_ids.end()) continue;
      tab_ids.push_back(info.tab_id);
      break;
    }
  }
  if (!tab_ids.empty()) {
    std::weak_ptr<SessionFeature*> weak = self_;
    notice.actions.push_back(NoticeAction{"Load it anyway", [weak, tab_ids]() {
                                            auto self = weak.lock();
                                            if (!self || (*self)->shut_down_ || !(*self)->host_) return;
                                            // Each one in its window; the first one ends in front.
                                            for (auto it = tab_ids.rbegin(); it != tab_ids.rend(); ++it) {
                                              (*self)->host_->ActivateTab(*it);
                                            }
                                          }});
  }
  host_->ShowNotice(notice);
}

SessionData SessionFeature::SessionToRestore() const {
  if (!last_session_) return {};
  // Pinned tabs reopened at startup are open already (PIN-002).
  return pinned_reopened_ ? WithoutPinned(last_session_->data) : last_session_->data;
}

void SessionFeature::Reopen(const ClosedItem& item) {
  if (!host_) return;
  if (item.kind == ClosedKind::kTab) {
    const session::SavedTab& tab = item.primary();
    if (CanReopen(tab)) {
      // Into the most recently active window (FeatureHost cannot target the
      // original window/position yet), pinned / in its group as before.
      const RestoredTab restored = ToRestoredTab(tab);
      std::optional<TabGroupInfo> group;
      for (const session::SavedGroup& g : item.window.groups) {
        if (g.id == restored.group_id) group = ToGroupInfo(g);
      }
      host_->RestoreTab(restored, group ? &*group : nullptr);
    }
  } else {
    RestoredWindow restored = ToRestored(item.window);
    if (!restored.tabs.empty()) host_->RestoreWindow(restored);
  }
}

void SessionFeature::ReopenLater(ClosedItem item) {
  // In a fresh task, after the bridge reply / key handling.
  std::weak_ptr<SessionFeature*> weak = self_;
  PostToUi([weak, item = std::move(item)]() {
    if (auto self = weak.lock(); self && !(*self)->shut_down_) {
      (*self)->Reopen(item);
    }
  });
}

bool SessionFeature::LastSessionAvailable() const {
  return last_session_.has_value() && !last_session_used_ &&
         session::HasMeaningfulTab(SessionToRestore());
}

std::vector<commands::CommandSpec> SessionFeature::Commands() const {
  return {{.id = "session.reopenClosed",
           .title = "Reopen closed tab",
           .category = "Tabs",
           .keywords = "undo restore recently closed window",
           .keys = {"Mod+Shift+T"}}};
}

bool SessionFeature::RunCommand(std::string_view id, const TabInfo& active) {
  if (id != "session.reopenClosed") return false;
  // Private window: nothing of its own was recorded, and the normal
  // profile's closed tabs must not reopen into it (INC-001).
  if (active.is_private) return true;
  // Ctrl+Shift+T: reopen the most recently closed tab or window.
  if (std::optional<ClosedItem> item = model_.TakeLatestClosed()) {
    AfterChange(false);  // The recently-closed list changed.
    ReopenLater(std::move(*item));
  }
  return true;
}

// ---------------------------------------------------------------------------
// Bridge

bool SessionFeature::AllowCommandFromPage(std::string_view page_host,
                                          std::string_view cmd) const {
  if (page_host == "newtab") {
    return cmd == "session.lastSession" || cmd == "session.restoreLast" ||
           cmd == "session.recentlyClosed" || cmd == "session.reopen" ||
           cmd == "session.removeClosed" || cmd == "session.undoRemoveClosed";
  }
  if (page_host == "settings") {
    return cmd == "session.getStartup" || cmd == "session.setStartup";
  }
  // Command palette (KEY-003, TAB-009): recently closed tabs and windows.
  if (page_host == "palette") {
    return cmd == "session.recentlyClosed" || cmd == "session.reopen";
  }
  return false;
}

void SessionFeature::HandleCommand(const BridgeRequest& request,
                                   BridgeCallback callback) {
  const std::string& cmd = request.cmd;
  // Private windows (INC-001): no session restore and no recently closed
  // list there (the normal profile's are neither shown nor reopened).
  if (request.is_private && cmd != "session.getStartup" &&
      cmd != "session.setStartup") {
    CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
    if (cmd == "session.lastSession") {
      out->SetBool("available", false);
      out->SetInt("windows", 0);
      out->SetInt("tabs", 0);
      out->SetDouble("savedAt", 0.0);
      out->SetBool("crashed", false);
    } else if (cmd == "session.recentlyClosed") {
      out->SetList("items", CefListValue::Create());
    } else {
      ReplyError(callback, 403, "not available in private windows");
      return;
    }
    ReplyDictionary(callback, out);
    return;
  }
  if (cmd == "session.lastSession") {
    HandleLastSession(callback);
  } else if (cmd == "session.restoreLast") {
    HandleRestoreLast(request, callback);
  } else if (cmd == "session.recentlyClosed") {
    HandleRecentlyClosed(request, callback);
  } else if (cmd == "session.reopen") {
    HandleReopen(request, callback);
  } else if (cmd == "session.removeClosed" || cmd == "session.undoRemoveClosed") {
    HandleRemoveClosed(request, callback);
  } else if (cmd == "session.getStartup") {
    HandleGetStartup(callback);
  } else if (cmd == "session.setStartup") {
    HandleSetStartup(request, callback);
  } else {
    ReplyError(callback, 404, "unknown command");
  }
}

void SessionFeature::HandleLastSession(BridgeCallback callback) {
  CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
  const bool available = LastSessionAvailable();
  out->SetBool("available", available);
  const SessionData restorable = available ? SessionToRestore() : SessionData();
  out->SetInt("windows", static_cast<int>(restorable.windows.size()));
  out->SetInt("tabs", restorable.TabCount());
  out->SetDouble("savedAt", available
                                ? static_cast<double>(last_session_->saved_at_ms)
                                : 0.0);
  out->SetBool("crashed", previous_crashed_);
  ReplyDictionary(callback, out);
}

void SessionFeature::HandleRestoreLast(const BridgeRequest& request,
                                       BridgeCallback callback) {
  if (!LastSessionAvailable() || !host_) {
    ReplyError(callback, 409, "no previous session to restore");
    return;
  }
  // Decide before opening windows: is the caller a lone new tab page whose
  // window would be left empty-looking? (Tab ids are only unique within a
  // window, so match the window too.)
  const int caller_window = request.window_id;
  const int caller_tab = request.tab_id;
  bool close_caller = false;
  if (caller_tab != 0) {
    int in_window = 0;
    bool caller_is_ntp = false;
    for (const TabInfo& t : host_->AllTabs()) {
      if (t.window_id != caller_window) continue;
      ++in_window;
      if (t.tab_id == caller_tab) caller_is_ntp = session::IsNewTabPageUrl(t.url);
    }
    close_caller = caller_is_ntp && in_window == 1;
  }
  last_session_used_ = true;
  BroadcastChanged();
  ReplyOk(callback);
  // Open the windows in a fresh task, after the reply went out.
  std::weak_ptr<SessionFeature*> weak = self_;
  PostToUi([weak, data = SessionToRestore(), close_caller, caller_window,
            caller_tab]() {
    auto self = weak.lock();
    if (!self || (*self)->shut_down_) return;
    const int opened = (*self)->OpenSession(data);
    VLOG(1) << "session: restored " << opened << " windows on request";
    if (!close_caller || opened == 0) return;
    // After the new windows exist, so closing it never quits the app.
    PostToUi([weak, caller_window, caller_tab]() {
      auto s = weak.lock();
      if (!s || !(*s)->host_ || (*s)->shut_down_) return;
      FeatureHost& host = *(*s)->host_;
      // FeatureHost::CloseTab(id) closes the first tab with that id in window
      // order; only call it if that is the caller's tab.
      for (const TabInfo& t : host.AllTabs()) {
        if (t.tab_id != caller_tab) continue;
        if (t.window_id == caller_window && session::IsNewTabPageUrl(t.url)) {
          host.CloseTab(caller_tab);
        }
        break;
      }
    });
  });
}

void SessionFeature::HandleRecentlyClosed(const BridgeRequest& request,
                                          BridgeCallback callback) {
  int64_t limit = static_cast<int64_t>(session::kMaxClosedItems);
  if (request.args->HasKey("limit")) {
    const std::optional<int64_t> v = GetInteger(request.args, "limit");
    if (!v || *v < 1 || *v > static_cast<int64_t>(session::kMaxClosedItems)) {
      ReplyError(callback, 400, "limit must be an integer 1..25");
      return;
    }
    limit = *v;
  }
  CefRefPtr<CefListValue> items = CefListValue::Create();
  size_t i = 0;
  for (const ClosedItem& c : model_.closed()) {
    if (static_cast<int64_t>(i) >= limit) break;
    CefRefPtr<CefDictionaryValue> item = CefDictionaryValue::Create();
    item->SetInt("id", static_cast<int>(c.id));
    item->SetString("kind", c.kind == ClosedKind::kTab ? "tab" : "window");
    item->SetString("url", c.primary().url);
    // TAB-014: a renamed tab is listed by its name.
    item->SetString("title", c.primary().display_title());
    item->SetInt("tabs", static_cast<int>(c.window.tabs.size()));
    item->SetDouble("closedAt", static_cast<double>(c.closed_at_ms));
    items->SetDictionary(i++, item);
  }
  CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
  out->SetList("items", items);
  ReplyDictionary(callback, out);
}

void SessionFeature::HandleReopen(const BridgeRequest& request,
                                  BridgeCallback callback) {
  const std::optional<int64_t> id = GetInteger(request.args, "id");
  if (!id || *id < 1 || *id > std::numeric_limits<int>::max()) {
    ReplyError(callback, 400, "id must be a positive integer");
    return;
  }
  std::optional<ClosedItem> item = model_.TakeClosed(*id);
  if (!item) {
    ReplyError(callback, 404, "no such recently closed item");
    return;
  }
  AfterChange(false);  // The recently-closed list changed.
  ReplyOk(callback);
  ReopenLater(std::move(*item));
}

void SessionFeature::HandleRemoveClosed(const BridgeRequest& request,
                                        BridgeCallback callback) {
  const std::optional<int64_t> id = GetInteger(request.args, "id");
  if (!id || *id < 1 || *id > std::numeric_limits<int>::max()) {
    ReplyError(callback, 400, "id must be a positive integer");
    return;
  }
  const bool undo = request.cmd == "session.undoRemoveClosed";
  if (!(undo ? model_.UndoRemoveClosed(*id) : model_.RemoveClosed(*id))) {
    ReplyError(callback, 404, undo ? "nothing to undo" : "no such recently closed item");
    return;
  }
  // Saved (debounced) without the entry, and every window's list updates
  // through session.changed.
  AfterChange(false);
  ReplyOk(callback);
}

void SessionFeature::HandleGetStartup(BridgeCallback callback) {
  CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
  out->SetString("mode", std::string(session::StartupModeName(startup_.mode)));
  CefRefPtr<CefListValue> pages = CefListValue::Create();
  for (size_t i = 0; i < startup_.pages.size(); ++i) {
    pages->SetString(i, startup_.pages[i]);
  }
  out->SetList("pages", pages);
  ReplyDictionary(callback, out);
}

void SessionFeature::HandleSetStartup(const BridgeRequest& request,
                                      BridgeCallback callback) {
  if (request.args->GetType("mode") != VTYPE_STRING) {
    ReplyError(callback, 400, "mode must be \"newtab\", \"restore\" or \"pages\"");
    return;
  }
  const std::optional<StartupMode> mode =
      session::ParseStartupMode(request.args->GetString("mode").ToString());
  if (!mode) {
    ReplyError(callback, 400, "mode must be \"newtab\", \"restore\" or \"pages\"");
    return;
  }
  session::StartupSettings next = startup_;
  next.mode = *mode;
  if (request.args->HasKey("pages")) {
    if (request.args->GetType("pages") != VTYPE_LIST) {
      ReplyError(callback, 400, "pages must be a list of URLs");
      return;
    }
    CefRefPtr<CefListValue> list = request.args->GetList("pages");
    if (list->GetSize() > session::kMaxStartupPages) {
      ReplyError(callback, 400, "at most 20 pages");
      return;
    }
    next.pages.clear();
    for (size_t i = 0; i < list->GetSize(); ++i) {
      if (list->GetType(i) != VTYPE_STRING) {
        ReplyError(callback, 400, "pages must be a list of URLs");
        return;
      }
      std::string url = list->GetString(i).ToString();
      if (!session::IsValidStartupPage(url)) {
        ReplyError(callback, 400,
                   "each page must be an http(s) URL or an internal page, "
                   "at most 2048 characters");
        return;
      }
      next.pages.push_back(std::move(url));
    }
  }
  if (!worker_) {
    ReplyError(callback, 500, "storage unavailable");
    return;
  }
  // The new mode applies once it is stored, so the settings page (which
  // rolls back on an error) and the browser always agree (REL-004).
  std::weak_ptr<SessionFeature*> weak = self_;
  worker_->Post([next, callback, weak](db::Database& db) {
    const bool ok = session::SessionStore(db).SaveStartup(next);
    if (!ok) LOG(ERROR) << "session: saving the startup setting failed";
    PostToUi([ok, callback, next, weak]() {
      if (!ok) {
        ReplyError(callback, 500, "storage error");
        return;
      }
      if (auto self = weak.lock()) (*self)->startup_ = next;
      ReplyOk(callback);
    });
  });
}

VEYRA_REGISTER_FEATURE(SessionFeature);

}  // namespace veyra
