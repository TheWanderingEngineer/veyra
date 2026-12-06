#include "app/features/sync/collections/core/readinglist_sync.h"

#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "app/features/readinglist/core/reading_list_sync_access.h"
#include "app/features/readinglist/core/reading_list_url.h"
#include "app/features/sync/collections/core/merge.h"
#include "app/features/sync/collections/core/sync_util.h"

namespace veyra::sync {
namespace {

using readinglist::Entry;
using readinglist::ReadingListStore;
using readinglist::Stamp;

// Encoding of one unit, for ties between two different values with the same stamp.
template <typename T>
std::string UnitBytes(const T& unit, std::optional<T> pb::ReadingListItem::*member) {
  pb::PlainRecord r;
  (r.reading_list.emplace().*member) = unit;
  return pb::EncodeToString(r);
}

template <typename T>
std::optional<T> UnitMax(const std::optional<T>& a, const std::optional<T>& b, std::optional<T> pb::ReadingListItem::*member) {
  if (!a) return b;
  if (!b) return a;
  const int c = CompareStamp(a->hlc, a->device_id, b->hlc, b->device_id);
  if (c != 0) return c > 0 ? a : b;
  return UnitBytes(*a, member) >= UnitBytes(*b, member) ? a : b;
}

bool Older(uint64_t hlc, const std::string& device, const pb::ReadingListItem& m) {
  return CompareStamp(hlc, device, m.deleted_hlc, m.deleted_device) < 0;
}

std::string HexOf(const pb::PlainRecord& r) { return HexEncode(pb::EncodeToString(r)); }

// The record kept in Entry::extra (unknown fields of newer clients), if any.
std::optional<pb::PlainRecord> ExtraOf(const Entry& e) {
  if (e.extra.empty()) return std::nullopt;
  std::string bytes;
  pb::PlainRecord r;
  if (!HexDecode(e.extra, &bytes) || !pb::Decode(bytes, &r) || !r.reading_list) return std::nullopt;
  return r;
}

void Bump(pb::PlainRecord* r, uint64_t hlc, const std::string& device) {
  if (CompareStamp(hlc, device, r->hlc, r->device_id) > 0) {
    r->hlc = hlc;
    r->device_id = device;
  }
}

}  // namespace

pb::PlainRecord NormalizeReadingList(const pb::PlainRecord& r) {
  pb::PlainRecord out = r;
  if (!out.reading_list) return out;
  pb::ReadingListItem& m = *out.reading_list;
  if (m.url && Older(m.url->hlc, m.url->device_id, m)) m.url.reset();
  if (m.info && Older(m.info->hlc, m.info->device_id, m)) m.info.reset();
  if (m.state && Older(m.state->hlc, m.state->device_id, m)) m.state.reset();
  if (m.progress && Older(m.progress->hlc, m.progress->device_id, m)) m.progress.reset();
  out.deleted = !m.url.has_value();
  out.schema = std::max<uint32_t>(out.schema, kRecordSchema);
  return out;
}

pb::PlainRecord MergeReadingList(const pb::PlainRecord& a, const pb::PlainRecord& b) {
  pb::PlainRecord out;
  MergeStamp(a, b, &out);
  const pb::PlainRecord& later = LaterRecord(a, b);
  out.unknown = later.unknown;
  const pb::ReadingListItem empty;
  const pb::ReadingListItem& ia = a.reading_list ? *a.reading_list : empty;
  const pb::ReadingListItem& ib = b.reading_list ? *b.reading_list : empty;
  pb::ReadingListItem& m = out.reading_list.emplace();
  m.item_id = !ia.item_id.empty() ? ia.item_id : ib.item_id;
  m.url = LwwMerge(ia.url, ib.url);
  m.info = UnitMax(ia.info, ib.info, &pb::ReadingListItem::info);
  m.state = UnitMax(ia.state, ib.state, &pb::ReadingListItem::state);
  m.progress = UnitMax(ia.progress, ib.progress, &pb::ReadingListItem::progress);
  const bool a_del = CompareStamp(ia.deleted_hlc, ia.deleted_device, ib.deleted_hlc, ib.deleted_device) >= 0;
  m.deleted_hlc = a_del ? ia.deleted_hlc : ib.deleted_hlc;
  m.deleted_device = a_del ? ia.deleted_device : ib.deleted_device;
  m.unknown = later.reading_list ? later.reading_list->unknown : std::string();
  return NormalizeReadingList(out);
}

bool ValidReadingListRecord(const pb::PlainRecord& r) {
  if (!r.reading_list) return false;
  const pb::ReadingListItem& m = *r.reading_list;
  if (!readinglist::IsItemId(m.item_id)) return false;
  if (m.url && (!readinglist::IsSaveableUrl(m.url->value) || readinglist::ItemIdForUrl(m.url->value) != m.item_id)) {
    return false;
  }
  // Values the store keeps as they are (so the record it gives back is the same): no NULs, sane sizes and ranges.
  auto ok = [](const std::string& s, size_t max) { return s.size() <= max && s.find('\0') == std::string::npos; };
  if (!ok(m.deleted_device, 128) || (m.url && !ok(m.url->device_id, 128))) return false;
  if (m.info && (!ok(m.info->title, 4096) || !ok(m.info->site, 1024) || !ok(m.info->excerpt, 8192) ||
                 !ok(m.info->lead_image, readinglist::kMaxUrlBytes) || !ok(m.info->lang, 64) || !ok(m.info->dir, 8) ||
                 !ok(m.info->device_id, 128) || m.info->minutes > 999)) {
    return false;
  }
  if (m.state && !ok(m.state->device_id, 128)) return false;
  if (m.progress && (!ok(m.progress->device_id, 128) || m.progress->permille > 1000)) return false;
  return true;
}

pb::PlainRecord ReadingListRecordOf(const Entry& e) {
  const std::optional<pb::PlainRecord> extra = ExtraOf(e);
  pb::PlainRecord r;
  if (extra) {
    r.schema = extra->schema;
    r.hlc = extra->hlc;
    r.device_id = extra->device_id;
    r.unknown = extra->unknown;
  }
  r.schema = std::max<uint32_t>(r.schema, kRecordSchema);
  pb::ReadingListItem& m = r.reading_list.emplace();
  const pb::ReadingListItem* old = extra ? &*extra->reading_list : nullptr;
  if (old) m.unknown = old->unknown;
  m.item_id = e.id;
  if (e.alive && e.add.hlc) {
    m.url = Lww(e.url, e.add.hlc, e.add.device);
    if (old && old->url && old->url->hlc == e.add.hlc && old->url->device_id == e.add.device) m.url->unknown = old->url->unknown;
    Bump(&r, e.add.hlc, e.add.device);
  }
  if (e.info_stamp.hlc) {
    pb::ReadingListInfo& i = m.info.emplace();
    i.title = e.info.title;
    i.site = e.info.site;
    i.excerpt = e.info.excerpt;
    i.lead_image = e.info.lead_image;
    i.minutes = static_cast<uint32_t>(std::max(0, e.info.minutes));
    i.lang = e.info.lang;
    i.dir = e.info.dir;
    i.hlc = e.info_stamp.hlc;
    i.device_id = e.info_stamp.device;
    if (old && old->info && old->info->hlc == i.hlc && old->info->device_id == i.device_id) i.unknown = old->info->unknown;
    Bump(&r, i.hlc, i.device_id);
  }
  if (e.state.hlc) {
    pb::ReadingListState& s = m.state.emplace();
    s.read = e.read;
    s.hlc = e.state.hlc;
    s.device_id = e.state.device;
    if (old && old->state && old->state->hlc == s.hlc && old->state->device_id == s.device_id) s.unknown = old->state->unknown;
    Bump(&r, s.hlc, s.device_id);
  }
  if (e.progress.hlc) {
    pb::ReadingListProgress& p = m.progress.emplace();
    p.permille = static_cast<uint32_t>(std::clamp(e.permille, 0, 1000));
    p.hlc = e.progress.hlc;
    p.device_id = e.progress.device;
    if (old && old->progress && old->progress->hlc == p.hlc && old->progress->device_id == p.device_id) {
      p.unknown = old->progress->unknown;
    }
    Bump(&r, p.hlc, p.device_id);
  }
  m.deleted_hlc = e.del.hlc;
  m.deleted_device = e.del.device;
  if (e.del.hlc) Bump(&r, e.del.hlc, e.del.device);
  return NormalizeReadingList(r);
}

Entry StampReadingListEntry(const Entry& e, uint64_t first, uint64_t second, const std::string& device_id) {
  Entry out = e;
  const bool add = e.dirty & readinglist::kDirtyAdd;
  const bool del = e.dirty & readinglist::kDirtyDelete;
  uint64_t add_hlc = first;
  uint64_t del_hlc = first;
  uint64_t unit_hlc = first;
  if (add && del) {
    if (e.alive) {
      del_hlc = first;
      add_hlc = second;
      unit_hlc = second;  // written with the re-add, after the delete
    } else {
      add_hlc = first;
      del_hlc = second;
    }
  }
  if (add && e.alive) out.add = Stamp{add_hlc, device_id};
  if (del) out.del = Stamp{del_hlc, device_id};
  if (e.alive) {
    if (e.dirty & readinglist::kDirtyInfo) out.info_stamp = Stamp{unit_hlc, device_id};
    if (e.dirty & readinglist::kDirtyState) out.state = Stamp{unit_hlc, device_id};
    if (e.dirty & readinglist::kDirtyProgress) out.progress = Stamp{unit_hlc, device_id};
  }
  out.dirty = 0;
  return out;
}

Entry ReadingListEntryOf(const pb::PlainRecord& r, const Entry* base) {
  Entry e = base ? *base : Entry();
  const pb::ReadingListItem empty;
  const pb::ReadingListItem& m = r.reading_list ? *r.reading_list : empty;
  e.id = m.item_id;
  e.alive = m.url.has_value() && !r.deleted;
  const Stamp add = m.url ? Stamp{m.url->hlc, m.url->device_id} : Stamp{};
  if (e.alive) {
    e.url = m.url->value;
    if (!base || !base->alive || !(base->add == add)) e.added_ms = HlcPhysicalMs(add.hlc);
    e.deleted_ms = 0;
  } else {
    e.url.clear();
    e.deleted_ms = HlcPhysicalMs(m.deleted_hlc);
  }
  e.add = add;
  if (m.info) {
    e.info.title = m.info->title;
    e.info.site = m.info->site;
    e.info.excerpt = m.info->excerpt;
    e.info.lead_image = m.info->lead_image;
    e.info.minutes = static_cast<int>(std::min<uint32_t>(m.info->minutes, 999));
    e.info.lang = m.info->lang;
    e.info.dir = m.info->dir;
    e.info_stamp = Stamp{m.info->hlc, m.info->device_id};
  } else {
    e.info = readinglist::ArticleInfo();
    e.info_stamp = Stamp{};
  }
  const Stamp state = m.state ? Stamp{m.state->hlc, m.state->device_id} : Stamp{};
  e.read = m.state && m.state->read;
  if (!(state == e.state) || !base) e.read_ms = state.hlc ? HlcPhysicalMs(state.hlc) : 0;
  e.state = state;
  const Stamp progress = m.progress ? Stamp{m.progress->hlc, m.progress->device_id} : Stamp{};
  e.permille = m.progress ? static_cast<int>(std::min<uint32_t>(m.progress->permille, 1000)) : 0;
  if (!(progress == e.progress) || !base) e.progress_ms = progress.hlc ? HlcPhysicalMs(progress.hlc) : 0;
  e.progress = progress;
  e.del = Stamp{m.deleted_hlc, m.deleted_device};
  e.dirty = 0;
  e.extra = HexOf(r);
  if (!e.alive) e.has_offline = false;
  return e;
}

namespace {

class ReadingListAdapter final : public CollectionAdapter {
 public:
  ReadingListAdapter(std::function<readinglist::ReadingListSyncAccess*()> find_access, AdapterEnv env)
      : find_access_(std::move(find_access)), env_(std::move(env)) {}
  ~ReadingListAdapter() override {
    *alive_ = false;
    Stop();
  }

