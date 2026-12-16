// In-memory model of the running session (windows -> ordered tabs) built from
// tab/window events, plus the recently-closed list. CEF-free (unit tested in
// tests/unit/session_model_test.cc). UI thread only in the app.
//
// Window close semantics (see veyra::Feature::OnTabClosed/OnWindowClosed):
//  - A single tab close removes the tab and, if it was worth keeping, adds it
//    to the recently-closed list.
//  - Tabs closing because their window closes (window_closing=true) stay in
//    the model until the window is gone. Then:
//      * not the last window: the window leaves the session and is added to
//        the recently-closed list;
//      * the last window (the app quits) or any window after SetQuitting():
//        the window stays in the session, so the next start can restore it.
// Tab order, pinned state and groups (PIN-002, GRP-001) come from
// StripChanged(), which also moves a tab between windows (TAB-002).
// Covers: SES-001, STR-001 (recently closed, restore source), PIN-002, GRP-001,
// WIN-004 (window placement), TAB-014 (tab names)

#pragma once

#include <cstdint>
#include <deque>
#include <optional>
#include <vector>

#include "app/features/session/core/session_types.h"

namespace veyra::session {

class SessionModel {
 public:
  // Each event returns true if the saved session (windows/tabs/active tab)
  // changed. Recently-closed changes are reported by closed_version().
  bool TabCreated(const TabState& tab);
  bool TabClosed(const TabState& tab, bool window_closing, int64_t now_ms);
  // WS-002 / TAB-013: the tab and the one it replaces were used at |tab.last_used_ms| (when set).
  bool TabActivated(const TabState& tab);
  // URL, title or custom name changed.
  bool TabUpdated(const TabState& tab);
  // The window's whole tab strip after a move, pin, group, favicon or name
  // change: |tabs| in order (url/title/custom name/pinned/group/favicon/
  // active) and its groups.
  // A listed tab the model has in another window moves here (a tab moved to
  // another window keeps its id). Tabs of this window that are not listed
  // (closing right now) keep their positions until TabClosed().
  bool StripChanged(int window_id, const std::vector<TabState>& tabs,
                    const std::vector<GroupState>& groups);
  bool WindowClosed(int window_id, bool last_window, int64_t now_ms);
  // TAB-001 / PIN-002: the window closes because its last unpinned tab was
  // closed, and its pinned tabs must not be lost. When WindowClosed() then
  // moves it to recently closed (not the profile's last window), its pinned
  // tabs stay in the session, carried to another window of the session
  // (after that window's own pinned tabs), so they come back at the next
  // start like every pinned tab; the recently-closed entry keeps the other
  // tabs. With no other window to carry them, the whole window stays in the
  // session. The profile's last window stays in the session anyway.
  void KeepPinnedTabs(int window_id);
  // WIN-004: where the window is (saved with it, also for a closed window).
  // Implausible values are stored as unknown.
  bool PlacementChanged(int window_id, const SavedPlacement& placement);
  // The whole app is quitting (e.g. Quit menu closing every window in turn):
  // windows closing from now on stay in the session.
  void SetQuitting() { quitting_ = true; }
  bool quitting() const { return quitting_; }

  // The session to save/restore: windows in opening order (empty windows
  // skipped), tabs whose URL is not restorable dropped, titles capped.
  SessionData Snapshot() const;
  int window_count() const { return static_cast<int>(windows_.size()); }

