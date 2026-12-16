// Undo for tab actions (TAB-016 "Undo anything"): closing tabs (one, a
// selection, others / above / below, duplicates, a whole group), moving and
// reordering, pinning, grouping and ungrouping, adding to and removing from a
// group, moving tabs to a new window. Rules and the stack: app/core/tabs/
// tab_undo.h. Bridge: ui/BRIDGE.md 3.2 (tabs.undo, tabs.undoState; the
// "tabs.undo" event drives the sidebar's toast and its "Undo ..." menu item).
//
// Recording: the sidebar commands (HandleCoreCommand) and the window commands
// (RunCommand: shortcuts, palette, main menu) run inside an UndoScope that
// copies the strip before the action; CloseTab notes every tab the action
// closes, MoveTabsToNewWindow where the tabs went. When the action ends and
// the strip changed, the entry goes on the window's stack (kMaxUndo, memory
// only) and the sidebar shows the toast.
//
// Undoing: closed tabs come back as placeholders (MEM-006: title, icon,
// name, ghost state; their page loads when they are shown, the one that was
// active is shown again), then the strip gets its old layout back
// (tabs::RestoreLayout: tabs opened since keep their place). CEF cannot give a
// new browser the old back/forward history (docs/KNOWN_GAPS.md). Tabs moved to
// a new window come back (Windows: the same pages, reparented; macOS: reopened
// by address) and that window closes if nothing else is left in it.
//
// Keys: Ctrl+Z (Cmd+Z) is page-first. It undoes when the key comes from the
// sidebar and none of its text fields has the keys, or from a page while the
// undo toast is up and no editable element of the page has the focus (the
// renderer reports it: VeyraApp::OnFocusedNodeChanged, tabs::kEditFocusMessage).
//
// Covers: TAB-016

#include <algorithm>
#include <chrono>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "app/core/internal_pages.h"
#include "app/core/ui_scheme.h"
#include "app/core/veyra_window.h"
#include "include/base/cef_logging.h"
#include "include/cef_parser.h"
#include "include/views/cef_window.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra {
namespace {

int64_t SteadyNowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

std::string KindName(tabs::UndoKind kind) {
  switch (kind) {
    case tabs::UndoKind::kClose: return "close";
    case tabs::UndoKind::kCloseGroup: return "closeGroup";
    case tabs::UndoKind::kMove: return "move";
    case tabs::UndoKind::kPin: return "pin";
    case tabs::UndoKind::kUnpin: return "unpin";
    case tabs::UndoKind::kGroup: return "group";
    case tabs::UndoKind::kUngroup: return "ungroup";
    case tabs::UndoKind::kAddToGroup: return "addToGroup";
    case tabs::UndoKind::kRemoveFromGroup: return "removeFromGroup";
    case tabs::UndoKind::kMoveToWindow: return "moveToWindow";
  }
  return "close";
}

bool SameLayout(const tabs::TabStripModel& a, const tabs::TabStripModel& b) {
  return a.tabs() == b.tabs() && a.OrderedGroups() == b.OrderedGroups();
}

// How many tabs an action touched: tabs that changed pinned state or group,
// or the fewest tabs whose moving explains the new order (tabs outside the
// longest run that kept its relative order).
int TouchedTabs(const tabs::TabStripModel& before, const tabs::TabStripModel& now) {
  int changed = 0;
  std::vector<int> old_index;
  for (const tabs::TabEntry& e : now.tabs()) {
    const tabs::TabEntry* was = before.Find(e.id);
    if (!was) continue;
    if (was->pinned != e.pinned || was->group != e.group) ++changed;
    old_index.push_back(before.IndexOf(e.id));
  }
  std::vector<int> tails;  // Longest increasing subsequence (patience).
  for (int v : old_index) {
    auto it = std::lower_bound(tails.begin(), tails.end(), v);
    if (it == tails.end()) {
      tails.push_back(v);
    } else {
      *it = v;
    }
  }
  const int moved = static_cast<int>(old_index.size() - tails.size());
  return std::max({1, changed, moved});
}

}  // namespace

// ---------------------------------------------------------------------------
// Recording

