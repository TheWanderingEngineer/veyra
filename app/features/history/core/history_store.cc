#include "app/features/history/core/history_store.h"

#include <algorithm>
#include <chrono>
#include <limits>
#include <unordered_map>
#include <unordered_set>

#include "app/features/history/core/history_url.h"

namespace veyra::history {
namespace {

// Forward-only (ARC-020): never edit a shipped migration, add a new one.
const std::vector<db::Migration> kMigrations = {
    {1, R"sql(
CREATE TABLE urls (
  id INTEGER PRIMARY KEY,
  url TEXT NOT NULL UNIQUE,
  url_key TEXT NOT NULL COLLATE NOCASE,
  host TEXT NOT NULL,
  title TEXT NOT NULL DEFAULT '',
  visit_count INTEGER NOT NULL DEFAULT 0,
  typed_count INTEGER NOT NULL DEFAULT 0,
  last_visit INTEGER NOT NULL DEFAULT 0,
  frecency INTEGER NOT NULL DEFAULT 0
);
CREATE INDEX urls_url_key ON urls(url_key);
CREATE INDEX urls_frecency ON urls(frecency DESC, url_key);
CREATE INDEX urls_host ON urls(host);
CREATE INDEX urls_last_visit ON urls(last_visit);

CREATE TABLE visits (
  id INTEGER PRIMARY KEY,
  url_id INTEGER NOT NULL REFERENCES urls(id) ON DELETE CASCADE,
  time INTEGER NOT NULL,
  transition INTEGER NOT NULL
);
CREATE INDEX visits_time ON visits(time);
CREATE INDEX visits_url_id ON visits(url_id);

CREATE VIRTUAL TABLE urls_fts USING fts5(
  title, url, content='urls', content_rowid='id',
  tokenize='unicode61 remove_diacritics 2');
CREATE TRIGGER urls_fts_insert AFTER INSERT ON urls BEGIN
  INSERT INTO urls_fts(rowid, title, url) VALUES (new.id, new.title, new.url);
END;
CREATE TRIGGER urls_fts_delete AFTER DELETE ON urls BEGIN
  INSERT INTO urls_fts(urls_fts, rowid, title, url) VALUES ('delete', old.id, old.title, old.url);
END;
CREATE TRIGGER urls_fts_update AFTER UPDATE OF title, url ON urls BEGIN
  INSERT INTO urls_fts(urls_fts, rowid, title, url) VALUES ('delete', old.id, old.title, old.url);
  INSERT INTO urls_fts(rowid, title, url) VALUES (new.id, new.title, new.url);
END;

CREATE TABLE excluded_hosts (host TEXT PRIMARY KEY) WITHOUT ROWID;
CREATE TABLE meta (key TEXT PRIMARY KEY, value INTEGER NOT NULL) WITHOUT ROWID;
)sql"},
    // Version 2: sync state (SYNC-043; used by app/features/sync/collections/core/history_sync.h).
    // Nothing is recorded until sync turns tracking on (meta 'sync_tracking' = 1).
    //   sync_visits         the synced ID of a local visit (and its exact synced time/transition)
    //   sync_pages          per page (normalized URL) the merged record as the server has it
    //   sync_dirty          pages changed locally since sync last looked (filled by triggers)
    //   sync_rules          history_deletes rules (own and downloaded), applied to late visits
    //   sync_local_deletes  user deletes not turned into rules yet
    {2, R"sql(
CREATE TABLE IF NOT EXISTS sync_visits (
  visit_id INTEGER PRIMARY KEY REFERENCES visits(id) ON DELETE CASCADE,
  sync_id TEXT NOT NULL UNIQUE,
  time_us INTEGER NOT NULL,
  transition INTEGER NOT NULL,
  device_id TEXT NOT NULL DEFAULT ''
);
CREATE TABLE IF NOT EXISTS sync_pages (
  url TEXT PRIMARY KEY NOT NULL,
  record TEXT NOT NULL,
  deleted INTEGER NOT NULL DEFAULT 0,
  updated_ms INTEGER NOT NULL DEFAULT 0,
  local_title TEXT NOT NULL DEFAULT ''
) WITHOUT ROWID;
CREATE TABLE IF NOT EXISTS sync_dirty (url TEXT PRIMARY KEY NOT NULL) WITHOUT ROWID;
CREATE TABLE IF NOT EXISTS sync_rules (
  rule_id TEXT PRIMARY KEY NOT NULL,
  record TEXT NOT NULL,
  created_ms INTEGER NOT NULL,
  own INTEGER NOT NULL DEFAULT 0
) WITHOUT ROWID;
CREATE TABLE IF NOT EXISTS sync_local_deletes (
  id INTEGER PRIMARY KEY,
  kind INTEGER NOT NULL,
  url TEXT NOT NULL DEFAULT '',
  host TEXT NOT NULL DEFAULT '',
  from_ms INTEGER NOT NULL DEFAULT 0,
  to_ms INTEGER NOT NULL DEFAULT 0,
  at_ms INTEGER NOT NULL
);
CREATE TRIGGER IF NOT EXISTS sync_visit_added AFTER INSERT ON visits
WHEN (SELECT value FROM meta WHERE key = 'sync_tracking') = 1 BEGIN
  INSERT OR IGNORE INTO sync_dirty(url) SELECT url FROM urls WHERE id = new.url_id;
END;
CREATE TRIGGER IF NOT EXISTS sync_title_changed AFTER UPDATE OF title ON urls
WHEN (SELECT value FROM meta WHERE key = 'sync_tracking') = 1 BEGIN
  INSERT OR IGNORE INTO sync_dirty(url) VALUES (new.url);
END;
)sql"},
};

constexpr char kSyncTrackingOn[] = "(SELECT value FROM meta WHERE key = 'sync_tracking') = 1";

// Frecency: visits (typed ones count 3x) weighted by how recent the last visit
// was. ?1 is "now" in ms. Buckets: 4, 14, 31 and 90 days. Stored in
// urls.frecency (see RefreshFrecency).
constexpr char kFrecency[] =
    "((visit_count + 2 * typed_count) * (CASE"
    " WHEN ?1 - last_visit < 345600000 THEN 100"
    " WHEN ?1 - last_visit < 1209600000 THEN 70"
    " WHEN ?1 - last_visit < 2678400000 THEN 50"
    " WHEN ?1 - last_visit < 7776000000 THEN 30"
    " ELSE 10 END))";

constexpr char kRetentionKey[] = "retention_days";
constexpr int kCandidateLimit = 40;

std::string AsciiLower(std::string_view s) {
  std::string out(s);
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return out;
}

UrlRow ReadUrlRow(const db::Statement& s) {
  UrlRow row;
  row.id = s.ColumnInt64(0);
  row.url = s.ColumnText(1);
  row.title = s.ColumnText(2);
  row.visit_count = s.ColumnInt(3);
  row.typed_count = s.ColumnInt(4);
  row.last_visit = s.ColumnInt64(5);
  return row;
}

}  // namespace

// static
const std::vector<db::Migration>& HistoryStore::Migrations() { return kMigrations; }

// static
int64_t HistoryStore::SystemNowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

HistoryStore::HistoryStore(db::Database& db, Clock clock) : db_(db), clock_(std::move(clock)) {
  // Deleted history is overwritten instead of lingering in free pages.
  db_.Execute("PRAGMA secure_delete = ON;");
  db_.Execute("CREATE TEMP TABLE IF NOT EXISTS hist_affected (id INTEGER PRIMARY KEY);");
  LoadExcluded();
}

void HistoryStore::LoadExcluded() {
  excluded_.clear();
  auto s = db_.Prepare("SELECT host FROM excluded_hosts ORDER BY host;");
  if (!s) return;
  while (s->Step()) excluded_.push_back(s->ColumnText(0));
}

bool HistoryStore::IsExcluded(std::string_view host) const {
  for (const auto& pattern : excluded_) {
    if (HostMatches(host, pattern)) return true;
  }
  return false;
}

HistoryStore::RecordResult HistoryStore::RecordVisit(std::string_view url, Transition transition,
                                                     int64_t time, int64_t* visit_id) {
  if (!ShouldRecordUrl(url) || !IsValidUtf8(url)) return RecordResult::kSkipped;
  const std::string host = HostOf(url);
  if (!host.empty() && IsExcluded(host)) return RecordResult::kSkipped;

  db::Transaction tx(db_);
  if (!tx.active()) return RecordResult::kError;
  const int typed = transition == Transition::kTyped ? 1 : 0;
  auto upsert = db_.Prepare(
      "INSERT INTO urls(url, url_key, host, visit_count, typed_count, last_visit)"
      " VALUES (?1, ?2, ?3, 1, ?4, ?5)"
      " ON CONFLICT(url) DO UPDATE SET visit_count = visit_count + 1,"
      "   typed_count = typed_count + excluded.typed_count,"
      "   last_visit = max(last_visit, excluded.last_visit)"
      " RETURNING id;");
  if (!upsert) return RecordResult::kError;
  upsert->Bind(1, url).Bind(2, UrlKey(url)).Bind(3, host).Bind(4, typed).Bind(5, time);
  if (!upsert->Step()) return RecordResult::kError;
  const int64_t url_id = upsert->ColumnInt64(0);
  upsert.reset();

  auto visit = db_.Prepare("INSERT INTO visits(url_id, time, transition) VALUES (?1, ?2, ?3);");
  if (!visit || !visit->Bind(1, url_id).Bind(2, time).Bind(3, static_cast<int>(transition)).Run()) {
    return RecordResult::kError;
  }
  if (visit_id) *visit_id = db_.LastInsertRowId();
  if (!UpdateFrecency(url_id)) return RecordResult::kError;
  return tx.Commit() ? RecordResult::kRecorded : RecordResult::kError;
}

bool HistoryStore::UpdateFrecency(int64_t url_id) {
  auto s = db_.Prepare(std::string("UPDATE urls SET frecency = ") + kFrecency + " WHERE id = ?2;");
  return s && s->Bind(1, clock_()).Bind(2, url_id).Run();
}

bool HistoryStore::RefreshFrecency() {
  auto s = db_.Prepare(std::string("UPDATE urls SET frecency = ") + kFrecency + " WHERE frecency <> " +
                       kFrecency + ";");
  return s && s->Bind(1, clock_()).Run();
}

bool HistoryStore::SetTitle(std::string_view url, std::string_view title) {
  if (url.empty() || url.size() > kMaxUrlBytes || !IsValidUtf8(title)) return false;
  const std::string clean = TruncateUtf8(title, kMaxTitleBytes);
  // Chromium shows the URL as title while a page has none: keep it empty.
  if (clean == url) return false;
  auto s = db_.Prepare("UPDATE urls SET title = ?1 WHERE url = ?2 AND title <> ?1;");
  if (!s || !s->Bind(1, clean).Bind(2, url).Run()) return false;
  return db_.Changes() > 0;
}

SuggestResult HistoryStore::Suggest(std::string_view text, int limit) {
  SuggestResult result;
  limit = std::clamp(limit, 1, 50);
  if (text.size() > kMaxQueryBytes || !IsValidUtf8(text)) return result;
  const std::string typed = NormalizeTypedText(text);
  std::string trimmed = typed;
  while (!trimmed.empty() && (trimmed.back() == ' ' || trimmed.back() == '\t')) trimmed.pop_back();
  if (trimmed.empty()) return result;
  const bool has_space = trimmed.find_first_of(" \t") != std::string::npos;
  const bool typed_path = trimmed.find('/') != std::string::npos;

  struct Candidate {
    UrlRow row;
    std::string key;
    double score = 0;
    bool prefix = false;
  };
  std::vector<Candidate> candidates;
  std::unordered_map<int64_t, size_t> by_id;

  // 1. Prefix matches on the URL without scheme/www. Short prefixes match
  //    many rows: walk the frecency index and stop at the first matches.
  //    Longer ones are selective: use the url_key range and sort.
  if (!has_space) {
    const std::string lower = AsciiLower(trimmed);
    const std::string upper = lower + "\xF4\x8F\xBF\xBF";  // Above any UTF-8 continuation.
    const char* index = trimmed.size() <= 2 ? "urls_frecency" : "urls_url_key";
    auto s = db_.Prepare(std::string("SELECT id, url, title, visit_count, typed_count, last_visit, url_key,"
                                     " frecency FROM urls INDEXED BY ") +
                         index +
                         " WHERE url_key >= ?1 AND url_key < ?2"
                         " ORDER BY frecency DESC LIMIT ?3;");
    if (s) {
      s->Bind(1, lower).Bind(2, upper).Bind(3, kCandidateLimit);
      while (s->Step()) {
        Candidate c;
        c.row = ReadUrlRow(*s);
        c.key = s->ColumnText(6);
        c.prefix = true;
        const std::string host_part = c.key.substr(0, c.key.find('/'));
        const bool root = c.key == host_part || c.key == host_part + "/";
        c.score = s->ColumnDouble(7) * (typed_path ? 3.0 : 4.0) * (root ? 1.5 : 1.0);
        by_id[c.row.id] = candidates.size();
        candidates.push_back(std::move(c));
      }
    }
  }

  // 2. Word matches on title and URL (FTS5). A single word of one or two
  //    letters only uses prefixes: as a word query it matches too much.
  const std::string fts = BuildFtsQuery(trimmed);
  if (!fts.empty() && (trimmed.size() >= 3 || has_space)) {
    auto s = db_.Prepare(
        "SELECT id, url, title, visit_count, typed_count, last_visit, url_key, frecency"
        " FROM urls INDEXED BY urls_frecency"
        " WHERE id IN (SELECT rowid FROM urls_fts WHERE urls_fts MATCH ?1)"
        " ORDER BY frecency DESC LIMIT ?2;");
    if (s) {
      s->Bind(1, fts).Bind(2, kCandidateLimit);
      while (s->Step()) {
        const int64_t id = s->ColumnInt64(0);
        if (by_id.count(id)) continue;
        Candidate c;
        c.row = ReadUrlRow(*s);
        c.key = s->ColumnText(6);
        c.score = s->ColumnDouble(7);
        by_id[id] = candidates.size();
        candidates.push_back(std::move(c));
      }
    }
  }
  if (candidates.empty()) return result;

  std::stable_sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
    if (a.score != b.score) return a.score > b.score;
    return a.row.url.size() < b.row.url.size();
  });

  // 3. Inline autocomplete from the best prefix match (OMN-002). Without a
  //    '/' in the input, complete the host only ("git" -> "github.com") and
  //    open the site root; with a '/', complete the whole URL.
  const bool trailing_space = trimmed.size() != typed.size();
  if (!has_space && !trailing_space) {
    for (size_t i = 0; i < candidates.size(); ++i) {
      const Candidate& c = candidates[i];
      if (!c.prefix) continue;
      std::string target;
      std::string url;
      if (typed_path) {
        target = c.key;
        url = c.row.url;
      } else {
        target = c.key.substr(0, c.key.find_first_of("/?#"));
        const size_t scheme_end = c.row.url.find("://");
        if (scheme_end != std::string::npos) {
          const size_t host_end = c.row.url.find_first_of("/?#", scheme_end + 3);
          url = c.row.url.substr(0, host_end) + "/";
        }
      }
      if (target.size() > trimmed.size() && !url.empty()) {
        result.inline_completion = target.substr(trimmed.size());
        result.inline_url = url;
        // The row Enter opens comes first.
        if (i != 0) std::rotate(candidates.begin(), candidates.begin() + i, candidates.begin() + i + 1);
      }
      break;
    }
  }

  for (auto& c : candidates) {
    if (static_cast<int>(result.items.size()) >= limit) break;
    result.items.push_back(std::move(c.row));
  }
  return result;
}

