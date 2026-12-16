// Undo for the tab strip (TAB-016 "Undo anything"): a per-window stack of the
// last kMaxUndo tab actions (close, move, pin/unpin, group, ungroup, add to /
// remove from a group, delete a group, move to another window), kept in memory
// for the session only. CEF-free (unit tested in tests/unit/tab_undo_test.cc);
// app/core/veyra_window_undo.cc records the actions and applies the undo.
//
// An entry keeps the strip's layout before the action (a TabStripModel copy:
// order, pinned state, groups) plus what is needed to reopen the tabs the
// action closed (address, titles, icon, mute and ghost state). Undoing puts
// the strip back into that layout as far as it can (RestoreLayout): tabs the
// action closed come back as new tabs (new ids, RemapTab), tabs opened since
// keep their place, groups deleted since are created again. So an undo never
// throws away work done after the action, and the strip invariants hold.
//
// Covers: TAB-016

#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "app/core/tabs/tab_strip_model.h"

namespace veyra::tabs {

inline constexpr size_t kMaxUndo = 30;
// How long the sidebar shows the undo toast (ms; its Undo button).
inline constexpr int kUndoToastMs = 8000;
// Renderer -> browser: [bool] an editable element (text field, content
// editable) of the frame has the focus now (app/core/veyra_app.cc). Ctrl/Cmd+Z
// then stays the page's.
inline constexpr char kEditFocusMessage[] = "veyra.editFocus";

enum class UndoKind {
  kClose,            // Close tab(s): one, a selection, others/above/below, duplicates.
  kCloseGroup,       // "Delete group": the group and its tabs.
  kMove,             // Reorder (drag, Move up/down), also into or out of a group by dragging.
  kPin,
  kUnpin,
  kGroup,            // New group from tab(s).
  kUngroup,          // The group goes, its tabs stay.
  kAddToGroup,
  kRemoveFromGroup,
  kMoveToWindow,     // Tab(s) or a group moved to a new window.
};

// The toast after the action ("Closed 3 tabs") and the menu item that undoes
// it ("Undo close 3 tabs"). |count|: tabs the action touched (>= 1).
std::string UndoToastText(UndoKind kind, int count);
std::string UndoMenuLabel(UndoKind kind, int count);

// Which bridge command or window command is an undoable action, and of what
// kind ("tabs.close" -> kClose, "tab.moveUp" -> kMove, "tabs.pin" with
// pinned=false -> kUnpin: |pinned| is the command's pinned argument, if any).
// nullopt for everything else.
std::optional<UndoKind> UndoKindForCommand(std::string_view cmd, std::optional<bool> pinned = std::nullopt);

// What reopening a closed tab needs.
struct ClosedTabRecord {
  int id = 0;  // Its id in UndoEntry::before (remapped once reopened).
  std::string url;
  std::string title;
  std::string custom_title;
  std::string favicon;
  bool muted = false;
  bool keep_awake = false;  // MEM-009.
  // Ghost tabs (TAB-017): it stays one, with its own duration, and the time
  // it had been unused when it closed.
  bool ghost = false;
  int ghost_minutes = 0;
  int64_t ghost_idle_ms = 0;

  bool operator==(const ClosedTabRecord&) const = default;
};

struct UndoEntry {
  int64_t seq = 0;  // Set by UndoStack::Push (increasing).
  UndoKind kind = UndoKind::kClose;
  int count = 0;
  TabStripModel before;                  // The layout before the action.
  std::vector<ClosedTabRecord> closed;   // Tabs it closed, in |before| order.
  int active_id = 0;                     // The active tab before the action.
  // kMoveToWindow: the window the tabs went to and their ids there.
  int moved_window_id = 0;
  std::vector<int> moved_ids;
  // WS-002: the space whose tabs |before| holds (an undo shows that space first).
  std::string space;
};

class UndoStack {
 public:
  // Adds |entry| on top; the oldest goes beyond kMaxUndo. Returns its seq.
  int64_t Push(UndoEntry entry);
  bool empty() const { return entries_.empty(); }
  size_t size() const { return entries_.size(); }
  const UndoEntry* top() const { return entries_.empty() ? nullptr : &entries_.back(); }
  std::optional<UndoEntry> Pop();
  void Clear() { entries_.clear(); }
  // A tab or group got a new id (a closed tab reopened, a group created
  // again): every entry follows it.
  void RemapTab(int old_id, int new_id);
  void RemapGroup(int old_id, int new_id);
  // Drops every entry that needs |window_id| (a window that closed).
  void ForgetWindow(int window_id);

 private:
  std::deque<UndoEntry> entries_;  // Oldest first.
  int64_t next_seq_ = 1;
};

// |model| with tab |old_id| renamed to |new_id| (group |old_id| -> |new_id|
// for RemapGroupId). Unknown ids: unchanged.
TabStripModel RemapTabId(const TabStripModel& model, int old_id, int new_id);
TabStripModel RemapGroupId(const TabStripModel& model, int old_id, int new_id);

// The strip |before| an action, rebuilt from the strip as it is now
// (|current|):
//  - tabs of |before| that are in |current| get their old order, pinned
//    state and group back; tabs of |before| that are gone stay gone (reopen
//    them first and remap their ids to have them placed);
//  - tabs of |current| that are not in |before| (opened since) stay right
//    before the tab they come before now (at the end if none), in their current group if it still
//    exists after the undo;
//  - a group of |before| that still exists keeps its current name, color,
//    collapsed state and mirror ID; one that is gone is created again from
//    |before| (not mirrored), with the id |group_id_for| returns for it
//    (the old id, or a new one if the old id is taken elsewhere).
// The result keeps the strip invariants (TabStripModel::Valid).
TabStripModel RestoreLayout(const TabStripModel& before, const TabStripModel& current,
                            const std::function<int(int old_group_id)>& group_id_for);

}  // namespace veyra::tabs
