// Saved mixes of the ambient player (AMB-004) in <DataDir>/ambient.db. Every
// function runs on the feature's db::DbWorker thread with that worker's
// Database. Only mixes the user saved by name are stored: nothing about
// when or how long anything played (AMB-012). CEF-free, unit tested
// (tests/unit/ambient_store_test.cc).
//
// Covers: AMB-004, AMB-012, ARC-020

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "app/features/ambient/core/ambient_model.h"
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

}  // namespace veyra::ambient