SearchPage HistoryStore::Search(std::string_view query, int64_t before_time, int64_t before_id,
                                int limit) {
  SearchPage page;
  limit = std::clamp(limit, 1, 500);
  if (query.size() > kMaxQueryBytes || !IsValidUtf8(query)) return page;
  std::string_view q = query;
  while (!q.empty() && (q.front() == ' ' || q.front() == '\t')) q.remove_prefix(1);
  while (!q.empty() && (q.back() == ' ' || q.back() == '\t')) q.remove_suffix(1);
  const std::string fts = BuildFtsQuery(q);
  if (!q.empty() && fts.empty()) return page;  // Only punctuation: nothing matches.

  if (before_time < 0) {
    before_time = std::numeric_limits<int64_t>::max();
    before_id = std::numeric_limits<int64_t>::max();
  }
  std::string sql =
      "SELECT v.id, u.url, u.title, v.time FROM visits v JOIN urls u ON u.id = v.url_id"
      " WHERE (v.time < ?1 OR (v.time = ?1 AND v.id < ?2))";
  if (!fts.empty()) sql += " AND u.id IN (SELECT rowid FROM urls_fts WHERE urls_fts MATCH ?4)";
  sql += " ORDER BY v.time DESC, v.id DESC LIMIT ?3;";
  auto s = db_.Prepare(sql);
  if (!s) return page;
  s->Bind(1, before_time).Bind(2, before_id).Bind(3, limit + 1);
  if (!fts.empty()) s->Bind(4, fts);
  while (s->Step()) {
    if (static_cast<int>(page.items.size()) == limit) {
      page.has_more = true;
      break;
    }
    VisitRow row;
    row.id = s->ColumnInt64(0);
    row.url = s->ColumnText(1);
    row.title = s->ColumnText(2);
    row.time = s->ColumnInt64(3);
    page.items.push_back(std::move(row));
  }
  return page;
}

