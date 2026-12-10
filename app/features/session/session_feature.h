// "session" feature: session saving and restore, crash recovery, recently
// closed tabs/windows and the startup mode (SES-001..003, STR-001, STR-002),
// with pinned tabs (PIN-002: reopened at every start, also without
// "restore"), tab groups (GRP-001) and lazy restore (MEM-006: the window
// code creates only the active tab of each restored window).
//
// Storage: <DataDir>/session.db on its own db::DbWorker (see
// core/session_store.h). The model (core/session_model.h) is rebuilt from tab
// and window events on the UI thread; snapshots are written debounced (at
// most every 5 s while changing) and once more in Shutdown().
//
// Bridge: docs/bridge/session.md. Ctrl+Shift+T reopens the last closed tab
// or window.

#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "app/features/feature.h"
#include "app/features/session/core/session_model.h"
#include "app/features/session/core/session_store.h"
#include "app/services/db/db_worker.h"

namespace veyra {

class SessionFeature : public Feature {
 public:
  SessionFeature();
  ~SessionFeature() override;

  std::string_view name() const override { return "session"; }

  void Start(FeatureHost& host) override;
  bool OpenStartupWindows(FeatureHost& host) override;
  void Shutdown() override;

  void OnTabCreated(const TabInfo& info) override;
  void OnTabClosed(const TabInfo& info, bool window_closing) override;
  void OnTabActivated(const TabInfo& info) override;
  void OnTabNavigated(const TabInfo& info, NavigationKind kind) override;
  void OnTabTitleChanged(const TabInfo& info) override;
  // TAB-005: a muted tab comes back muted (SES-001).
  void OnTabAudioChanged(const TabInfo& info) override;
  void OnTabStripChanged(int window_id, const std::vector<TabInfo>& tabs,
                         const std::vector<TabGroupInfo>& groups) override;
  void OnWindowClosed(int window_id, bool last_window) override;
  void OnWindowClosingKeepsPinnedTabs(int window_id) override;
  void OnClosedTabsReopened(int window_id, const std::vector<std::string>& urls) override;
  void OnWindowPlacementChanged(int window_id,
                                const WindowPlacement& placement) override;

  std::vector<commands::CommandSpec> Commands() const override;
  bool RunCommand(std::string_view id, const TabInfo& active) override;
  void OnQuitRequested() override { model_.SetQuitting(); }
  // Windows log off / shut down: the open windows are written and the run
  // marked clean before the process is ended (SES-001).
  void OnSessionEnding() override;

  bool AllowCommandFromPage(std::string_view page_host,
                            std::string_view cmd) const override;
  void HandleCommand(const BridgeRequest& request,
                     BridgeCallback callback) override;

 private:
  // Data read once at startup on the DB thread.
  struct BootData {
    int64_t run_id = 0;
    session::PreviousRun previous;
    std::optional<session::StoredSession> last;
    // SES-012: |last| is still the session to restore (no later run wrote).
    bool last_is_source = false;
    std::vector<session::ClosedItem> closed;
    session::StartupSettings startup;
  };

  void ApplyBoot(const BootData& boot);
  // After any model change: schedules a debounced write and broadcasts
  // "session.changed" if the recently-closed list changed.
  void AfterChange(bool session_changed);
  void OnSaveTimer();
  void WriteNow();
  void BroadcastChanged();

  // Opens the windows of |session| (skipping sidebar URLs). Returns the
  // number of windows opened.
  int OpenSession(const session::SessionData& session);
  // SES-007/SES-012 after a crash loop: every window of |session| comes back
  // with all of its tabs asleep and a new tab page in front (so the page that
  // kept crashing does not load by itself), then a quiet notice names that
  // page with "Load it anyway". Returns the number of windows opened.
  int OpenSessionAsleep(const session::SessionData& session);
  void ShowCrashLoopNotice(const std::vector<session::SavedTab>& suspects);
  void Reopen(const session::ClosedItem& item);
  // Reopen() in a posted task.
  void ReopenLater(session::ClosedItem item);
  bool LastSessionAvailable() const;
  // The previous session as "Restore previous session" reopens it: without
  // the pinned tabs if they were reopened at startup.
  session::SessionData SessionToRestore() const;

  void HandleLastSession(BridgeCallback callback);
  void HandleRestoreLast(const BridgeRequest& request, BridgeCallback callback);
  void HandleRecentlyClosed(const BridgeRequest& request, BridgeCallback callback);
  void HandleReopen(const BridgeRequest& request, BridgeCallback callback);
  // session.removeClosed / session.undoRemoveClosed (NTP-004).
  void HandleRemoveClosed(const BridgeRequest& request, BridgeCallback callback);
  void HandleGetStartup(BridgeCallback callback);
  void HandleSetStartup(const BridgeRequest& request, BridgeCallback callback);

  FeatureHost* host_ = nullptr;
  std::unique_ptr<db::DbWorker> worker_;
  // Weak handle for delayed tasks that may outlive the feature.
  std::shared_ptr<SessionFeature*> self_;

  session::SessionModel model_;
  session::SaveDebouncer debouncer_;
  uint64_t broadcast_closed_version_ = 0;

  int64_t run_id_ = 0;
  bool previous_crashed_ = false;
  // SES-007: too many startup crashes in a row: the session comes back
  // asleep (OpenSessionAsleep), startup pages are not opened.
  bool crash_loop_ = false;
  int startup_crashes_ = 0;
  // The previous run's session ("Restore previous session").
  std::optional<session::StoredSession> last_session_;
  // SES-012: last_session_ is still the session to restore: no run after it
  // wrote its own session (runs that crashed or were killed before their
  // first write do not count). Only then does "restore" mode reopen it
  // automatically, and are its pinned tabs reopened in the other modes.
  bool last_is_source_ = false;
  bool last_session_used_ = false;
  session::StartupSettings startup_;
  // The previous run's pinned tabs were reopened at startup (PIN-002).
  bool pinned_reopened_ = false;
  bool shut_down_ = false;
  // Sync's access to the open windows (session::SessionSyncAccess, registered under the data
  // dir) and its change observer.
  class SyncAccess;
  std::unique_ptr<SyncAccess> sync_access_;
  std::string sync_key_;
  std::function<void()> sync_observer_;
};

}  // namespace veyra
