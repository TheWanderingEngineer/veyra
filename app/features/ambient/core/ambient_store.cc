#include "app/features/ambient/core/ambient_store.h"

#include <chrono>
#include <optional>

namespace veyra::ambient {

namespace {

int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

std::optional<SavedMix> FindMix(db::Database& db, int64_t id) {
  auto stmt = db.Prepare("SELECT id, name, spec FROM mixes WHERE id = ?;");
  if (!stmt || !stmt->Bind(1, id).Step()) return std::nullopt;
  std::optional<Mix> mix = ParseMix(stmt->ColumnText(2));
  if (!mix) return std::nullopt;
  return SavedMix{stmt->ColumnInt64(0), stmt->ColumnText(1), std::move(*mix)};
}

// Id of the mix named |name| (case-insensitive, ASCII), 0 if none, -1 on error.
int64_t IdForName(db::Database& db, const std::string& name) {
  auto stmt = db.Prepare("SELECT id FROM mixes WHERE name = ? COLLATE NOCASE;");
  if (!stmt) return -1;
  if (stmt->Bind(1, name).Step()) return stmt->ColumnInt64(0);
  return stmt->ok() ? 0 : -1;
}

int64_t Count(db::Database& db) {
  auto stmt = db.Prepare("SELECT COUNT(*) FROM mixes;");
  if (!stmt || !stmt->Step()) return -1;
  return stmt->ColumnInt64(0);
}

}  // namespace

const std::vector<db::Migration>& Migrations() {
  static const std::vector<db::Migration> migrations = {
      {1,
       "CREATE TABLE mixes ("
       "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
       "  name TEXT NOT NULL,"
       "  spec TEXT NOT NULL,"
       "  created_at INTEGER NOT NULL,"
       "  updated_at INTEGER NOT NULL"
       ");"
       "CREATE UNIQUE INDEX mixes_name ON mixes(name COLLATE NOCASE);"},
  };
  return migrations;
}

std::vector<SavedMix> ListMixes(db::Database& db) {
  std::vector<SavedMix> out;
  auto stmt = db.Prepare("SELECT id, name, spec FROM mixes ORDER BY name COLLATE NOCASE, id;");
  if (!stmt) return out;
  while (stmt->Step()) {
    std::optional<Mix> mix = ParseMix(stmt->ColumnText(2));
    if (!mix || mix->empty()) continue;
    out.push_back({stmt->ColumnInt64(0), stmt->ColumnText(1), std::move(*mix)});
  }
  return out;
}

SaveResult SaveMix(db::Database& db, std::string_view name, const Mix& mix) {
  SaveResult result;
  const std::string clean = CleanMixName(name);
  const Mix normalized = NormalizeMix(mix);
  if (clean.empty() || normalized.empty()) {
    result.error = StoreError::kInvalid;
    return result;
  }
  const std::string spec = SerializeMix(normalized);
  const int64_t existing = IdForName(db, clean);
  if (existing < 0) {
    result.error = StoreError::kStorage;
    return result;
  }
  const int64_t now = NowMs();
  if (existing > 0) {
    auto stmt = db.Prepare("UPDATE mixes SET name = ?, spec = ?, updated_at = ? WHERE id = ?;");
    if (!stmt || !stmt->Bind(1, clean).Bind(2, spec).Bind(3, now).Bind(4, existing).Run()) {
      result.error = StoreError::kStorage;
      return result;
    }
    result.saved = {existing, clean, normalized};
    return result;
  }
  const int64_t count = Count(db);
  if (count < 0) {
    result.error = StoreError::kStorage;
    return result;
  }
  if (count >= static_cast<int64_t>(kMaxSavedMixes)) {
    result.error = StoreError::kFull;
    return result;
  }
  auto stmt = db.Prepare(
      "INSERT INTO mixes (name, spec, created_at, updated_at) VALUES (?, ?, ?, ?);");
  if (!stmt || !stmt->Bind(1, clean).Bind(2, spec).Bind(3, now).Bind(4, now).Run()) {
    result.error = StoreError::kStorage;
    return result;
  }
  result.saved = {db.LastInsertRowId(), clean, normalized};
  return result;
}

SaveResult RenameMix(db::Database& db, int64_t id, std::string_view name) {
  SaveResult result;
  const std::string clean = CleanMixName(name);
  if (clean.empty()) {
    result.error = StoreError::kInvalid;
    return result;
  }
  std::optional<SavedMix> current = FindMix(db, id);
  if (!current) {
    result.error = StoreError::kNotFound;
    return result;
  }
  const int64_t other = IdForName(db, clean);
  if (other < 0) {
    result.error = StoreError::kStorage;
    return result;
  }
  if (!db.BeginTransaction()) {
    result.error = StoreError::kStorage;
    return result;
  }
  // Renaming onto another mix's name replaces that mix.
  if (other > 0 && other != id) {
    auto del = db.Prepare("DELETE FROM mixes WHERE id = ?;");
    if (!del || !del->Bind(1, other).Run()) {
      db.Rollback();
      result.error = StoreError::kStorage;
      return result;
    }
  }
  auto stmt = db.Prepare("UPDATE mixes SET name = ?, updated_at = ? WHERE id = ?;");
  if (!stmt || !stmt->Bind(1, clean).Bind(2, NowMs()).Bind(3, id).Run() || !db.Commit()) {
    db.Rollback();
    result.error = StoreError::kStorage;
    return result;
  }
  current->name = clean;
  result.saved = std::move(*current);
  return result;
}

StoreError DeleteMix(db::Database& db, int64_t id) {
  auto stmt = db.Prepare("DELETE FROM mixes WHERE id = ?;");
  if (!stmt || !stmt->Bind(1, id).Run()) return StoreError::kStorage;
  return db.Changes() > 0 ? StoreError::kNone : StoreError::kNotFound;
}

}  // namespace veyra::ambient
