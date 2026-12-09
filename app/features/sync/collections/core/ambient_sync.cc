#include "app/features/sync/collections/core/ambient_sync.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <map>
#include <set>
#include <utility>

#include "app/features/ambient/core/ambient_store.h"
#include "app/features/ambient/core/ambient_sync_access.h"
#include "app/features/ambient/core/youtube_source.h"
#include "app/features/ambient/core/youtube_url.h"
#include "app/features/sync/collections/core/merge.h"
#include "app/features/sync/collections/core/sync_util.h"
#include "app/services/db/database.h"

namespace veyra::sync {
namespace {

using ambient::Mix;
using ambient::YtSource;

constexpr char kSep = '\x1f';
constexpr uint64_t kMaxDurationMs = static_cast<uint64_t>(ambient::kMaxYoutubeSeconds * 10 * 1000);

bool IsItemId(std::string_view id, uint32_t kind) {
  return kind == kAmbientKindDefault ? id == kAmbientDefaultItemId : IsHexId(id);
}

std::string HexOf(const pb::PlainRecord& r) { return HexEncode(pb::EncodeToString(r)); }

std::optional<pb::PlainRecord> RecordOfHex(const std::string& hex) {
  std::string bytes;
  pb::PlainRecord r;
  if (!HexDecode(hex, &bytes) || !pb::Decode(bytes, &r) || !r.ambient) return std::nullopt;
  return r;
}

// FNV-1a 64 (the base keeps a poster's hash, not the image).
std::string Fnv(std::string_view s) {
  uint64_t h = 1469598103934665603ULL;
  for (char c : s) {
    h ^= static_cast<uint8_t>(c);
    h *= 1099511628211ULL;
  }
  return std::to_string(h);
}

std::string Lower(std::string_view s) {
  std::string out(s);
  for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return out;
}

// ---------------------------------------------------------------- mix specs

// Splits "a=1;yt:x=2" into tokens and calls |fn| with the yt id of each "yt:<id>..." key ("" for other tokens);
// |fn| returns the replacement id. Returns the joined text.
template <typename Fn>
std::string MapYtIds(std::string_view text, Fn&& fn, bool* ok) {
  std::string out;
  *ok = true;
  while (!text.empty()) {
    const size_t semi = text.find(';');
    std::string_view part = text.substr(0, semi);
    text = semi == std::string_view::npos ? std::string_view() : text.substr(semi + 1);
    if (part.empty()) continue;
    if (!out.empty()) out += ';';
    if (part.substr(0, 3) != "yt:") {
      out.append(part);
      continue;
    }
    const std::string_view rest = part.substr(3);
    const size_t end = rest.find_first_of(":=");
    if (end == std::string_view::npos || end == 0) {
      *ok = false;
      return {};
    }
    std::optional<std::string> id = fn(rest.substr(0, end));
    if (!id) {
      *ok = false;
      return {};
    }
    out += "yt:";
    out += *id;
    out.append(rest.substr(end));
  }
  return out;
}

// Wire spec -> local mix. Sources: |local_of(item id)| gives the local id (> 0), 0 if the source is gone (the layer is
// dropped), -1 if it is not here yet (pending).
enum class Translate { kOk, kPending, kInvalid };
Translate WireToLocal(std::string_view wire, const std::function<int64_t(const std::string&)>& local_of, Mix* out) {
  bool pending = false;
  std::set<int64_t> dropped;  // Placeholder ids of layers that are left out (removed after parsing).
  std::map<std::string, int64_t> seen;
  bool ok = true;
  const std::string text = MapYtIds(
      wire,
      [&](std::string_view id) -> std::optional<std::string> {
        if (!IsHexId(id)) return std::nullopt;
        auto it = seen.find(std::string(id));
        int64_t local = 0;
        if (it != seen.end()) {
          local = it->second;
        } else {
          local = local_of(std::string(id));
          if (local < 0) pending = true;
          if (local <= 0) {
            // Beyond every row id, and at most 12 digits like every id of the text form.
            local = int64_t{900'000'000'000} + static_cast<int64_t>(dropped.size());
            dropped.insert(local);
          }
          seen[std::string(id)] = local;
        }
        return std::to_string(local);
      },
      &ok);
  if (!ok) return Translate::kInvalid;
  std::optional<Mix> mix = ambient::ParseMix(text);
  if (!mix) return Translate::kInvalid;
  if (pending) return Translate::kPending;
  std::erase_if(mix->yt, [&](const ambient::YtLayer& l) { return dropped.count(l.source) > 0; });
  *out = std::move(*mix);
  return Translate::kOk;
}

// ---------------------------------------------------------------- sources and records

YtSource SourceOfItem(const pb::AmbientItem& m) {
  YtSource s;
  s.video_id = m.video_id;
  s.name = ambient::CleanMixName(m.name);
  s.title = ambient::CleanLabel(m.title, ambient::kMaxYtTitleBytes);
  s.duration_s = static_cast<double>(std::min(m.duration_ms, kMaxDurationMs)) / 1000.0;
  s.options = ambient::NormalizeYtOptions(ambient::ParseYtOptions(m.options).value_or(ambient::YtOptions{}),
                                          s.duration_s);
  s.thumb = m.thumb.size() <= ambient::kMaxYtThumbBytes && m.thumb.rfind("data:image/", 0) == 0 ? m.thumb : "";
  return s;
}

uint64_t DurationMs(double seconds) {
  if (!(seconds > 0)) return 0;
  return std::min<uint64_t>(static_cast<uint64_t>(std::llround(seconds * 1000.0)), kMaxDurationMs);
}

pb::AmbientItem ItemOfSource(const YtSource& s, const std::string& item_id, int64_t created_ms) {
  pb::AmbientItem m;
  m.item_id = item_id;
  m.kind = kAmbientKindSource;
  m.name = s.name;
  m.video_id = s.video_id;
  m.title = s.title;
  m.duration_ms = DurationMs(s.duration_s);
  m.options = ambient::SerializeYtOptions(s.options);
  m.thumb = s.thumb;
  m.created_ms = created_ms;
  return m;
}

// What a source row is, as compared with its base (the poster by hash).
std::string SourceContent(const YtSource& s) {
  std::string c = "y";
  for (const std::string& f : {s.video_id, s.name, s.title, std::to_string(DurationMs(s.duration_s)),
                               ambient::SerializeYtOptions(s.options), Fnv(s.thumb)}) {
    c += kSep;
    c += f;
  }
  return c;
}

// Two sources that are "the same" (one saved on each device before they synced).
std::string SourceKey(const YtSource& s) {
  return s.video_id + kSep + Lower(s.name) + kSep + ambient::SerializeYtOptions(s.options);
}

std::string MixContent(std::string_view name, std::string_view wire) {
  return std::string("m") + kSep + std::string(name) + kSep + std::string(wire);
}
std::string MixKey(std::string_view name, std::string_view wire) { return Lower(name) + kSep + std::string(wire); }

}  // namespace

std::string AmbientWireSpec(const Mix& mix, const std::function<std::string(int64_t)>& item_of) {
  Mix m = mix;
  std::erase_if(m.yt, [&](const ambient::YtLayer& l) { return item_of(l.source).empty(); });
  bool ok = true;
  return MapYtIds(
      ambient::SerializeMix(m),
      [&](std::string_view id) -> std::optional<std::string> {
        const int64_t local = std::atoll(std::string(id).c_str());
        return item_of(local);
      },
      &ok);
}

std::optional<std::string> CanonicalAmbientSpec(std::string_view wire) {
  std::map<std::string, int64_t> local;
  std::map<int64_t, std::string> item;
  Mix mix;
  const Translate t = WireToLocal(
      wire,
      [&](const std::string& id) -> int64_t {
        auto [it, inserted] = local.emplace(id, static_cast<int64_t>(local.size()) + 1);
        item[it->second] = id;
        return it->second;
      },
      &mix);
  if (t != Translate::kOk) return std::nullopt;
  return AmbientWireSpec(mix, [&](int64_t id) {
    auto it = item.find(id);
    return it == item.end() ? std::string() : it->second;
  });
}

bool ValidAmbientRecord(const pb::PlainRecord& r) {
  if (!r.ambient) return false;
  const pb::AmbientItem& m = *r.ambient;
  if (m.kind < kAmbientKindMix || m.kind > kAmbientKindDefault || !IsItemId(m.item_id, m.kind)) return false;
  if (m.item_id == kAmbientDefaultItemId && m.kind != kAmbientKindDefault) return false;
  if (r.deleted) return true;
  switch (m.kind) {
    case kAmbientKindMix: {
      if (m.name.empty() || ambient::CleanMixName(m.name) != m.name) return false;
      const std::optional<std::string> spec = CanonicalAmbientSpec(m.spec);
      if (!spec) return false;
      Mix mix;
      int64_t n = 0;
      return WireToLocal(*spec, [&](const std::string&) { return ++n; }, &mix) == Translate::kOk && !mix.empty();
    }
    case kAmbientKindSource:
      return ambient::IsValidYoutubeId(m.video_id) && !m.name.empty() && ambient::CleanMixName(m.name) == m.name &&
             m.title.size() <= ambient::kMaxYtTitleBytes * 2 && m.duration_ms <= kMaxDurationMs &&
             ambient::ParseYtOptions(m.options).has_value() && m.thumb.size() <= ambient::kMaxYtThumbBytes &&
             (m.thumb.empty() || m.thumb.rfind("data:image/", 0) == 0);
    case kAmbientKindDefault:
      return ambient::FindPreset(m.value) != nullptr ||
             (m.value.rfind("mix:", 0) == 0 && IsHexId(std::string_view(m.value).substr(4)));
  }
  return false;
}

pb::PlainRecord MergeAmbient(const pb::PlainRecord& a, const pb::PlainRecord& b) { return MergeWholeRecord(a, b); }

// ---------------------------------------------------------------- the reconcile step

namespace {

struct Item {
  pb::PlainRecord rec;
  int64_t local_id = 0;
  std::string base;
  bool dirty = false;    // to be written to sync_items
  bool stored = false;   // a row exists in sync_items
  bool live() const { return !rec.deleted && rec.ambient.has_value(); }
  uint32_t kind() const { return rec.ambient ? rec.ambient->kind : 0; }
};

class Reconciler {
 public:
  Reconciler(db::Database& db, const AmbientReconcileIn& in) : db_(db), in_(in), local_default_(in.local_default) {}

