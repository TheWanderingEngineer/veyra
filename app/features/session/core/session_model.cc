#include "app/features/session/core/session_model.h"

#include <algorithm>

#include "app/core/tabs/tab_strip_model.h"

namespace veyra::session {

SessionModel::Window* SessionModel::FindWindow(int window_id) {
  for (auto& w : windows_) {
    if (w.window_id == window_id) return &w;
  }
  return nullptr;
}

SessionModel::Window& SessionModel::GetOrAddWindow(int window_id) {
  if (Window* w = FindWindow(window_id)) return *w;
  windows_.push_back(Window{window_id, {}, 0, false, {}});
  return windows_.back();
}

bool SessionModel::TabCreated(const TabState& tab) {
  Window& w = GetOrAddWindow(tab.window_id);
  auto it = std::find_if(w.tabs.begin(), w.tabs.end(),
                         [&](const Tab& t) { return t.tab_id == tab.tab_id; });
  if (it != w.tabs.end()) {
    it->url = tab.url;
    it->title = tab.title;
    it->custom_title = tab.custom_title;
  } else {
    const int index =
        std::clamp(tab.index, 0, static_cast<int>(w.tabs.size()));
    w.tabs.insert(w.tabs.begin() + index, Tab{tab.tab_id, tab.url, tab.title, tab.pinned,
                                              tab.group_id, tab.favicon, tab.custom_title, tab.mirror_id,
                                              tab.ghost, tab.ghost_minutes, tab.ghost_last_used_ms,
                                              tab.muted, tab.keep_awake, tab.space, tab.last_used_ms});
  }
  if (tab.active || w.active_tab_id == 0) w.active_tab_id = tab.tab_id;
  return true;
}

bool SessionModel::TabClosed(const TabState& tab, bool window_closing,
                             int64_t now_ms) {
  Window* w = FindWindow(tab.window_id);
  if (!w) return false;
  if (window_closing) {
    // The window decides in WindowClosed() (quit keeps it, close moves it to
    // recently closed); keep its tabs as they were.
    w->closing = true;
    return false;
  }
  // A tab closed on its own leaves the window even when the window started
  // closing before its browser was gone (the tabs closed one by one, the
  // last one closing the window): the order of these events is up to the
  // platform.
  auto it = std::find_if(w->tabs.begin(), w->tabs.end(),
                         [&](const Tab& t) { return t.tab_id == tab.tab_id; });
  if (it == w->tabs.end()) return false;
  const int index = static_cast<int>(it - w->tabs.begin());
  Tab closed = *it;
  if (!tab.url.empty()) {  // The event carries the latest state.
    closed.url = tab.url;
    closed.title = tab.title;
    closed.custom_title = tab.custom_title;
  }
  w->tabs.erase(it);
  if (w->active_tab_id == closed.tab_id) {
    w->active_tab_id = w->tabs.empty() ? 0 : w->tabs.front().tab_id;
  }
  // TAB-017: a ghost tab leaves no trace (not listed, not reopened).
  if (IsMeaningfulUrl(closed.url) && !closed.ghost &&
      !TakePendingForget(tab.window_id, closed.url, now_ms)) {
    ClosedItem item;
    item.kind = ClosedKind::kTab;
    item.closed_at_ms = now_ms;
    item.window_id = tab.window_id;
    item.index = index;
    // Pinned state and group come along (reopened as they were, if cheap).
    item.window.tabs.push_back(ToSavedTab(closed));
    for (const GroupState& g : w->groups) {
      if (g.id == closed.group_id) {
        item.window.groups.push_back(SavedGroup{g.id, g.title, g.color, g.collapsed});
      }
    }
    NormalizeGroups(item.window);
    ClearMirrorIds(item.window);
    PushClosed(std::move(item));
  }
  return true;
}

bool SessionModel::TabActivated(const TabState& tab) {
  Window* w = FindWindow(tab.window_id);
  if (!w || w->active_tab_id == tab.tab_id) return false;
  const bool known =
      std::any_of(w->tabs.begin(), w->tabs.end(),
                  [&](const Tab& t) { return t.tab_id == tab.tab_id; });
  if (!known) return false;
  if (tab.last_used_ms > 0) {
    for (Tab& t : w->tabs) {
      if (t.tab_id == tab.tab_id || t.tab_id == w->active_tab_id) {
        t.last_used_ms = std::max(t.last_used_ms, tab.last_used_ms);
      }
    }
  }
  w->active_tab_id = tab.tab_id;
  return true;
}

bool SessionModel::TabUpdated(const TabState& tab) {
  Window* w = FindWindow(tab.window_id);
  if (!w) return false;
  for (Tab& t : w->tabs) {
    if (t.tab_id != tab.tab_id) continue;
    if (t.url == tab.url && t.title == tab.title && t.custom_title == tab.custom_title &&
        t.muted == tab.muted && t.keep_awake == tab.keep_awake) {
      return false;
    }
    t.url = tab.url;
    t.title = tab.title;
    t.custom_title = tab.custom_title;
    t.muted = tab.muted;
    t.keep_awake = tab.keep_awake;
    return true;
  }
  return false;
}

bool SessionModel::StripChanged(int window_id, const std::vector<TabState>& tabs,
                                const std::vector<GroupState>& groups) {
  Window& w = GetOrAddWindow(window_id);
  if (w.closing) return false;  // Kept as it was until WindowClosed().
  std::vector<Tab> next;
  next.reserve(tabs.size());
  int active = w.active_tab_id;
  for (const TabState& s : tabs) {
    Tab t;
    auto it = std::find_if(w.tabs.begin(), w.tabs.end(),
                           [&](const Tab& x) { return x.tab_id == s.tab_id; });
    if (it != w.tabs.end()) {
      t = *it;
    } else {
      t.tab_id = s.tab_id;
      // Moved from another window: it leaves that one (no recently-closed
      // entry, it is still open).
      for (Window& other : windows_) {
        if (&other == &w) continue;
        auto o = std::find_if(other.tabs.begin(), other.tabs.end(),
                              [&](const Tab& x) { return x.tab_id == s.tab_id; });
        if (o == other.tabs.end()) continue;
        t = *o;
        other.tabs.erase(o);
        if (other.active_tab_id == t.tab_id) {
          other.active_tab_id = other.tabs.empty() ? 0 : other.tabs.front().tab_id;
        }
        break;
      }
    }
    if (!s.url.empty()) {
      t.url = s.url;
      t.title = s.title;
    }
    t.pinned = s.pinned;
    t.group_id = s.pinned ? 0 : s.group_id;
    t.favicon = s.favicon;
    t.custom_title = s.custom_title;
    t.mirror_id = s.mirror_id;
    t.ghost = s.ghost;
    t.ghost_minutes = s.ghost_minutes;
    t.ghost_last_used_ms = s.ghost_last_used_ms;
    t.muted = s.muted;
    t.keep_awake = s.keep_awake;
    t.split = s.split;  // WS-001.
    t.split_ratio = s.split_ratio;
    t.split_vertical = s.split_vertical;
    t.space = s.space;
    t.last_used_ms = std::max(t.last_used_ms, s.last_used_ms);
    if (s.active) active = s.tab_id;
    next.push_back(std::move(t));
  }
  // Tabs that are closing right now keep their old positions.
  for (size_t i = 0; i < w.tabs.size(); ++i) {
    const Tab& old = w.tabs[i];
    const bool listed = std::any_of(tabs.begin(), tabs.end(), [&](const TabState& s) {
      return s.tab_id == old.tab_id;
    });
    if (!listed) next.insert(next.begin() + std::min(i, next.size()), old);
  }
  const bool changed = next != w.tabs || groups != w.groups || active != w.active_tab_id;
  w.tabs = std::move(next);
  w.groups = groups;
  w.active_tab_id = active;
  return changed;
}

bool SessionModel::WindowClosed(int window_id, bool last_window,
                                int64_t now_ms) {
  if (last_window) quitting_ = true;
  auto it = std::find_if(windows_.begin(), windows_.end(), [&](const Window& w) {
    return w.window_id == window_id;
  });
  if (it == windows_.end()) return false;
  if (quitting_) {
    it->closing = false;  // Kept as it was: restored on the next start.
    return false;
  }
  const bool has_pinned = std::any_of(it->tabs.begin(), it->tabs.end(),
                                      [](const Tab& t) { return t.pinned; });
  if (it->keep_pinned && has_pinned) {
    auto target = std::find_if(windows_.begin(), windows_.end(), [&](const Window& w) {
      return w.window_id != window_id && !w.closing;
    });
    if (target == windows_.end()) {
      target = std::find_if(windows_.begin(), windows_.end(),
                            [&](const Window& w) { return w.window_id != window_id; });
    }
    if (target == windows_.end()) {
      // Nowhere to carry them: the window stays in the session as it was.
      it->closing = false;
      it->keep_pinned = false;
      return false;
    }
    // The pinned tabs go after the other window's own pinned tabs (the real
    // window does not list them, so StripChanged keeps them where they are).
    auto pos = std::find_if(target->tabs.begin(), target->tabs.end(),
                            [](const Tab& t) { return !t.pinned; });
    std::vector<Tab> carried;
    for (const Tab& t : it->tabs) {
      if (t.pinned) carried.push_back(t);
    }
    target->tabs.insert(pos, carried.begin(), carried.end());
    std::erase_if(it->tabs, [](const Tab& t) { return t.pinned; });
    if (std::none_of(it->tabs.begin(), it->tabs.end(),
                     [&](const Tab& t) { return t.tab_id == it->active_tab_id; })) {
      it->active_tab_id = it->tabs.empty() ? 0 : it->tabs.front().tab_id;
    }
  }
  SavedWindow saved = ToSaved(*it);
  ClearMirrorIds(saved);  // A reopened window has normal groups (sharedgroups reopens the group elsewhere).
  DropGhostTabs(saved);   // TAB-017: ghost tabs are not reopened.
  windows_.erase(it);
  if (HasMeaningfulTab(saved)) {
    ClosedItem item;
    item.kind = ClosedKind::kWindow;
    item.closed_at_ms = now_ms;
    item.window_id = window_id;
    item.window = std::move(saved);
    PushClosed(std::move(item));
  }
  return true;
}

void SessionModel::KeepPinnedTabs(int window_id) {
  if (Window* w = FindWindow(window_id)) w->keep_pinned = true;
}

bool SessionModel::PlacementChanged(int window_id,
                                    const SavedPlacement& placement) {
  Window& w = GetOrAddWindow(window_id);
  if (w.closing) return false;  // Kept as it was until WindowClosed().
  const SavedPlacement sane = SanitizePlacement(placement);
  if (w.placement == sane) return false;
  w.placement = sane;
  return true;
}

// static
SavedTab SessionModel::ToSavedTab(const Tab& t) {
  SavedTab out;
  out.url = t.url;
  out.title = TruncateTitle(t.title);
  out.custom_title = tabs::SanitizeTabName(t.custom_title);
  out.pinned = t.pinned;
  out.group = t.pinned ? 0 : t.group_id;
  if (IsSavableFavicon(t.favicon)) out.favicon = t.favicon;
  out.mirror_id = t.mirror_id;
  out.ghost = t.ghost;
  out.ghost_minutes = t.ghost ? std::max(0, t.ghost_minutes) : 0;
  out.ghost_last_used_ms = t.ghost ? t.ghost_last_used_ms : 0;
  out.muted = t.muted;
  out.keep_awake = t.keep_awake;
  // WS-001: pinned tabs are never in a split.
  if (t.split > 0 && !t.pinned) {
    out.split = t.split;
    out.split_ratio = std::clamp(t.split_ratio, 0, 1000);
    out.split_vertical = t.split_vertical;
  }
  out.space = t.space;
  out.last_used_ms = t.last_used_ms;
  return out;
}

// static
SavedWindow SessionModel::ToSaved(const Window& window) {
  SavedWindow out;
  for (const Tab& t : window.tabs) {
    if (!IsRestorableUrl(t.url)) continue;
    if (t.tab_id == window.active_tab_id) {
      out.active_index = static_cast<int>(out.tabs.size());
    }
    out.tabs.push_back(ToSavedTab(t));
  }
  for (const GroupState& g : window.groups) {
    out.groups.push_back(SavedGroup{g.id, g.title, g.color, g.collapsed, g.mirror_id});
  }
  NormalizeGroups(out);
  out.placement = window.placement;
  return out;
}

SessionData SessionModel::Snapshot() const {
  SessionData data;
  for (const Window& w : windows_) {
    SavedWindow saved = ToSaved(w);
    if (!saved.tabs.empty()) data.windows.push_back(std::move(saved));
  }
  return data;
}

void SessionModel::PushClosed(ClosedItem item) {
  item.id = next_closed_id_++;
  closed_.push_front(std::move(item));
  while (closed_.size() > kMaxClosedItems) closed_.pop_back();
  ++closed_version_;
}

void SessionModel::AppendLoadedClosed(const std::vector<ClosedItem>& items) {
  bool changed = false;
  for (const ClosedItem& loaded : items) {
    if (closed_.size() >= kMaxClosedItems) break;
    ClosedItem item = loaded;
    item.id = next_closed_id_++;
    closed_.push_back(std::move(item));
    changed = true;
  }
  if (changed) ++closed_version_;
}

std::optional<ClosedItem> SessionModel::TakeClosed(int64_t id) {
  auto it = std::find_if(closed_.begin(), closed_.end(),
                         [&](const ClosedItem& c) { return c.id == id; });
  if (it == closed_.end()) return std::nullopt;
  ClosedItem item = std::move(*it);
  closed_.erase(it);
  ++closed_version_;
  return item;
}

std::optional<ClosedItem> SessionModel::TakeLatestClosed() {
  if (closed_.empty()) return std::nullopt;
  return TakeClosed(closed_.front().id);
}

bool SessionModel::RemoveClosed(int64_t id) {
  std::optional<ClosedItem> item = TakeClosed(id);
  if (!item) return false;
  removed_.push_back(std::move(*item));
  while (removed_.size() > kMaxRemovedKept) removed_.pop_front();
  return true;
}

bool SessionModel::UndoRemoveClosed(int64_t id) {
  auto it = std::find_if(removed_.begin(), removed_.end(),
                         [&](const ClosedItem& c) { return c.id == id; });
  if (it == removed_.end()) return false;
  ClosedItem item = std::move(*it);
  removed_.erase(it);
  if (std::any_of(closed_.begin(), closed_.end(), [&](const ClosedItem& c) { return c.id == id; })) {
    return false;
  }
  // Newest first: before the first entry closed earlier than it.
  auto at = std::find_if(closed_.begin(), closed_.end(), [&](const ClosedItem& c) {
    return c.closed_at_ms < item.closed_at_ms;
  });
  if (at == closed_.end() && closed_.size() >= kMaxClosedItems) return false;  // Too old by now.
  closed_.insert(at, std::move(item));
  while (closed_.size() > kMaxClosedItems) closed_.pop_back();
  ++closed_version_;
  return true;
}

void SessionModel::ForgetClosedTabs(int window_id, const std::vector<std::string>& urls, int64_t now_ms) {
  for (const std::string& url : urls) {
    auto it = std::find_if(closed_.begin(), closed_.end(), [&](const ClosedItem& c) {
      return c.kind == ClosedKind::kTab && c.window_id == window_id && c.window.tabs.size() == 1 &&
             c.window.tabs.front().url == url;
    });
    if (it != closed_.end()) {
      closed_.erase(it);
      ++closed_version_;
    } else {
      forget_pending_.push_back({window_id, url, now_ms + kForgetPendingMs});
    }
  }
}

bool SessionModel::TakePendingForget(int window_id, const std::string& url, int64_t now_ms) {
  std::erase_if(forget_pending_, [now_ms](const PendingForget& p) { return p.until_ms < now_ms; });
  auto it = std::find_if(forget_pending_.begin(), forget_pending_.end(), [&](const PendingForget& p) {
    return p.window_id == window_id && p.url == url;
  });
  if (it == forget_pending_.end()) return false;
  forget_pending_.erase(it);
  return true;
}

// ---------------------------------------------------------------------------

int64_t SaveDebouncer::OnChange(int64_t now_ms) {
  dirty_ = true;
  if (pending_) return -1;
  pending_ = true;
  int64_t due = now_ms + quiet_ms_;
  if (saved_once_) due = std::max(due, last_save_ms_ + min_interval_ms_);
  return due - now_ms;
}

bool SaveDebouncer::OnTimer(int64_t now_ms) {
  pending_ = false;
  if (!dirty_) return false;
  MarkSaved(now_ms);
  return true;
}

void SaveDebouncer::MarkSaved(int64_t now_ms) {
  dirty_ = false;
  saved_once_ = true;
  last_save_ms_ = now_ms;
}

}  // namespace veyra::session