std::vector<TopSite> HistoryStore::TopSites(int limit) {
  std::vector<TopSite> out;
  limit = std::clamp(limit, 1, 100);
  auto s = db_.Prepare(
      "SELECT url, title, visit_count, host FROM urls INDEXED BY urls_frecency"
      " WHERE last_visit >= ?1 ORDER BY frecency DESC LIMIT 300;");
  if (!s) return out;
  s->Bind(1, clock_() - 90 * kMsPerDay);
  std::unordered_set<std::string> hosts;
  while (s->Step() && static_cast<int>(out.size()) < limit) {
    std::string host = s->ColumnText(3);
    if (!host.empty() && !hosts.insert(host.rfind("www.", 0) == 0 ? host.substr(4) : host).second) {
      continue;
    }
    out.push_back({s->ColumnText(0), s->ColumnText(1), s->ColumnInt(2)});
  }
  return out;
}

bool HistoryStore::RecomputeAffected() {
  auto frecency = db_.Prepare(std::string("UPDATE urls SET frecency = ") + kFrecency +
                              " WHERE id IN (SELECT id FROM temp.hist_affected);");
  return db_.Execute(
             "UPDATE urls SET"
             " visit_count = (SELECT COUNT(*) FROM visits WHERE url_id = urls.id),"
             " typed_count = (SELECT COUNT(*) FROM visits WHERE url_id = urls.id AND transition = 1),"
             " last_visit = COALESCE((SELECT MAX(time) FROM visits WHERE url_id = urls.id), 0)"
             " WHERE id IN (SELECT id FROM temp.hist_affected);") &&
         frecency && frecency->Bind(1, clock_()).Run() &&
         db_.Execute(
             "DELETE FROM urls WHERE visit_count = 0 AND id IN (SELECT id FROM temp.hist_affected);") &&
         db_.Execute("DELETE FROM temp.hist_affected;");
}