VeyraWindow::UndoScope::UndoScope(VeyraWindow* w, std::optional<tabs::UndoKind> kind) : window(w) {
  if (!kind || w->closing_ || !w->window_) return;
  started = true;
  if (w->undo_rec_) {
    ++w->undo_rec_->depth;  // Part of the action already recorded.
    return;
  }
  UndoRecording rec;
  rec.entry.kind = *kind;
  rec.entry.before = w->strip_;
  rec.entry.active_id = w->active_tab_id_;
  rec.entry.space = w->active_space_;  // WS-002.
  rec.depth = 1;
  w->undo_rec_ = std::move(rec);
}

VeyraWindow::UndoScope::~UndoScope() {
  if (started) window->EndUndo();
}

std::optional<tabs::UndoKind> VeyraWindow::UndoKindOf(const std::string& cmd,
                                                      CefRefPtr<CefDictionaryValue> args) const {
  std::optional<bool> pinned;
  if (args && args->GetType("pinned") == VTYPE_BOOL) pinned = args->GetBool("pinned");
  return tabs::UndoKindForCommand(cmd, pinned);
}

void VeyraWindow::NoteUndoClose(const Tab& tab) {
  if (!undo_rec_) return;
  tabs::ClosedTabRecord r;
  r.id = tab.id;
  r.url = tab.url;
  r.title = tab.title;
  r.custom_title = tab.custom_title;
  r.favicon = tab.favicon;
  r.muted = tab.muted;
  r.keep_awake = tab.keep_awake;
  r.ghost = tab.ghost;
  r.ghost_minutes = tab.ghost_minutes;
  r.ghost_idle_ms = tab.ghost ? tab.ghost_clock.IdleMs(GhostSteadyMs()) : 0;
  undo_rec_->entry.closed.push_back(std::move(r));
}

void VeyraWindow::NoteUndoMove(int window_id, const std::vector<int>& ids) {
  if (!undo_rec_ || window_id <= 0) return;
  undo_rec_->entry.moved_window_id = window_id;
  undo_rec_->entry.moved_ids = ids;
}

void VeyraWindow::EndUndo() {
  if (!undo_rec_ || --undo_rec_->depth > 0) return;
  tabs::UndoEntry entry = std::move(undo_rec_->entry);
  undo_rec_.reset();
  // The window closes (its last tab went): the session keeps it instead.
  if (closing_ || !window_) return;
  if (entry.kind == tabs::UndoKind::kMoveToWindow && !entry.moved_window_id) return;
  if (SameLayout(entry.before, strip_) && entry.closed.empty()) return;
  if (!entry.closed.empty()) {
    entry.count = static_cast<int>(entry.closed.size());
  } else if (entry.kind == tabs::UndoKind::kMoveToWindow) {
    entry.count = static_cast<int>(entry.moved_ids.size());
  } else {
    entry.count = TouchedTabs(entry.before, strip_);
  }
  undo_.Push(std::move(entry));
  PushUndoState(/*toast=*/true);
}

// ---------------------------------------------------------------------------
// Undoing

int VeyraWindow::UndoGroupId(int old_id) const {
  for (const VeyraWindow* w : LiveWindows()) {
    if (w->strip_.FindGroup(old_id)) return AllocateGroupId();
    for (const auto& [space, parked] : w->parked_spaces_) {  // WS-002.
      if (parked.strip.FindGroup(old_id)) return AllocateGroupId();
    }
  }
  return old_id > 0 ? old_id : AllocateGroupId();
}

