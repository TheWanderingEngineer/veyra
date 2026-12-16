#include "app/features/sync/collections/core/spaces_sync.h"

#include <algorithm>
#include <map>
#include <set>
#include <utility>
#include <vector>

#include "app/features/spaces/core/space_list.h"
#include "app/features/sync/collections/core/merge.h"
#include "app/features/sync/collections/core/sync_meta_store.h"
#include "app/features/sync/collections/core/sync_util.h"
#include "app/services/prefs/prefs.h"

namespace veyra::sync {
namespace {

constexpr char kNamespace[] = "spaces";
constexpr char kInitialKey[] = "#initial";

// A space's synced fields as one string (what "changed locally" compares).
std::string LocalFields(const spaces::Space& s) {
  return s.name + '\t' + s.icon + '\t' + s.color + '\t' + std::to_string(s.order);
}

spaces::Space SpaceOf(const pb::SpaceItem& item) {
  spaces::Space s;
  s.id = item.space_id;
  s.name = spaces::SanitizeSpaceName(item.name);
  s.icon = spaces::SanitizeSpaceIcon(item.icon);
  s.color = spaces::SanitizeSpaceColor(item.color);
  s.order = item.order;
  return s;
}

struct Shadow {
  pb::PlainRecord record;
  std::string local;  // LocalFields when both last agreed; "" while the space is not in the local list.
};

std::string EncodeShadow(const Shadow& s) {
  return HexEncode(pb::EncodeToString(s.record)) + ":" + HexEncode(s.local);
}

bool DecodeShadow(const std::string& text, Shadow* out) {
  const size_t colon = text.find(':');
  if (colon == std::string::npos) return false;
  std::string bytes;
  if (!HexDecode(text.substr(0, colon), &bytes) || !pb::Decode(bytes, &out->record) || !out->record.space) {
    return false;
  }
  return HexDecode(text.substr(colon + 1), &out->local);
}

class SpacesAdapter final : public CollectionAdapter {
 public:
  SpacesAdapter(prefs::Prefs* prefs, std::shared_ptr<SyncMetaStore> meta, AdapterEnv env)
      : prefs_(prefs), meta_(std::move(meta)), env_(std::move(env)) {}
  ~SpacesAdapter() override {
    *alive_ = false;
    Stop();
  }

  std::string type() const override { return "spaces"; }

  void Start(SyncClock* clock, std::function<void(OutgoingRecord)> sink) override {
    clock_ = clock;
    sink_ = std::move(sink);
    started_ = true;
    if (prefs_ && observer_id_ == 0) {
      auto alive = alive_;
      observer_id_ = prefs_->AddObserver([this, alive](const std::string& key) {
        if (!*alive || applying_ || key != spaces::kListPref) return;
        ScheduleFlush();
      });
    }
    WhenLoaded([this] { Flush(true); });
  }

  void Stop() override {
    started_ = false;
    sink_ = nullptr;
    if (prefs_ && observer_id_) prefs_->RemoveObserver(observer_id_);
    observer_id_ = 0;
  }

  void ApplyRemote(std::vector<IncomingRecord> records,
                   std::function<void(std::vector<OutgoingRecord>)> done) override {
    auto decoded = std::make_shared<std::vector<pb::PlainRecord>>(DecodeIncoming(records, clock_));
    WhenLoaded([this, decoded, done = std::move(done)] {
      std::map<std::string, pb::PlainRecord> upload;
      for (pb::PlainRecord& r : Flush(false)) upload[r.space->space_id] = std::move(r);
      bool touched = false;
      for (const pb::PlainRecord& in : *decoded) {
        if (!ValidSpaceRecord(in)) continue;
        const std::string id = in.space->space_id;
        pb::PlainRecord remote = in;
        remote.schema = std::max<uint32_t>(remote.schema, kRecordSchema);
        auto it = shadow_.find(id);
        const pb::PlainRecord merged = it == shadow_.end() ? remote : MergeSpace(it->second.record, remote);
        shadow_[id].record = merged;
        Save(id);
        remote_dirty_.insert(id);
        touched = true;
        if (pb::EncodeToString(merged) != pb::EncodeToString(remote)) {
          upload[id] = merged;
        } else {
          upload.erase(id);
        }
      }
      if (touched) ApplyToPref();
      std::vector<OutgoingRecord> out;
      for (auto& [id, r] : upload) out.push_back(MakeOutgoing(id, r));
      done(std::move(out));
    });
  }

