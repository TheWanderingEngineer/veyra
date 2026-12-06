// Order, pinned state and groups of one window's tabs. CEF-free (unit tested
// in tests/unit/tab_strip_model_test.cc); VeyraWindow keeps its tab list in
// this order and asks it where tabs go.
//
// Invariants (checked by Valid()):
//  - Pinned tabs come first and are never in a group (PIN-001, VT-003).
//  - The tabs of a group are contiguous; a group exists only while it has at
//    least one tab (GRP-001, GRP-003).
//  - Tab and group ids are unique.
// Every operation keeps them; indices are positions in the whole list
// (pinned tabs included) and are clamped, never rejected.
//
// Covers: TAB-001, TAB-006, TAB-014 (tab names), PIN-001, GRP-001, GRP-002, GRP-003, GRP-005, VT-003

#pragma once

#include <array>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace veyra::tabs {

// Group colors (GRP-001): ids shared with the sidebar's --group-<id> design
// tokens (ui/src/styles/tokens.css), which adapt to light and dark themes.
inline constexpr std::array<std::string_view, 9> kGroupColors = {
    "grey", "blue", "red", "yellow", "green", "pink", "purple", "cyan", "orange"};
inline constexpr std::string_view kDefaultGroupColor = "blue";
// Group names longer than this (bytes, UTF-8) are cut.
inline constexpr size_t kMaxGroupTitleBytes = 128;

// A custom group color (GRP-001): "#rrggbb", lowercase hex. The sidebar
// adapts its lightness to the theme (ui/src/lib/groupColor.ts), so any hue
// keeps its text contrast in light and dark mode.
bool IsCustomGroupColor(std::string_view color);
// A palette id (kGroupColors) or a custom color.
bool IsValidGroupColor(std::string_view color);
// Control characters removed, whitespace trimmed, capped at
// kMaxGroupTitleBytes without cutting a UTF-8 sequence. May be empty (an
// unnamed group shows its color only).
std::string SanitizeGroupTitle(std::string_view title);
// Duplicate detection key (TAB-006 "Close duplicate tabs", TAB-012): the
// URL without its #fragment, with the scheme and host lowercased, a default
// port (:80 for http, :443 for https) dropped and a trailing slash of the
// path removed ("https://a.test/x/" and "HTTPS://A.test:443/x#y" are the
// same page). The query stays.
std::string DuplicateKey(std::string_view url);
// TAB-012: pages the duplicate notice looks at: http(s) and file URLs (not
// the new tab page, veyra:// pages, about:, data:, chrome://, ...).
bool IsDuplicateCheckUrl(std::string_view url);

// TAB-014: a tab's custom name (the user renamed it). Longer names (in
// Unicode code points) are cut; the sidebar's field stops at the same length.
inline constexpr size_t kMaxTabNameChars = 100;
// Control characters removed (newlines and tabs become spaces), whitespace
// trimmed, capped at kMaxTabNameChars code points without cutting a UTF-8
// sequence. Empty: not renamed (the tab shows its page title).
std::string SanitizeTabName(std::string_view name);
// What Veyra shows for a tab: its custom name if it has one, else |title|.
inline const std::string& TabDisplayTitle(const std::string& custom_name,
                                          const std::string& title) {
  return custom_name.empty() ? title : custom_name;
}

struct TabGroup {
  int id = 0;
  std::string title;
  std::string color = std::string(kDefaultGroupColor);
  bool collapsed = false;
  // Mirrored on all devices (app/features/sharedgroups): its ID in the sync
  // account, or empty.
  std::string mirror_id;

  bool operator==(const TabGroup&) const = default;
};

struct TabEntry {
  int id = 0;
  bool pinned = false;
  int group = 0;  // 0: not in a group.

  bool operator==(const TabEntry&) const = default;
};

class TabStripModel {
 public:
  const std::vector<TabEntry>& tabs() const { return tabs_; }
  int count() const { return static_cast<int>(tabs_.size()); }
  bool empty() const { return tabs_.empty(); }
  int pinned_count() const;

  // -1 if unknown.
  int IndexOf(int id) const;
  const TabEntry* Find(int id) const;
  bool Contains(int id) const { return IndexOf(id) >= 0; }

  // Groups in the order they appear in the tab list.
  std::vector<TabGroup> OrderedGroups() const;
  const TabGroup* FindGroup(int group_id) const;
  // [first, last] index of the group's tabs, or nullopt.
  std::optional<std::pair<int, int>> GroupRange(int group_id) const;
  std::vector<int> GroupTabs(int group_id) const;
  // In a collapsed group (not shown in the sidebar).
  bool IsHidden(int id) const;

  // Adds a new tab near |index| (-1 or past the end: at the end). A pinned tab
  // goes into the pinned area. With an existing |group| it joins it and lands
  // inside or next to the group's range; otherwise it never splits a group
  // (it goes after that group). Returns the final index, -1 if |id| exists.
  int Insert(int id, int index, bool pinned = false, int group = 0);
  // Where a tab opened "below" |id| goes (new tab below, duplicate) and which
  // group it joins: right after it, in its group; after the pinned tabs for a
  // pinned |id|. Returns -1 for an unknown id.
  int IndexBelow(int id, int* group) const;
  // Removes the tab; a group left empty is deleted. False if unknown.
  bool Remove(int id);