  // Recently closed, newest first, at most kMaxClosedItems.
  const std::deque<ClosedItem>& closed() const { return closed_; }
  std::vector<ClosedItem> ClosedList() const {
    return {closed_.begin(), closed_.end()};
  }
  // Appends items loaded from storage (newest first) after the current ones,
  // assigning fresh ids. Respects the cap.
  void AppendLoadedClosed(const std::vector<ClosedItem>& items);
  // Removes and returns one entry (nullopt if unknown).
  std::optional<ClosedItem> TakeClosed(int64_t id);
  std::optional<ClosedItem> TakeLatestClosed();
  // NTP-004: the user removed one entry from the list (the new tab page's X
  // button); it is saved without it, so it does not come back. The entry is
  // kept aside in memory (the last kMaxRemovedKept) for UndoRemoveClosed.
  // False if |id| is unknown.
  bool RemoveClosed(int64_t id);
  // Puts a removed entry back where it was (by closing time, same id).
  // False if it is not kept any more or its id is listed again.
  bool UndoRemoveClosed(int64_t id);
  // TAB-016: an undo reopened tabs closed in |window_id| (by address): their
  // newest recently-closed entries go, also when the close is reported up to
  // kForgetPendingMs later (a page still running its unload handlers).
  void ForgetClosedTabs(int window_id, const std::vector<std::string>& urls, int64_t now_ms);
  static constexpr int64_t kForgetPendingMs = 10000;
  static constexpr size_t kMaxRemovedKept = 8;
  // Bumped on every change of the recently-closed list.
  uint64_t closed_version() const { return closed_version_; }

 private:
  struct Tab {
    int tab_id = 0;
    std::string url;
    std::string title;
    bool pinned = false;
    int group_id = 0;
    std::string favicon;
    std::string custom_title;  // TAB-014.
    std::string mirror_id;     // Mirrored tab groups.
    bool ghost = false;        // TAB-017 (never recently closed).
    int ghost_minutes = 0;
    int64_t ghost_last_used_ms = 0;
    bool muted = false;  // TAB-005.
    bool keep_awake = false;  // MEM-009.
    std::string space;          // WS-002.
    int64_t last_used_ms = 0;   // TAB-013.
    int split = 0;  // WS-001 (TabState::split*).
    int split_ratio = 500;
    bool split_vertical = false;

    bool operator==(const Tab&) const = default;
  };
  struct Window {
    int window_id = 0;
    std::vector<Tab> tabs;
    int active_tab_id = 0;
    bool closing = false;
    bool keep_pinned = false;  // KeepPinnedTabs().
    std::vector<GroupState> groups;
    SavedPlacement placement;
  };

  Window* FindWindow(int window_id);
  Window& GetOrAddWindow(int window_id);
  static SavedWindow ToSaved(const Window& window);
  static SavedTab ToSavedTab(const Tab& tab);
  void PushClosed(ClosedItem item);

  std::vector<Window> windows_;  // Opening order.
  std::deque<ClosedItem> closed_;
  std::deque<ClosedItem> removed_;  // Newest last (RemoveClosed).
  struct PendingForget {
    int window_id = 0;
    std::string url;
    int64_t until_ms = 0;
  };
  std::vector<PendingForget> forget_pending_;  // ForgetClosedTabs.
  // Consumes a pending forget for this closed tab.
  bool TakePendingForget(int window_id, const std::string& url, int64_t now_ms);
  int64_t next_closed_id_ = 1;
  uint64_t closed_version_ = 0;
  bool quitting_ = false;
};

// Decides when to write the session: soon after a change (|quiet_ms|, to
// coalesce bursts), but never more often than every |min_interval_ms| while
// changes keep coming (SES-001: at most every 5 s; at most 5 s of loss).
// Times are monotonic milliseconds supplied by the caller (testable).
class SaveDebouncer {
 public:
  explicit SaveDebouncer(int64_t min_interval_ms = 5000, int64_t quiet_ms = 1000)
      : min_interval_ms_(min_interval_ms), quiet_ms_(quiet_ms) {}

  // Records a change. Returns the delay in ms after which OnTimer() must be
  // called, or -1 if a timer is already pending.
  int64_t OnChange(int64_t now_ms);
  // The scheduled timer fired. True: write now (marks the state saved).
  bool OnTimer(int64_t now_ms);
  // A write happened outside the timer (e.g. final flush).
  void MarkSaved(int64_t now_ms);

  bool dirty() const { return dirty_; }
  bool timer_pending() const { return pending_; }

 private:
  const int64_t min_interval_ms_;
  const int64_t quiet_ms_;
  bool dirty_ = false;
  bool pending_ = false;
  bool saved_once_ = false;
  int64_t last_save_ms_ = 0;
};

}  // namespace veyra::session
