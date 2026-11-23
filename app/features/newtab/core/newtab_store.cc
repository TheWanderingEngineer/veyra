#include "app/features/newtab/core/newtab_store.h"

#include <algorithm>
#include <chrono>
#include <map>

#include "app/features/newtab/core/shortcut_url.h"
#include "app/features/newtab/core/wallpaper.h"

namespace veyra::newtab {
namespace {

int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

// Rewrites positions 0..n-1 in the order of |ids|. Caller holds a transaction.
bool WritePositions(db::Database& db, const std::vector<int64_t>& ids) {
  auto stmt = db.Prepare("UPDATE shortcuts SET position = ? WHERE id = ?;");
  if (!stmt) return false;
  for (size_t i = 0; i < ids.size(); ++i) {
    stmt->Reset();
    if (!stmt->Bind(1, static_cast<int64_t>(i)).Bind(2, ids[i]).Run()) return false;
  }
  return true;
}

std::vector<int64_t> OrderedIds(db::Database& db, bool* ok) {
  std::vector<int64_t> ids;
  auto stmt = db.Prepare("SELECT id FROM shortcuts ORDER BY position, id;");
  if (!stmt) {
    *ok = false;
    return ids;
  }
  while (stmt->Step()) ids.push_back(stmt->ColumnInt64(0));
  *ok = stmt->ok();
  return ids;
}

std::optional<Shortcut> FindShortcut(db::Database& db, int64_t id) {
  auto stmt = db.Prepare(
      "SELECT id, title, url, position FROM shortcuts WHERE id = ?;");
  if (!stmt || !stmt->Bind(1, id).Step()) return std::nullopt;
  return Shortcut{stmt->ColumnInt64(0), stmt->ColumnText(1), stmt->ColumnText(2),
                  stmt->ColumnInt(3)};
}

// Id of the shortcut with |url|, 0 if none, -1 on error.
int64_t IdForUrl(db::Database& db, const std::string& url) {
  auto stmt = db.Prepare("SELECT id FROM shortcuts WHERE url = ?;");
  if (!stmt) return -1;
  if (stmt->Bind(1, url).Step()) return stmt->ColumnInt64(0);
  return stmt->ok() ? 0 : -1;
}

}  // namespace

const std::vector<db::Migration>& Migrations() {
  static const std::vector<db::Migration> migrations = {
      {1,
       "CREATE TABLE config ("
       "  key TEXT PRIMARY KEY NOT NULL,"
       "  value TEXT NOT NULL"
       ") WITHOUT ROWID;"
       "CREATE TABLE shortcuts ("
       "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
       "  title TEXT NOT NULL,"
       "  url TEXT NOT NULL UNIQUE,"
       "  position INTEGER NOT NULL,"
       "  created_at INTEGER NOT NULL"
       ");"
       "CREATE INDEX shortcuts_position ON shortcuts(position);"},
      {2,
       "CREATE TABLE wallpaper ("
       "  id INTEGER PRIMARY KEY CHECK (id = 1),"
       "  mime TEXT NOT NULL,"
       "  data TEXT NOT NULL,"
       "  updated_at INTEGER NOT NULL"
       ");"},
  };
  return migrations;
}

Config LoadConfig(db::Database& db) {
  std::map<std::string, ConfigValue> stored;
  if (auto stmt = db.Prepare("SELECT key, value FROM config;")) {
    while (stmt->Step()) {
      std::string key = stmt->ColumnText(0);
      if (auto v = DecodeConfigValue(key, stmt->ColumnText(1))) {
        stored.emplace(std::move(key), std::move(*v));
      }
    }
  }
  return MergeStored(stored);
}

bool SaveConfig(db::Database& db, const ConfigPatch& patch) {
  db::Transaction tx(db);
  if (!tx.active()) return false;
  auto stmt = db.Prepare(
      "INSERT INTO config(key, value) VALUES (?, ?) "
      "ON CONFLICT(key) DO UPDATE SET value = excluded.value;");
  if (!stmt) return false;
  for (const auto& [key, value] : patch) {
    if (!FindConfigKey(key)) return false;
    stmt->Reset();
    if (!stmt->Bind(1, key).Bind(2, EncodeConfigValue(value)).Run()) return false;
  }
  return tx.Commit();
}

std::optional<Wallpaper> LoadWallpaper(db::Database& db) {
  auto stmt = db.Prepare("SELECT mime, data FROM wallpaper WHERE id = 1;");
  if (!stmt || !stmt->Step()) return std::nullopt;
  Wallpaper w{stmt->ColumnText(0), stmt->ColumnText(1)};
  if (!IsValidWallpaper(w.mime, w.base64)) return std::nullopt;
  return w;
}

bool SaveWallpaper(db::Database& db, std::string_view mime, std::string_view base64) {
  if (!IsValidWallpaper(mime, base64)) return false;
  auto stmt = db.Prepare(
      "INSERT INTO wallpaper(id, mime, data, updated_at) VALUES (1, ?, ?, ?) "
      "ON CONFLICT(id) DO UPDATE SET mime = excluded.mime, data = excluded.data, "
      "updated_at = excluded.updated_at;");
  return stmt && stmt->Bind(1, mime).Bind(2, base64).Bind(3, NowMs()).Run();
}

bool ClearWallpaper(db::Database& db) {
  auto stmt = db.Prepare("DELETE FROM wallpaper;");
  return stmt && stmt->Run();
}

std::vector<Shortcut> ListShortcuts(db::Database& db) {
  std::vector<Shortcut> out;
  auto stmt = db.Prepare(
      "SELECT id, title, url, position FROM shortcuts ORDER BY position, id;");
  if (!stmt) return out;
  while (stmt->Step()) {
    out.push_back({stmt->ColumnInt64(0), stmt->ColumnText(1), stmt->ColumnText(2),
                   stmt->ColumnInt(3)});
  }
  return out;
}

ShortcutResult AddShortcut(db::Database& db, std::string_view title,
                           std::string_view url, std::optional<int64_t> index) {
  const std::string clean_url = NormalizeShortcutUrl(url);
  if (clean_url.empty()) return {StoreError::kInvalid};
  const std::string clean_title = CleanShortcutTitle(title);

  db::Transaction tx(db);
  if (!tx.active()) return {StoreError::kStorage};
  bool ok = true;
  std::vector<int64_t> ids = OrderedIds(db, &ok);
  if (!ok) return {StoreError::kStorage};
  if (ids.size() >= kMaxShortcuts) return {StoreError::kFull};
  const int64_t existing = IdForUrl(db, clean_url);
  if (existing < 0) return {StoreError::kStorage};
  if (existing > 0) return {StoreError::kDuplicate};

  auto insert = db.Prepare(
      "INSERT INTO shortcuts(title, url, position, created_at) VALUES (?, ?, ?, ?);");
  if (!insert ||
      !insert->Bind(1, clean_title)
           .Bind(2, clean_url)
           .Bind(3, static_cast<int64_t>(ids.size()))
           .Bind(4, NowMs())
           .Run()) {
    return {StoreError::kStorage};
  }
  const int64_t id = db.LastInsertRowId();
  const auto at = static_cast<size_t>(
      std::clamp<int64_t>(index.value_or(static_cast<int64_t>(ids.size())), 0,
                          static_cast<int64_t>(ids.size())));
  ids.insert(ids.begin() + static_cast<std::ptrdiff_t>(at), id);
  if (!WritePositions(db, ids) || !tx.Commit()) return {StoreError::kStorage};
  return {StoreError::kNone,
          Shortcut{id, clean_title, clean_url, static_cast<int>(at)}};
}

ShortcutResult UpdateShortcut(db::Database& db, int64_t id,
                              std::optional<std::string_view> title,
                              std::optional<std::string_view> url) {
  std::optional<Shortcut> current = FindShortcut(db, id);
  if (!current) return {StoreError::kNotFound};
  Shortcut next = *current;
  if (url) {
    next.url = NormalizeShortcutUrl(*url);
    if (next.url.empty()) return {StoreError::kInvalid};
    const int64_t existing = IdForUrl(db, next.url);
    if (existing < 0) return {StoreError::kStorage};
    if (existing > 0 && existing != id) return {StoreError::kDuplicate};
  }
  if (title) next.title = CleanShortcutTitle(*title);
  auto stmt = db.Prepare("UPDATE shortcuts SET title = ?, url = ? WHERE id = ?;");
  if (!stmt || !stmt->Bind(1, next.title).Bind(2, next.url).Bind(3, id).Run()) {
    return {StoreError::kStorage};
  }
  return {StoreError::kNone, next};
}

StoreError RemoveShortcut(db::Database& db, int64_t id) {
  db::Transaction tx(db);
  if (!tx.active()) return StoreError::kStorage;
  auto stmt = db.Prepare("DELETE FROM shortcuts WHERE id = ?;");
  if (!stmt || !stmt->Bind(1, id).Run()) return StoreError::kStorage;
  if (db.Changes() == 0) return StoreError::kNotFound;
  bool ok = true;
  const std::vector<int64_t> ids = OrderedIds(db, &ok);
  if (!ok || !WritePositions(db, ids) || !tx.Commit()) return StoreError::kStorage;
  return StoreError::kNone;
}

StoreError MoveShortcut(db::Database& db, int64_t id, int64_t index) {
  db::Transaction tx(db);
  if (!tx.active()) return StoreError::kStorage;
  bool ok = true;
  std::vector<int64_t> ids = OrderedIds(db, &ok);
  if (!ok) return StoreError::kStorage;
  auto it = std::find(ids.begin(), ids.end(), id);
  if (it == ids.end()) return StoreError::kNotFound;
  ids.erase(it);
  const auto at = static_cast<size_t>(
      std::clamp<int64_t>(index, 0, static_cast<int64_t>(ids.size())));
  ids.insert(ids.begin() + static_cast<std::ptrdiff_t>(at), id);
  if (!WritePositions(db, ids) || !tx.Commit()) return StoreError::kStorage;
  return StoreError::kNone;
}

}  // namespace veyra::newtab
