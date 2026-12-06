// The reading list of one profile (RL-001..RL-003): <profile>/Veyra/readinglist.db. One row per item, keyed by the
// item ID of its URL (reading_list_url.h), plus the local offline copies (page snapshots, page_snapshot.h) in a
// table of their own, which is never synced.
//
// Rows stay as tombstones (alive = 0, nothing but the ID and the delete stamp) after a delete so sync can carry the
// delete to the other devices (SYNC_PROTOCOL 6, 120 days); an item that sync never saw is removed at once. Every
// local change marks the units it touched dirty (kDirty*); the sync adapter (app/features/sync/collections/core/
// readinglist_sync.h) stamps them with HLCs, uploads them and writes the merged result back with PutEntry. Without
// sync the stamps simply stay 0.
//
// Offline copies (RL-003): at most kMaxSnapshotBytes each (page_snapshot.h) and kOfflineBudgetBytes per profile;
// when a new copy does not fit, the copies of read items go first (least recently opened first), then the oldest
// ones. Never written for private windows (the feature's rule; the store does not know about windows).
//
// Threading: the caller's (the feature's DbWorker thread). CEF-free; unit tested in tests/unit/readinglist_test.cc.

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "app/services/db/database.h"

namespace veyra::readinglist {

inline constexpr int64_t kOfflineBudgetBytes = 200LL * 1024 * 1024;
inline constexpr int64_t kTombstoneRetentionMs = 120LL * 24 * 60 * 60 * 1000;
// Longest values kept (bytes, UTF-8 safe cuts).
inline constexpr size_t kMaxTitleBytes = 512;
inline constexpr size_t kMaxSiteBytes = 128;
inline constexpr size_t kMaxExcerptBytes = 600;

// Units a local change touched (Entry::dirty).
enum Dirty : int {
  kDirtyAdd = 1,
  kDirtyInfo = 2,
  kDirtyState = 4,
  kDirtyProgress = 8,
  kDirtyDelete = 16,
};

// What an item shows (one unit for sync).
struct ArticleInfo {
  std::string title;
  std::string site;
  std::string excerpt;
  std::string lead_image;
  int minutes = 0;
  std::string lang;
  std::string dir;
  bool operator==(const ArticleInfo&) const = default;
};

// A sync stamp: HLC and writer device (0 / "": none yet).
struct Stamp {
  uint64_t hlc = 0;
  std::string device;
  bool operator==(const Stamp&) const = default;
};

struct Entry {
  std::string id;
  std::string url;      // "" for tombstones
  bool alive = false;
  int64_t added_ms = 0;  // when it was (re)added (list order, "added 2 days ago")
  ArticleInfo info;
  bool read = false;
  int64_t read_ms = 0;
  int permille = 0;      // reading progress 0..1000
  int64_t progress_ms = 0;
  int64_t deleted_ms = 0;
  // Sync state (readinglist_sync.h).
  Stamp add, info_stamp, state, progress, del;
  int dirty = 0;
  std::string extra;  // hex of the last merged record (keeps fields newer clients write)
  bool has_offline = false;  // List() / Get() fill this from the offline table
  bool operator==(const Entry&) const = default;
};

struct OfflineCopy {
  std::string id;
  std::string html;
  std::string base_url;
  int64_t bytes = 0;
  int64_t saved_ms = 0;
  int64_t opened_ms = 0;
};

class ReadingListStore {
 public:
  explicit ReadingListStore(db::Database& db) : db_(db) {}

  static const std::vector<db::Migration>& Migrations();

  // Live items, newest first (by added_ms, then ID).
  std::vector<Entry> List();
  // Every row, tombstones included (sync).
  std::vector<Entry> All();
  std::vector<Entry> DirtyEntries();
  std::optional<Entry> Get(const std::string& id);

  // Adds |url| (or brings a deleted item back) with |info|; an item already in the list keeps its place and
  // state and only takes the new info where it had none. |created| (optional) tells whether it was new or
  // revived. nullopt if |url| cannot be saved or the database failed.
  std::optional<Entry> Add(const std::string& url, const ArticleInfo& info, int64_t now_ms, bool* created = nullptr);
  // Removes a live item (and its offline copy). False if there is none.
  bool Remove(const std::string& id, int64_t now_ms);
  bool SetRead(const std::string& id, bool read, int64_t now_ms);
  // |permille| clamped to 0..1000. Reaching 1000 does not mark the item read (the reader decides).
  bool SetProgress(const std::string& id, int permille, int64_t now_ms);
  // Replaces the item's info (the reader extracted it again).
  bool SetInfo(const std::string& id, const ArticleInfo& info);

  // Sync: writes |e| as it is (all columns; the offline copy is untouched unless the item is gone, then it is
  // deleted too).
  bool PutEntry(const Entry& e);
  // Removes tombstones deleted more than kTombstoneRetentionMs before |now_ms|. Returns how many.
  int PurgeTombstones(int64_t now_ms);

  // Offline copies.
  bool SaveOffline(const std::string& id, const std::string& html, const std::string& base_url, int64_t now_ms,
                   int64_t budget_bytes = kOfflineBudgetBytes);
  std::optional<OfflineCopy> GetOffline(const std::string& id);
  void TouchOffline(const std::string& id, int64_t now_ms);
  bool DeleteOffline(const std::string& id);
  int64_t OfflineBytes();

  // Live items whose URL normalizes to the same item ID as |url| ("is this page in the list?").
  std::optional<Entry> FindByUrl(const std::string& url);

 private:
  bool Write(const Entry& e);
  std::vector<Entry> Query(const char* where_and_order, const std::string& arg = std::string());
  db::Database& db_;
};

// |info| with every field cleaned and cut to its limit (titles and excerpts collapsed to one line, lead images
// https only, minutes 0..999, dir "rtl"/"ltr"/"").
ArticleInfo CleanInfo(const ArticleInfo& info);

}  // namespace veyra::readinglist
