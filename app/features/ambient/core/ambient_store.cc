#include "app/features/ambient/core/ambient_store.h"

#include <chrono>
#include <optional>
#include <string>
#include <vector>

#include "app/features/ambient/core/youtube_url.h"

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
      // Custom YouTube sources (AMB-006). |thumb| is a small data URL.
      {2,
       "CREATE TABLE yt_sources ("
       "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
       "  video_id TEXT NOT NULL,"
       "  name TEXT NOT NULL,"
       "  title TEXT NOT NULL,"
       "  duration REAL NOT NULL,"
       "  options TEXT NOT NULL,"
       "  thumb TEXT NOT NULL,"
       "  created_at INTEGER NOT NULL,"
       "  updated_at INTEGER NOT NULL"
       ");"},
      // Sync of mixes, sources and the default mix (AMB-011, app/features/sync/collections/core/ambient_sync.h):
      // the merged record of every item of the account, the local row it is bound to and what that row looked
      // like when both last agreed (a difference is a local change). In the same file, so a lost ambient.db
      // never looks like "everything was deleted here".
      {3,
       "CREATE TABLE sync_items ("
       "  item_id TEXT PRIMARY KEY,"
       "  record TEXT NOT NULL,"
       "  local_id INTEGER NOT NULL DEFAULT 0,"
       "  base TEXT NOT NULL DEFAULT ''"
       ");"
       "CREATE TABLE sync_meta (key TEXT PRIMARY KEY, value TEXT NOT NULL);"},
  };
  return migrations;
}

// ---------------------------------------------------------------------------
// YouTube sources.

namespace {

constexpr char kYtColumns[] = "id, video_id, name, title, duration, options, thumb";

std::optional<YtSource> ReadYtSource(db::Statement& stmt) {
  YtSource s;
  s.id = stmt.ColumnInt64(0);
  s.video_id = stmt.ColumnText(1);
  s.name = stmt.ColumnText(2);
  s.title = stmt.ColumnText(3);
  s.duration_s = stmt.ColumnDouble(4);
  std::optional<YtOptions> options = ParseYtOptions(stmt.ColumnText(5));
  s.thumb = stmt.ColumnText(6);
  // Hand-edited rows: an unusable video id drops the row, unusable options
  // fall back to the defaults.
  if (!IsValidYoutubeId(s.video_id) || s.name.empty()) return std::nullopt;
  if (!(s.duration_s >= 0)) s.duration_s = 0;
  s.options = NormalizeYtOptions(options.value_or(YtOptions{}), s.duration_s);
  if (s.thumb.size() > kMaxYtThumbBytes || s.thumb.rfind("data:image/", 0) != 0) s.thumb.clear();
  return s;
}

std::optional<YtSource> FindYtSource(db::Database& db, int64_t id) {
  auto stmt = db.Prepare(std::string("SELECT ") + kYtColumns + " FROM yt_sources WHERE id = ?;");
  if (!stmt || !stmt->Bind(1, id).Step()) return std::nullopt;
  return ReadYtSource(*stmt);
}

}  // namespace

std::vector<YtSource> ListYtSources(db::Database& db) {
  std::vector<YtSource> out;
  auto stmt = db.Prepare(std::string("SELECT ") + kYtColumns + " FROM yt_sources ORDER BY id;");
  if (!stmt) return out;
  while (stmt->Step()) {
    if (std::optional<YtSource> s = ReadYtSource(*stmt)) out.push_back(std::move(*s));
  }
  return out;
}

