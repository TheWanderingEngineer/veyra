// What the mirrored tab groups feature (app/features/sharedgroups, docs/bridge/sharedgroups.md) does to a window's
// tab strip, through its FeatureHost (WindowFeatureHost in veyra_window.cc): mirror IDs on groups and tabs, and the
// changes another device made: new groups and tabs, moves, a new URL for a sleeping tab, closes.
//
// None of this takes the focus or activates a tab: new tabs are sleeping placeholders (MEM-006) that load when the
// user selects them, so a change on another device never reloads or plays anything here in the background.
//
// The pinned tabs in sync (app/features/pinsync) use the same mirror IDs and two calls of their own: a pinned
// placeholder, and a move among a window's pinned tabs.
//
// Covers: SYNC-018 (mirrored tab groups, the window side), SYNC-050 (pinned tabs in sync, the window side)

#include <algorithm>

#include "app/core/internal_pages.h"
#include "app/core/veyra_window.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra {
namespace {

bool IsPngDataUrl(const std::string& s) {
  return s.rfind("data:image/png;base64,", 0) == 0 && s.size() <= 8 * 1024;
}

}  // namespace

bool VeyraWindow::SetGroupMirrorId(int group_id, const std::string& mirror_id) {
  if (is_private_ || !strip_.FindGroup(group_id)) return false;
  if (strip_.FindGroup(group_id)->mirror_id == mirror_id) return true;
  strip_.SetGroupMirrorId(group_id, mirror_id);
  if (mirror_id.empty()) {
    for (auto& tab : tabs_) {
      if (tab->group == group_id) tab->mirror_id.clear();
    }
  }
  NotifyStripChanged();
  return true;
}

bool VeyraWindow::SetTabMirrorId(int tab_id, const std::string& mirror_id) {
  Tab* tab = FindTabById(tab_id);
  if (!tab) return false;
  if (is_private_ || tab->mirror_id == mirror_id) return true;
  tab->mirror_id = mirror_id;
  NotifyStripChanged();
  return true;
}

int VeyraWindow::OpenMirrorGroup(const TabGroupInfo& group, const std::vector<RestoredTab>& tabs) {
  if (is_private_ || closing_ || tabs.empty()) return 0;
  std::vector<int> ids;
  for (const RestoredTab& t : tabs) {
    NewTabOptions options;
    options.activate = false;
    options.batch = true;  // no browser, no activation, one strip change at the end
    options.lazy = true;
    options.title = t.title;
    options.favicon = t.favicon;
    options.mirror_id = t.mirror_id;
    if (const int id = InsertNewTab(t.url, options)) ids.push_back(id);
  }
  if (ids.empty()) return 0;
  const int group_id = CreateGroup(ids, group.title, group.color);
  if (!group_id) return 0;
  strip_.SetGroupMirrorId(group_id, group.mirror_id);
  NotifyStripChanged();
  return group_id;
}

int VeyraWindow::OpenMirrorTab(int group_id, int index, const RestoredTab& tab) {
  if (is_private_ || closing_) return 0;
  const auto range = strip_.GroupRange(group_id);
  if (!range) return 0;
  const int size = range->second - range->first + 1;
  NewTabOptions options;
  options.activate = false;
  options.batch = true;
  options.lazy = true;
  options.group = group_id;
  options.index = range->first + std::clamp(index, 0, size);
  options.title = tab.title;
  options.custom_title = tab.custom_title;
  options.favicon = tab.favicon;
  options.mirror_id = tab.mirror_id;
  const int id = InsertNewTab(tab.url, options);
  if (id) NotifyStripChanged();
  return id;
}

bool VeyraWindow::MoveTabIntoGroup(int tab_id, int group_id, int index) {
  if (!strip_.Contains(tab_id) || !strip_.FindGroup(group_id)) return false;
  // The final strip position: before the group's |index|-th other tab, or after its last one.
  std::vector<int> order;
  for (const tabs::TabEntry& e : strip_.tabs()) {
    if (e.id != tab_id) order.push_back(e.id);
  }
  std::vector<int> members;
  for (int id : strip_.GroupTabs(group_id)) {
    if (id != tab_id) members.push_back(id);
  }
  int at = strip_.IndexOf(tab_id);
  if (!members.empty()) {
    const size_t k = static_cast<size_t>(std::clamp(index, 0, static_cast<int>(members.size())));
    const int anchor = k < members.size() ? members[k] : members.back();
    at = static_cast<int>(std::find(order.begin(), order.end(), anchor) - order.begin());
    if (k >= members.size()) ++at;
  }
  const tabs::TabEntry* e = strip_.Find(tab_id);
  if (e->group == group_id && strip_.IndexOf(tab_id) == at) return true;
  MoveTab(tab_id, at, group_id, /*pinned=*/false);
  return true;
}

bool VeyraWindow::RetargetSleepingTab(int tab_id, const RestoredTab& tab) {
  Tab* t = FindTabById(tab_id);
  if (!t || t->closing || t->browser || !t->lazy || tab_id == creating_tab_id_) return false;
  t->url = tab.url;
  t->title = tab.title.empty() ? tab.url : tab.title;
  if (tab.favicon.empty() || IsPngDataUrl(tab.favicon)) t->favicon = tab.favicon;
  t->restore_scroll = false;  // another page now
  ++t->favicon_seq;
  NotifyStripChanged();
  return true;
}

int VeyraWindow::OpenPinnedMirrorTab(int index, const RestoredTab& tab) {
  if (is_private_ || closing_) return 0;
  int pinned = 0;
  for (const tabs::TabEntry& e : strip_.tabs()) pinned += e.pinned ? 1 : 0;
  NewTabOptions options;
  options.activate = false;
  options.batch = true;
  options.lazy = true;
  options.pinned = true;
  options.index = std::clamp(index, 0, pinned);  // pinned tabs come first in the strip
  options.title = tab.title;
  options.custom_title = tab.custom_title;
  options.favicon = tab.favicon;
  options.mirror_id = tab.mirror_id;
  const int id = InsertNewTab(tab.url, options);
  if (id) NotifyStripChanged();
  return id;
}

bool VeyraWindow::MovePinnedMirrorTab(int tab_id, int index) {
  const tabs::TabEntry* e = strip_.Find(tab_id);
  if (!e || !e->pinned) return false;
  int pinned = 0;
  for (const tabs::TabEntry& t : strip_.tabs()) pinned += t.pinned ? 1 : 0;
  const int at = std::clamp(index, 0, pinned - 1);
  if (strip_.IndexOf(tab_id) == at) return true;
  MoveTab(tab_id, at, 0);
  return true;
}

void VeyraWindow::CloseTabKeepWindow(int tab_id) {
  if (!strip_.Contains(tab_id) || closing_) return;
  int open = 0;
  for (const auto& t : tabs_) open += t->closing ? 0 : 1;
  if (open <= 1 || strip_.ClosingClosesWindow({tab_id})) {
    // The window stays: a new tab page (in the background) takes the last place.
    NewTabOptions options;
    options.activate = false;
    InsertNewTab(kNewTabPageUrl, options);
  }
  CloseTab(tab_id);
}

}  // namespace veyra
