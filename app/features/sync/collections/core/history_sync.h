// The "history" and "history_deletes" collections (docs/SYNC_PROTOCOL.md 13; SYNC-043).
//
// State lives in history.db (HistoryStore migration 2): sync_pages (per normalized URL the merged
// record as the server has it), sync_visits (synced 16-byte ID of each local visit), sync_rules,
// and the change logs sync_dirty / sync_local_deletes that history.db fills by itself while
// tracking is on, so changes made while sync is not running are not lost.
//
// Rules as implemented:
//  - a page record = union of visits by visit ID, title LWW, minus visits matched by any delete
//    rule, newest 200 visits within 90 days of the writer's clock; a page with no visit left is a
//    tombstone (no visits). Whether a merged page differs from the server copy is decided after
//    trimming both at the local clock, so devices with different clocks do not ping-pong;
//  - local visits get a random visit ID the first time they are synced; downloaded visits are
//    added to the local history (except excluded hosts, URLs Veyra never records and visits older
//    than the local retention period) with their ID;
//  - outgoing pages are merged with the last known server copy, so visits this device does not
//    keep (retention, excluded hosts) are never dropped from the server by its uploads;
//  - user deletes (URL, single visits, time range, host, clear all; not retention pruning) become
//    grow-only rules (uploaded with a 180-day TTL). A rule without an upper time bound covers only
//    visits before its creation (physical time of created_hlc), so later visits are kept. Rules
//    delete matching local visits when they arrive, filter later-arriving visits, and pages they
//    touch are re-uploaded without the deleted visits.
//  - a new rule gets a random rule_id (HistoryDeleteRule.rule_id = 7, 32 lowercase hex), which is
//    also its record's natural ID. Downloaded rules are stored under their rule_id; rules written
//    before the field existed (no valid rule_id) are still read and stored under a key derived
//    from their content, as before. CollectAll re-uploads only this device's own rules, unchanged
//    (an old own rule keeps its old body: its natural ID was always the random ID stored with it).
//  - ApplyRemoteResult reports applied = false while history is unavailable (no access or no
//    database); the engine then downloads the same records again later.

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "app/features/sync/collection_adapter.h"
#include "app/features/sync/collections/core/adapter_env.h"
#include "app/features/sync/collections/core/plain_record.h"

namespace veyra::db {
class Database;
}
namespace veyra::history {
class HistorySyncAccess;
class HistoryStore;
}

namespace veyra::sync {

inline constexpr int64_t kHistoryRuleRetentionMs = 180LL * 24 * 60 * 60 * 1000;

// Chromium ui::PageTransition core values <-> Veyra's history::Transition.
uint32_t ToSyncTransition(int local_transition);
int FromSyncTransition(uint32_t sync_transition);

class HistorySyncCore {
 public:
  explicit HistorySyncCore(db::Database& db);
  ~HistorySyncCore();

  struct Rule {
    std::string id;
    pb::PlainRecord record;
    uint32_t ttl_seconds = 0;
  };
  struct ApplyResult {
    std::vector<pb::PlainRecord> upload;
    bool local_changed = false;
  };

  // Turns on change tracking in history.db (idempotent).
  void EnableTracking();
  // User deletes -> rules (stored; returned when |take_unsent| and marked as handed over).
  std::vector<Rule> FlushRules(const SyncStamp& stamp, bool take_unsent);
  // Pages changed locally -> records to upload.
  std::vector<pb::PlainRecord> FlushPages(const SyncStamp& stamp);
  ApplyResult ApplyPages(const std::vector<pb::PlainRecord>& records, const SyncStamp& stamp);
  // Downloaded rules: stored and applied to local visits; pages they touch are marked changed.
  ApplyResult ApplyRules(const std::vector<pb::PlainRecord>& records, const SyncStamp& stamp);
  std::vector<pb::PlainRecord> CollectAllPages(const SyncStamp& stamp);
  std::vector<Rule> CollectAllRules(const SyncStamp& stamp);
  // Rules within retention (expired ones are removed).
  std::vector<pb::HistoryDeleteRule> Rules(int64_t now_ms);
  // Pages marked as changed and not processed yet (tests).
  int64_t DirtyCount();

 private:
  bool BuildPage(const std::string& url, const pb::PlainRecord* remote, const SyncStamp& stamp,
                 const std::vector<pb::HistoryDeleteRule>& rules, pb::PlainRecord* merged, bool* upload);
  void MarkPagesForRule(const pb::HistoryDeleteRule& rule);
  bool ApplyRuleLocally(const pb::HistoryDeleteRule& rule);

  db::Database& db_;
  std::unique_ptr<history::HistoryStore> store_;  // created on first use
};

// The two adapters, in this order: "history", "history_deletes". They share their state.
std::vector<std::unique_ptr<CollectionAdapter>> CreateHistoryAdapters(
    std::function<history::HistorySyncAccess*()> find_access, AdapterEnv env);

}  // namespace veyra::sync