void HistoryStore::Checkpoint() {
  // Moves the deletes into the main file and empties the WAL, so removed
  // history does not stay readable in history.db-wal.
  db_.Execute("PRAGMA wal_checkpoint(TRUNCATE);");
}

void HistoryStore::NoteDeleteForSync(int kind, std::string_view url, std::string_view host, int64_t from_ms,
                                     int64_t to_ms) {
  if (!record_sync_deletes_) return;
  auto s = db_.Prepare(std::string("INSERT INTO sync_local_deletes(kind, url, host, from_ms, to_ms, at_ms) "
                                   "SELECT ?1, ?2, ?3, ?4, ?5, ?6 WHERE ") +
                       kSyncTrackingOn + ";");
  // std::string: an empty string_view may have no data and would bind NULL.
  if (s) {
    s->Bind(1, kind).Bind(2, std::string(url)).Bind(3, std::string(host)).Bind(4, from_ms).Bind(5, to_ms)
        .Bind(6, clock_()).Run();
  }
}

bool HistoryStore::DeleteUrl(std::string_view url) {
  if (url.empty() || url.size() > kMaxUrlBytes) return true;
  auto s = db_.Prepare("DELETE FROM urls WHERE url = ?1;");  // Visits cascade.
  if (!s || !s->Bind(1, url).Run()) return false;
  if (db_.Changes() > 0) Checkpoint();
  NoteDeleteForSync(1, url, {}, 0, clock_() + 1);
  return true;
}

