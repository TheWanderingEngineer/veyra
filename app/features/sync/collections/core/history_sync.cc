#include "app/features/sync/collections/core/history_sync.h"

#include <algorithm>
#include <limits>
#include <map>
#include <set>
#include <utility>

#include "app/features/history/core/history_store.h"
#include "app/features/history/core/history_sync_access.h"
#include "app/features/sync/collections/core/merge.h"
#include "app/features/sync/collections/core/sync_util.h"
#include "app/services/db/database.h"

namespace veyra::sync {
namespace {

using history::HistoryStore;

constexpr int kOwnSent = 1;    // sync_rules.own: this device's rule, handed to the engine
constexpr int kOwnUnsent = 2;  // this device's rule, not handed over yet

uint64_t Fnv64(std::string_view s) {
  uint64_t h = 1469598103934665603ULL;
  for (char c : s) {
    h ^= static_cast<uint8_t>(c);
    h *= 1099511628211ULL;
  }
  return h;
}

std::string ContentKey(const pb::HistoryDeleteRule& rule) {
  pb::PlainRecord r;
  r.history_delete = rule;
  r.history_delete->unknown.clear();
  const uint64_t h = Fnv64(pb::EncodeToString(r));
  std::string bytes(8, '\0');
  for (int i = 0; i < 8; ++i) bytes[i] = static_cast<char>((h >> (8 * i)) & 0xFF);
  return "c" + HexEncode(bytes);
}

// How a rule is identified: its rule_id (rules written since round 12), else its content (older
// rules carry no ID). Content keys start with 'c' followed by 16 hex digits, so they never equal a
// 32-character rule ID.
std::string RuleKey(const pb::HistoryDeleteRule& rule) {
  return IsHexId(rule.rule_id) ? rule.rule_id : ContentKey(rule);
}

struct PageRow {
  bool exists = false;
  pb::PlainRecord record;
  std::string local_title;
};

PageRow LoadPage(db::Database& db, const std::string& url) {
  PageRow row;
  auto s = db.Prepare("SELECT record, local_title FROM sync_pages WHERE url = ?;");
  if (!s || !s->Bind(1, url).Step()) return row;
  std::string bytes;
  if (!HexDecode(s->ColumnText(0), &bytes) || !pb::Decode(bytes, &row.record) || !row.record.history) return row;
  row.exists = true;
  row.local_title = s->ColumnText(1);
  return row;
}

void SavePage(db::Database& db, const std::string& url, const pb::PlainRecord& record, const std::string& local_title,
              int64_t now_ms) {
  auto s = db.Prepare(
      "INSERT OR REPLACE INTO sync_pages(url, record, deleted, updated_ms, local_title) VALUES (?, ?, ?, ?, ?);");
  if (s) {
    s->Bind(1, url)
        .Bind(2, HexEncode(pb::EncodeToString(record)))
        .Bind(3, record.deleted ? 1 : 0)
        .Bind(4, now_ms)
        .Bind(5, local_title)
        .Run();
  }
}

// Local rows of the page |url| (normalized): the exact URL and fragment variants.
constexpr char kPageMatch[] = "(u.url = ?1 OR substr(u.url, 1, length(?1) + 1) = ?1 || '#')";

std::string LocalTitle(db::Database& db, const std::string& url) {
  auto s = db.Prepare(std::string("SELECT u.title FROM urls u WHERE ") + kPageMatch +
                      " ORDER BY (u.url = ?1) DESC, u.last_visit DESC LIMIT 1;");
  return s && s->Bind(1, url).Step() ? s->ColumnText(0) : std::string();
}

bool UrlRowExists(db::Database& db, const std::string& url) {
  auto s = db.Prepare("SELECT 1 FROM urls WHERE url = ?;");
  return s && s->Bind(1, url).Step();
}

bool KnownVisit(db::Database& db, const std::string& sync_id_hex) {
  auto s = db.Prepare("SELECT 1 FROM sync_visits WHERE sync_id = ?;");
  return s && s->Bind(1, sync_id_hex).Step();
}

// Header fields of two page records compared without their stamps.
bool SameContent(const pb::PlainRecord& a, const pb::PlainRecord& b) {
  pb::PlainRecord x = a, y = b;
  x.hlc = y.hlc = 0;
  x.device_id.clear();
  y.device_id.clear();
  x.schema = y.schema = 0;
  return pb::EncodeToString(x) == pb::EncodeToString(y);
}

pb::PlainRecord EmptyPage(const std::string& url) {
  pb::PlainRecord r;
  r.schema = kRecordSchema;
  r.deleted = true;
  r.history.emplace().url = url;
  return r;
}

int64_t RetentionCutoffMs(HistoryStore& store, int64_t now_ms) {
  const int days = store.RetentionDays();
  return days == 0 ? std::numeric_limits<int64_t>::min() : now_ms - static_cast<int64_t>(days) * history::kMsPerDay;
}

}  // namespace

uint32_t ToSyncTransition(int local) {
  switch (static_cast<history::Transition>(local)) {
    case history::Transition::kTyped: return 1;       // TYPED
    case history::Transition::kLink: return 0;        // LINK
    case history::Transition::kBackForward: return 0;  // a qualifier in Chromium; core LINK
    default: return 6;                                // AUTO_TOPLEVEL
  }
}

int FromSyncTransition(uint32_t sync) {
  switch (sync & 0xFF) {
    case 1: case 2: case 5: case 9: case 10: return static_cast<int>(history::Transition::kTyped);
    case 0: case 7: return static_cast<int>(history::Transition::kLink);
    default: return static_cast<int>(history::Transition::kOther);
  }
}

HistorySyncCore::HistorySyncCore(db::Database& db) : db_(db) {}
HistorySyncCore::~HistorySyncCore() = default;

void HistorySyncCore::EnableTracking() {
  db_.Execute("INSERT OR REPLACE INTO meta(key, value) VALUES ('sync_tracking', 1);");
}

int64_t HistorySyncCore::DirtyCount() {
  auto s = db_.Prepare("SELECT COUNT(*) FROM sync_dirty;");
  return s && s->Step() ? s->ColumnInt64(0) : -1;
}

std::vector<pb::HistoryDeleteRule> HistorySyncCore::Rules(int64_t now_ms) {
  if (auto d = db_.Prepare("DELETE FROM sync_rules WHERE created_ms < ?;")) {
    d->Bind(1, now_ms - kHistoryRuleRetentionMs).Run();
  }
  std::vector<pb::HistoryDeleteRule> out;
  auto s = db_.Prepare("SELECT record FROM sync_rules;");
  if (!s) return out;
  while (s->Step()) {
    std::string bytes;
    pb::PlainRecord r;
    if (HexDecode(s->ColumnText(0), &bytes) && pb::Decode(bytes, &r) && r.history_delete) {
      out.push_back(*r.history_delete);
    }
  }
  return out;
}

void HistorySyncCore::MarkPagesForRule(const pb::HistoryDeleteRule& rule) {
  if (rule.kind == pb::HistoryDeleteRule::kUrl) {
    const std::string url = NormalizeHistoryUrl(rule.url);
    if (auto s = db_.Prepare("INSERT OR IGNORE INTO sync_dirty(url) VALUES (?);")) s->Bind(1, url).Run();
    return;
  }
  auto pages = db_.Prepare("SELECT url FROM sync_pages WHERE deleted = 0;");
  auto mark = db_.Prepare("INSERT OR IGNORE INTO sync_dirty(url) VALUES (?);");
  if (!pages || !mark) return;
  std::vector<std::string> urls;
  while (pages->Step()) urls.push_back(pages->ColumnText(0));
  for (const std::string& url : urls) {
    if (rule.kind == pb::HistoryDeleteRule::kHost && !HostMatchesRule(HostOfUrl(url), rule.host)) continue;
    mark->Reset();
    mark->Bind(1, url).Run();
  }
}

bool HistorySyncCore::ApplyRuleLocally(const pb::HistoryDeleteRule& rule) {
  std::string where;
  switch (rule.kind) {
    case pb::HistoryDeleteRule::kUrl: where = kPageMatch; break;
    case pb::HistoryDeleteRule::kHost: where = "(u.host = ?2 OR substr(u.host, -length(?3)) = ?3)"; break;
    case pb::HistoryDeleteRule::kTimeRange:
    case pb::HistoryDeleteRule::kAll: where = "1"; break;
    default: return false;
  }
  auto s = db_.Prepare(
      "SELECT v.id, u.url, u.host, IFNULL(sv.time_us, v.time * 1000) FROM visits v JOIN urls u ON u.id = v.url_id "
      "LEFT JOIN sync_visits sv ON sv.visit_id = v.id WHERE " +
      where + " AND v.time >= ?4 / 1000 - 1 AND coalesce(?1, ?2, ?3, 1) IS NOT NULL;");
  if (!s) return false;
  const std::string url = NormalizeHistoryUrl(rule.url);
  s->Bind(1, url).Bind(2, rule.host).Bind(3, "." + rule.host).Bind(4, rule.from_us);
  std::vector<int64_t> ids;
  std::set<std::string> pages;
  while (s->Step()) {
    const std::string page = NormalizeHistoryUrl(s->ColumnText(1));
    if (!RuleMatches(rule, page, HostOfUrl(page), s->ColumnInt64(3))) continue;
    ids.push_back(s->ColumnInt64(0));
    pages.insert(page);
  }
  s.reset();
  if (ids.empty()) return false;
  HistoryStore store(db_);
  store.set_record_sync_deletes(false);  // Downloaded rule: no new local delete.
  for (size_t i = 0; i < ids.size(); i += 500) {
    std::vector<int64_t> chunk(ids.begin() + static_cast<std::ptrdiff_t>(i),
                               ids.begin() + static_cast<std::ptrdiff_t>(std::min(ids.size(), i + 500)));
    store.DeleteVisits(chunk);
  }
  if (auto mark = db_.Prepare("INSERT OR IGNORE INTO sync_dirty(url) VALUES (?);")) {
    for (const std::string& p : pages) {
      mark->Reset();
      mark->Bind(1, p).Run();
    }
  }
  return true;
}

std::vector<HistorySyncCore::Rule> HistorySyncCore::FlushRules(const SyncStamp& st, bool take_unsent) {
  EnableTracking();
  struct Pending {
    int64_t id;
    int kind;
    std::string url, host;
    int64_t from_ms, to_ms;
  };
  std::vector<Pending> pending;
  if (auto s = db_.Prepare("SELECT id, kind, url, host, from_ms, to_ms FROM sync_local_deletes ORDER BY id;")) {
    while (s->Step()) {
      pending.push_back({s->ColumnInt64(0), s->ColumnInt(1), s->ColumnText(2), s->ColumnText(3), s->ColumnInt64(4),
                         s->ColumnInt64(5)});
    }
  }
  for (const Pending& p : pending) {
    pb::PlainRecord r;
    r.schema = kRecordSchema;
    r.hlc = st.hlc;
    r.device_id = st.device_id;
    pb::HistoryDeleteRule& rule = r.history_delete.emplace();
    rule.kind = p.kind;
    if (p.kind == pb::HistoryDeleteRule::kUrl) rule.url = NormalizeHistoryUrl(p.url);
    if (p.kind == pb::HistoryDeleteRule::kHost) rule.host = p.host;
    rule.from_us = p.from_ms > 0 ? p.from_ms * 1000 : 0;
    rule.to_us = p.to_ms > 0 ? p.to_ms * 1000 : 0;
    rule.created_hlc = st.hlc;
    rule.rule_id = NewHexId();  // also the record's natural ID
    if (auto ins = db_.Prepare("INSERT OR IGNORE INTO sync_rules(rule_id, record, created_ms, own) VALUES (?, ?, ?, ?);")) {
      ins->Bind(1, rule.rule_id).Bind(2, HexEncode(pb::EncodeToString(r))).Bind(3, st.now_ms).Bind(4, kOwnUnsent).Run();
    }
    MarkPagesForRule(rule);
    if (auto del = db_.Prepare("DELETE FROM sync_local_deletes WHERE id = ?;")) del->Bind(1, p.id).Run();
  }
  std::vector<Rule> out;
  if (!take_unsent) return out;
  auto s = db_.Prepare("SELECT rule_id, record, created_ms FROM sync_rules WHERE own = ?;");
  if (!s) return out;
  s->Bind(1, kOwnUnsent);
  while (s->Step()) {
    Rule rule;
    rule.id = s->ColumnText(0);
    std::string bytes;
    if (!HexDecode(s->ColumnText(1), &bytes) || !pb::Decode(bytes, &rule.record)) continue;
    const int64_t left_ms = s->ColumnInt64(2) + kHistoryRuleRetentionMs - st.now_ms;
    rule.ttl_seconds = static_cast<uint32_t>(std::max<int64_t>(1, left_ms / 1000));
    out.push_back(std::move(rule));
  }
  s.reset();
  if (auto u = db_.Prepare("UPDATE sync_rules SET own = ? WHERE own = ?;")) u->Bind(1, kOwnSent).Bind(2, kOwnUnsent).Run();
  return out;
}

bool HistorySyncCore::BuildPage(const std::string& url, const pb::PlainRecord* remote, const SyncStamp& st,
                                const std::vector<pb::HistoryDeleteRule>& rules, pb::PlainRecord* merged_out,
                                bool* upload) {
  *upload = false;
  if (url.empty()) return false;
  PageRow row = LoadPage(db_, url);
  const pb::PlainRecord shadow = row.exists ? row.record : EmptyPage(url);

  // The local copy: this device's visits (IDs assigned on first sync) and a changed title.
  pb::PlainRecord local = EmptyPage(url);
  local.hlc = 0;
  pb::HistoryPage& lp = *local.history;
  const std::string title_now = LocalTitle(db_, url);
  if (!title_now.empty() && title_now != row.local_title) lp.title = Lww(title_now, st.hlc, st.device_id);
  {
    auto q = db_.Prepare(std::string("SELECT v.id, v.time, v.transition, sv.sync_id, sv.time_us, sv.transition, "
                                     "sv.device_id FROM visits v JOIN urls u ON u.id = v.url_id LEFT JOIN sync_visits sv "
                                     "ON sv.visit_id = v.id WHERE ") +
                         kPageMatch + " AND v.time >= ?2 ORDER BY v.time DESC LIMIT 400;");
    auto add = db_.Prepare(
        "INSERT OR IGNORE INTO sync_visits(visit_id, sync_id, time_us, transition, device_id) VALUES (?, ?, ?, ?, ?);");
    if (q && add) {
      q->Bind(1, url).Bind(2, st.now_ms - kMaxSyncedVisitAgeMs);
      struct NewVisit {
        int64_t id;
        pb::Visit v;
      };
      std::vector<NewVisit> fresh;
      while (q->Step()) {
        pb::Visit v;
        if (!q->ColumnIsNull(3)) {
          if (!HexDecode(q->ColumnText(3), &v.visit_id)) continue;
          v.time_us = q->ColumnInt64(4);
          v.transition = static_cast<uint32_t>(q->ColumnInt64(5));
          v.device_id = q->ColumnText(6);
          lp.visits.push_back(std::move(v));
        } else {
          v.visit_id = RandomBytes(16);
          v.time_us = q->ColumnInt64(1) * 1000;
          v.transition = ToSyncTransition(q->ColumnInt(2));
          v.device_id = st.device_id;
          fresh.push_back({q->ColumnInt64(0), v});
        }
      }
      q.reset();
      for (NewVisit& f : fresh) {
        add->Reset();
        add->Bind(1, f.id)
            .Bind(2, HexEncode(f.v.visit_id))
            .Bind(3, f.v.time_us)
            .Bind(4, static_cast<int64_t>(f.v.transition))
            .Bind(5, f.v.device_id);
        if (add->Run()) lp.visits.push_back(std::move(f.v));
      }
    }
  }

  pb::PlainRecord merged = MergeHistory(shadow, local, rules, st.now_ms);
  if (remote) merged = MergeHistory(merged, *remote, rules, st.now_ms);

  // Downloaded visits and title into the local history.
  bool local_changed = false;
  if (!merged.deleted) {
    if (!store_) {
      store_ = std::make_unique<HistoryStore>(db_);
      store_->set_record_sync_deletes(false);
    }
    HistoryStore& store = *store_;
    const int64_t cutoff = RetentionCutoffMs(store, st.now_ms);
    auto add = db_.Prepare(
        "INSERT OR IGNORE INTO sync_visits(visit_id, sync_id, time_us, transition, device_id) VALUES (?, ?, ?, ?, ?);");
    for (const pb::Visit& v : merged.history->visits) {
      const std::string hex = HexEncode(v.visit_id);
      if (KnownVisit(db_, hex)) continue;
      const int64_t ms = v.time_us / 1000;
      if (ms < cutoff) continue;
      int64_t visit_row = 0;
      if (store.RecordVisit(url, static_cast<history::Transition>(FromSyncTransition(v.transition)), ms, &visit_row) !=
          HistoryStore::RecordResult::kRecorded) {
        continue;
      }
      local_changed = true;
      if (add) {
        add->Reset();
        add->Bind(1, visit_row).Bind(2, hex).Bind(3, v.time_us).Bind(4, static_cast<int64_t>(v.transition)).Bind(5, v.device_id).Run();
      }
    }
    if (merged.history->title && UrlRowExists(db_, url) && LocalTitle(db_, url) != merged.history->title->value &&
        store.SetTitle(url, merged.history->title->value)) {
      local_changed = true;
    }
  }

  // Compare with the server's copy, both trimmed at our clock, the server's copy without applying
  // the delete rules: visits a rule removed must disappear from the server too.
  std::optional<pb::PlainRecord> server;
  if (remote) {
    server = *remote;
  } else if (row.exists) {
    server = row.record;
  }
  if (server) NormalizeHistory(&*server, {}, st.now_ms);
  if (!server ? !merged.deleted : !SameContent(merged, *server)) {
    *upload = true;
    merged.hlc = st.hlc;
    merged.device_id = st.device_id;
    merged.schema = kRecordSchema;
  } else if (server) {
    merged = *server;
  }
  if (server || !merged.deleted) SavePage(db_, url, merged, LocalTitle(db_, url), st.now_ms);
  *merged_out = std::move(merged);
  return local_changed;
}

std::vector<pb::PlainRecord> HistorySyncCore::FlushPages(const SyncStamp& st) {
  EnableTracking();
  const std::vector<pb::HistoryDeleteRule> rules = Rules(st.now_ms);
  std::vector<std::string> raw;
  if (auto s = db_.Prepare("SELECT url FROM sync_dirty;")) {
    while (s->Step()) raw.push_back(s->ColumnText(0));
  }
  std::set<std::string> pages;
  for (const std::string& u : raw) {
    const std::string n = NormalizeHistoryUrl(u);
    // Workspace documents (veyra://kanban/?id=..., WRK-001) live on this device only: never uploaded.
    if (!n.empty() && n.rfind("veyra://", 0) != 0) pages.insert(n);
  }
  std::vector<pb::PlainRecord> out;
  for (const std::string& url : pages) {
    pb::PlainRecord merged;
    bool upload = false;
    BuildPage(url, nullptr, st, rules, &merged, &upload);
    if (upload) out.push_back(std::move(merged));
  }
  if (auto del = db_.Prepare("DELETE FROM sync_dirty WHERE url = ?;")) {
    for (const std::string& u : raw) {
      del->Reset();
      del->Bind(1, u).Run();
    }
  }
  return out;
}

HistorySyncCore::ApplyResult HistorySyncCore::ApplyPages(const std::vector<pb::PlainRecord>& records,
                                                        const SyncStamp& st) {
  ApplyResult result;
  FlushRules(st, false);
  std::map<std::string, pb::PlainRecord> upload;
  for (pb::PlainRecord& r : FlushPages(st)) upload[r.history->url] = std::move(r);
  const std::vector<pb::HistoryDeleteRule> rules = Rules(st.now_ms);
  for (const pb::PlainRecord& in : records) {
    if (!in.history) continue;
    const std::string url = NormalizeHistoryUrl(in.history->url);
    if (url.empty()) continue;
    pb::PlainRecord remote = in;
    remote.history->url = url;
    pb::PlainRecord merged;
    bool up = false;
    if (BuildPage(url, &remote, st, rules, &merged, &up)) result.local_changed = true;
    if (up) {
      upload[url] = std::move(merged);
    } else {
      upload.erase(url);
    }
  }
  // Pages the new local visits marked (downloaded visits fire the triggers) are processed.
  if (auto s = db_.Prepare("DELETE FROM sync_dirty;")) s->Run();
  for (auto& [url, r] : upload) result.upload.push_back(std::move(r));
  return result;
}

HistorySyncCore::ApplyResult HistorySyncCore::ApplyRules(const std::vector<pb::PlainRecord>& records,
                                                        const SyncStamp& st) {
  ApplyResult result;
  EnableTracking();
  std::set<std::string> known;
  if (auto s = db_.Prepare("SELECT record FROM sync_rules;")) {
    while (s->Step()) {
      std::string bytes;
      pb::PlainRecord r;
      if (HexDecode(s->ColumnText(0), &bytes) && pb::Decode(bytes, &r) && r.history_delete) {
        known.insert(RuleKey(*r.history_delete));
      }
    }
  }
  for (const pb::PlainRecord& in : records) {
    if (!in.history_delete || in.deleted) continue;  // Expired rules disappear by TTL.
    const pb::HistoryDeleteRule& rule = *in.history_delete;
    const std::string key = RuleKey(rule);
    if (!known.insert(key).second) continue;
    int64_t created = HlcPhysicalMs(rule.created_hlc ? rule.created_hlc : in.hlc);
    if (created <= 0 || created > st.now_ms) created = st.now_ms;
    if (created < st.now_ms - kHistoryRuleRetentionMs) continue;
    if (auto ins = db_.Prepare("INSERT OR IGNORE INTO sync_rules(rule_id, record, created_ms, own) VALUES (?, ?, ?, 0);")) {
      ins->Bind(1, key).Bind(2, HexEncode(pb::EncodeToString(in))).Bind(3, created).Run();
    }
    if (ApplyRuleLocally(rule)) result.local_changed = true;
    MarkPagesForRule(rule);
  }
  return result;
}

std::vector<pb::PlainRecord> HistorySyncCore::CollectAllPages(const SyncStamp& st) {
  EnableTracking();
  FlushRules(st, false);
  const std::vector<pb::HistoryDeleteRule> rules = Rules(st.now_ms);
  std::set<std::string> pages;
  if (auto s = db_.Prepare("SELECT url FROM urls WHERE last_visit >= ?;")) {
    s->Bind(1, st.now_ms - kMaxSyncedVisitAgeMs);
    while (s->Step()) {
      const std::string n = NormalizeHistoryUrl(s->ColumnText(0));
      if (!n.empty()) pages.insert(n);
    }
  }
  if (auto s = db_.Prepare("SELECT url FROM sync_pages WHERE deleted = 0 OR updated_ms >= ?;")) {
    s->Bind(1, st.now_ms - kTombstoneRetentionMs);
    while (s->Step()) pages.insert(s->ColumnText(0));
  }
  std::vector<pb::PlainRecord> out;
  for (const std::string& url : pages) {
    pb::PlainRecord merged;
    bool upload = false;
    BuildPage(url, nullptr, st, rules, &merged, &upload);
    if (!merged.deleted || LoadPage(db_, url).exists) out.push_back(std::move(merged));
  }
  if (auto s = db_.Prepare("DELETE FROM sync_dirty;")) s->Run();
  return out;
}

std::vector<HistorySyncCore::Rule> HistorySyncCore::CollectAllRules(const SyncStamp& st) {
  FlushRules(st, false);
  Rules(st.now_ms);  // Drops expired ones.
  std::vector<Rule> out;
  auto s = db_.Prepare("SELECT rule_id, record, created_ms FROM sync_rules WHERE own <> 0;");
  if (!s) return out;
  while (s->Step()) {
    Rule rule;
    rule.id = s->ColumnText(0);
    std::string bytes;
    if (!HexDecode(s->ColumnText(1), &bytes) || !pb::Decode(bytes, &rule.record)) continue;
    const int64_t left_ms = s->ColumnInt64(2) + kHistoryRuleRetentionMs - st.now_ms;
    rule.ttl_seconds = static_cast<uint32_t>(std::max<int64_t>(1, left_ms / 1000));
    out.push_back(std::move(rule));
  }
  s.reset();
  if (auto u = db_.Prepare("UPDATE sync_rules SET own = ? WHERE own = ?;")) u->Bind(1, kOwnSent).Bind(2, kOwnUnsent).Run();
  return out;
}

// ------------------------------------------------------------------ adapters

namespace {

// State shared by the "history" and "history_deletes" adapters (one local-change observer, one
// flush that turns deletes into rules before pages are rebuilt).
class HistorySyncShared : public std::enable_shared_from_this<HistorySyncShared> {
 public:
  HistorySyncShared(std::function<history::HistorySyncAccess*()> find_access, AdapterEnv env)
      : find_access_(std::move(find_access)), env_(std::move(env)) {}

