// Saved mixes of the ambient player (AMB-004) and the user's custom YouTube
// sources (AMB-006) in <DataDir>/ambient.db. Every function runs on the
// feature's db::DbWorker thread with that worker's Database. Only what the
// user saved is stored: nothing about when or how long anything played
// (AMB-012). CEF-free, unit tested (tests/unit/ambient_model_test.cc,
// ambient_youtube_test.cc).
//
// Covers: AMB-004, AMB-006, AMB-012, ARC-020

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "app/features/ambient/core/ambient_model.h"
#include "app/features/ambient/core/youtube_source.h"
#include "app/services/db/database.h"

namespace veyra::ambient {

struct SavedMix {
  int64_t id = 0;
  std::string name;
  Mix mix;
};

enum class StoreError {
  kNone,
  kInvalid,   // Empty name or mix (400).
  kNotFound,  // Unknown id (404).
  kFull,      // kMaxSavedMixes reached (409).
  kStorage,   // SQLite failure (500).
};

struct SaveResult {
  StoreError error = StoreError::kNone;
  SavedMix saved;
};

const std::vector<db::Migration>& Migrations();

// Every saved mix, by name (case-insensitive). Rows whose mix text no longer
// parses (hand-edited files) are skipped.
std::vector<SavedMix> ListMixes(db::Database& db);
// Saves |mix| under |name| (cleaned by CleanMixName). A mix with the same
// name (case-insensitive) is replaced and keeps its id.
SaveResult SaveMix(db::Database& db, std::string_view name, const Mix& mix);
SaveResult RenameMix(db::Database& db, int64_t id, std::string_view name);
StoreError DeleteMix(db::Database& db, int64_t id);

// ---------------------------------------------------------------------------
// Custom YouTube sources (AMB-006), table yt_sources: the video id, the
// user's name for it, the title, length and small poster image the player
// reported when it was added, and the loop options. Nothing about playback.

struct YtSourceResult {
  StoreError error = StoreError::kNone;  // kFull: kMaxYtSources reached.
  YtSource source;
};

// Every source, oldest first (the order they were added).
std::vector<YtSource> ListYtSources(db::Database& db);
// Adds |source| (its id is ignored; the name is cleaned by CleanMixName and
// falls back to the title, then to "YouTube video"). The same video may be
// added more than once (different sections of one long video).
YtSourceResult AddYtSource(db::Database& db, const YtSource& source);
// Changes the name (if |name| is set) and the options (if |options| is set).
YtSourceResult UpdateYtSource(db::Database& db, int64_t id, const std::string* name,
                              const YtOptions* options);
// Deletes the source and removes it from every saved mix (a mix that has
// nothing else is deleted with it).
StoreError DeleteYtSource(db::Database& db, int64_t id);

// ---------------------------------------------------------------------------
// Rows as the sync of mixes sees them (AMB-011, app/features/sync/collections/
// core/ambient_sync.h; table sync_items of migration 3 is its own). The
// writers below take the values as they are (the caller cleaned them and
// keeps names unique and the limits): no "same name replaces" rule.

struct SyncMixRow {
  int64_t id = 0;
  std::string name;
  Mix mix;
  int64_t created_ms = 0;
};
struct SyncSourceRow {
  YtSource source;
  int64_t created_ms = 0;
};
// By id; rows that do not parse are left out (like ListMixes / ListYtSources).
std::vector<SyncMixRow> ListMixRows(db::Database& db);
std::vector<SyncSourceRow> ListSourceRows(db::Database& db);
// The new row's id, 0 on error. |created_ms| 0: now.
int64_t InsertMixRow(db::Database& db, const std::string& name, const Mix& mix, int64_t created_ms);
bool UpdateMixRow(db::Database& db, int64_t id, const std::string& name, const Mix& mix);
int64_t InsertSourceRow(db::Database& db, const YtSource& source, int64_t created_ms);
// By source.id.
bool UpdateSourceRow(db::Database& db, const YtSource& source);

}  // namespace veyra::ambient
