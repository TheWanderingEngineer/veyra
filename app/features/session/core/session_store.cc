#include "app/features/session/core/session_store.h"

#include <algorithm>
#include <map>

#include "app/core/tabs/tab_strip_model.h"

namespace veyra::session {
namespace {

constexpr char kStartupModeKey[] = "startup_mode";

// Columns from |first|: url, title, pinned, group_id, custom_title[, favicon].
SavedTab ReadTab(const db::Statement& row, int first, bool with_favicon) {
  SavedTab tab;
  tab.url = row.ColumnText(first);
  tab.title = row.ColumnText(first + 1);
  tab.pinned = row.ColumnInt(first + 2) != 0;
  tab.group = std::max(0, row.ColumnInt(first + 3));
  // Defensive against edits: the same rules as a rename (TAB-014).
  tab.custom_title = tabs::SanitizeTabName(row.ColumnText(first + 4));
  if (with_favicon) {
    std::string favicon = row.ColumnText(first + 5);
    if (IsSavableFavicon(favicon)) tab.favicon = std::move(favicon);
  }
  return tab;
}

// Columns from |first|: x, y, width, height, show_state (schema v3),
// sidebar_hidden, system_fullscreen (schema v8).
SavedPlacement ReadPlacement(const db::Statement& row, int first) {
  SavedPlacement p;
  p.x = row.ColumnInt(first);
  p.y = row.ColumnInt(first + 1);
  p.width = row.ColumnInt(first + 2);
  p.height = row.ColumnInt(first + 3);
  p.state = row.ColumnInt(first + 4);
  p.sidebar_hidden = row.ColumnInt(first + 5) != 0;
  p.system_fullscreen = row.ColumnInt(first + 6) != 0;
  return SanitizePlacement(p);
}

// Columns from |first|: group_id, title, color, collapsed.
SavedGroup ReadGroup(const db::Statement& row, int first) {
  SavedGroup group;
  group.id = row.ColumnInt(first);
  group.title = row.ColumnText(first + 1);
  group.color = row.ColumnText(first + 2);
  group.collapsed = row.ColumnInt(first + 3) != 0;
  return group;
}

}  // namespace

// static
const std::vector<db::Migration>& SessionStore::Migrations() {
  static const std::vector<db::Migration> kMigrations = {
      {1,
       "CREATE TABLE runs ("
       "  id INTEGER PRIMARY KEY,"
       "  started_at INTEGER NOT NULL,"
       "  ended_at INTEGER,"
       "  clean_exit INTEGER NOT NULL DEFAULT 0);"
       "CREATE TABLE snapshots ("
       "  id INTEGER PRIMARY KEY,"
       "  run_id INTEGER NOT NULL REFERENCES runs(id) ON DELETE CASCADE,"
       "  saved_at INTEGER NOT NULL);"
       "CREATE INDEX snapshots_by_run ON snapshots(run_id);"
       "CREATE TABLE snapshot_windows ("
       "  snapshot_id INTEGER NOT NULL REFERENCES snapshots(id) ON DELETE CASCADE,"
       "  position INTEGER NOT NULL,"
       "  active_index INTEGER NOT NULL,"
       "  PRIMARY KEY (snapshot_id, position));"
       "CREATE TABLE snapshot_tabs ("
       "  snapshot_id INTEGER NOT NULL REFERENCES snapshots(id) ON DELETE CASCADE,"
       "  window_position INTEGER NOT NULL,"
       "  position INTEGER NOT NULL,"
       "  url TEXT NOT NULL,"
       "  title TEXT NOT NULL,"
       "  PRIMARY KEY (snapshot_id, window_position, position));"
       "CREATE TABLE closed_items ("
       "  position INTEGER PRIMARY KEY,"  // 0 = newest
       "  kind INTEGER NOT NULL,"         // 0 tab, 1 window
       "  closed_at INTEGER NOT NULL,"
       "  window_id INTEGER NOT NULL,"
       "  tab_index INTEGER NOT NULL,"
       "  active_index INTEGER NOT NULL);"
       "CREATE TABLE closed_tabs ("
       "  item_position INTEGER NOT NULL"
       "    REFERENCES closed_items(position) ON DELETE CASCADE,"
       "  position INTEGER NOT NULL,"
       "  url TEXT NOT NULL,"
       "  title TEXT NOT NULL,"
       "  PRIMARY KEY (item_position, position));"
       "CREATE TABLE settings ("
       "  key TEXT PRIMARY KEY,"
       "  value TEXT NOT NULL);"
       "CREATE TABLE startup_pages ("
       "  position INTEGER PRIMARY KEY,"
       "  url TEXT NOT NULL);"},
      // Pinned tabs (PIN-002), tab groups (GRP-001) and placeholder favicons
      // for lazy restore (MEM-006). Existing rows: unpinned, no group.
      {2,
       "ALTER TABLE snapshot_tabs ADD COLUMN pinned INTEGER NOT NULL DEFAULT 0;"
       "ALTER TABLE snapshot_tabs ADD COLUMN group_id INTEGER NOT NULL DEFAULT 0;"
       "ALTER TABLE snapshot_tabs ADD COLUMN favicon TEXT NOT NULL DEFAULT '';"
       "CREATE TABLE snapshot_groups ("
       "  snapshot_id INTEGER NOT NULL REFERENCES snapshots(id) ON DELETE CASCADE,"
       "  window_position INTEGER NOT NULL,"
       "  group_id INTEGER NOT NULL,"
       "  title TEXT NOT NULL,"
       "  color TEXT NOT NULL,"
       "  collapsed INTEGER NOT NULL,"
       "  PRIMARY KEY (snapshot_id, window_position, group_id));"
       "ALTER TABLE closed_tabs ADD COLUMN pinned INTEGER NOT NULL DEFAULT 0;"
       "ALTER TABLE closed_tabs ADD COLUMN group_id INTEGER NOT NULL DEFAULT 0;"
       "CREATE TABLE closed_groups ("
       "  item_position INTEGER NOT NULL"
       "    REFERENCES closed_items(position) ON DELETE CASCADE,"
       "  group_id INTEGER NOT NULL,"
       "  title TEXT NOT NULL,"
       "  color TEXT NOT NULL,"
       "  collapsed INTEGER NOT NULL,"
       "  PRIMARY KEY (item_position, group_id));"},
      // Window placement (WIN-004): normal bounds in screen DIP and show
      // state (0 normal, 1 maximized, 2 full screen). Existing rows: 0 x 0,
      // i.e. unknown (such windows open like new ones).
      {3,
       "ALTER TABLE snapshot_windows ADD COLUMN x INTEGER NOT NULL DEFAULT 0;"
       "ALTER TABLE snapshot_windows ADD COLUMN y INTEGER NOT NULL DEFAULT 0;"
       "ALTER TABLE snapshot_windows ADD COLUMN width INTEGER NOT NULL DEFAULT 0;"
       "ALTER TABLE snapshot_windows ADD COLUMN height INTEGER NOT NULL DEFAULT 0;"
       "ALTER TABLE snapshot_windows ADD COLUMN show_state INTEGER NOT NULL DEFAULT 0;"
       "ALTER TABLE closed_items ADD COLUMN x INTEGER NOT NULL DEFAULT 0;"
       "ALTER TABLE closed_items ADD COLUMN y INTEGER NOT NULL DEFAULT 0;"
       "ALTER TABLE closed_items ADD COLUMN width INTEGER NOT NULL DEFAULT 0;"
       "ALTER TABLE closed_items ADD COLUMN height INTEGER NOT NULL DEFAULT 0;"
       "ALTER TABLE closed_items ADD COLUMN show_state INTEGER NOT NULL DEFAULT 0;"},
      // Crash-loop protection (SES-007): when a run got past startup.
      // Existing rows: NULL (unknown; a crashed old run counts as a startup
      // crash only if nothing newer settled).
      {4, "ALTER TABLE runs ADD COLUMN settled_at INTEGER;"},
      // Tab names (TAB-014): the name the user gave a tab ('' = not renamed;
      // existing rows keep their page titles).
      {5,
       "ALTER TABLE snapshot_tabs ADD COLUMN custom_title TEXT NOT NULL DEFAULT '';"
       "ALTER TABLE closed_tabs ADD COLUMN custom_title TEXT NOT NULL DEFAULT '';"},
      // Mirrored tab groups (app/features/sharedgroups): the IDs of a
      // mirrored group and its tabs in the sync account, '' = not mirrored.
      // Snapshot only (recently closed items reopen as normal groups).
      {6,
       "ALTER TABLE snapshot_tabs ADD COLUMN mirror_id TEXT NOT NULL DEFAULT '';"
       "ALTER TABLE snapshot_groups ADD COLUMN mirror_id TEXT NOT NULL DEFAULT '';"},
      // Ghost tabs (TAB-017): 1 = a ghost tab, its own duration in minutes
      // (0: the profile's setting) and when it was last used (wall ms).
      // Snapshot only (ghost tabs are never recently closed).
      {7,
       "ALTER TABLE snapshot_tabs ADD COLUMN ghost INTEGER NOT NULL DEFAULT 0;"
       "ALTER TABLE snapshot_tabs ADD COLUMN ghost_minutes INTEGER NOT NULL DEFAULT 0;"
       "ALTER TABLE snapshot_tabs ADD COLUMN ghost_last_used INTEGER NOT NULL DEFAULT 0;"},
      // SES-001 "same everything" (0.2.10): muted tabs (TAB-005) and, per
      // window, a sidebar hidden with Ctrl/Cmd+Shift+E and the system's full
      // screen (macOS green button: the sidebar stays). Existing rows: not
      // muted, sidebar shown, Veyra's own full screen.
      {8,
       "ALTER TABLE snapshot_tabs ADD COLUMN muted INTEGER NOT NULL DEFAULT 0;"
       "ALTER TABLE closed_tabs ADD COLUMN muted INTEGER NOT NULL DEFAULT 0;"
       "ALTER TABLE snapshot_windows ADD COLUMN sidebar_hidden INTEGER NOT NULL DEFAULT 0;"
       "ALTER TABLE snapshot_windows ADD COLUMN system_fullscreen INTEGER NOT NULL DEFAULT 0;"
       "ALTER TABLE closed_items ADD COLUMN sidebar_hidden INTEGER NOT NULL DEFAULT 0;"
       "ALTER TABLE closed_items ADD COLUMN system_fullscreen INTEGER NOT NULL DEFAULT 0;"},
      // SES-001 (0.3.1): tabs come back by default. Profiles that stored "newtab" (the old default, which the
      // Settings page saved along with any startup edit, so it rarely was a real choice) move to "restore" once.
      // "pages" stays; a later choice of "newtab" in Settings is kept (this runs only once per profile).
      {9, "UPDATE settings SET value = 'restore' WHERE key = 'startup_mode' AND value = 'newtab';"},
      // SES-012 (0.3.2): tabs are only ever removed by the user. 1 = the run wrote its session at least once
      // (Save, also an empty one: the user closed every tab); a run that crashed or was killed before its first
      // write never replaces the session before it as the one to restore. Existing rows count as written.
      {10, "ALTER TABLE runs ADD COLUMN wrote INTEGER NOT NULL DEFAULT 1;"},
      // MEM-009 (0.3.2): "Never sleep this tab" (1). Snapshot only.
      {11, "ALTER TABLE snapshot_tabs ADD COLUMN keep_awake INTEGER NOT NULL DEFAULT 0;"},
      // WS-002 Spaces (0.4.0): the space a tab is in ('' = the profile's first space: rows from before spaces) and
      // when it was last used (wall ms, 0 = unknown: counts as used at restore; TAB-013 cleanup). Recently closed
      // tabs keep their space (they reopen there).
      {12,
       "ALTER TABLE snapshot_tabs ADD COLUMN space_id TEXT NOT NULL DEFAULT '';"
       "ALTER TABLE snapshot_tabs ADD COLUMN last_used INTEGER NOT NULL DEFAULT 0;"
       "ALTER TABLE closed_tabs ADD COLUMN space_id TEXT NOT NULL DEFAULT '';"},
      // WS-001 (0.4.0): split view pairs, per tab: the pair's window-local number (0: none), the first pane's
      // share in permille, top / bottom (1). Snapshot only. Its own step (the Spaces step is v12).
      {13,
       "ALTER TABLE snapshot_tabs ADD COLUMN split INTEGER NOT NULL DEFAULT 0;"
       "ALTER TABLE snapshot_tabs ADD COLUMN split_ratio INTEGER NOT NULL DEFAULT 500;"
       "ALTER TABLE snapshot_tabs ADD COLUMN split_vertical INTEGER NOT NULL DEFAULT 0;"},
  };
  return kMigrations;
}

bool SessionStore::Exec(std::string_view sql) {
  auto stmt = db_.Prepare(sql);
  return stmt && stmt->Run();
}

int64_t SessionStore::BeginRun(int64_t now_ms, PreviousRun* previous) {
  if (previous) *previous = PreviousRun{};
  if (previous) {
    auto last = db_.Prepare(
        "SELECT id, clean_exit, started_at FROM runs ORDER BY id DESC LIMIT 1;");
    if (last && last->Step()) {
      previous->run_id = last->ColumnInt64(0);
      previous->crashed = last->ColumnInt(1) == 0;
      previous->started_at_ms = last->ColumnInt64(2);
    }
    // SES-007: the newest runs that ended without a clean exit before they
    // settled, in a row.
    auto runs = db_.Prepare(
        "SELECT clean_exit, settled_at IS NOT NULL FROM runs ORDER BY id DESC LIMIT ?;");
    if (runs && runs->Bind(1, kMaxRunsKept).ok()) {
      while (runs->Step()) {
        if (runs->ColumnInt(0) != 0 || runs->ColumnInt(1) != 0) break;
        ++previous->startup_crashes;
      }
    }
  }
  auto insert =
      db_.Prepare("INSERT INTO runs(started_at, clean_exit, wrote) VALUES (?, 0, 0);");
  if (!insert || !insert->Bind(1, now_ms).Run()) return 0;
  return db_.LastInsertRowId();
}

bool SessionStore::MarkSettled(int64_t run_id, int64_t now_ms) {
  auto stmt = db_.Prepare(
      "UPDATE runs SET settled_at = ? WHERE id = ? AND settled_at IS NULL;");
  return stmt && stmt->Bind(1, now_ms).Bind(2, run_id).Run();
}

bool SessionStore::MarkCleanExit(int64_t run_id, int64_t now_ms) {
  auto stmt =
      db_.Prepare("UPDATE runs SET clean_exit = 1, ended_at = ? WHERE id = ?;");
  return stmt && stmt->Bind(1, now_ms).Bind(2, run_id).Run() &&
         db_.Changes() == 1;
}

bool SessionStore::InsertSnapshot(int64_t run_id, const SessionData& session,
                                  int64_t now_ms) {
  auto snap = db_.Prepare("INSERT INTO snapshots(run_id, saved_at) VALUES (?, ?);");
  if (!snap || !snap->Bind(1, run_id).Bind(2, now_ms).Run()) return false;
  const int64_t snapshot_id = db_.LastInsertRowId();
  auto win = db_.Prepare(
      "INSERT INTO snapshot_windows(snapshot_id, position, active_index, x, y, "
      "width, height, show_state, sidebar_hidden, system_fullscreen) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?);");
  auto tab = db_.Prepare(
      "INSERT INTO snapshot_tabs(snapshot_id, window_position, position, url, "
      "title, pinned, group_id, favicon, custom_title, mirror_id, ghost, "
      "ghost_minutes, ghost_last_used, muted, keep_awake, space_id, last_used) "
      "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?);");
  auto group = db_.Prepare(
      "INSERT INTO snapshot_groups(snapshot_id, window_position, group_id, "
      "title, color, collapsed, mirror_id) VALUES (?, ?, ?, ?, ?, ?, ?);");
  if (!win || !tab || !group) return false;
  for (size_t w = 0; w < session.windows.size(); ++w) {
    const SavedWindow& window = session.windows[w];
    const SavedPlacement p = SanitizePlacement(window.placement);
    win->Reset();
    if (!win->Bind(1, snapshot_id)
             .Bind(2, static_cast<int>(w))
             .Bind(3, window.active_index)
             .Bind(4, p.x)
             .Bind(5, p.y)
             .Bind(6, p.width)
             .Bind(7, p.height)
             .Bind(8, p.state)
             .Bind(9, p.sidebar_hidden ? 1 : 0)
             .Bind(10, p.system_fullscreen ? 1 : 0)
             .Run()) {
      return false;
    }
    for (size_t t = 0; t < window.tabs.size(); ++t) {
      tab->Reset();
      if (!tab->Bind(1, snapshot_id)
               .Bind(2, static_cast<int>(w))
               .Bind(3, static_cast<int>(t))
               .Bind(4, window.tabs[t].url)
               .Bind(5, window.tabs[t].title)
               .Bind(6, window.tabs[t].pinned ? 1 : 0)
               .Bind(7, window.tabs[t].group)
               .Bind(8, window.tabs[t].favicon)
               .Bind(9, window.tabs[t].custom_title)
               .Bind(10, window.tabs[t].mirror_id)
               .Bind(11, window.tabs[t].ghost ? 1 : 0)
               .Bind(12, window.tabs[t].ghost_minutes)
               .Bind(13, window.tabs[t].ghost_last_used_ms)
               .Bind(14, window.tabs[t].muted ? 1 : 0)
               .Bind(15, window.tabs[t].keep_awake ? 1 : 0)
               .Bind(16, window.tabs[t].space)
               .Bind(17, window.tabs[t].last_used_ms)
               .Run()) {
        return false;
      }
    }
    for (const SavedGroup& g : window.groups) {
      group->Reset();
      if (!group->Bind(1, snapshot_id)
               .Bind(2, static_cast<int>(w))
               .Bind(3, g.id)
               .Bind(4, g.title)
               .Bind(5, g.color)
               .Bind(6, g.collapsed ? 1 : 0)
               .Bind(7, g.mirror_id)
               .Run()) {
        return false;
      }
    }
  }
  // WS-001 (schema v13): the tabs that are in a split view pair (few rows).
  std::unique_ptr<db::Statement> split;
  for (size_t w = 0; w < session.windows.size(); ++w) {
    for (size_t t = 0; t < session.windows[w].tabs.size(); ++t) {
      const SavedTab& st = session.windows[w].tabs[t];
      if (st.split <= 0) continue;
      if (!split) {
        split = db_.Prepare(
            "UPDATE snapshot_tabs SET split = ?, split_ratio = ?, split_vertical = ? "
            "WHERE snapshot_id = ? AND window_position = ? AND position = ?;");
        if (!split) return true;  // Pairs are extra: the tabs are saved either way.
      }
      split->Reset();
      if (!split->Bind(1, st.split)
               .Bind(2, std::clamp(st.split_ratio, 0, 1000))
               .Bind(3, st.split_vertical ? 1 : 0)
               .Bind(4, snapshot_id)
               .Bind(5, static_cast<int>(w))
               .Bind(6, static_cast<int>(t))
               .Run()) {
        return false;
      }
    }
  }
  return true;
}

bool SessionStore::ReplaceClosed(const std::vector<ClosedItem>& closed) {
  if (!Exec("DELETE FROM closed_items;")) return false;
  auto item = db_.Prepare(
      "INSERT INTO closed_items(position, kind, closed_at, window_id, "
      "tab_index, active_index, x, y, width, height, show_state, sidebar_hidden, "
      "system_fullscreen) "
      "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?);");
  auto tab = db_.Prepare(
      "INSERT INTO closed_tabs(item_position, position, url, title, pinned, "
      "group_id, custom_title, muted, space_id) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?);");
  auto group = db_.Prepare(
      "INSERT INTO closed_groups(item_position, group_id, title, color, "
      "collapsed) VALUES (?, ?, ?, ?, ?);");
  if (!item || !tab || !group) return false;
  const size_t count = std::min(closed.size(), kMaxClosedItems);
  for (size_t i = 0; i < count; ++i) {
    const ClosedItem& c = closed[i];
    const SavedPlacement p = SanitizePlacement(c.window.placement);
    item->Reset();
    if (!item->Bind(1, static_cast<int>(i))
             .Bind(2, static_cast<int>(c.kind))
             .Bind(3, c.closed_at_ms)
             .Bind(4, c.window_id)
             .Bind(5, c.index)
             .Bind(6, c.window.active_index)
             .Bind(7, p.x)
             .Bind(8, p.y)
             .Bind(9, p.width)
             .Bind(10, p.height)
             .Bind(11, p.state)
             .Bind(12, p.sidebar_hidden ? 1 : 0)
             .Bind(13, p.system_fullscreen ? 1 : 0)
             .Run()) {
      return false;
    }
    for (size_t t = 0; t < c.window.tabs.size(); ++t) {
      tab->Reset();
      if (!tab->Bind(1, static_cast<int>(i))
               .Bind(2, static_cast<int>(t))
               .Bind(3, c.window.tabs[t].url)
               .Bind(4, c.window.tabs[t].title)
               .Bind(5, c.window.tabs[t].pinned ? 1 : 0)
               .Bind(6, c.window.tabs[t].group)
               .Bind(7, c.window.tabs[t].custom_title)
               .Bind(8, c.window.tabs[t].muted ? 1 : 0)
               .Bind(9, c.window.tabs[t].space)
               .Run()) {
        return false;
      }
    }
    for (const SavedGroup& g : c.window.groups) {
      group->Reset();
      if (!group->Bind(1, static_cast<int>(i))
               .Bind(2, g.id)
               .Bind(3, g.title)
               .Bind(4, g.color)
               .Bind(5, g.collapsed ? 1 : 0)
               .Run()) {
        return false;
      }
    }
  }
  return true;
}

bool SessionStore::Save(int64_t run_id, const SessionData& session,
                        const std::vector<ClosedItem>& closed, int64_t now_ms) {
  if (run_id <= 0) return false;
  db::Transaction tx(db_);
  if (!tx.active()) return false;
  auto drop = db_.Prepare("DELETE FROM snapshots WHERE run_id = ?;");
  if (!drop || !drop->Bind(1, run_id).Run()) return false;
  auto wrote = db_.Prepare("UPDATE runs SET wrote = 1 WHERE id = ? AND wrote = 0;");
  if (!wrote || !wrote->Bind(1, run_id).Run()) return false;
  if (HasMeaningfulTab(session) && !InsertSnapshot(run_id, session, now_ms)) {
    return false;
  }
  auto prune = db_.Prepare(
      "DELETE FROM snapshots WHERE id NOT IN ("
      "  SELECT id FROM snapshots ORDER BY id DESC LIMIT ?);");
  if (!prune || !prune->Bind(1, kMaxSnapshots).Run()) return false;
  auto prune_runs = db_.Prepare(
      "DELETE FROM runs WHERE id NOT IN (SELECT run_id FROM snapshots) "
      "AND id NOT IN (SELECT id FROM runs ORDER BY id DESC LIMIT ?);");
  if (!prune_runs || !prune_runs->Bind(1, kMaxRunsKept).Run()) return false;
  if (!ReplaceClosed(closed)) return false;
  return tx.Commit();
}

std::optional<StoredSession> SessionStore::LoadLatestSnapshot(
    int64_t exclude_run_id) {
  auto snap = db_.Prepare(
      "SELECT id, run_id, saved_at FROM snapshots WHERE run_id <> ? "
      "ORDER BY id DESC LIMIT 1;");
  if (!snap || !snap->Bind(1, exclude_run_id).Step()) return std::nullopt;
  const int64_t snapshot_id = snap->ColumnInt64(0);
  StoredSession out;
  out.run_id = snap->ColumnInt64(1);
  out.saved_at_ms = snap->ColumnInt64(2);

  auto wins = db_.Prepare(
      "SELECT position, active_index, x, y, width, height, show_state, "
      "sidebar_hidden, system_fullscreen "
      "FROM snapshot_windows WHERE snapshot_id = ? ORDER BY position;");
  if (!wins) return std::nullopt;
  wins->Bind(1, snapshot_id);
  std::map<int, size_t> by_position;
  while (wins->Step()) {
    by_position[wins->ColumnInt(0)] = out.data.windows.size();
    SavedWindow w;
    w.active_index = wins->ColumnInt(1);
    w.placement = ReadPlacement(*wins, 2);
    out.data.windows.push_back(std::move(w));
  }
  auto tabs = db_.Prepare(
      "SELECT window_position, url, title, pinned, group_id, custom_title, "
      "favicon, mirror_id, ghost, ghost_minutes, ghost_last_used, muted, keep_awake, space_id, last_used "
      "FROM snapshot_tabs "
      "WHERE snapshot_id = ? "
      "ORDER BY window_position, position;");
  if (!tabs) return std::nullopt;
  tabs->Bind(1, snapshot_id);
  while (tabs->Step()) {
    auto it = by_position.find(tabs->ColumnInt(0));
    if (it == by_position.end()) continue;
    SavedTab tab = ReadTab(*tabs, 1, true);
    tab.mirror_id = tabs->ColumnText(7);
    tab.ghost = tabs->ColumnInt(8) != 0;
    tab.ghost_minutes = tab.ghost ? std::max(0, tabs->ColumnInt(9)) : 0;
    tab.ghost_last_used_ms = tab.ghost ? tabs->ColumnInt64(10) : 0;
    tab.muted = tabs->ColumnInt(11) != 0;
    tab.keep_awake = tabs->ColumnInt(12) != 0;  // MEM-009 (v11).
    tab.space = SanitizeSpaceRef(tabs->ColumnText(13));  // WS-002 (v12).
    tab.last_used_ms = std::max<int64_t>(0, tabs->ColumnInt64(14));
    out.data.windows[it->second].tabs.push_back(std::move(tab));
  }
  auto groups = db_.Prepare(
      "SELECT window_position, group_id, title, color, collapsed, mirror_id "
      "FROM snapshot_groups WHERE snapshot_id = ? "
      "ORDER BY window_position, group_id;");
  if (!groups) return std::nullopt;
  groups->Bind(1, snapshot_id);
  while (groups->Step()) {
    auto it = by_position.find(groups->ColumnInt(0));
    if (it == by_position.end()) continue;
    SavedGroup group = ReadGroup(*groups, 1);
    group.mirror_id = groups->ColumnText(5);
    out.data.windows[it->second].groups.push_back(std::move(group));
  }
  // WS-001 (schema v13): split view pairs (tabs are stored at positions 0..n-1).
  if (auto split = db_.Prepare(
          "SELECT window_position, position, split, split_ratio, split_vertical FROM snapshot_tabs "
          "WHERE snapshot_id = ? AND split > 0;")) {
    split->Bind(1, snapshot_id);
    while (split->Step()) {
      auto it = by_position.find(split->ColumnInt(0));
      if (it == by_position.end()) continue;
      std::vector<SavedTab>& tabs_of = out.data.windows[it->second].tabs;
      const int at = split->ColumnInt(1);
      if (at < 0 || at >= static_cast<int>(tabs_of.size())) continue;
      tabs_of[static_cast<size_t>(at)].split = split->ColumnInt(2);
      tabs_of[static_cast<size_t>(at)].split_ratio = std::clamp(split->ColumnInt(3), 0, 1000);
      tabs_of[static_cast<size_t>(at)].split_vertical = split->ColumnInt(4) != 0;
    }
  }
  // Drop empty windows, clamp active indices and drop dangling group
  // references (defensive against edits).
  std::erase_if(out.data.windows,
                [](const SavedWindow& w) { return w.tabs.empty(); });
  for (SavedWindow& w : out.data.windows) {
    w.active_index =
        std::clamp(w.active_index, 0, static_cast<int>(w.tabs.size()) - 1);
    NormalizeGroups(w);
  }
  if (out.data.windows.empty()) return std::nullopt;
  return out;
}

bool SessionStore::IsRestoreSource(int64_t snapshot_run_id, int64_t current_run_id) {
  // A later run that wrote anything (its own snapshot, or an empty session because the user closed every tab)
  // replaced it. Runs that crashed or were killed before their first write did not (SES-012).
  auto stmt = db_.Prepare("SELECT COUNT(*) FROM runs WHERE id > ? AND id <> ? AND wrote <> 0;");
  return stmt && stmt->Bind(1, snapshot_run_id).Bind(2, current_run_id).Step() && stmt->ColumnInt(0) == 0;
}

int SessionStore::SnapshotCount() {
  auto stmt = db_.Prepare("SELECT COUNT(*) FROM snapshots;");
  return stmt && stmt->Step() ? stmt->ColumnInt(0) : -1;
}

std::vector<ClosedItem> SessionStore::LoadClosed() {
  std::vector<ClosedItem> out;
  auto items = db_.Prepare(
      "SELECT position, kind, closed_at, window_id, tab_index, active_index, "
      "x, y, width, height, show_state, sidebar_hidden, system_fullscreen "
      "FROM closed_items ORDER BY position LIMIT ?;");
  if (!items) return out;
  items->Bind(1, static_cast<int>(kMaxClosedItems));
  std::map<int, size_t> by_position;
  while (items->Step()) {
    const int kind = items->ColumnInt(1);
    if (kind != 0 && kind != 1) continue;
    ClosedItem c;
    c.kind = static_cast<ClosedKind>(kind);
    c.closed_at_ms = items->ColumnInt64(2);
    c.window_id = items->ColumnInt(3);
    c.index = items->ColumnInt(4);
    c.window.active_index = items->ColumnInt(5);
    c.window.placement = ReadPlacement(*items, 6);
    by_position[items->ColumnInt(0)] = out.size();
    out.push_back(std::move(c));
  }
  auto tabs = db_.Prepare(
      "SELECT item_position, url, title, pinned, group_id, custom_title, muted, space_id "
      "FROM closed_tabs ORDER BY item_position, position;");
  if (!tabs) return {};
  while (tabs->Step()) {
    auto it = by_position.find(tabs->ColumnInt(0));
    if (it == by_position.end()) continue;
    SavedTab tab = ReadTab(*tabs, 1, false);
    tab.muted = tabs->ColumnInt(6) != 0;
    tab.space = SanitizeSpaceRef(tabs->ColumnText(7));  // WS-002 (v12).
    out[it->second].window.tabs.push_back(std::move(tab));
  }
  auto groups = db_.Prepare(
      "SELECT item_position, group_id, title, color, collapsed "
      "FROM closed_groups ORDER BY item_position, group_id;");
  if (!groups) return {};
  while (groups->Step()) {
    auto it = by_position.find(groups->ColumnInt(0));
    if (it == by_position.end()) continue;
    out[it->second].window.groups.push_back(ReadGroup(*groups, 1));
  }
  std::erase_if(out, [](const ClosedItem& c) {
    return c.window.tabs.empty() ||
           (c.kind == ClosedKind::kTab && c.window.tabs.size() != 1);
  });
  for (ClosedItem& c : out) {
    c.window.active_index = std::clamp(
        c.window.active_index, 0, static_cast<int>(c.window.tabs.size()) - 1);
    NormalizeGroups(c.window);
  }
  return out;
}

StartupSettings SessionStore::LoadStartup() {
  // Nothing stored: the profile never chose a mode, so it gets the default
  // (kRestore since 0.2.10; profiles that never chose move to it too).
  StartupSettings out;
  auto mode = db_.Prepare("SELECT value FROM settings WHERE key = ?;");
  if (mode && mode->Bind(1, kStartupModeKey).Step()) {
    out.mode = ParseStartupMode(mode->ColumnText(0)).value_or(out.mode);
  }
  auto pages = db_.Prepare("SELECT url FROM startup_pages ORDER BY position;");
  while (pages && pages->Step()) {
    std::string url = pages->ColumnText(0);
    if (IsValidStartupPage(url) && out.pages.size() < kMaxStartupPages) {
      out.pages.push_back(std::move(url));
    }
  }
  return out;
}

bool SessionStore::SaveStartup(const StartupSettings& settings) {
  db::Transaction tx(db_);
  if (!tx.active()) return false;
  auto mode = db_.Prepare(
      "INSERT INTO settings(key, value) VALUES (?, ?) "
      "ON CONFLICT(key) DO UPDATE SET value = excluded.value;");
  if (!mode ||
      !mode->Bind(1, kStartupModeKey).Bind(2, StartupModeName(settings.mode)).Run()) {
    return false;
  }
  if (!Exec("DELETE FROM startup_pages;")) return false;
  auto page = db_.Prepare("INSERT INTO startup_pages(position, url) VALUES (?, ?);");
  if (!page) return false;
  int position = 0;
  for (const std::string& url : settings.pages) {
    if (!IsValidStartupPage(url) || position >= static_cast<int>(kMaxStartupPages)) {
      continue;
    }
    page->Reset();
    if (!page->Bind(1, position++).Bind(2, url).Run()) return false;
  }
  return tx.Commit();
}

}  // namespace veyra::session