  AmbientReconcileOut Run() {
    if (!db_.BeginTransaction()) return Fail();
    if (!Load()) return Fail();
    MergeIncoming();
    LocalToItems(in_.first);
    if (!ItemsToLocal(in_.second)) return Fail();
    LocalToItems(in_.second);  // what applying remote items changed here (stripped mixes, names kept apart)
    Prune();
    if (!Save() || !db_.Commit()) return Fail();
    for (auto& [id, r] : upload_) out_.upload.push_back(MakeOutgoing(id, r));
    if (in_.collect_all) {
      out_.upload.clear();
      for (auto& [id, item] : items_) out_.upload.push_back(MakeOutgoing(id, item.rec));
    }
    return std::move(out_);
  }

 private:
  AmbientReconcileOut Fail() {
    db_.Rollback();
    AmbientReconcileOut out;
    out.ok = false;
    return out;
  }

  bool Load() {
    // Items of another account profile (signed in elsewhere, another profile linked): start over.
    std::string stored_sync_id;
    if (auto st = db_.Prepare("SELECT value FROM sync_meta WHERE key = 'sync_id';")) {
      if (st->Step()) stored_sync_id = st->ColumnText(0);
    } else {
      return false;
    }
    if (!in_.sync_id.empty() && stored_sync_id != in_.sync_id) {
      if (!stored_sync_id.empty() && !db_.Execute("DELETE FROM sync_items;")) return false;
      auto put = db_.Prepare("INSERT OR REPLACE INTO sync_meta (key, value) VALUES ('sync_id', ?);");
      if (!put || !put->Bind(1, in_.sync_id).Run()) return false;
    }
    auto st = db_.Prepare("SELECT item_id, record, local_id, base FROM sync_items;");
    if (!st) return false;
    while (st->Step()) {
      std::optional<pb::PlainRecord> r = RecordOfHex(st->ColumnText(1));
      const std::string id = st->ColumnText(0);
      if (!r || r->ambient->item_id != id) {
        dropped_rows_.push_back(id);  // unreadable (edited by hand): forgotten
        continue;
      }
      Item& item = items_[id];
      item.rec = std::move(*r);
      item.local_id = st->ColumnInt64(2);
      item.base = st->ColumnText(3);
      item.stored = true;
    }
    return true;
  }