  std::string type() const override { return "readinglist"; }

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
    auto decoded = std::make_shared<std::vector<pb::PlainRecord>>(DecodeIncoming(records, clock_));
    readinglist::ReadingListSyncAccess* access = Access();
    if (!access) {
      done(ApplyResult{{}, false});
      return;
    }
    const SyncStamp first = MakeStamp(clock_, env_);
    const SyncStamp second = MakeStamp(clock_, env_);
    auto post_ui = env_.post_ui;
    auto alive = alive_;
    access->PostDb([this, alive, decoded, first, second, post_ui, done = std::move(done)](db::Database* db) mutable {
      auto result = std::make_shared<ApplyResult>();
      bool changed = false;
      if (!db) {
        result->applied = false;
      } else {
        ReadingListStore store(*db);
        std::map<std::string, pb::PlainRecord> upload;
        for (const pb::PlainRecord& in : *decoded) {
          if (!ValidReadingListRecord(in)) continue;
          const pb::PlainRecord remote = NormalizeReadingList(in);
          const std::string id = remote.reading_list->item_id;
          const std::optional<Entry> local = store.Get(id);
          pb::PlainRecord merged = remote;
          std::optional<Entry> stamped;
          if (local) {
            stamped = local->dirty ? StampReadingListEntry(*local, first.hlc, second.hlc, first.device_id) : *local;
            merged = MergeReadingList(ReadingListRecordOf(*stamped), remote);
          }
          const Entry target = ReadingListEntryOf(merged, stamped ? &*stamped : nullptr);
          if (!local || !(target == *local)) {
            if (store.PutEntry(target)) {
              changed = true;
            } else {
              result->applied = false;
            }
          }
          if (pb::EncodeToString(merged) != pb::EncodeToString(remote)) {
            upload[id] = merged;
          } else {
            upload.erase(id);
          }
        }
        if (result->applied) {
          for (auto& [id, r] : upload) result->upload.push_back(MakeOutgoing(id, r));
        }
      }
      post_ui([this, alive, result, changed, done = std::move(done)]() mutable {
        if (changed && *alive) {
          if (readinglist::ReadingListSyncAccess* a = Access()) a->ChangedFromSync();
        }
        done(std::move(*result));
      });
    });
  }