bool HistoryStore::DeleteVisits(const std::vector<int64_t>& visit_ids) {
  if (visit_ids.empty()) return true;
  // For sync: each deleted visit becomes a rule for its URL at its exact time.
  std::vector<std::pair<std::string, int64_t>> deleted;
  if (record_sync_deletes_) {
    auto q = db_.Prepare("SELECT u.url, v.time FROM visits v JOIN urls u ON u.id = v.url_id WHERE v.id = ?1;");
    for (const int64_t id : visit_ids) {
      if (!q) break;
      q->Reset();
      if (q->Bind(1, id).Step()) deleted.emplace_back(q->ColumnText(0), q->ColumnInt64(1));
    }
  }
  if (!DeleteVisitsById(visit_ids)) return false;
  for (const auto& [url, time] : deleted) NoteDeleteForSync(1, url, {}, time, time + 1);
  return true;
}

bool HistoryStore::DeleteVisitsById(const std::vector<int64_t>& visit_ids) {
  db::Transaction tx(db_);
  if (!tx.active() || !db_.Execute("DELETE FROM temp.hist_affected;")) return false;
  auto mark = db_.Prepare("INSERT OR IGNORE INTO temp.hist_affected SELECT url_id FROM visits WHERE id = ?1;");
  auto del = db_.Prepare("DELETE FROM visits WHERE id = ?1;");
  if (!mark || !del) return false;
  for (const int64_t id : visit_ids) {
    if (!mark->Bind(1, id).Run() || !del->Bind(1, id).Run()) return false;
    mark->Reset();
    del->Reset();
  }
  if (!RecomputeAffected() || !tx.Commit()) return false;
  Checkpoint();
  return true;
}