  OutgoingRecord MergeConflict(const OutgoingRecord& local, const IncomingRecord& server) override {
    pb::PlainRecord l, s;
    if (!pb::Decode(local.plain_record, &l) || !pb::Decode(server.plain_record, &s)) return local;
    if (server.server_deleted) s.deleted = true;
    if (!ValidSpaceRecord(l) || !ValidSpaceRecord(s)) return local;
    return MakeOutgoing(local.natural_id, MergeSpace(l, s));
  }

  void CollectAll(std::function<void(std::vector<OutgoingRecord>)> done) override {
    WhenLoaded([this, done = std::move(done)] {
      if (!initial_) {
        initial_ = true;
        meta_->Put(kNamespace, kInitialKey, "1");
      }
      Flush(false);
      std::vector<OutgoingRecord> out;
      for (const auto& [id, s] : shadow_) out.push_back(MakeOutgoing(id, s.record));
      done(std::move(out));
    });
  }

 private:
  bool PrefReady() const { return prefs_ && prefs_->IsRegistered(spaces::kListPref); }

  void WhenLoaded(std::function<void()> task) {
    if (loaded_) {
      task();
      return;
    }
    waiting_.push_back(std::move(task));
    if (loading_) return;
    loading_ = true;
    auto alive = alive_;
    meta_->Load(kNamespace, [this, alive](std::map<std::string, std::string> values) {
      if (!*alive) return;
      for (const auto& [key, text] : values) {
        if (key == kInitialKey) {
          initial_ = text == "1";
          continue;
        }
        Shadow s;
        if (DecodeShadow(text, &s) && spaces::IsValidSpaceId(key)) shadow_[key] = std::move(s);
      }
      loaded_ = true;
      loading_ = false;
      std::vector<std::function<void()>> tasks = std::move(waiting_);
      waiting_.clear();
      for (auto& t : tasks) t();
    });
  }

  void ScheduleFlush() {
    if (flush_scheduled_) return;
    flush_scheduled_ = true;
    auto alive = alive_;
    env_.post_ui([this, alive] {
      if (!*alive) return;
      flush_scheduled_ = false;
      WhenLoaded([this] { Flush(true); });
    });
  }

  void Save(const std::string& id) { meta_->Put(kNamespace, id, EncodeShadow(shadow_[id])); }

  // The downloaded merges (remote_dirty_) into the pref: live items are added or updated, tombstones remove their
  // space. Other spaces stay as they are. A record the pref is not registered for yet waits.
  void ApplyToPref() {
    if (!PrefReady()) {
      apply_pending_ = true;
      return;
    }
    apply_pending_ = false;
    const std::string text = prefs_->GetString(spaces::kListPref);
    std::vector<spaces::Space> list = text.empty() ? std::vector<spaces::Space>() : spaces::DecodeSpaces(text);
    for (const std::string& id : remote_dirty_) {
      Shadow& s = shadow_[id];
      const bool here = spaces::FindSpace(list, id) != nullptr;
      if (s.record.deleted) {
        if (here) std::erase_if(list, [&](const spaces::Space& x) { return x.id == id; });
        if (!s.local.empty()) {
          s.local.clear();
          Save(id);
        }
        continue;
      }
      spaces::Space space = SpaceOf(*s.record.space);
      if (here) {
        *std::find_if(list.begin(), list.end(), [&](const spaces::Space& x) { return x.id == id; }) = space;
      } else {
        list.push_back(space);
      }
      if (std::string fields = LocalFields(space); fields != s.local) {
        s.local = std::move(fields);
        Save(id);
      }
    }
    remote_dirty_.clear();
    // Every space deleted: the profile is back to its implicit default (DecodeSpaces of an empty text).
    std::string next = list.empty() ? std::string() : spaces::EncodeSpaces(spaces::NormalizeSpaces(list));
    if (next != text) {
      applying_ = true;
      prefs_->Set(spaces::kListPref, next);
      applying_ = false;
    }
  }