bool VeyraWindow::Undo() {
  if (closing_ || !window_) return false;
  while (std::optional<tabs::UndoEntry> entry = undo_.Pop()) {
    // WS-002: an action in another space is undone there (shown first); one in a deleted space is skipped.
    if (!entry->space.empty() && entry->space != active_space_) {
      if (!spaces::FindSpace(space_list_, entry->space)) continue;
      SwitchSpace(entry->space);
    }
    std::vector<std::string> reopened_urls;
    bool reopened_active = false;
    if (entry->kind == tabs::UndoKind::kMoveToWindow) {
      if (!UndoMoveToWindow(*entry)) continue;  // That window is gone: older entries.
    } else {
      // Closed tabs come back as placeholders (their page loads when shown).
      for (const tabs::ClosedTabRecord& r : entry->closed) {
        NewTabOptions options;
        options.activate = false;
        options.batch = true;
        options.lazy = true;
        options.title = r.title;
        options.custom_title = r.custom_title;
        options.favicon = r.favicon;
        options.ghost = r.ghost;
        options.ghost_minutes = r.ghost_minutes;
        options.ghost_idle_ms = r.ghost_idle_ms;
        const bool internal = r.url.empty() || IsUiUrl(r.url);
        const int id = InsertNewTab(internal ? std::string(kNewTabPageUrl) : r.url, options);
        if (!id) break;
        if (Tab* tab = FindTabById(id)) {
          tab->muted = r.muted;
          tab->keep_awake = r.keep_awake;  // MEM-009.
        }
        if (!internal) reopened_urls.push_back(r.url);
        entry->before = tabs::RemapTabId(entry->before, r.id, id);
        undo_.RemapTab(r.id, id);
        if (entry->active_id == r.id) {
          entry->active_id = id;
          reopened_active = true;
        }
      }
    }
    std::map<int, int> regrouped;
    strip_ = tabs::RestoreLayout(entry->before, strip_, [&](int old_id) {
      const int id = UndoGroupId(old_id);
      regrouped[old_id] = id;
      return id;
    });
    for (const auto& [old_id, id] : regrouped) undo_.RemapGroup(old_id, id);
    SyncTabOrder();
    if (!reopened_urls.empty()) {
      NotifyFeatures([&](Feature& f) { f.OnClosedTabsReopened(window_id_, reopened_urls); });
    }
    ++undo_runs_;
    undo_toast_until_ms_ = 0;
    if (reopened_active && strip_.Contains(entry->active_id)) {
      ActivateTab(entry->active_id);
    } else if (!strip_.Contains(active_tab_id_) && strip_.count() > 0) {
      ActivateTab(strip_.tabs().front().id);
    }
    NotifyStripChanged();
    if (window_) window_->Activate();
    PushUndoState(/*toast=*/false);
    return true;
  }
  PushUndoState(/*toast=*/false);
  return false;
}

bool VeyraWindow::UndoMoveToWindow(tabs::UndoEntry& entry) {
  VeyraWindow* other = nullptr;
  for (VeyraWindow* w : LiveWindows()) {
    if (w != this && w->window_id_ == entry.moved_window_id && w->window_ && !w->closing_) other = w;
  }
  if (!other) return false;
  // The tabs that came from here (also those a window without reparenting
  // reopened under new ids), in that window's order.
  std::vector<int> ids;
  for (const tabs::TabEntry& e : other->strip_.tabs()) {
    const Tab* tab = other->FindTabById(e.id);
    if (tab && !tab->closing && tab->moved_from_window == window_id_ && e.id != other->creating_tab_id_) {
      ids.push_back(e.id);
    }
  }
  if (ids.empty()) return false;
  int open_there = 0;
  for (const auto& t : other->tabs_) open_there += t->closing ? 0 : 1;
  const bool all = static_cast<int>(ids.size()) >= open_there;
  if (platform::CanReparentTabWindows() && tab_container_) {
    AdoptTabsFrom(other, ids);  // Same ids: |entry.before| places them.
    if (all) {
      if (other->window_) other->window_->Close();  // Empty now.
    } else {
      other->NotifyStripChanged();
    }
    return true;
  }
  // macOS: the pages open here again (the n-th tab there is the n-th moved
  // id, MoveTabsToNewWindow kept their order) and close there.
  std::vector<std::string> urls;
  for (size_t n = 0; n < ids.size(); ++n) {
    const Tab* tab = other->FindTabById(ids[n]);
    NewTabOptions options;
    options.activate = false;
    options.batch = true;
    options.lazy = true;
    options.title = tab->title;
    options.custom_title = tab->custom_title;
    options.favicon = tab->favicon;
    options.ghost = tab->ghost;
    options.ghost_minutes = tab->ghost_minutes;
    options.ghost_idle_ms = tab->ghost ? tab->ghost_clock.IdleMs(GhostSteadyMs()) : 0;
    const bool internal = tab->url.empty() || IsUiUrl(tab->url);
    const int new_id = InsertNewTab(internal ? std::string(kNewTabPageUrl) : tab->url, options);
    if (!new_id) break;
    if (!internal) urls.push_back(tab->url);
    if (n < entry.moved_ids.size()) entry.before = tabs::RemapTabId(entry.before, entry.moved_ids[n], new_id);
    if (Tab* created = FindTabById(new_id)) {
      created->muted = tab->muted;
      created->keep_awake = tab->keep_awake;  // MEM-009.
    }
  }
  // Closed there as single tabs (nothing for recently closed: open here).
  NotifyFeatures([&](Feature& f) { f.OnClosedTabsReopened(other->window_id_, urls); });
  if (all) {
    for (int id : ids) {
      if (Tab* tab = other->FindTabById(id)) tab->closing = true;
    }
    if (other->window_) other->window_->Close();
  } else {
    other->CloseTabs(ids);
  }
  return true;
}

