// Workspace documents of one profile (WRK-001..006, docs/bridge/workspace.md): <profile>/Veyra/workspace.db, one
// row per document (Kanban board, canvas, mind map, dashboard, Pomodoro timer). The browser keeps the document's
// kind, title, times and revision; |data| is the page's own JSON text, opaque here (the feature checks that it is
// an object and at most kMaxDataBytes).
//
// Deleting keeps the row for kDeletedRetentionMs ("recently deleted": the page offers Restore); PurgeDeleted (the
// feature runs it at start and once a day) removes older ones for good. Local only (no sync yet).
//
// Threading: the caller's (the feature's DbWorker thread). CEF-free; unit tested in tests/unit/workspace_test.cc.

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "app/services/db/database.h"

namespace veyra::workspace {

enum class Kind { kKanban, kCanvas, kMindmap, kDashboard, kPomodoro };

inline constexpr Kind kKinds[] = {Kind::kKanban, Kind::kCanvas, Kind::kMindmap, Kind::kDashboard,
                                  Kind::kPomodoro};
inline constexpr int64_t kDeletedRetentionMs = 30LL * 24 * 60 * 60 * 1000;
inline constexpr size_t kMaxDataBytes = 8u * 1024 * 1024;
// Titles: 1..kMaxTitleChars characters (code points) after trimming.
inline constexpr size_t kMaxTitleChars = 120;
inline constexpr size_t kMaxList = 500;

// "kanban" | "canvas" | "mindmap" | "dashboard" | "pomodoro" (also the page's host).
std::string_view KindName(Kind kind);
std::optional<Kind> ParseKind(std::string_view name);
// "Kanban board", "Canvas", "Mind map", "Dashboard", "Pomodoro".
std::string_view DefaultTitle(Kind kind);

// 16 lowercase hex characters.
bool IsDocId(std::string_view id);
// A new random ID (std::random_device).
std::string NewDocId();
// veyra://<kind>/?id=<id>
std::string DocUrl(Kind kind, std::string_view id);

// |raw| trimmed (ASCII and Unicode spaces at the ends, control characters dropped) and cut to kMaxTitleChars
// code points; "" if nothing is left or it is not valid UTF-8.
std::string CleanTitle(std::string_view raw);

struct DocMeta {
  std::string id;
  Kind kind = Kind::kKanban;
  std::string title;
  int64_t created_ms = 0;
  int64_t modified_ms = 0;
  int64_t rev = 0;
  int64_t deleted_ms = 0;  // 0: live.
  bool operator==(const DocMeta&) const = default;
};

struct Doc {
  DocMeta meta;
  std::string data;  // JSON text of an object ("{}" for a new document).
};

// Bridge replies (docs/bridge/workspace.md), built here so the document's data (already JSON text) is never parsed
// again: a JSON string literal; {id, kind, title, createdMs, modifiedMs, rev}; the same plus "data".
std::string JsonString(std::string_view s);
std::string MetaJson(const DocMeta& meta);
std::string DocJson(const Doc& doc);

enum class SaveStatus { kOk, kNotFound, kConflict, kError };
struct SaveResult {
  SaveStatus status = SaveStatus::kError;
  int64_t rev = 0;  // kOk: the new rev; kConflict: the current one.
};

class WorkspaceStore {
 public:
  explicit WorkspaceStore(db::Database& db) : db_(db) {}

  static const std::vector<db::Migration>& Migrations();

  // A new document (rev 1) with |id| (IsDocId), |title| (cleaned; empty: the kind's default) and |data| ("" means
  // "{}"). nullopt on a bad id, a taken id or a database error.
  std::optional<DocMeta> Create(const std::string& id, Kind kind, std::string_view title, std::string_view data,
                                int64_t now_ms);
  // A live document (|include_deleted|: also one in "recently deleted").
  std::optional<Doc> Get(const std::string& id, bool include_deleted = false);
  std::optional<DocMeta> GetMeta(const std::string& id, bool include_deleted = false);
  // Saves |data| and/or |title| (a title that cleans to "" is ignored; nullptr: unchanged) when |base_rev| is the
  // current rev; the rev goes up by one even if nothing changed. Deleted documents are kNotFound.
  SaveResult Save(const std::string& id, int64_t base_rev, const std::string* data, const std::string* title,
                  int64_t now_ms);
  // Live documents, newest modified first (then id), at most |limit|; all kinds when |kind| is nullopt.
  std::vector<DocMeta> List(std::optional<Kind> kind, size_t limit = kMaxList);
  // "Recently deleted" (WRK-007): documents deleted less than kDeletedRetentionMs before |now_ms| (Restore still
  // works), newest deleted first, at most |limit|.
  std::vector<DocMeta> ListDeleted(int64_t now_ms, size_t limit = kMaxList);
  // Moves a live document to "recently deleted". False if there is none.
  bool Delete(const std::string& id, int64_t now_ms);
  // Brings back a document deleted less than kDeletedRetentionMs before |now_ms| (rev + 1). False otherwise; true
  // for a live one (nothing to do).
  bool Restore(const std::string& id, int64_t now_ms);
  // A copy of a live document under |new_id|: title + " copy" (cut to kMaxTitleChars), the same data, rev 1.
  std::optional<DocMeta> Duplicate(const std::string& id, const std::string& new_id, int64_t now_ms);
  // Removes documents deleted more than kDeletedRetentionMs before |now_ms|. Returns how many.
  int PurgeDeleted(int64_t now_ms);

 private:
  db::Database& db_;
};

}  // namespace veyra::workspace
