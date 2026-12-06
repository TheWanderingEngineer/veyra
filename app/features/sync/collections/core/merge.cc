#include "app/features/sync/collections/core/merge.h"

#include <algorithm>
#include <map>
#include <tuple>

#include "app/features/sync/collections/core/sync_util.h"

namespace veyra::sync {
namespace {

int64_t MinNonZero(int64_t a, int64_t b) {
  if (!a) return b;
  if (!b) return a;
  return std::min(a, b);
}

// Stamp, schema and unknown fields of the merge of |a| and |b|.
pb::PlainRecord MergedHeader(const pb::PlainRecord& a, const pb::PlainRecord& b) {
  pb::PlainRecord out;
  MergeStamp(a, b, &out);
  out.schema = std::max<uint32_t>(out.schema, kRecordSchema);
  out.unknown = LaterRecord(a, b).unknown;
  return out;
}

const pb::Placement* LaterPlacement(const std::optional<pb::Placement>& a, const std::optional<pb::Placement>& b) {
  if (!a) return b ? &*b : nullptr;
  if (!b) return &*a;
  const int c = CompareStamp(a->hlc, a->device_id, b->hlc, b->device_id);
  if (c != 0) return c > 0 ? &*a : &*b;
  // Tie: deterministic by content.
  if (a->parent_guid != b->parent_guid) return a->parent_guid > b->parent_guid ? &*a : &*b;
  if (a->position != b->position) return a->position > b->position ? &*a : &*b;
  return a->unknown >= b->unknown ? &*a : &*b;
}

}  // namespace

// ------------------------------------------------------------------ bookmarks

pb::PlainRecord BookmarkTombstone(const std::string& guid, uint64_t hlc, const std::string& device_id) {
  pb::PlainRecord r;
  r.schema = kRecordSchema;
  r.deleted = true;
  r.hlc = hlc;
  r.device_id = device_id;
  r.bookmark.emplace().guid = guid;
  return r;
}

pb::PlainRecord MergeBookmark(const pb::PlainRecord& a, const pb::PlainRecord& b) {
  pb::PlainRecord out = MergedHeader(a, b);
  const pb::Bookmark empty;
  const pb::Bookmark& ba = a.bookmark ? *a.bookmark : empty;
  const pb::Bookmark& bb = b.bookmark ? *b.bookmark : empty;
  pb::Bookmark& m = out.bookmark.emplace();
  m.guid = !ba.guid.empty() ? ba.guid : bb.guid;
  if (a.deleted || b.deleted) {
    out.deleted = true;
    return out;  // Tombstones carry the GUID only.
  }
  const pb::PlainRecord& later = LaterRecord(a, b);
  const pb::Bookmark& bl = later.bookmark ? *later.bookmark : empty;
  m.kind = bl.kind ? bl.kind : (ba.kind ? ba.kind : bb.kind);
  m.title = LwwMerge(ba.title, bb.title);
  m.url = LwwMerge(ba.url, bb.url);
  if (const pb::Placement* p = LaterPlacement(ba.placement, bb.placement)) m.placement = *p;
  m.date_added_ms = MinNonZero(ba.date_added_ms, bb.date_added_ms);
  m.unknown = bl.unknown;
  return out;
}

// ------------------------------------------------------------------ history

bool RuleMatches(const pb::HistoryDeleteRule& rule, const std::string& url, const std::string& host,
                 int64_t time_us) {
  if (time_us < rule.from_us) return false;
  int64_t to = rule.to_us;
  if (to == 0 && rule.kind != pb::HistoryDeleteRule::kTimeRange) to = HlcPhysicalMs(rule.created_hlc) * 1000;
  if (to != 0 && time_us >= to) return false;
  switch (rule.kind) {
    case pb::HistoryDeleteRule::kUrl: return !rule.url.empty() && NormalizeHistoryUrl(rule.url) == url;
    case pb::HistoryDeleteRule::kHost: return HostMatchesRule(host, rule.host);
    case pb::HistoryDeleteRule::kTimeRange: return true;
    case pb::HistoryDeleteRule::kAll: return true;
    default: return false;  // Unknown kinds (newer clients) delete nothing here.
  }
}

void NormalizeHistory(pb::PlainRecord* r, const std::vector<pb::HistoryDeleteRule>& rules, int64_t now_ms) {
  r->schema = std::max<uint32_t>(r->schema, kRecordSchema);
  if (!r->history) r->history.emplace();
  pb::HistoryPage& page = *r->history;
  const std::string url = NormalizeHistoryUrl(page.url);
  const std::string host = HostOfUrl(url);
  const int64_t cutoff_us = (now_ms - kMaxSyncedVisitAgeMs) * 1000;
  std::erase_if(page.visits, [&](const pb::Visit& v) {
    if (v.time_us < cutoff_us || v.visit_id.empty()) return true;
    for (const pb::HistoryDeleteRule& rule : rules) {
      if (RuleMatches(rule, url, host, v.time_us)) return true;
    }
    return false;
  });
  std::sort(page.visits.begin(), page.visits.end(), [](const pb::Visit& x, const pb::Visit& y) {
    if (x.time_us != y.time_us) return x.time_us > y.time_us;
    return x.visit_id < y.visit_id;
  });
  if (page.visits.size() > kMaxSyncedVisits) page.visits.resize(kMaxSyncedVisits);
  // The title stays in a tombstone: dropping it would make the merge depend on the order of
  // the inputs (the URL is in the record anyway).
  r->deleted = page.visits.empty();
}

pb::PlainRecord MergeHistory(const pb::PlainRecord& a, const pb::PlainRecord& b,
                             const std::vector<pb::HistoryDeleteRule>& rules, int64_t now_ms) {
  pb::PlainRecord out = MergedHeader(a, b);
  const pb::HistoryPage empty;
  const pb::HistoryPage& ha = a.history ? *a.history : empty;
  const pb::HistoryPage& hb = b.history ? *b.history : empty;
  pb::HistoryPage& m = out.history.emplace();
  m.url = !ha.url.empty() ? ha.url : hb.url;
  if (!ha.url.empty() && !hb.url.empty() && ha.url != hb.url) m.url = std::min(ha.url, hb.url);
  m.title = LwwMerge(ha.title, hb.title);
  // Visits each side would drop anyway are left out before the union, so that two copies of the
  // same visit ID (never written, but possible in malformed input) do not make the result depend
  // on the order of the merges.
  pb::PlainRecord fa = a, fb = b;
  NormalizeHistory(&fa, rules, now_ms);
  NormalizeHistory(&fb, rules, now_ms);
  std::map<std::string, pb::Visit> visits;
  for (const pb::HistoryPage* h : {&*fa.history, &*fb.history}) {
    for (const pb::Visit& v : h->visits) {
      auto [it, inserted] = visits.emplace(v.visit_id, v);
      if (!inserted &&
          std::tie(v.time_us, v.transition, v.device_id, v.unknown) >
              std::tie(it->second.time_us, it->second.transition, it->second.device_id, it->second.unknown)) {
        it->second = v;
      }
    }
  }
  for (auto& [id, v] : visits) m.visits.push_back(std::move(v));
  const pb::PlainRecord& later = LaterRecord(a, b);
  m.unknown = later.history ? later.history->unknown : std::string();
  NormalizeHistory(&out, rules, now_ms);
  return out;
}

// ------------------------------------------------------------------ whole record

pb::PlainRecord MergeWholeRecord(const pb::PlainRecord& a, const pb::PlainRecord& b) { return LaterRecord(a, b); }

// ------------------------------------------------------------------ passwords

pb::PlainRecord MergePassword(const pb::PlainRecord& a, const pb::PlainRecord& b) {
  pb::PlainRecord out = MergedHeader(a, b);
  const pb::PasswordEntry empty;
  const pb::PasswordEntry& pa = a.password ? *a.password : empty;
  const pb::PasswordEntry& pb_ = b.password ? *b.password : empty;
  pb::PasswordEntry& m = out.password.emplace();
  m.entry_id = !pa.entry_id.empty() ? pa.entry_id : pb_.entry_id;
  if (a.deleted || b.deleted) {
    out.deleted = true;
    return out;  // No secrets in tombstones.
  }
  const pb::PlainRecord& later = LaterRecord(a, b);
  const pb::PasswordEntry& pl = later.password ? *later.password : empty;
  // Origin and username travel together, from the later record unless it has neither.
  const pb::PasswordEntry& other = &pl == &pa ? pb_ : pa;
  const bool later_has = !pl.origin.empty() || !pl.username.empty();
  m.origin = later_has ? pl.origin : other.origin;
  m.username = later_has ? pl.username : other.username;
  m.created_ms = MinNonZero(pa.created_ms, pb_.created_ms);
  m.password = LwwMerge(pa.password, pb_.password);
  m.notes = LwwMerge(pa.notes, pb_.notes);
  // History: every password value either side has seen (its history and its current value, the
  // latter stamped with the physical time of its HLC), deduplicated by value (latest time wins),
  // newest kMaxPasswordHistory + 1 kept. It includes the current password; the local view leaves
  // that one out. A set union like this is order-independent, a "loser of this merge" is not.
  std::map<std::string, int64_t> history;
  auto add = [&history](const std::string& pw, int64_t at) {
    if (pw.empty()) return;
    auto [it, inserted] = history.emplace(pw, at);
    if (!inserted) it->second = std::max(it->second, at);
  };
  for (const pb::PasswordEntry* e : {&pa, &pb_}) {
    for (const pb::PasswordHistory& h : e->history) add(h.password, h.replaced_ms);
    if (e->password) add(e->password->value, HlcPhysicalMs(e->password->hlc));
  }
  for (const auto& [pw, at] : history) {
    pb::PasswordHistory h;
    h.password = pw;
    h.replaced_ms = at;
    m.history.push_back(std::move(h));
  }
  std::sort(m.history.begin(), m.history.end(), [](const pb::PasswordHistory& x, const pb::PasswordHistory& y) {
    if (x.replaced_ms != y.replaced_ms) return x.replaced_ms > y.replaced_ms;
    return x.password < y.password;
  });
  if (m.history.size() > kMaxPasswordHistory + 1) m.history.resize(kMaxPasswordHistory + 1);
  m.unknown = pl.unknown;
  return out;
}

// ------------------------------------------------------------------ profiles

pb::PlainRecord MergeProfile(const pb::PlainRecord& a, const pb::PlainRecord& b) {
  pb::PlainRecord out = MergedHeader(a, b);
  const pb::SyncProfile empty;
  const pb::SyncProfile& pa = a.profile ? *a.profile : empty;
  const pb::SyncProfile& pb_ = b.profile ? *b.profile : empty;
  pb::SyncProfile& m = out.profile.emplace();
  m.sync_id = !pa.sync_id.empty() ? pa.sync_id : pb_.sync_id;
  if (a.deleted || b.deleted) {
    out.deleted = true;
    return out;
  }
  m.name = LwwMerge(pa.name, pb_.name);
  m.color = LwwMerge(pa.color, pb_.color);
  m.avatar = LwwMerge(pa.avatar, pb_.avatar);
  m.order = LwwMerge(pa.order, pb_.order);
  m.picture = LwwMerge(pa.picture, pb_.picture);
  m.created_ms = MinNonZero(pa.created_ms, pb_.created_ms);
  const pb::PlainRecord& later = LaterRecord(a, b);
  m.unknown = later.profile ? later.profile->unknown : std::string();
  return out;
}

// ------------------------------------------------------------------ mirrored tab groups

pb::PlainRecord MergeSharedGroupItem(const pb::PlainRecord& a, const pb::PlainRecord& b) {
  pb::PlainRecord out = MergedHeader(a, b);
  const pb::SharedGroupItem empty;
  const pb::SharedGroupItem& sa = a.shared_group ? *a.shared_group : empty;
  const pb::SharedGroupItem& sb = b.shared_group ? *b.shared_group : empty;
  pb::SharedGroupItem& m = out.shared_group.emplace();
  // The same natural ID has the same IDs; the smaller non-empty one keeps the merge order-free anyway.
  auto pick = [](const std::string& x, const std::string& y) {
    if (x.empty()) return y;
    if (y.empty()) return x;
    return std::min(x, y);
  };
  m.group_id = pick(sa.group_id, sb.group_id);
  m.tab_id = pick(sa.tab_id, sb.tab_id);
  if (a.deleted || b.deleted) {
    out.deleted = true;
    m.keep_open = (a.deleted && sa.keep_open) || (b.deleted && sb.keep_open);
    return out;  // Tombstones carry the IDs and keep_open only.
  }
  m.title = LwwMerge(sa.title, sb.title);
  m.color = LwwMerge(sa.color, sb.color);
  m.url = LwwMerge(sa.url, sb.url);
  if (const pb::Placement* p = LaterPlacement(sa.placement, sb.placement)) m.placement = *p;
  m.favicon = LwwMerge(sa.favicon, sb.favicon);
  m.created_ms = MinNonZero(sa.created_ms, sb.created_ms);
  const pb::PlainRecord& later = LaterRecord(a, b);
  m.unknown = later.shared_group ? later.shared_group->unknown : std::string();
  return out;
}

}  // namespace veyra::sync