  void MergeIncoming() {
    for (const pb::PlainRecord& in : in_.incoming) {
      if (!ValidAmbientRecord(in)) continue;
      pb::PlainRecord remote = in;
      if (remote.deleted) {  // a tombstone keeps the ID and the kind only
        pb::AmbientItem m;
        m.item_id = in.ambient->item_id;
        m.kind = in.ambient->kind;
        remote.ambient = std::move(m);
      }
      const std::string id = remote.ambient->item_id;
      auto it = items_.find(id);
      pb::PlainRecord merged = it == items_.end() ? remote : MergeAmbient(it->second.rec, remote);
      if (it == items_.end() || !(merged == it->second.rec)) {
        Item& item = items_[id];
        item.rec = merged;
        item.dirty = true;
      }
      if (pb::EncodeToString(merged) != pb::EncodeToString(remote)) {
        upload_[id] = merged;
      } else {
        upload_.erase(id);
      }
    }
  }

  // A local write of item |id| (|m| the new body, or a tombstone).
  void Write(const std::string& id, std::optional<pb::AmbientItem> m, uint32_t kind, const SyncStamp& st) {
    Item& item = items_[id];
    pb::PlainRecord r;
    r.schema = kRecordSchema;
    r.hlc = st.hlc;
    r.device_id = st.device_id;
    if (m) {
      if (item.live()) {  // fields of newer clients are kept (SYNC-047)
        r.unknown = item.rec.unknown;
        m->unknown = item.rec.ambient->unknown;
      }
      r.ambient = std::move(*m);
    } else {
      r.deleted = true;
      pb::AmbientItem t;
      t.item_id = id;
      t.kind = kind;
      r.ambient = std::move(t);
    }
    // Never older than what this device has (a clock that went back).
    if (item.rec.ambient && CompareStamp(r.hlc, r.device_id, item.rec.hlc, item.rec.device_id) <= 0) {
      r.hlc = item.rec.hlc + 1;
    }
    item.rec = r;
    item.dirty = true;
    upload_[id] = std::move(r);
  }

