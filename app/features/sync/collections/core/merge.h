// The merge rules of docs/SYNC_PROTOCOL.md section 13 as pure functions on PlainRecords. Every
// Merge* is commutative, associative and idempotent for records of the same natural ID, so every
// device converges whatever order it sees the writes in (SYNC-041). The adapters use them for
// downloads (ApplyRemote), conflicts (MergeConflict) and to fold local changes into their copy of
// the server state. CEF-free; unit tested in tests/unit/sync_merge_test.cc and exercised by the
// simulation (tests/unit/sync_simulation_test.cc).

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "app/features/sync/collections/core/plain_record.h"

namespace veyra::sync {

inline constexpr uint32_t kRecordSchema = 1;
inline constexpr int64_t kDayMs = 24LL * 60 * 60 * 1000;

// ---------------------------------------------------------------- bookmarks
// Per-field LWW (title, url, placement as one unit); deletes are final: a tombstone absorbs every
// concurrent or later edit of the same GUID (the editing device keeps its copy in "Recently
// deleted"; restoring it creates a new GUID). kind and the record's unknown fields come from the
// later record; date_added_ms is the earliest non-zero one.
pb::PlainRecord MergeBookmark(const pb::PlainRecord& a, const pb::PlainRecord& b);
pb::PlainRecord BookmarkTombstone(const std::string& guid, uint64_t hlc, const std::string& device_id);

// ---------------------------------------------------------------- history
inline constexpr size_t kMaxSyncedVisits = 200;
inline constexpr int64_t kMaxSyncedVisitAgeMs = 90 * kDayMs;

// Does |rule| delete a visit at |time_us| to the page |url| (normalized) on |host|? Rules without
// an upper bound (to_us = 0) only cover visits before the rule was made (physical time of
// created_hlc), so a later visit to the same URL or host is kept.
bool RuleMatches(const pb::HistoryDeleteRule& rule, const std::string& url, const std::string& host,
                 int64_t time_us);

// Visit union by visit ID (same ID twice: the larger encoding), title LWW, then: visits matched by
// a rule dropped, only the newest kMaxSyncedVisits within kMaxSyncedVisitAgeMs of |now_ms| kept,
// sorted newest first. No visits left = a tombstone (url and title, no visits).
pb::PlainRecord MergeHistory(const pb::PlainRecord& a, const pb::PlainRecord& b,
                             const std::vector<pb::HistoryDeleteRule>& rules, int64_t now_ms);
// The same normalization for one record.
void NormalizeHistory(pb::PlainRecord* record, const std::vector<pb::HistoryDeleteRule>& rules,
                      int64_t now_ms);

// ---------------------------------------------------------------- whole-record LWW
// history_deletes (immutable rules), settings (per key) and tabs (owner-only): the later record.
pb::PlainRecord MergeWholeRecord(const pb::PlainRecord& a, const pb::PlainRecord& b);

// ---------------------------------------------------------------- passwords
inline constexpr size_t kMaxPasswordHistory = 10;
// Deletes are final (tombstone keeps entry_id only). password and notes per-field LWW; history
// is the union of both histories and both current passwords (replaced_ms of a current password =
// the physical time of its HLC), deduplicated by password (latest replaced_ms), newest
// kMaxPasswordHistory + 1 kept; so a password that lost goes to history, and the record's history
// also holds the current one (the local view leaves it out). origin and username are fixed per
// entry (taken from the later record if two writers disagree).
pb::PlainRecord MergePassword(const pb::PlainRecord& a, const pb::PlainRecord& b);

// ---------------------------------------------------------------- profiles
// Deletes are final (tombstone keeps sync_id only); name, color, avatar, order, picture per-field LWW;
// created_ms is the earliest non-zero one.
pb::PlainRecord MergeProfile(const pb::PlainRecord& a, const pb::PlainRecord& b);

// ---------------------------------------------------------------- mirrored tab groups
// SharedGroupItem (group or tab of a mirrored group, shared_groups_sync.h). Deletes are final (a
// tombstone keeps the IDs and keep_open, which is true if any merged tombstone has it); title, color,
// url, favicon per-field LWW; placement (group + position) one LWW unit like bookmarks; created_ms is
// the earliest non-zero one; IDs: the non-empty (smaller) one.
pb::PlainRecord MergeSharedGroupItem(const pb::PlainRecord& a, const pb::PlainRecord& b);

}  // namespace veyra::sync