void VeyraWindow::AdoptTabsFrom(VeyraWindow* from, const std::vector<int>& ids) {
  const std::set<int> leaving(ids.begin(), ids.end());
  if (leaving.count(from->active_tab_id_)) {
    if (const int next = from->NeighbourOf(from->active_tab_id_, leaving)) from->ActivateTab(next);
  }
  for (int id : ids) {
    auto it = std::find_if(from->tabs_.begin(), from->tabs_.end(), [id](const auto& t) { return t->id == id; });
    if (it == from->tabs_.end()) continue;
    std::unique_ptr<Tab> tab = std::move(*it);
    from->tabs_.erase(it);
    from->strip_.Remove(id);
    from->pending_tab_ids_.erase(std::remove(from->pending_tab_ids_.begin(), from->pending_tab_ids_.end(), id),
                                 from->pending_tab_ids_.end());
    if (tab->browser) {
      const CefWindowHandle handle = tab->browser->GetHost()->GetWindowHandle();
      platform::SetTabWindowVisible(handle, false, CefSize());
      const int browser_id = tab->browser->GetIdentifier();
      // Its CefClient may be |from| (created there): events go on to here.
      from->moved_out_browsers_.insert(browser_id);
      moved_out_browsers_.erase(browser_id);
      if (!platform::ReparentTabWindow(handle, *tab_container_)) {
        LOG(ERROR) << "Moving tab " << id << " back failed";
      }
    } else {
      tab->lazy = true;  // Created here when activated.
    }
    if (auto sub = from->page_subscriptions_.find(id); sub != from->page_subscriptions_.end()) {
      page_subscriptions_[id] = sub->second;
      from->page_subscriptions_.erase(sub);
    }
    tab->moved_from_window = 0;
    tabs_.push_back(std::move(tab));
    strip_.Insert(id, -1);
  }
  from->SyncTabOrder();
  SyncTabOrder();
  ApplyTabVisibility();
}

// ---------------------------------------------------------------------------
// Sidebar

void VeyraWindow::PushUndoState(bool toast) {
  const tabs::UndoEntry* top = undo_.top();
  CefRefPtr<CefDictionaryValue> data = CefDictionaryValue::Create();
  data->SetBool("canUndo", top != nullptr);
  if (top) {
    data->SetString("kind", KindName(top->kind));
    data->SetInt("count", top->count);
    data->SetString("label", tabs::UndoMenuLabel(top->kind, top->count));
    data->SetString("text", tabs::UndoToastText(top->kind, top->count));
    data->SetDouble("seq", static_cast<double>(top->seq));
  }
  data->SetBool("toast", toast && top != nullptr);
  data->SetInt("toastMs", tabs::kUndoToastMs);
  if (toast && top) undo_toast_until_ms_ = SteadyNowMs() + tabs::kUndoToastMs;
  PushEvent("tabs.undo", data);
}

bool VeyraWindow::UndoKeyAllowed() const {
  if (!key_browser_) return true;  // Menu, palette.
  const auto it = editable_focus_.find(key_browser_->GetIdentifier());
  if (it != editable_focus_.end() && it->second) return false;  // A text field's own undo.
  if (IsUiBrowser(key_browser_)) return true;
  return SteadyNowMs() < undo_toast_until_ms_;
}

void VeyraWindow::OnEditableFocus(CefRefPtr<CefBrowser> browser, bool editable) {
  if (!browser) return;
  if (editable) {
    editable_focus_[browser->GetIdentifier()] = true;
  } else {
    editable_focus_.erase(browser->GetIdentifier());
  }
}

}  // namespace veyra
