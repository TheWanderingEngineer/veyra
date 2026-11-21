#include "app/features/downloads/core/download_store.h"

#include <string>

namespace veyra::downloads {

namespace {

const std::vector<db::Migration> kMigrations = {
    {1, R"sql(
CREATE TABLE downloads (
  id INTEGER PRIMARY KEY,
  url TEXT NOT NULL,
  path TEXT NOT NULL DEFAULT '',
  file_name TEXT NOT NULL DEFAULT '',
  mime TEXT NOT NULL DEFAULT '',
  total_bytes INTEGER NOT NULL DEFAULT -1,
  received_bytes INTEGER NOT NULL DEFAULT 0,
  state TEXT NOT NULL,
  danger INTEGER NOT NULL DEFAULT 0,
  start_time INTEGER NOT NULL,
  end_time INTEGER NOT NULL DEFAULT 0,
  interrupt_reason INTEGER NOT NULL DEFAULT 0
);
CREATE INDEX downloads_start_time ON downloads(start_time);
)sql"},
};

}  // namespace

const std::vector<db::Migration>& DownloadStore::Migrations() { return kMigrations; }

std::vector<DownloadRecord> DownloadStore::LoadForStartup(int64_t now_ms) {
  {
    auto s = db_.Prepare(
        "UPDATE downloads SET state = 'interrupted', end_time = ?1 "
        "WHERE state IN ('in_progress', 'paused');");
    if (s) s->Bind(1, now_ms).Run();
  }
  {
    auto s = db_.Prepare(
        "DELETE FROM downloads WHERE id NOT IN "
        "(SELECT id FROM downloads ORDER BY id DESC LIMIT ?1);");
    if (s) s->Bind(1, static_cast<int64_t>(kMaxStoredDownloads)).Run();
  }
  std::vector<DownloadRecord> out;
  auto s = db_.Prepare(
      "SELECT id, url, path, file_name, mime, total_bytes, received_bytes, state, danger, "
      "start_time, end_time, interrupt_reason FROM downloads ORDER BY id ASC;");
  if (!s) return out;
  while (s->Step()) {
    DownloadRecord r;
    r.id = s->ColumnInt64(0);
    r.url = s->ColumnText(1);
    r.path = s->ColumnText(2);
    r.file_name = s->ColumnText(3);
    r.mime = s->ColumnText(4);
    r.total_bytes = s->ColumnInt64(5);
    r.received_bytes = s->ColumnInt64(6);
    r.state = StateFromName(s->ColumnText(7)).value_or(State::kInterrupted);
    r.danger = DangerFromInt(s->ColumnInt64(8));
    r.start_time = s->ColumnInt64(9);
    r.end_time = s->ColumnInt64(10);
    r.interrupt_reason = s->ColumnInt(11);
    out.push_back(std::move(r));
  }
  return out;
}

bool DownloadStore::Put(const DownloadRecord& r) {
  if (r.is_private) return true;  // INC-006: never on disk.
  auto s = db_.Prepare(
      "INSERT OR REPLACE INTO downloads (id, url, path, file_name, mime, total_bytes, "
      "received_bytes, state, danger, start_time, end_time, interrupt_reason) "
      "VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11, ?12);");
  if (!s) return false;
  s->Bind(1, r.id)
      .Bind(2, r.url)
      .Bind(3, r.path)
      .Bind(4, r.file_name)
      .Bind(5, r.mime)
      .Bind(6, r.total_bytes)
      .Bind(7, r.received_bytes)
      .Bind(8, StateName(r.state))
      .Bind(9, static_cast<int64_t>(r.danger))
      .Bind(10, r.start_time)
      .Bind(11, r.end_time)
      .Bind(12, r.interrupt_reason);
  return s->Run();
}

bool DownloadStore::Remove(const std::vector<int64_t>& ids) {
  if (ids.empty()) return true;
  db::Transaction tx(db_);
  auto s = db_.Prepare("DELETE FROM downloads WHERE id = ?1;");
  if (!s || !tx.active()) return false;
  for (int64_t id : ids) {
    s->Reset();
    if (!s->Bind(1, id).Run()) return false;
  }
  return tx.Commit();
}

int64_t DownloadStore::Count() {
  auto s = db_.Prepare("SELECT COUNT(*) FROM downloads;");
  return s && s->Step() ? s->ColumnInt64(0) : 0;
}

}  // namespace veyra::downloads