  // Moves |id| to final position |index| as a member of |group| (0: none;
  // an unknown group counts as none). Pinned tabs move within the pinned
  // area only (|group| ignored). Returns true if anything changed.
  bool Move(int id, int index, int group);
  // TAB-011: moves several tabs together (a multi-selection dragged as one):
  // they keep their relative (strip) order and end up next to each other,
  // the first of them at |index| of the list *without* them (the position
  // the sidebar's drag preview computes), each a member of |group| (0:
  // none; pinned tabs stay in the pinned area and never join a group).
  // Unknown ids are skipped. True if anything changed.
  bool MoveMany(const std::vector<int>& ids, int index, int group);
  // One step left (-1) or right (+1), keyboard style: at the edge of its
  // group a tab first leaves the group (staying in place); next to an
  // expanded group it first joins it; a collapsed group is jumped over.
  bool MoveBy(int id, int delta);
  // Pin: leaves its group, goes to the end of the pinned area. Unpin: goes to
  // the first position after the pinned tabs.
  bool SetPinned(int id, bool pinned);

  // Adds a group as is (session restore); |group.id| must be new and > 0.
  // It is deleted again unless tabs join it (Insert/Move).
  bool AddGroup(const TabGroup& group);
  // Creates |group| (new id > 0) from |ids| (known tabs, at least one): they
  // are unpinned, leave their groups and become contiguous, in their current
  // order, where the first of them is (moved after a group it would split).
  bool CreateGroup(const TabGroup& group, const std::vector<int>& ids);
  // Appends |ids| (unpinned first) to the end of an existing group.
  bool AddToGroup(int group_id, const std::vector<int>& ids);
  // Each tab leaves its group and goes right after it (Chrome's behavior),
  // keeping the tabs' relative order. True if any tab was in a group.
  bool RemoveFromGroup(const std::vector<int>& ids);
  // Deletes the group; its tabs stay where they are.
  bool Ungroup(int group_id);
  // Changes what is given. |title| is sanitized; an invalid |color| fails
  // the whole call. True if the group exists (even if nothing changed).
  bool UpdateGroup(int group_id, const std::optional<std::string>& title,
                   const std::optional<std::string>& color,
                   std::optional<bool> collapsed);
  // Moves the whole group so that its first tab ends up at |index| (in the
  // list without the group's own tabs, after the pinned tabs). A position
  // inside another group snaps to that group's nearest edge.
  bool MoveGroup(int group_id, int index);
  // Mirrored tab groups: sets the group's mirror ID ("" clears it). False if
  // the group is unknown.
  bool SetGroupMirrorId(int group_id, const std::string& mirror_id);

  // Close selections (TAB-006). Pinned tabs are never included (PIN-001).
  // Every tab except |id|.
  std::vector<int> OthersOf(int id) const;
  // Tabs after |id| in the list.
  std::vector<int> Below(int id) const;
  // Tabs before |id| in the list (pinned ones excluded, like Below).
  std::vector<int> Above(int id) const;
  // For every URL open in more than one tab: all but one of them. The one
  // kept is |keep_id| if it has that URL, else |active_id|, else a pinned
  // tab, else the first. |url_of| gives a tab's URL.
  std::vector<int> Duplicates(int keep_id, int active_id,
                              const std::function<std::string(int)>& url_of) const;
  // True when closing |ids| leaves no tab. Unknown ids are ignored; false
  // for an empty list or an empty strip.
  bool LeavesNoTab(const std::vector<int>& ids) const;
  // True when closing |ids| leaves only pinned tabs: |ids| closes at least
  // one unpinned tab and no unpinned tab would remain, while pinned tabs do.
  bool LeavesOnlyPinned(const std::vector<int>& ids) const;
  // TAB-001: closing |ids| closes the window instead: no tab would remain,
  // or the last unpinned tab goes and only pinned tabs would remain (they
  // outlive the window in the session, PIN-002). Closing a pinned tab while
  // unpinned tabs exist, or one of several pinned tabs of a window that has
  // only pinned tabs, does not.
  bool ClosingClosesWindow(const std::vector<int>& ids) const {
    return LeavesNoTab(ids) || LeavesOnlyPinned(ids);
  }

  // The closest tab outside |group_id| that is not hidden: first after the
  // group, then before it. 0 if there is none.
  int NearestOutsideGroup(int group_id) const;

  // Invariants above (tests, debug checks).
  bool Valid() const;

 private:
  // Index for a tab that is not in the list yet (see Insert).
  int ClampIndex(int index, bool pinned, int group) const;
  // Deletes groups without tabs.
  void PruneGroups();
  TabGroup* MutableGroup(int group_id);

  std::vector<TabEntry> tabs_;
  std::vector<TabGroup> groups_;  // Creation order; see OrderedGroups().
};

}  // namespace veyra::tabs
