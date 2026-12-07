#include "app/core/tabs/tab_undo.h"

#include <algorithm>
#include <map>
#include <set>
#include <utility>

namespace veyra::tabs {
namespace {

std::string Tabs(int count, const char* one, const char* many) {
  return count <= 1 ? std::string(one) : std::to_string(count) + " " + many;
}

}  // namespace

std::string UndoToastText(UndoKind kind, int count) {
  switch (kind) {
    case UndoKind::kClose:
      return count <= 1 ? "Tab closed" : "Closed " + std::to_string(count) + " tabs";
    case UndoKind::kCloseGroup:
      return "Group deleted";
    case UndoKind::kMove:
      return count <= 1 ? "Tab moved" : "Moved " + std::to_string(count) + " tabs";
    case UndoKind::kPin:
      return count <= 1 ? "Tab pinned" : "Pinned " + std::to_string(count) + " tabs";
    case UndoKind::kUnpin:
      return count <= 1 ? "Tab unpinned" : "Unpinned " + std::to_string(count) + " tabs";
    case UndoKind::kGroup:
      return count <= 1 ? "Group created" : "Grouped " + std::to_string(count) + " tabs";
    case UndoKind::kUngroup:
      return "Group ungrouped";
    case UndoKind::kAddToGroup:
      return count <= 1 ? "Added to group" : "Added " + std::to_string(count) + " tabs to group";
    case UndoKind::kRemoveFromGroup:
      return count <= 1 ? "Removed from group" : "Removed " + std::to_string(count) + " tabs from group";
    case UndoKind::kMoveToWindow:
      return count <= 1 ? "Moved to new window" : "Moved " + std::to_string(count) + " tabs to new window";
  }
  return "Done";
}

std::string UndoMenuLabel(UndoKind kind, int count) {
  switch (kind) {
    case UndoKind::kClose:
      return "Undo close " + Tabs(count, "tab", "tabs");
    case UndoKind::kCloseGroup:
      return "Undo delete group";
    case UndoKind::kMove:
      return "Undo move";
    case UndoKind::kPin:
      return "Undo pin";
    case UndoKind::kUnpin:
      return "Undo unpin";
    case UndoKind::kGroup:
      return "Undo group";
    case UndoKind::kUngroup:
      return "Undo ungroup";
    case UndoKind::kAddToGroup:
      return "Undo add to group";
    case UndoKind::kRemoveFromGroup:
      return "Undo remove from group";
    case UndoKind::kMoveToWindow:
      return "Undo move to new window";
  }
  return "Undo";
}

std::optional<UndoKind> UndoKindForCommand(std::string_view cmd, std::optional<bool> pinned) {
  static const std::map<std::string_view, UndoKind> kCommands = {
      // Sidebar bridge (ui/BRIDGE.md 3.1).
      {"tabs.close", UndoKind::kClose},
      {"tabs.closeOthers", UndoKind::kClose},
      {"tabs.closeBelow", UndoKind::kClose},
      {"tabs.closeAbove", UndoKind::kClose},
      {"tabs.closeDuplicates", UndoKind::kClose},
      {"tabs.closeMany", UndoKind::kClose},
      {"tabs.switchToDuplicate", UndoKind::kClose},
      {"tabs.move", UndoKind::kMove},
      {"tabs.moveMany", UndoKind::kMove},
      {"groups.move", UndoKind::kMove},
      {"tabs.pin", UndoKind::kPin},
      {"tabs.pinMany", UndoKind::kPin},
      {"tabs.moveToNewWindow", UndoKind::kMoveToWindow},
      {"groups.moveToNewWindow", UndoKind::kMoveToWindow},
      {"groups.create", UndoKind::kGroup},
      {"groups.addTabs", UndoKind::kAddToGroup},
      {"groups.removeTabs", UndoKind::kRemoveFromGroup},
      {"groups.ungroup", UndoKind::kUngroup},
      {"groups.close", UndoKind::kCloseGroup},
      // Window commands (shortcuts, palette, main menu).
      {"tab.close", UndoKind::kClose},
      {"tab.closeOthers", UndoKind::kClose},
      {"tab.closeBelow", UndoKind::kClose},
      {"tab.closeAbove", UndoKind::kClose},
      {"tab.closeDuplicates", UndoKind::kClose},
      {"tab.moveUp", UndoKind::kMove},
      {"tab.moveDown", UndoKind::kMove},
      {"tab.togglePin", UndoKind::kPin},
      {"tab.moveToNewWindow", UndoKind::kMoveToWindow},
      {"tab.addToNewGroup", UndoKind::kGroup},
      {"tab.removeFromGroup", UndoKind::kRemoveFromGroup},
  };
  auto it = kCommands.find(cmd);
  if (it == kCommands.end()) return std::nullopt;
  if (it->second == UndoKind::kPin && pinned == false) return UndoKind::kUnpin;
  return it->second;
}

// ---------------------------------------------------------------------------
// UndoStack

int64_t UndoStack::Push(UndoEntry entry) {
  entry.seq = next_seq_++;
  const int64_t seq = entry.seq;
  entries_.push_back(std::move(entry));
  while (entries_.size() > kMaxUndo) entries_.pop_front();
  return seq;
}

std::optional<UndoEntry> UndoStack::Pop() {
  if (entries_.empty()) return std::nullopt;
  UndoEntry entry = std::move(entries_.back());
  entries_.pop_back();
  return entry;
}

void UndoStack::RemapTab(int old_id, int new_id) {
  if (old_id == new_id) return;
  for (UndoEntry& e : entries_) {
    e.before = RemapTabId(e.before, old_id, new_id);
    if (e.active_id == old_id) e.active_id = new_id;
    for (ClosedTabRecord& r : e.closed) {
      if (r.id == old_id) r.id = new_id;
    }
    for (int& id : e.moved_ids) {
      if (id == old_id) id = new_id;
    }
  }
}

void UndoStack::RemapGroup(int old_id, int new_id) {
  if (old_id == new_id) return;
  for (UndoEntry& e : entries_) e.before = RemapGroupId(e.before, old_id, new_id);
}

void UndoStack::ForgetWindow(int window_id) {
  std::erase_if(entries_, [window_id](const UndoEntry& e) {
    return e.kind == UndoKind::kMoveToWindow && e.moved_window_id == window_id;
  });
}

// ---------------------------------------------------------------------------
// Layouts

TabStripModel RemapTabId(const TabStripModel& model, int old_id, int new_id) {
  if (!model.Contains(old_id) || model.Contains(new_id)) return model;
  TabStripModel out;
  for (const TabGroup& g : model.OrderedGroups()) out.AddGroup(g);
  for (const TabEntry& e : model.tabs()) {
    out.Insert(e.id == old_id ? new_id : e.id, -1, e.pinned, e.group);
  }
  return out;
}

TabStripModel RemapGroupId(const TabStripModel& model, int old_id, int new_id) {
  if (!model.FindGroup(old_id) || model.FindGroup(new_id) || new_id <= 0) return model;
  TabStripModel out;
  for (const TabGroup& g : model.OrderedGroups()) {
    TabGroup copy = g;
    if (copy.id == old_id) copy.id = new_id;
    out.AddGroup(copy);
  }
  for (const TabEntry& e : model.tabs()) {
    out.Insert(e.id, -1, e.pinned, e.group == old_id ? new_id : e.group);
  }
  return out;
}

TabStripModel RestoreLayout(const TabStripModel& before, const TabStripModel& current,
                            const std::function<int(int old_group_id)>& group_id_for) {
  struct Slot {
    int id = 0;
    bool pinned = false;
    int group = 0;  // A group id of |before| (from_before) or of |current|.
    bool from_before = false;
  };
  // 1. The tabs of |before| that are still open, in their old order.
  std::vector<Slot> order;
  std::set<int> placed;
  for (const TabEntry& e : before.tabs()) {
    if (!current.Contains(e.id)) continue;
    order.push_back({e.id, e.pinned, e.group, true});
    placed.insert(e.id);
  }
  // 2. Tabs opened since: right before the tab they come before now (a tab
  // opened at the end stays at the end).
  const auto& now = current.tabs();
  for (size_t i = 0; i < now.size(); ++i) {
    const TabEntry& e = now[i];
    if (placed.count(e.id)) continue;
    size_t at = order.size();
    for (size_t k = i + 1; k < now.size(); ++k) {
      const int next = now[k].id;
      if (!placed.count(next)) continue;
      auto it = std::find_if(order.begin(), order.end(), [next](const Slot& s) { return s.id == next; });
      at = static_cast<size_t>(it - order.begin());
      break;
    }
    order.insert(order.begin() + static_cast<long>(at), Slot{e.id, e.pinned, e.group, false});
    placed.insert(e.id);
  }
  // 3. Groups: those that still exist as they are now; the others as they
  // were, with an id the caller picks.
  TabStripModel out;
  std::map<int, int> before_group_ids;  // |before| group id -> id in |out|.
  auto group_for = [&](const Slot& s) -> int {
    if (s.group == 0) return 0;
    if (!s.from_before) {
      // A tab opened since keeps its group only if that group exists here.
      if (const TabGroup* g = current.FindGroup(s.group)) {
        if (!out.FindGroup(g->id)) out.AddGroup(*g);
        return g->id;
      }
      return 0;
    }
    if (auto it = before_group_ids.find(s.group); it != before_group_ids.end()) return it->second;
    int id = 0;
    if (const TabGroup* g = current.FindGroup(s.group)) {
      if (!out.FindGroup(g->id)) out.AddGroup(*g);
      id = g->id;
    } else if (const TabGroup* old = before.FindGroup(s.group)) {
      TabGroup copy = *old;
      copy.mirror_id.clear();  // Created again: a normal group.
      copy.id = group_id_for ? group_id_for(old->id) : old->id;
      if (copy.id <= 0 || out.FindGroup(copy.id) || current.FindGroup(copy.id)) copy.id = 0;
      if (copy.id && out.AddGroup(copy)) id = copy.id;
    }
    before_group_ids[s.group] = id;
    return id;
  };
  for (const Slot& s : order) {
    const int group = s.pinned ? 0 : group_for(s);
    out.Insert(s.id, -1, s.pinned, group);
  }
  // Groups added for tabs that then could not join them are dropped.
  TabStripModel clean;
  for (const TabGroup& g : out.OrderedGroups()) clean.AddGroup(g);
  for (const TabEntry& e : out.tabs()) clean.Insert(e.id, -1, e.pinned, e.group);
  return clean;
}

}  // namespace veyra::tabs