  struct Side {
    bool started = false;
    std::function<void(OutgoingRecord)> sink;
  };
  Side pages;
  Side rules;
  SyncClock* clock = nullptr;
  AdapterEnv& env() { return env_; }

  history::HistorySyncAccess* Access() {
    history::HistorySyncAccess* access = find_access_ ? find_access_() : nullptr;
    const bool started = pages.started || rules.started;
    if (started && access && access != observed_) {
      observed_ = access;
      std::weak_ptr<HistorySyncShared> weak = weak_from_this();
      access->SetLocalChangeObserver([weak] {
        if (auto self = weak.lock()) self->ScheduleFlush();
      });
    }
    return access;
  }

  void StopObserving() {
    if (pages.started || rules.started) return;
    if (observed_ && find_access_ && find_access_() == observed_) observed_->SetLocalChangeObserver(nullptr);
    observed_ = nullptr;
  }

  void ScheduleFlush() {
    if (!pages.started && !rules.started) return;
    if (flush_pending_) {
      rerun_ = true;
      return;
    }
    history::HistorySyncAccess* access = Access();
    if (!access) return;
    flush_pending_ = true;
    rerun_ = false;
    const SyncStamp st = MakeStamp(clock, env_);
    const bool want_rules = rules.started;
    const bool want_pages = pages.started;
    std::weak_ptr<HistorySyncShared> weak = weak_from_this();
    auto post_ui = env_.post_ui;
    access->PostDb([weak, post_ui, st, want_rules, want_pages](db::Database* db) {
      auto rules_out = std::make_shared<std::vector<HistorySyncCore::Rule>>();
      auto pages_out = std::make_shared<std::vector<pb::PlainRecord>>();
      if (db) {
        HistorySyncCore core(*db);
        *rules_out = core.FlushRules(st, want_rules);
        if (want_pages) *pages_out = core.FlushPages(st);
      }
      post_ui([weak, rules_out, pages_out] {
        auto self = weak.lock();
        if (!self) return;
        self->flush_pending_ = false;
        if (self->rules.started && self->rules.sink) {
          for (const auto& r : *rules_out) self->rules.sink(MakeOutgoing(r.id, r.record, r.ttl_seconds));
        }
        if (self->pages.started && self->pages.sink) {
          for (const auto& r : *pages_out) self->pages.sink(MakeOutgoing(r.history->url, r));
        }
        if (self->rerun_) self->ScheduleFlush();
      });
    });
  }

