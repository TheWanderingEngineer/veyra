// Storage of the new tab page: configuration and user shortcuts, in
// <DataDir>/newtab.db. Every function runs on the feature's db::DbWorker
// thread with that worker's Database. CEF-free, unit tested.
// Covers: NTP-003 (styles, tweaks, pinned tiles, background image), ARC-020
// (migrations)

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "app/features/newtab/core/newtab_config.h"
#include "app/services/db/database.h"

namespace veyra::newtab {

struct Shortcut {
  int64_t id = 0;
  std::string title;
  std::string url;
  int position = 0;  // 0-based, contiguous.
};

enum class StoreError {
  kNone,
  kInvalid,    // Bad URL/title/argument (400).
  kNotFound,   // Unknown id (404).
  kFull,       // kMaxShortcuts reached (409).
  kDuplicate,  // Same URL already pinned (409).
  kStorage,    // SQLite failure (500).
};

struct ShortcutResult {
  StoreError error = StoreError::kNone;
  Shortcut shortcut;
};

const std::vector<db::Migration>& Migrations();

// Configuration.
Config LoadConfig(db::Database& db);
// |patch| must already be validated (ValidatePatch). Writes atomically.
bool SaveConfig(db::Database& db, const ConfigPatch& patch);

// The user's background image (at most one), as validated base64 text
// (wallpaper.h). LoadWallpaper re-checks what it reads and returns nullopt for
// none or anything that no longer validates.
struct Wallpaper {
  std::string mime;
  std::string base64;
};
std::optional<Wallpaper> LoadWallpaper(db::Database& db);
bool SaveWallpaper(db::Database& db, std::string_view mime, std::string_view base64);
bool ClearWallpaper(db::Database& db);

// Shortcuts, ordered by position.
std::vector<Shortcut> ListShortcuts(db::Database& db);
// Validates |url| (NormalizeShortcutUrl) and cleans |title|. Inserts at
// |index| (clamped; nullopt = at the end), shifting later shortcuts.
ShortcutResult AddShortcut(db::Database& db, std::string_view title,
                           std::string_view url,
                           std::optional<int64_t> index = std::nullopt);
// Changes the title and/or URL (nullopt keeps the current value).
ShortcutResult UpdateShortcut(db::Database& db, int64_t id,
                              std::optional<std::string_view> title,
                              std::optional<std::string_view> url);
StoreError RemoveShortcut(db::Database& db, int64_t id);
// Moves shortcut |id| to |index| (clamped to 0..count-1).
StoreError MoveShortcut(db::Database& db, int64_t id, int64_t index);

}  // namespace veyra::newtab