  void Bind(Item& item, int64_t local_id, std::string base) {
    item.local_id = local_id;
    item.base = std::move(base);
    item.dirty = true;
  }

  // ---- local rows -> items

  std::string ItemOfLocalSource(int64_t local) const {
    for (const auto& [id, item] : items_) {
      if (item.kind() == kAmbientKindSource && item.local_id == local) return id;
    }
    return {};
  }
  std::string WireOf(const Mix& mix) const {
    std::map<int64_t, std::string> bound;
    for (const auto& [id, item] : items_) {
      if (item.kind() == kAmbientKindSource && item.local_id) bound[item.local_id] = id;
    }
    return AmbientWireSpec(mix, [&](int64_t local) {
      auto it = bound.find(local);
      return it == bound.end() ? std::string() : it->second;
    });
  }
  // The local id of a source item: > 0 here, 0 gone, -1 not here yet.
  int64_t LocalOfSource(const std::string& id) const {
    auto it = items_.find(id);
    if (it == items_.end()) return -1;
    if (!it->second.live()) return 0;
    return it->second.local_id ? it->second.local_id : -1;
  }

  void LocalToItems(const SyncStamp& st) {
    const std::vector<ambient::SyncSourceRow> sources = ambient::ListSourceRows(db_);
    const std::vector<ambient::SyncMixRow> mixes = ambient::ListMixRows(db_);
    std::set<int64_t> source_ids, mix_ids;
    for (const auto& r : sources) source_ids.insert(r.source.id);
    for (const auto& r : mixes) mix_ids.insert(r.id);

    // Deleted here.
    for (auto& [id, item] : items_) {
      if (!item.local_id) continue;
      const bool gone = item.kind() == kAmbientKindSource ? !source_ids.count(item.local_id)
                        : item.kind() == kAmbientKindMix  ? !mix_ids.count(item.local_id)
                                                           : false;
      if (!gone) continue;
      if (item.live()) Write(id, std::nullopt, item.kind(), st);
      Bind(item, 0, {});
    }

    // Sources: changed here, or new (taking an unbound item with the same content first).
    for (const ambient::SyncSourceRow& row : sources) {
      const std::string content = SourceContent(row.source);
      std::string id = ItemOfLocalSource(row.source.id);
      if (!id.empty()) {
        Item& item = items_[id];
        if (content != item.base) {
          const int64_t created = item.live() && item.rec.ambient->created_ms ? item.rec.ambient->created_ms : row.created_ms;
          Write(id, ItemOfSource(row.source, id, created), kAmbientKindSource, st);
          Bind(item, row.source.id, content);
        }
        continue;
      }
      for (auto& [iid, item] : items_) {
        if (item.kind() == kAmbientKindSource && item.live() && !item.local_id &&
            SourceKey(SourceOfItem(*item.rec.ambient)) == SourceKey(row.source)) {
          id = iid;
          break;
        }
      }
      if (!id.empty()) {
        Bind(items_[id], row.source.id, content);  // differences (title, poster) come from the account
        continue;
      }
      id = NewHexId();
      Write(id, ItemOfSource(row.source, id, row.created_ms), kAmbientKindSource, st);
      Bind(items_[id], row.source.id, content);
    }

    // Mixes, the same way (their YouTube layers named by the source items just bound).
    for (const ambient::SyncMixRow& row : mixes) {
      const std::string wire = WireOf(row.mix);
      const std::string content = MixContent(row.name, wire);
      std::string id;
      for (const auto& [iid, item] : items_) {
        if (item.kind() == kAmbientKindMix && item.local_id == row.id) id = iid;
      }
      if (!id.empty()) {
        Item& item = items_[id];
        if (content != item.base) {
          pb::AmbientItem m;
          m.item_id = id;
          m.kind = kAmbientKindMix;
          m.name = row.name;
          m.spec = wire;
          m.created_ms = item.live() && item.rec.ambient->created_ms ? item.rec.ambient->created_ms : row.created_ms;
          Write(id, std::move(m), kAmbientKindMix, st);
          Bind(item, row.id, content);
        }
        continue;
      }
      for (auto& [iid, item] : items_) {
        if (item.kind() != kAmbientKindMix || !item.live() || item.local_id) continue;
        const std::optional<std::string> spec = CanonicalAmbientSpec(item.rec.ambient->spec);
        if (spec && MixKey(item.rec.ambient->name, *spec) == MixKey(row.name, wire)) {
          id = iid;
          break;
        }
      }
      if (!id.empty()) {
        Bind(items_[id], row.id, content);
        continue;
      }
      Mix kept = row.mix;
      std::erase_if(kept.yt, [&](const ambient::YtLayer& l) { return ItemOfLocalSource(l.source).empty(); });
      if (kept.empty()) continue;  // only sources that are not synced (cannot happen: every source has an item)
      id = NewHexId();
      pb::AmbientItem m;
      m.item_id = id;
      m.kind = kAmbientKindMix;
      m.name = row.name;
      m.spec = wire;
      m.created_ms = row.created_ms;
      Write(id, std::move(m), kAmbientKindMix, st);
      Bind(items_[id], row.id, content);
    }

    // The default mix.
    std::optional<std::string> wire_default;
    if (ambient::FindPreset(local_default_)) {
      wire_default = local_default_;
    } else if (local_default_.rfind("mix:", 0) == 0) {
      const int64_t local = std::atoll(local_default_.c_str() + 4);
      for (const auto& [iid, item] : items_) {
        if (item.kind() == kAmbientKindMix && item.live() && item.local_id == local) wire_default = "mix:" + iid;
      }
    }
    if (wire_default) {
      auto it = items_.find(kAmbientDefaultItemId);
      const bool known = it != items_.end() && !it->second.base.empty();
      const bool account_has_one = it != items_.end() && it->second.live();
      // A device that never agreed with the account's choice takes it (ItemsToLocal) instead of overwriting it; one
      // that has no choice in the account writes only a choice of its own (not the built-in default).
      const bool write = known ? *wire_default != it->second.base : !account_has_one && *wire_default != "focus";
      if (write) {
        pb::AmbientItem m;
        m.item_id = kAmbientDefaultItemId;
        m.kind = kAmbientKindDefault;
        m.value = *wire_default;
        Write(kAmbientDefaultItemId, std::move(m), kAmbientKindDefault, st);
        Bind(items_[kAmbientDefaultItemId], 0, *wire_default);
      }
    }
  }