 private:
  std::function<history::HistorySyncAccess*()> find_access_;
  AdapterEnv env_;
  history::HistorySyncAccess* observed_ = nullptr;
  bool flush_pending_ = false;
  bool rerun_ = false;
};

class HistoryAdapterBase : public CollectionAdapter {
 public:
  HistoryAdapterBase(std::shared_ptr<HistorySyncShared> shared, bool rules)
      : shared_(std::move(shared)), rules_(rules) {}
  ~HistoryAdapterBase() override { Stop(); }

  std::string type() const override { return rules_ ? "history_deletes" : "history"; }

  void Start(SyncClock* clock, std::function<void(OutgoingRecord)> sink) override {
    shared_->clock = clock;
    Side().started = true;
    Side().sink = std::move(sink);
    shared_->ScheduleFlush();
  }
  void Stop() override {
    Side().started = false;
    Side().sink = nullptr;
    shared_->StopObserving();
  }

  // Not applied (the engine retries later) while history is unavailable (no access, no database).
  void ApplyRemoteResult(std::vector<IncomingRecord> records, std::function<void(ApplyResult)> done) override {
    std::vector<pb::PlainRecord> decoded = DecodeIncoming(records, shared_->clock);
    history::HistorySyncAccess* access = shared_->Access();
    if (!access) {
      done(ApplyResult{{}, false});
      return;
    }
    const SyncStamp st = MakeStamp(shared_->clock, shared_->env());
    std::weak_ptr<HistorySyncShared> weak = shared_;
    auto post_ui = shared_->env().post_ui;
    const bool rules = rules_;
    access->PostDb([weak, post_ui, st, rules, decoded = std::move(decoded), done = std::move(done)](db::Database* db) {
      auto result = std::make_shared<HistorySyncCore::ApplyResult>();
      if (db) {
        HistorySyncCore core(*db);
        *result = rules ? core.ApplyRules(decoded, st) : core.ApplyPages(decoded, st);
      }
      const bool applied = db != nullptr;
      post_ui([weak, rules, result, applied, done] {
        auto self = weak.lock();
        if (self && result->local_changed) {
          if (history::HistorySyncAccess* a = self->Access()) a->ChangedFromSync();
        }
        // Rules touched pages: rebuild them (upload without the deleted visits).
        if (self && rules) self->ScheduleFlush();
        ApplyResult out;
        out.applied = applied;
        for (const pb::PlainRecord& r : result->upload) out.upload.push_back(MakeOutgoing(r.history->url, r));
        done(std::move(out));
      });
    });
  }