bool HistoryStore::DeleteVisitsInRange(int64_t from, int64_t to_exclusive) {
  if (from >= to_exclusive) return true;
  db::Transaction tx(db_);
  if (!tx.active() || !db_.Execute("DELETE FROM temp.hist_affected;")) return false;
  auto mark = db_.Prepare(
      "INSERT OR IGNORE INTO temp.hist_affected SELECT url_id FROM visits WHERE time >= ?1 AND time < ?2;");
  if (!mark || !mark->Bind(1, from).Bind(2, to_exclusive).Run()) return false;
  auto del = db_.Prepare("DELETE FROM visits WHERE time >= ?1 AND time < ?2;");
  if (!del || !del->Bind(1, from).Bind(2, to_exclusive).Run()) return false;
  const bool changed = db_.Changes() > 0;
  if (!RecomputeAffected() || !tx.Commit()) return false;
  if (changed) Checkpoint();
  return true;
}

bool HistoryStore::DeleteRange(int64_t from, int64_t to) {
  if (to == std::numeric_limits<int64_t>::max()) to = std::numeric_limits<int64_t>::max() - 1;
  if (!DeleteVisitsInRange(from, to + 1)) return false;
  NoteDeleteForSync(3, {}, {}, from, to + 1);
  return true;
}

bool HistoryStore::DeleteHost(std::string_view host) {
  if (host.empty() || host.size() > kMaxHostBytes) return true;
  auto s = db_.Prepare(
      "DELETE FROM urls WHERE host = ?1"
      " OR (length(host) > length(?2) AND substr(host, -length(?2)) = ?2);");
  if (!s || !s->Bind(1, host).Bind(2, "." + std::string(host)).Run()) return false;
  if (db_.Changes() > 0) Checkpoint();
  NoteDeleteForSync(2, {}, host, 0, clock_() + 1);
  return true;
}