  // ---- items -> local rows

  // |name|, or "<name> (2)", "(3)", ... so no other mix (than |except|) has it (case-insensitive like the index).
  std::string UniqueMixName(const std::string& name, int64_t except) {
    auto taken = [&](const std::string& n) {
      auto st = db_.Prepare("SELECT id FROM mixes WHERE name = ? COLLATE NOCASE AND id != ?;");
      return st && st->Bind(1, n).Bind(2, except).Step();
    };
    if (!taken(name)) return name;
    for (int k = 2; k < 1000; ++k) {
      const std::string suffix = " (" + std::to_string(k) + ")";
      std::string base = ambient::CleanMixName(name);
      while (base.size() + suffix.size() > ambient::kMaxMixNameBytes && !base.empty()) {
        base.pop_back();
        while (!base.empty() && (static_cast<uint8_t>(base.back()) & 0xC0) == 0x80) base.pop_back();
        if (!base.empty() && static_cast<uint8_t>(base.back()) >= 0xC0) base.pop_back();
      }
      const std::string candidate = ambient::CleanMixName(base + suffix);
      if (!taken(candidate)) return candidate;
    }
    return name + " " + NewHexId().substr(0, 6);
  }

  int64_t Count(const char* table) {
    auto st = db_.Prepare(std::string("SELECT COUNT(*) FROM ") + table + ";");
    return st && st->Step() ? st->ColumnInt64(0) : 1'000'000;
  }