  OutgoingRecord MergeConflict(const OutgoingRecord& local, const IncomingRecord& server) override {
    pb::PlainRecord l, s;
    if (!pb::Decode(local.plain_record, &l)) return local;
    if (!pb::Decode(server.plain_record, &s)) return local;
    if (rules_) {
      OutgoingRecord out = MakeOutgoing(local.natural_id, MergeWholeRecord(l, s), local.ttl_seconds);
      return out;
    }
    if (server.server_deleted) s.deleted = true;
    if (!l.history || !s.history) return local;
    // Pure: no rules available here; ApplyRemote filters again with the local rules.
    const int64_t now = shared_->env().now_ms ? shared_->env().now_ms() : 0;
    return MakeOutgoing(local.natural_id, MergeHistory(l, s, {}, now));
  }

  void CollectAll(std::function<void(std::vector<OutgoingRecord>)> done) override {
    history::HistorySyncAccess* access = shared_->Access();
    if (!access) {
      done({});
      return;
    }
    const SyncStamp st = MakeStamp(shared_->clock, shared_->env());
    auto post_ui = shared_->env().post_ui;
    const bool rules = rules_;
    access->PostDb([post_ui, st, rules, done = std::move(done)](db::Database* db) {
      auto out = std::make_shared<std::vector<OutgoingRecord>>();
      if (db) {
        HistorySyncCore core(*db);
        if (rules) {
          for (const auto& r : core.CollectAllRules(st)) out->push_back(MakeOutgoing(r.id, r.record, r.ttl_seconds));
        } else {
          for (const auto& r : core.CollectAllPages(st)) out->push_back(MakeOutgoing(r.history->url, r));
        }
      }
      post_ui([out, done] { done(std::move(*out)); });
    });
  }

 private:
  HistorySyncShared::Side& Side() { return rules_ ? shared_->rules : shared_->pages; }

  std::shared_ptr<HistorySyncShared> shared_;
  const bool rules_;
};

}  // namespace

std::vector<std::unique_ptr<CollectionAdapter>> CreateHistoryAdapters(
    std::function<history::HistorySyncAccess*()> find_access, AdapterEnv env) {
  auto shared = std::make_shared<HistorySyncShared>(std::move(find_access), std::move(env));
  std::vector<std::unique_ptr<CollectionAdapter>> out;
  out.push_back(std::make_unique<HistoryAdapterBase>(shared, false));
  out.push_back(std::make_unique<HistoryAdapterBase>(shared, true));
  return out;
}

}  // namespace veyra::sync