  OutgoingRecord MergeConflict(const OutgoingRecord& local, const IncomingRecord& server) override {
    pb::PlainRecord l, s;
    if (!pb::Decode(local.plain_record, &l) || !pb::Decode(server.plain_record, &s)) return local;
    if (server.server_deleted) s.deleted = true;
    if (!ValidReadingListRecord(s)) return local;
    return MakeOutgoing(local.natural_id, MergeReadingList(l, NormalizeReadingList(s)));
  }

  void CollectAll(std::function<void(std::vector<OutgoingRecord>)> done) override {
    readinglist::ReadingListSyncAccess* access = Access();
    if (!access) {
      done({});
      return;
    }
    const SyncStamp first = MakeStamp(clock_, env_);
    const SyncStamp second = MakeStamp(clock_, env_);
    const int64_t now = env_.now_ms ? env_.now_ms() : 0;
    auto post_ui = env_.post_ui;
    access->PostDb([first, second, now, post_ui, done = std::move(done)](db::Database* db) mutable {
      auto out = std::make_shared<std::vector<OutgoingRecord>>();
      if (db) {
        ReadingListStore store(*db);
        for (const Entry& e : store.All()) {
          if (!e.alive && now && e.deleted_ms < now - readinglist::kTombstoneRetentionMs) continue;
          Entry s = e;
          if (e.dirty) {
            s = StampReadingListEntry(e, first.hlc, second.hlc, first.device_id);
            const pb::PlainRecord r = ReadingListRecordOf(s);
            s.extra = HexOf(r);
            store.PutEntry(s);
          }
          out->push_back(MakeOutgoing(e.id, ReadingListRecordOf(s)));
        }
      }
      post_ui([out, done = std::move(done)]() mutable { done(std::move(*out)); });
    });
  }