  // ambient::DeleteYtSource without its own transaction.
  bool DeleteSourceRow(int64_t id) {
    auto del = db_.Prepare("DELETE FROM yt_sources WHERE id = ?;");
    if (!del || !del->Bind(1, id).Run()) return false;
    for (ambient::SyncMixRow& row : ambient::ListMixRows(db_)) {
      const size_t before = row.mix.yt.size();
      std::erase_if(row.mix.yt, [id](const ambient::YtLayer& l) { return l.source == id; });
      if (row.mix.yt.size() == before) continue;
      if (row.mix.empty()) {
        auto st = db_.Prepare("DELETE FROM mixes WHERE id = ?;");
        if (!st || !st->Bind(1, row.id).Run()) return false;
      } else if (!ambient::UpdateMixRow(db_, row.id, row.name, row.mix)) {
        return false;
      }
    }
    return true;
  }

  bool ItemsToLocal(const SyncStamp& st) {
    // Sources first: mixes name them.
    std::vector<ambient::SyncSourceRow> rows = ambient::ListSourceRows(db_);
    std::map<int64_t, const ambient::SyncSourceRow*> row_of;
    for (const auto& r : rows) row_of[r.source.id] = &r;
    std::vector<std::string> ids;
    for (const auto& [id, item] : items_) ids.push_back(id);
    for (const std::string& id : ids) {
      Item& item = items_[id];
      if (item.kind() != kAmbientKindSource) continue;
      if (!item.live()) {
        if (item.local_id) {
          if (row_of.count(item.local_id) && !DeleteSourceRow(item.local_id)) return false;
          Bind(item, 0, {});
          out_.library_changed = true;
        }
        continue;
      }
      YtSource s = SourceOfItem(*item.rec.ambient);
      const std::string content = SourceContent(s);
      if (!item.local_id) {
        // The same source saved here under another item (both devices had it before they synced): one item stays,
        // the one with the smaller ID.
        std::string other;
        for (const auto& [oid, o] : items_) {
          if (o.kind() == kAmbientKindSource && o.live() && o.local_id && row_of.count(o.local_id) &&
              SourceKey(row_of[o.local_id]->source) == SourceKey(s)) {
            other = oid;
          }
        }
        if (!other.empty()) {
          if (id < other) {
            Item& o = items_[other];
            const int64_t local = o.local_id;
            Write(other, std::nullopt, kAmbientKindSource, st);
            Bind(o, 0, {});
            Bind(item, local, SourceContent(row_of[local]->source));
          } else {
            continue;  // that device keeps it under our ID (above, on its side)
          }
        } else {
          if (Count("yt_sources") >= static_cast<int64_t>(ambient::kMaxYtSources)) continue;
          const int64_t local = ambient::InsertSourceRow(db_, s, item.rec.ambient->created_ms);
          if (!local) return false;
          Bind(item, local, content);
          out_.library_changed = true;
          continue;
        }
      }
      if (content != item.base) {
        if (!row_of.count(item.local_id)) continue;  // deleted here a moment ago: LocalToItems writes it
        s.id = item.local_id;
        if (!ambient::UpdateSourceRow(db_, s)) return false;
        Bind(item, item.local_id, content);
        out_.library_changed = true;
      }
    }

    // Mixes.
    for (const std::string& id : ids) {
      if (!items_.count(id)) continue;
      Item& item = items_[id];
      if (item.kind() != kAmbientKindMix) continue;
      if (!item.live()) {
        if (item.local_id) {
          auto del = db_.Prepare("DELETE FROM mixes WHERE id = ?;");
          if (!del || !del->Bind(1, item.local_id).Run()) return false;
          Bind(item, 0, {});
          out_.library_changed = true;
        }
        continue;
      }
      const pb::AmbientItem& m = *item.rec.ambient;
      const std::optional<std::string> spec = CanonicalAmbientSpec(m.spec);
      if (!spec) continue;
      const std::string content = MixContent(m.name, *spec);
      if (item.local_id && content == item.base) continue;
      Mix mix;
      const Translate t = WireToLocal(*spec, [this](const std::string& sid) { return LocalOfSource(sid); }, &mix);
      if (t != Translate::kOk) continue;  // a source it names is not here yet
      const std::vector<ambient::SyncMixRow> mixes = ambient::ListMixRows(db_);
      if (!item.local_id) {
        // The same mix saved here under another item: as for sources.
        std::string other;
        for (const ambient::SyncMixRow& row : mixes) {
          for (const auto& [oid, o] : items_) {
            if (o.kind() == kAmbientKindMix && o.live() && o.local_id == row.id &&
                MixKey(row.name, WireOf(row.mix)) == MixKey(m.name, *spec)) {
              other = oid;
            }
          }
        }
        if (!other.empty()) {
          if (id < other) {
            Item& o = items_[other];
            const int64_t local = o.local_id;
            Write(other, std::nullopt, kAmbientKindMix, st);
            Bind(o, 0, {});
            Bind(item, local, content);
          }
          continue;
        }
        if (mix.empty()) continue;  // every source it had is gone
        if (Count("mixes") >= static_cast<int64_t>(ambient::kMaxSavedMixes)) continue;
        const int64_t local = ambient::InsertMixRow(db_, UniqueMixName(m.name, 0), mix, m.created_ms);
        if (!local) return false;
        Bind(item, local, content);
        out_.library_changed = true;
        continue;
      }
      bool here = false;
      for (const ambient::SyncMixRow& row : mixes) here = here || row.id == item.local_id;
      if (!here) continue;  // deleted here a moment ago: LocalToItems writes it
      if (mix.empty()) {
        // Its last source is gone: the mix goes with it (as when a source is deleted here).
        auto del = db_.Prepare("DELETE FROM mixes WHERE id = ?;");
        if (!del || !del->Bind(1, item.local_id).Run()) return false;
      } else if (!ambient::UpdateMixRow(db_, item.local_id, UniqueMixName(m.name, item.local_id), mix)) {
        return false;
      }
      Bind(item, item.local_id, content);
      out_.library_changed = true;
    }

    // The default mix.
    auto it = items_.find(kAmbientDefaultItemId);
    if (it != items_.end() && it->second.live() && it->second.rec.ambient->value != it->second.base) {
      const std::string& value = it->second.rec.ambient->value;
      std::optional<std::string> local;
      if (ambient::FindPreset(value)) {
        local = value;
      } else {
        const int64_t mix = [&]() -> int64_t {
          auto m = items_.find(value.substr(4));
          return m != items_.end() && m->second.live() && m->second.kind() == kAmbientKindMix ? m->second.local_id : 0;
        }();
        if (mix > 0) local = "mix:" + std::to_string(mix);
      }
      if (local) {
        Bind(it->second, 0, value);
        if (*local != local_default_) out_.default_mix = *local;
        local_default_ = *local;
      }
    }
    return true;
  }