YtSourceResult AddYtSource(db::Database& db, const YtSource& source) {
  YtSourceResult result;
  if (!IsValidYoutubeId(source.video_id)) {
    result.error = StoreError::kInvalid;
    return result;
  }
  YtSource s = source;
  s.title = CleanLabel(s.title, kMaxYtTitleBytes);
  s.name = CleanMixName(s.name);
  if (s.name.empty()) s.name = CleanMixName(s.title);
  if (s.name.empty()) s.name = "YouTube video";
  if (!(s.duration_s >= 0) || s.duration_s > kMaxYoutubeSeconds * 10) s.duration_s = 0;
  s.options = NormalizeYtOptions(s.options, s.duration_s);
  if (s.thumb.size() > kMaxYtThumbBytes || s.thumb.rfind("data:image/", 0) != 0) s.thumb.clear();

  auto count = db.Prepare("SELECT COUNT(*) FROM yt_sources;");
  if (!count || !count->Step()) {
    result.error = StoreError::kStorage;
    return result;
  }
  if (count->ColumnInt64(0) >= static_cast<int64_t>(kMaxYtSources)) {
    result.error = StoreError::kFull;
    return result;
  }
  const int64_t now = NowMs();
  auto stmt = db.Prepare(
      "INSERT INTO yt_sources (video_id, name, title, duration, options, thumb, created_at, updated_at) "
      "VALUES (?, ?, ?, ?, ?, ?, ?, ?);");
  if (!stmt || !stmt->Bind(1, s.video_id)
                    .Bind(2, s.name)
                    .Bind(3, s.title)
                    .Bind(4, s.duration_s)
                    .Bind(5, SerializeYtOptions(s.options))
                    .Bind(6, s.thumb)
                    .Bind(7, now)
                    .Bind(8, now)
                    .Run()) {
    result.error = StoreError::kStorage;
    return result;
  }
  s.id = db.LastInsertRowId();
  result.source = std::move(s);
  return result;
}

YtSourceResult UpdateYtSource(db::Database& db, int64_t id, const std::string* name,
                              const YtOptions* options) {
  YtSourceResult result;
  std::optional<YtSource> current = FindYtSource(db, id);
  if (!current) {
    result.error = StoreError::kNotFound;
    return result;
  }
  if (name) {
    const std::string clean = CleanMixName(*name);
    if (clean.empty()) {
      result.error = StoreError::kInvalid;
      return result;
    }
    current->name = clean;
  }
  if (options) current->options = NormalizeYtOptions(*options, current->duration_s);
  auto stmt = db.Prepare("UPDATE yt_sources SET name = ?, options = ?, updated_at = ? WHERE id = ?;");
  if (!stmt || !stmt->Bind(1, current->name)
                    .Bind(2, SerializeYtOptions(current->options))
                    .Bind(3, NowMs())
                    .Bind(4, id)
                    .Run()) {
    result.error = StoreError::kStorage;
    return result;
  }
  result.source = std::move(*current);
  return result;
}