bool HistoryStore::ClearAll() {
  db::Transaction tx(db_);
  if (!tx.active() || !db_.Execute("DELETE FROM visits; DELETE FROM urls;") ||
      !db_.Execute("INSERT INTO urls_fts(urls_fts) VALUES ('rebuild');") || !tx.Commit()) {
    return false;
  }
  Checkpoint();
  NoteDeleteForSync(4, {}, {}, 0, clock_() + 1);
  return true;
}

int HistoryStore::RetentionDays() {
  auto s = db_.Prepare("SELECT value FROM meta WHERE key = ?1;");
  if (!s || !s->Bind(1, kRetentionKey).Step()) return kDefaultRetentionDays;
  return std::clamp(s->ColumnInt(0), 0, kMaxRetentionDays);
}

bool HistoryStore::SetRetentionDays(int days) {
  if (days < 0 || days > kMaxRetentionDays) return false;
  auto s = db_.Prepare(
      "INSERT INTO meta(key, value) VALUES (?1, ?2)"
      " ON CONFLICT(key) DO UPDATE SET value = excluded.value;");
  return s && s->Bind(1, kRetentionKey).Bind(2, days).Run();
}

bool HistoryStore::PruneExpired() {
  const int days = RetentionDays();
  if (days == 0) return true;
  const int64_t cutoff = clock_() - static_cast<int64_t>(days) * kMsPerDay;
  auto any = db_.Prepare("SELECT 1 FROM visits WHERE time < ?1 LIMIT 1;");
  if (!any) return false;
  if (!any->Bind(1, cutoff).Step()) return any->ok();
  any.reset();
  return DeleteVisitsInRange(std::numeric_limits<int64_t>::min(), cutoff);
}

bool HistoryStore::AddExcludedHost(std::string_view host) {
  if (host.empty() || host.size() > kMaxHostBytes) return false;
  if (std::find(excluded_.begin(), excluded_.end(), host) != excluded_.end()) return true;
  if (excluded_.size() >= kMaxExcludedHosts) return false;
  auto s = db_.Prepare("INSERT OR IGNORE INTO excluded_hosts(host) VALUES (?1);");
  if (!s || !s->Bind(1, host).Run()) return false;
  LoadExcluded();
  return true;
}

bool HistoryStore::RemoveExcludedHost(std::string_view host) {
  auto s = db_.Prepare("DELETE FROM excluded_hosts WHERE host = ?1;");
  if (!s || !s->Bind(1, host).Run()) return false;
  LoadExcluded();
  return true;
}

int64_t HistoryStore::UrlCount() {
  auto s = db_.Prepare("SELECT COUNT(*) FROM urls;");
  return s && s->Step() ? s->ColumnInt64(0) : -1;
}

int64_t HistoryStore::VisitCount() {
  auto s = db_.Prepare("SELECT COUNT(*) FROM visits;");
  return s && s->Step() ? s->ColumnInt64(0) : -1;
}

}  // namespace veyra::history