  void Prune() {
    const int64_t now = in_.first.now_ms;
    for (auto it = items_.begin(); it != items_.end();) {
      const Item& item = it->second;
      if (!item.live() && !item.local_id && now && HlcPhysicalMs(item.rec.hlc) + kTombstoneRetentionMs < now) {
        if (item.stored) dropped_rows_.push_back(it->first);
        upload_.erase(it->first);
        it = items_.erase(it);
      } else {
        ++it;
      }
    }
  }

  bool Save() {
    for (const std::string& id : dropped_rows_) {
      auto st = db_.Prepare("DELETE FROM sync_items WHERE item_id = ?;");
      if (!st || !st->Bind(1, id).Run()) return false;
    }
    for (const auto& [id, item] : items_) {
      if (!item.dirty) continue;
      auto st = db_.Prepare("INSERT OR REPLACE INTO sync_items (item_id, record, local_id, base) VALUES (?, ?, ?, ?);");
      if (!st || !st->Bind(1, id).Bind(2, HexOf(item.rec)).Bind(3, item.local_id).Bind(4, item.base).Run()) return false;
    }
    return true;
  }

  db::Database& db_;
  const AmbientReconcileIn& in_;
  std::string local_default_;
  std::map<std::string, Item> items_;
  std::map<std::string, pb::PlainRecord> upload_;
  std::vector<std::string> dropped_rows_;
  AmbientReconcileOut out_;
};

}  // namespace

AmbientReconcileOut ReconcileAmbient(db::Database& db, const AmbientReconcileIn& in) { return Reconciler(db, in).Run(); }

// ---------------------------------------------------------------- the adapter

namespace {

class AmbientAdapter final : public CollectionAdapter {
 public:
  AmbientAdapter(std::function<ambient::AmbientSyncAccess*()> find_access, std::function<std::string()> sync_id,
                 AdapterEnv env)
      : find_access_(std::move(find_access)), sync_id_(std::move(sync_id)), env_(std::move(env)) {}
  ~AmbientAdapter() override {
    *alive_ = false;
    Stop();
  }

  std::string type() const override { return "ambient"; }

  void Start(SyncClock* clock, std::function<void(OutgoingRecord)> sink) override {
    clock_ = clock;
    sink_ = std::move(sink);
    started_ = true;
    ScanLocal();  // Changes made while sync was not running.
  }

  void Stop() override {
    started_ = false;
    sink_ = nullptr;
    if (observed_ && find_access_ && find_access_() == observed_) observed_->SetLocalChangeObserver(nullptr);
    observed_ = nullptr;
  }

