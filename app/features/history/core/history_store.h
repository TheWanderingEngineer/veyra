// Browsing history storage on one SQLite database (history.db). CEF-free;
// unit tested in tests/unit/history_store_test.cc.
//
// Threading: like db::Database, a HistoryStore is used on one thread only (in
// the app: the history DbWorker thread).
//
// Schema (Migrations()):
//   urls(id, url UNIQUE, url_key, host, title, visit_count, typed_count,
//        last_visit, frecency)            one row per distinct URL
//   visits(id, url_id -> urls ON DELETE CASCADE, time, transition)
//   urls_fts                              FTS5 over urls(title, url), kept in
//                                         sync by triggers
//   excluded_hosts(host)                  "never record" list (HIS-007)
//   meta(key, value)                      settings (retention_days)
// Times are milliseconds since the Unix epoch (UTC).
//
// Covers: HIS-001, HIS-002 (search, deletes), HIS-004 (retention), HIS-005
//         (FTS5), HIS-007 (excluded hosts), OMN-002/OMN-004 (suggestions),
//         ARC-020 (migrations)

#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "app/services/db/database.h"

namespace veyra::history {

// Stored in visits.transition. Values are persisted: never renumber.
enum class Transition : int {
  kLink = 0,       // Link click, form submit, script navigation.
  kTyped = 1,      // Address bar, bookmarks, new tab: counts as typed.
  kBackForward = 2,
  kOther = 3,      // Start URL, restore, anything else.
};

inline constexpr int kDefaultRetentionDays = 365;
inline constexpr int kMaxRetentionDays = 36500;
inline constexpr size_t kMaxExcludedHosts = 1000;
inline constexpr int64_t kMsPerDay = 86400000;

struct UrlRow {
  int64_t id = 0;
  std::string url;
  std::string title;
  int visit_count = 0;
  int typed_count = 0;
  int64_t last_visit = 0;
};

struct SuggestResult {
  std::vector<UrlRow> items;  // Best first.
  // Inline autocomplete (OMN-002): the text to append to what was typed
  // ("hub.com" for "git") and the URL Enter opens. Empty if none.
  std::string inline_completion;
  std::string inline_url;
};

struct VisitRow {
  int64_t id = 0;
  std::string url;
  std::string title;
  int64_t time = 0;
};

struct SearchPage {
  std::vector<VisitRow> items;  // Newest first.
  bool has_more = false;        // Pass the last item's (time, id) as cursor.
};

struct TopSite {
  std::string url;
  std::string title;
  int visit_count = 0;
};

class HistoryStore {
 public:
  static const std::vector<db::Migration>& Migrations();

  // Milliseconds since the Unix epoch. Injectable for tests.
  using Clock = std::function<int64_t()>;
  static int64_t SystemNowMs();

  // |db| must outlive the store and already be migrated. Loads the excluded
  // hosts and enables secure_delete (deleted history is overwritten on disk).
  explicit HistoryStore(db::Database& db, Clock clock = &SystemNowMs);
  HistoryStore(const HistoryStore&) = delete;
  HistoryStore& operator=(const HistoryStore&) = delete;

  enum class RecordResult { kRecorded, kSkipped, kError };
  // Records one visit to |url| at |time|. Skips URLs that ShouldRecordUrl()
  // rejects and excluded hosts.
  // |visit_id| (optional) receives the new visit's row id.
  RecordResult RecordVisit(std::string_view url, Transition transition, int64_t time,
                           int64_t* visit_id = nullptr);
  // Sets the title of an already recorded URL. Returns true if a row changed.
  bool SetTitle(std::string_view url, std::string_view title);

  // Omnibox suggestions for |text| (OMN-002/003/004): prefix matches on the
  // URL (without scheme/www) and word matches on title and URL, ranked by
  // frecency (visit and typed counts weighted by recency). |limit| 1..50.
  SuggestResult Suggest(std::string_view text, int limit);

  // Visits newest first, optionally filtered by |query| (words over title
  // and URL). Cursor: visits strictly older than (before_time, before_id);
  // before_time < 0 starts at the newest. |limit| 1..500.
  SearchPage Search(std::string_view query, int64_t before_time, int64_t before_id, int limit);

  // Most frecent URLs visited in the last 90 days, one per host.
  std::vector<TopSite> TopSites(int limit);

  // Every delete returns false only on a storage error. Each one leaves urls
  // consistent with the remaining visits (counts, last visit; URLs without
  // visits are removed) and checkpoints the WAL so deleted rows do not linger
  // on disk.
  bool DeleteUrl(std::string_view url);
  bool DeleteVisits(const std::vector<int64_t>& visit_ids);
  // Visits with from <= time <= to.
  bool DeleteRange(int64_t from, int64_t to);
  // |host| and its subdomains (already normalized, see NormalizeHostInput).
  bool DeleteHost(std::string_view host);
  bool ClearAll();

  // Retention (HIS-004). 0 = keep forever.
  int RetentionDays();
  bool SetRetentionDays(int days);
  // Deletes visits older than the retention period. Returns false on error.
  bool PruneExpired();
  // Frecency is stored per URL (indexed, so suggestions can stop early); its
  // recency weight only changes at day boundaries, so call this about once a
  // day. Returns false on error.
  bool RefreshFrecency();

  // "Never record" hosts (HIS-007); subdomains are excluded too.
  const std::vector<std::string>& ExcludedHosts() const { return excluded_; }
  bool IsExcluded(std::string_view host) const;
  bool AddExcludedHost(std::string_view host);     // Normalized host.
  bool RemoveExcludedHost(std::string_view host);

  // Sync (SYNC-043): while sync tracking is on (meta 'sync_tracking', set by the sync adapter),
  // the user deletes above (DeleteUrl, DeleteVisits, DeleteRange, DeleteHost, ClearAll; not
  // retention pruning) are also written to sync_local_deletes, from which sync makes
  // history_deletes rules. Sync turns that off on its own store instance while it applies
  // downloaded rules (no echo).
  void set_record_sync_deletes(bool record) { record_sync_deletes_ = record; }

  // Number of rows (tests and diagnostics).
  int64_t UrlCount();
  int64_t VisitCount();

 private:
  bool DeleteVisitsById(const std::vector<int64_t>& visit_ids);
  // Deletes visits with from <= time < to_exclusive.
  bool DeleteVisitsInRange(int64_t from, int64_t to_exclusive);
  bool RecomputeAffected();
  bool UpdateFrecency(int64_t url_id);
  void Checkpoint();
  void LoadExcluded();
  // Records a user delete for sync (see set_record_sync_deletes). |kind| is the
  // HistoryDeleteRule kind (1 url, 2 host, 3 time range, 4 all); |to_ms| is exclusive.
  void NoteDeleteForSync(int kind, std::string_view url, std::string_view host, int64_t from_ms,
                         int64_t to_ms);

  db::Database& db_;
  Clock clock_;
  std::vector<std::string> excluded_;
  bool record_sync_deletes_ = true;
};

}  // namespace veyra::history