 private:
  readinglist::ReadingListSyncAccess* Access() {
    readinglist::ReadingListSyncAccess* access = find_access_ ? find_access_() : nullptr;
    if (started_ && access && access != observed_) {
      observed_ = access;
      auto alive = alive_;
      access->SetLocalChangeObserver([this, alive] {
        if (*alive) ScanLocal();
      });
    }
    return access;
  }

  // Stamps and uploads every local change the store marked.
  void ScanLocal() {
    if (!started_) return;
    readinglist::ReadingListSyncAccess* access = Access();
    if (!access) return;
    const SyncStamp first = MakeStamp(clock_, env_);
    const SyncStamp second = MakeStamp(clock_, env_);
    auto post_ui = env_.post_ui;
    auto alive = alive_;
    access->PostDb([this, alive, first, second, post_ui](db::Database* db) {
      if (!db) return;
      ReadingListStore store(*db);
      auto out = std::make_shared<std::vector<OutgoingRecord>>();
      for (const Entry& e : store.DirtyEntries()) {
        Entry s = StampReadingListEntry(e, first.hlc, second.hlc, first.device_id);
        const pb::PlainRecord r = ReadingListRecordOf(s);
        s.extra = HexOf(r);
        if (!store.PutEntry(s)) continue;
        out->push_back(MakeOutgoing(e.id, r));
      }
      if (out->empty()) return;
      post_ui([this, alive, out] {
        if (!*alive || !started_ || !sink_) return;
        for (OutgoingRecord& r : *out) sink_(std::move(r));
      });
    });
  }

  std::function<readinglist::ReadingListSyncAccess*()> find_access_;
  AdapterEnv env_;
  SyncClock* clock_ = nullptr;
  std::function<void(OutgoingRecord)> sink_;
  bool started_ = false;
  readinglist::ReadingListSyncAccess* observed_ = nullptr;
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

}  // namespace

std::unique_ptr<CollectionAdapter> CreateReadingListAdapter(
    std::function<readinglist::ReadingListSyncAccess*()> find_access, AdapterEnv env) {
  return std::make_unique<ReadingListAdapter>(std::move(find_access), std::move(env));
}

}  // namespace veyra::sync