  void ApplyRemoteResult(std::vector<IncomingRecord> records, std::function<void(ApplyResult)> done) override {
    ambient::AmbientSyncAccess* access = Access();
    if (!access) {
      done(ApplyResult{{}, false});
      return;
    }
    AmbientReconcileIn in = Input(access);
    in.incoming = DecodeIncoming(records, clock_);
    in.first = MakeStamp(clock_, env_);
    in.second = MakeStamp(clock_, env_);
    Post(access, std::move(in), [done = std::move(done)](AmbientReconcileOut out) mutable {
      done(ApplyResult{std::move(out.upload), out.ok});
    });
  }

  OutgoingRecord MergeConflict(const OutgoingRecord& local, const IncomingRecord& server) override {
    pb::PlainRecord l, s;
    if (!pb::Decode(local.plain_record, &l) || !pb::Decode(server.plain_record, &s)) return local;
    if (server.server_deleted) {
      s.deleted = true;
      if (s.ambient) {
        pb::AmbientItem t;
        t.item_id = s.ambient->item_id;
        t.kind = s.ambient->kind;
        s.ambient = std::move(t);
      }
    }
    if (!ValidAmbientRecord(s) || s.ambient->item_id != local.natural_id) return local;
    return MakeOutgoing(local.natural_id, MergeAmbient(l, s));
  }

  void CollectAll(std::function<void(std::vector<OutgoingRecord>)> done) override {
    ambient::AmbientSyncAccess* access = Access();
    if (!access) {
      done({});
      return;
    }
    AmbientReconcileIn in = Input(access);
    in.first = MakeStamp(clock_, env_);
    in.second = MakeStamp(clock_, env_);
    in.collect_all = true;
    Post(access, std::move(in), [done = std::move(done)](AmbientReconcileOut out) mutable {
      done(out.ok ? std::move(out.upload) : std::vector<OutgoingRecord>{});
    });
  }

 private:
  ambient::AmbientSyncAccess* Access() {
    ambient::AmbientSyncAccess* access = find_access_ ? find_access_() : nullptr;
    if (started_ && access && access != observed_) {
      observed_ = access;
      auto alive = alive_;
      access->SetLocalChangeObserver([this, alive] {
        if (*alive) ScanLocal();
      });
    }
    return access;
  }

  AmbientReconcileIn Input(ambient::AmbientSyncAccess* access) {
    AmbientReconcileIn in;
    in.local_default = access->DefaultMix();
    in.sync_id = sync_id_ ? sync_id_() : std::string();
    return in;
  }

  // Runs one step on the DB thread; |done| gets the result on the UI thread after the library was refreshed.
  void Post(ambient::AmbientSyncAccess* access, AmbientReconcileIn in, std::function<void(AmbientReconcileOut)> done) {
    auto alive = alive_;
    auto post_ui = env_.post_ui;
    auto input = std::make_shared<AmbientReconcileIn>(std::move(in));
    access->PostDb([this, alive, input, post_ui, done = std::move(done)](db::Database* db) mutable {
      auto out = std::make_shared<AmbientReconcileOut>();
      if (db) {
        *out = ReconcileAmbient(*db, *input);
      } else {
        out->ok = false;
      }
      post_ui([this, alive, out, done = std::move(done)]() mutable {
        if (*alive && out->ok && (out->library_changed || out->default_mix)) {
          if (ambient::AmbientSyncAccess* a = find_access_ ? find_access_() : nullptr) {
            a->ChangedFromSync(out->library_changed, out->default_mix);
          }
        }
        done(std::move(*out));
      });
    });
  }

  // Stamps and uploads every local change.
  void ScanLocal() {
    if (!started_) return;
    ambient::AmbientSyncAccess* access = Access();
    if (!access) return;
    AmbientReconcileIn in = Input(access);
    in.first = MakeStamp(clock_, env_);
    in.second = MakeStamp(clock_, env_);
    auto alive = alive_;
    Post(access, std::move(in), [this, alive](AmbientReconcileOut out) {
      if (!*alive || !started_ || !sink_ || !out.ok) return;
      for (OutgoingRecord& r : out.upload) sink_(std::move(r));
    });
  }

  std::function<ambient::AmbientSyncAccess*()> find_access_;
  std::function<std::string()> sync_id_;
  AdapterEnv env_;
  SyncClock* clock_ = nullptr;
  std::function<void(OutgoingRecord)> sink_;
  bool started_ = false;
  ambient::AmbientSyncAccess* observed_ = nullptr;
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

}  // namespace

std::unique_ptr<CollectionAdapter> CreateAmbientAdapter(std::function<ambient::AmbientSyncAccess*()> find_access,
                                                        std::function<std::string()> sync_id, AdapterEnv env) {
  return std::make_unique<AmbientAdapter>(std::move(find_access), std::move(sync_id), std::move(env));
}

}  // namespace veyra::sync
