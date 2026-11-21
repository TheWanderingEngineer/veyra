// Downloads list storage on one SQLite database (<profile>/Veyra/downloads.db).
// CEF-free; unit tested in tests/unit/downloads_store_test.cc.
//
// The feature keeps the whole list in memory on the UI thread; this store
// only mirrors it so finished downloads survive restarts. Private-window
// downloads (INC-006) are never passed here.
//
// Threading: used on one thread only (the downloads DbWorker thread).
//
// Schema (Migrations()):
//   downloads(id, url, path, file_name, mime, total_bytes, received_bytes,
//             state, danger, start_time, end_time, interrupt_reason)
//
// Covers: DL-001 (persistent list), ARC-020 (migrations)

#pragma once

#include <cstdint>
#include <vector>

#include "app/features/downloads/core/download_model.h"
#include "app/services/db/database.h"

namespace veyra::downloads {

// Most recent rows kept in the database and the in-memory list.
inline constexpr size_t kMaxStoredDownloads = 1000;

class DownloadStore {
 public:
  static const std::vector<db::Migration>& Migrations();

  explicit DownloadStore(db::Database& db) : db_(db) {}

  // Startup: rows still active (in progress or paused when Veyra quit or
  // crashed) become interrupted with |now_ms| as end time; rows beyond the
  // newest kMaxStoredDownloads are deleted. Then returns every row, oldest
  // first.
  std::vector<DownloadRecord> LoadForStartup(int64_t now_ms);

  // Inserts or replaces the row with |record.id|. Private records are ignored
  // (returns true without writing).
  bool Put(const DownloadRecord& record);
  bool Remove(const std::vector<int64_t>& ids);
  int64_t Count();

 private:
  db::Database& db_;
};

}  // namespace veyra::downloads