  // Local changes since the last look. |emit|: hand them to the engine (else returned only).
  std::vector<pb::PlainRecord> Flush(bool emit) {
    std::vector<pb::PlainRecord> out;
    if (!PrefReady()) return out;
    if (apply_pending_) ApplyToPref();
    const std::string text = prefs_->GetString(spaces::kListPref);
    if (text.empty()) return out;  // The implicit default list: nothing to say.
    const std::vector<spaces::Space> list = spaces::DecodeSpaces(text);
    SyncStamp st;
    bool stamped = false;
    auto stamp = [&]() -> const SyncStamp& {
      if (!stamped) {
        st = MakeStamp(clock_, env_);
        stamped = true;
      }
      return st;
    };
    std::set<std::string> present;
    for (const spaces::Space& s : list) {
      present.insert(s.id);
      const std::string fields = LocalFields(s);
      auto it = shadow_.find(s.id);
      if (it != shadow_.end() && !it->second.record.deleted && it->second.local == fields) continue;
      if (it == shadow_.end() && !initial_) continue;  // CollectAll uploads it.
      pb::PlainRecord r;
      r.schema = kRecordSchema;
      r.hlc = stamp().hlc;
      r.device_id = stamp().device_id;
      pb::SpaceItem& item = r.space.emplace();
      item.space_id = s.id;
      item.name = s.name;
      item.icon = s.icon;
      item.color = s.color;
      item.order = s.order;
      if (it != shadow_.end() && it->second.record.space) item.unknown = it->second.record.space->unknown;
      Shadow& sh = shadow_[s.id];
      sh.record = r;
      sh.local = fields;
      Save(s.id);
      out.push_back(std::move(r));
    }
    for (auto& [id, sh] : shadow_) {
      if (present.count(id) || sh.record.deleted || sh.local.empty()) continue;
      // Gone from the list here: a delete.
      pb::PlainRecord r;
      r.schema = kRecordSchema;
      r.deleted = true;
      r.hlc = stamp().hlc;
      r.device_id = stamp().device_id;
      r.space.emplace().space_id = id;
      sh.record = r;
      sh.local.clear();
      Save(id);
      out.push_back(std::move(r));
    }
    if (emit && started_ && sink_) {
      for (const pb::PlainRecord& r : out) sink_(MakeOutgoing(r.space->space_id, r));
    }
    return out;
  }

  prefs::Prefs* prefs_;
  std::shared_ptr<SyncMetaStore> meta_;
  AdapterEnv env_;
  SyncClock* clock_ = nullptr;
  std::function<void(OutgoingRecord)> sink_;
  bool started_ = false;
  int observer_id_ = 0;
  bool applying_ = false;
  bool apply_pending_ = false;
  bool flush_scheduled_ = false;
  bool loaded_ = false;
  bool loading_ = false;
  bool initial_ = false;
  std::vector<std::function<void()>> waiting_;
  std::map<std::string, Shadow> shadow_;
  std::set<std::string> remote_dirty_;  // Merged from downloads, not yet in the pref.
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

}  // namespace

bool ValidSpaceRecord(const pb::PlainRecord& r) {
  return r.space.has_value() && spaces::IsValidSpaceId(r.space->space_id);
}

pb::PlainRecord MergeSpace(const pb::PlainRecord& a, const pb::PlainRecord& b) { return MergeWholeRecord(a, b); }

std::unique_ptr<CollectionAdapter> CreateSpacesAdapter(prefs::Prefs* prefs, std::shared_ptr<SyncMetaStore> meta,
                                                       AdapterEnv env) {
  return std::make_unique<SpacesAdapter>(prefs, std::move(meta), std::move(env));
}

}  // namespace veyra::sync