StoreError DeleteYtSource(db::Database& db, int64_t id) {
  if (!db.BeginTransaction()) return StoreError::kStorage;
  auto del = db.Prepare("DELETE FROM yt_sources WHERE id = ?;");
  if (!del || !del->Bind(1, id).Run()) {
    db.Rollback();
    return StoreError::kStorage;
  }
  if (db.Changes() == 0) {
    db.Rollback();
    return StoreError::kNotFound;
  }
  // Saved mixes no longer name it.
  struct Change {
    int64_t id;
    std::string spec;  // Empty: delete the mix.
  };
  std::vector<Change> changes;
  {
    auto list = db.Prepare("SELECT id, spec FROM mixes;");
    if (!list) {
      db.Rollback();
      return StoreError::kStorage;
    }
    while (list->Step()) {
      std::optional<Mix> mix = ParseMix(list->ColumnText(1));
      if (!mix) continue;
      const size_t before = mix->yt.size();
      std::erase_if(mix->yt, [id](const YtLayer& l) { return l.source == id; });
      if (mix->yt.size() == before) continue;
      changes.push_back({list->ColumnInt64(0), mix->empty() ? std::string() : SerializeMix(*mix)});
    }
  }
  for (const Change& c : changes) {
    bool ok;
    if (c.spec.empty()) {
      auto stmt = db.Prepare("DELETE FROM mixes WHERE id = ?;");
      ok = stmt && stmt->Bind(1, c.id).Run();
    } else {
      auto stmt = db.Prepare("UPDATE mixes SET spec = ?, updated_at = ? WHERE id = ?;");
      ok = stmt && stmt->Bind(1, c.spec).Bind(2, NowMs()).Bind(3, c.id).Run();
    }
    if (!ok) {
      db.Rollback();
      return StoreError::kStorage;
    }
  }
  return db.Commit() ? StoreError::kNone : StoreError::kStorage;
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

// ---------------------------------------------------------------------------
// Rows as sync sees them (AMB-011).

std::vector<SyncMixRow> ListMixRows(db::Database& db) {
  std::vector<SyncMixRow> out;
  auto stmt = db.Prepare("SELECT id, name, spec, created_at FROM mixes ORDER BY id;");
  if (!stmt) return out;
  while (stmt->Step()) {
    std::optional<Mix> mix = ParseMix(stmt->ColumnText(2));
    if (!mix || mix->empty()) continue;
    out.push_back({stmt->ColumnInt64(0), stmt->ColumnText(1), std::move(*mix), stmt->ColumnInt64(3)});
  }
  return out;
}

std::vector<SyncSourceRow> ListSourceRows(db::Database& db) {
  std::vector<SyncSourceRow> out;
  auto stmt = db.Prepare(std::string("SELECT ") + kYtColumns + ", created_at FROM yt_sources ORDER BY id;");
  if (!stmt) return out;
  while (stmt->Step()) {
    if (std::optional<YtSource> s = ReadYtSource(*stmt)) out.push_back({std::move(*s), stmt->ColumnInt64(7)});
  }
  return out;
}

int64_t InsertMixRow(db::Database& db, const std::string& name, const Mix& mix, int64_t created_ms) {
  const int64_t now = NowMs();
  auto stmt = db.Prepare("INSERT INTO mixes (name, spec, created_at, updated_at) VALUES (?, ?, ?, ?);");
  if (!stmt || !stmt->Bind(1, name).Bind(2, SerializeMix(mix)).Bind(3, created_ms ? created_ms : now).Bind(4, now).Run()) {
    return 0;
  }
  return db.LastInsertRowId();
}

bool UpdateMixRow(db::Database& db, int64_t id, const std::string& name, const Mix& mix) {
  auto stmt = db.Prepare("UPDATE mixes SET name = ?, spec = ?, updated_at = ? WHERE id = ?;");
  return stmt && stmt->Bind(1, name).Bind(2, SerializeMix(mix)).Bind(3, NowMs()).Bind(4, id).Run();
}

int64_t InsertSourceRow(db::Database& db, const YtSource& s, int64_t created_ms) {
  const int64_t now = NowMs();
  auto stmt = db.Prepare(
      "INSERT INTO yt_sources (video_id, name, title, duration, options, thumb, created_at, updated_at) "
      "VALUES (?, ?, ?, ?, ?, ?, ?, ?);");
  if (!stmt || !stmt->Bind(1, s.video_id)
                    .Bind(2, s.name)
                    .Bind(3, s.title)
                    .Bind(4, s.duration_s)
                    .Bind(5, SerializeYtOptions(s.options))
                    .Bind(6, s.thumb)
                    .Bind(7, created_ms ? created_ms : now)
                    .Bind(8, now)
                    .Run()) {
    return 0;
  }
  return db.LastInsertRowId();
}

bool UpdateSourceRow(db::Database& db, const YtSource& s) {
  auto stmt = db.Prepare(
      "UPDATE yt_sources SET video_id = ?, name = ?, title = ?, duration = ?, options = ?, thumb = ?, "
      "updated_at = ? WHERE id = ?;");
  return stmt && stmt->Bind(1, s.video_id)
                     .Bind(2, s.name)
                     .Bind(3, s.title)
                     .Bind(4, s.duration_s)
                     .Bind(5, SerializeYtOptions(s.options))
                     .Bind(6, s.thumb)
                     .Bind(7, NowMs())
                     .Bind(8, s.id)
                     .Run();
}

}  // namespace veyra::ambient
