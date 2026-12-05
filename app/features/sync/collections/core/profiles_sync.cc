#include "app/features/sync/collections/core/profiles_sync.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <map>
#include <optional>
#include <set>
#include <utility>

#include "app/features/sync/collections/core/merge.h"
#include "app/features/sync/collections/core/sync_util.h"
#include "app/services/profiles/profile_store.h"

namespace veyra::sync {
namespace {

using profiles::Profile;
using profiles::ProfileStore;

// ------------------------------------------------------------------ stored state

// The local picture as Meta remembers it: "" for none, else a 64-bit FNV-1a digest in hex (the picture itself
// is already in the stored record; a digest keeps profiles.db from holding it a third time).
std::string PictureDigest(const std::string& picture) {
  if (picture.empty()) return {};
  uint64_t h = 14695981039346656037ull;
  for (const char c : picture) {
    h ^= static_cast<unsigned char>(c);
    h *= 1099511628211ull;
  }
  std::string bytes(8, '\0');
  for (int i = 0; i < 8; ++i) bytes[static_cast<size_t>(i)] = static_cast<char>((h >> (8 * (7 - i))) & 0xFF);
  return HexEncode(bytes);
}

struct Meta {
  bool has_record = false;
  pb::PlainRecord record;
  std::string name, color, avatar;  // what the local profile had when sync last looked
  std::string picture;              // PictureDigest of the local picture then
};

// "<record hex>:<name hex>:<color hex>:<avatar hex>[:<picture digest>]" (the fifth part since 0.2.6; a meta
// without it means "no picture").
std::string EncodeMeta(const Meta& m) {
  return (m.has_record ? HexEncode(pb::EncodeToString(m.record)) : std::string()) + ":" + HexEncode(m.name) + ":" +
         HexEncode(m.color) + ":" + HexEncode(m.avatar) + (m.picture.empty() ? std::string() : ":" + m.picture);
}

Meta DecodeMeta(const std::string& text) {
  Meta m;
  std::vector<std::string> parts;
  size_t start = 0;
  while (true) {
    const size_t colon = text.find(':', start);
    parts.push_back(text.substr(start, colon == std::string::npos ? std::string::npos : colon - start));
    if (colon == std::string::npos) break;
    start = colon + 1;
  }
  if (parts.size() != 4 && parts.size() != 5) return Meta();
  if (parts.size() == 5) m.picture = parts[4];
  std::string bytes;
  if (!parts[0].empty() && HexDecode(parts[0], &bytes) && pb::Decode(bytes, &m.record) && m.record.profile) {
    m.has_record = true;
  }
  if (!HexDecode(parts[1], &m.name) || !HexDecode(parts[2], &m.color) || !HexDecode(parts[3], &m.avatar)) {
    return Meta();
  }
  return m;
}

struct State {
  bool initial = false;
  bool create = true;
  std::vector<std::string> linked;  // sync IDs linked when sync last looked
};

State DecodeState(const std::string& text) {
  State s;
  size_t start = 0;
  while (start < text.size()) {
    size_t end = text.find(';', start);
    if (end == std::string::npos) end = text.size();
    const std::string item = text.substr(start, end - start);
    const size_t eq = item.find('=');
    if (eq != std::string::npos) {
      const std::string key = item.substr(0, eq);
      const std::string value = item.substr(eq + 1);
      if (key == "initial") s.initial = value == "1";
      if (key == "create") s.create = value != "0";
      if (key == "linked") {
        size_t p = 0;
        while (p < value.size()) {
          size_t comma = value.find(',', p);
          if (comma == std::string::npos) comma = value.size();
          if (IsValidSyncId(value.substr(p, comma - p))) s.linked.push_back(value.substr(p, comma - p));
          p = comma + 1;
        }
      }
    }
    start = end + 1;
  }
  return s;
}

std::string EncodeState(const State& s) {
  std::string linked;
  for (const std::string& id : s.linked) linked += (linked.empty() ? "" : ",") + id;
  return std::string("initial=") + (s.initial ? "1" : "0") + ";create=" + (s.create ? "1" : "0") + ";linked=" + linked;
}

double OrderValue(const pb::PlainRecord& r) {
  if (!r.profile || !r.profile->order || r.profile->order->value.empty()) return HUGE_VAL;
  const std::string& v = r.profile->order->value;
  char* end = nullptr;
  const double d = std::strtod(v.c_str(), &end);
  return end && *end == '\0' && std::isfinite(d) ? d : HUGE_VAL;
}

std::string LwwValue(const std::optional<pb::LwwString>& v) { return v ? v->value : std::string(); }

std::optional<ProfileMapping>& PendingMapping() {
  static std::optional<ProfileMapping> mapping;
  return mapping;
}

class ProfilesAdapter;
ProfilesAdapter*& Instance() {
  static ProfilesAdapter* instance = nullptr;
  return instance;
}

// ------------------------------------------------------------------ adapter

class ProfilesAdapter final : public CollectionAdapter {
 public:
  ProfilesAdapter(std::shared_ptr<ProfileListHost> host, AdapterEnv env) : host_(std::move(host)), env_(std::move(env)) {
    Instance() = this;
  }
  ~ProfilesAdapter() override {
    *alive_ = false;
    Stop();
    if (Instance() == this) Instance() = nullptr;
  }

  std::string type() const override { return "profiles"; }
  bool per_profile() const override { return false; }

  void Start(SyncClock* clock, std::function<void(OutgoingRecord)> sink) override {
    clock_ = clock;
    sink_ = std::move(sink);
    started_ = true;
    if (observer_id_ == 0) {
      auto alive = alive_;
      observer_id_ = store().AddObserver([this, alive] {
        if (*alive) ScheduleFlush();
      });
    }
    if (DecodeState(store().sync_state()).initial) Emit(Flush(MakeStamp(clock_, env_)));
  }

  void Stop() override {
    started_ = false;
    sink_ = nullptr;
    if (observer_id_) store().RemoveObserver(observer_id_);
    observer_id_ = 0;
  }

  void ApplyRemote(std::vector<IncomingRecord> records,
                   std::function<void(std::vector<OutgoingRecord>)> done) override {
    std::vector<pb::PlainRecord> decoded = DecodeIncoming(records, clock_);
    const SyncStamp st = MakeStamp(clock_, env_);
    std::map<std::string, pb::PlainRecord> upload;
    bool changed = false;
    if (!DecodeState(store().sync_state()).initial) changed = FirstSync(decoded) || changed;
    for (pb::PlainRecord& r : Flush(st)) upload[r.profile->sync_id] = std::move(r);
    const State state = DecodeState(store().sync_state());
    for (const pb::PlainRecord& in : decoded) {
      if (!in.profile || !IsValidSyncId(in.profile->sync_id)) continue;
      const std::string id = in.profile->sync_id;
      const pb::PlainRecord remote = MergeProfile(in, in);
      auto known = known_.find(id);
      known_[id] = known == known_.end() ? remote : MergeProfile(known->second, remote);
      const Profile* p = store().FindBySyncId(id);
      if (remote.deleted) {
        upload.erase(id);
        if (p) {
          const Profile copy = *p;
          Unlink(copy.id);
          host_->ProfileUnlinked(copy);
          changed = true;
        }
        continue;
      }
      if (!p) {
        if (state.create && CreateLocal(remote)) changed = true;
        continue;
      }
      Meta m = DecodeMeta(p->sync_meta);
      const pb::PlainRecord merged = m.has_record ? MergeProfile(m.record, remote) : remote;
      const int64_t pid = p->id;
      changed = ApplyValues(pid, merged, &m) || changed;
      m.has_record = true;
      m.record = merged;
      store().SetSyncInfo(pid, id, EncodeMeta(m));
      if (pb::EncodeToString(merged) != pb::EncodeToString(remote)) {
        upload[id] = merged;
      } else {
        upload.erase(id);
      }
    }
    changed = ApplyOrder() || changed;
    if (changed) host_->ProfilesChanged();
    std::vector<OutgoingRecord> out;
    for (auto& [id, r] : upload) out.push_back(MakeOutgoing(id, r));
    done(std::move(out));
  }

  OutgoingRecord MergeConflict(const OutgoingRecord& local, const IncomingRecord& server) override {
    pb::PlainRecord l, s;
    if (!pb::Decode(local.plain_record, &l) || !pb::Decode(server.plain_record, &s)) return local;
    if (server.server_deleted) s.deleted = true;
    return MakeOutgoing(local.natural_id, MergeProfile(l, s));
  }

  void CollectAll(std::function<void(std::vector<OutgoingRecord>)> done) override {
    bool changed = false;
    if (!DecodeState(store().sync_state()).initial) changed = FirstSync({});
    std::map<std::string, pb::PlainRecord> all;
    for (pb::PlainRecord& r : Flush(MakeStamp(clock_, env_))) all[r.profile->sync_id] = std::move(r);
    for (const Profile& p : store().profiles()) {
      if (p.sync_id.empty() || all.count(p.sync_id)) continue;
      Meta m = DecodeMeta(p.sync_meta);
      if (m.has_record) all[p.sync_id] = m.record;
    }
    if (changed) host_->ProfilesChanged();
    std::vector<OutgoingRecord> out;
    for (auto& [id, r] : all) out.push_back(MakeOutgoing(id, r));
    done(std::move(out));
  }

  // ---- API (profiles_sync.h) ----
  std::vector<AccountProfile> Known() {
    std::map<std::string, pb::PlainRecord> records = known_;
    for (const Profile& p : store().profiles()) {
      if (p.sync_id.empty()) continue;
      Meta m = DecodeMeta(p.sync_meta);
      if (m.has_record) records[p.sync_id] = m.record;
    }
    std::vector<std::pair<double, AccountProfile>> list;
    for (const auto& [id, r] : records) {
      if (r.deleted || !r.profile) continue;
      AccountProfile a = ToAccountProfile(r);
      if (const Profile* p = store().FindBySyncId(id)) a.local_dir = p->dir;
      list.push_back({OrderValue(r), std::move(a)});
    }
    std::sort(list.begin(), list.end(), [](const auto& x, const auto& y) {
      if (x.first != y.first) return x.first < y.first;
      return x.second.sync_id < y.second.sync_id;
    });
    std::vector<AccountProfile> out;
    for (auto& e : list) out.push_back(std::move(e.second));
    return out;
  }

  bool Link(int64_t profile_id, const std::string& sync_id) {
    const Profile* p = store().Find(profile_id);
    if (!p) return false;
    if (sync_id.empty()) {
      LinkNew(profile_id);
    } else {
      if (!IsValidSyncId(sync_id)) return false;
      const Profile* other = store().FindBySyncId(sync_id);
      if (other && other->id != profile_id) return false;
      Meta m;
      auto known = known_.find(sync_id);
      if (known != known_.end()) {
        if (known->second.deleted) return false;
        m.has_record = true;
        m.record = known->second;
        ApplyValues(profile_id, m.record, &m);
      }
      if (store().SetSyncInfo(profile_id, sync_id, EncodeMeta(m)) != profiles::Error::kNone) return false;
    }
    host_->ProfilesChanged();
    ScheduleFlush();
    return true;
  }

  bool UnlinkApi(int64_t profile_id) {
    const Profile* p = store().Find(profile_id);
    if (!p || p->sync_id.empty()) return false;
    Unlink(profile_id);
    return true;
  }

 private:
  ProfileStore& store() { return host_->store(); }

  static AccountProfile ToAccountProfile(const pb::PlainRecord& r) {
    AccountProfile a;
    a.sync_id = r.profile->sync_id;
    a.name = LwwValue(r.profile->name);
    a.color = LwwValue(r.profile->color);
    a.avatar = LwwValue(r.profile->avatar);
    a.order = LwwValue(r.profile->order);
    return a;
  }

  std::string NewUniqueSyncId() {
    while (true) {
      std::string id = NewSyncId();
      if (!store().FindBySyncId(id) && !known_.count(id)) return id;
    }
  }

  void LinkNew(int64_t profile_id) { store().SetSyncInfo(profile_id, NewUniqueSyncId(), ""); }

  void Unlink(int64_t profile_id) {
    const Profile* p = store().Find(profile_id);
    if (!p) return;
    const std::string id = p->sync_id;
    store().SetSyncInfo(profile_id, "", "");
    State s = DecodeState(store().sync_state());
    std::erase(s.linked, id);
    store().SetSyncState(EncodeState(s));
  }

  // The sign-in mapping (once per install).
  bool FirstSync(const std::vector<pb::PlainRecord>& decoded) {
    ProfileMapping mapping = PendingMapping().value_or(ProfileMapping());
    PendingMapping().reset();
    std::vector<const pb::PlainRecord*> account;
    for (const pb::PlainRecord& r : decoded) {
      if (!r.deleted && r.profile && IsValidSyncId(r.profile->sync_id)) account.push_back(&r);
    }
    std::sort(account.begin(), account.end(), [](const pb::PlainRecord* a, const pb::PlainRecord* b) {
      const double oa = OrderValue(*a), ob = OrderValue(*b);
      if (oa != ob) return oa < ob;
      return a->profile->sync_id < b->profile->sync_id;
    });
    bool changed = false;
    const Profile* def = store().Find(profiles::kDefaultProfileId);
    if (def && def->sync_id.empty() && mapping.default_profile != kDoNotSync) {
      const pb::PlainRecord* target = nullptr;
      if (mapping.default_profile == kLinkToFirst) {
        for (const pb::PlainRecord* r : account) {
          if (!store().FindBySyncId(r->profile->sync_id)) {
            target = r;
            break;
          }
        }
      } else if (mapping.default_profile != kLinkAsNew) {
        for (const pb::PlainRecord* r : account) {
          if (r->profile->sync_id == mapping.default_profile && !store().FindBySyncId(r->profile->sync_id)) target = r;
        }
      }
      if (target) {
        Meta m;
        m.has_record = true;
        m.record = MergeProfile(*target, *target);
        ApplyValues(profiles::kDefaultProfileId, m.record, &m);
        store().SetSyncInfo(profiles::kDefaultProfileId, target->profile->sync_id, EncodeMeta(m));
      } else {
        LinkNew(profiles::kDefaultProfileId);
      }
      changed = true;
    }
    if (mapping.link_other_profiles) {
      std::vector<int64_t> ids;
      for (const Profile& p : store().profiles()) {
        if (!p.is_default() && p.sync_id.empty()) ids.push_back(p.id);
      }
      for (int64_t id : ids) LinkNew(id);
      changed = changed || !ids.empty();
    }
    State s = DecodeState(store().sync_state());
    s.initial = true;
    s.create = mapping.create_missing;
    store().SetSyncState(EncodeState(s));
    return changed;
  }

  // Writes the record's name, color and avatar to the local profile where possible; |m| gets
  // what the profile has afterwards. True if the profile changed.
  bool ApplyValues(int64_t id, const pb::PlainRecord& record, Meta* m) {
    bool changed = false;
    const Profile* p = store().Find(id);
    if (!p || !record.profile) return false;
    const pb::SyncProfile& sp = *record.profile;
    const std::string name = LwwValue(sp.name);
    if (!name.empty() && name != p->name) {
      for (int n = 1; n <= 20; ++n) {
        const std::string candidate = n == 1 ? name : name + " (" + std::to_string(n) + ")";
        const profiles::Error e = store().Update(id, candidate, std::nullopt, std::nullopt);
        if (e == profiles::Error::kNone) {
          changed = true;
          break;
        }
        if (e != profiles::Error::kDuplicateName) break;
        p = store().Find(id);
        if (p && p->name == candidate) break;
      }
    }
    p = store().Find(id);
    const std::string color = LwwValue(sp.color);
    if (p && sp.color && color != p->color && profiles::IsValidColor(color) &&
        store().Update(id, std::nullopt, color, std::nullopt) == profiles::Error::kNone) {
      changed = true;
    }
    p = store().Find(id);
    const std::string avatar = LwwValue(sp.avatar);
    if (p && sp.avatar && avatar != p->avatar && profiles::IsValidAvatar(avatar) &&
        store().Update(id, std::nullopt, std::nullopt, avatar) == profiles::Error::kNone) {
      changed = true;
    }
    p = store().Find(id);
    // The picture: "" removes it; a value this device does not accept (too large, unknown format) is skipped.
    const std::string picture = LwwValue(sp.picture);
    if (p && sp.picture && picture != p->picture && profiles::IsValidPicture(picture) &&
        store().SetPicture(id, picture) == profiles::Error::kNone) {
      changed = true;
    }
    p = store().Find(id);
    if (p) {
      m->name = p->name;
      m->color = p->color;
      m->avatar = p->avatar;
      // A record without the field: nobody has set a picture for this account profile yet. A local picture
      // (set before this profile was linked) then counts as a local change and is uploaded by the next Flush.
      m->picture = sp.picture ? PictureDigest(p->picture) : std::string();
    }
    return changed;
  }

  bool CreateLocal(const pb::PlainRecord& record) {
    const pb::SyncProfile& sp = *record.profile;
    const std::string name = LwwValue(sp.name);
    std::string color = LwwValue(sp.color);
    if (!profiles::IsValidColor(color)) color.clear();
    std::string avatar = LwwValue(sp.avatar);
    if (!profiles::IsValidAvatar(avatar)) avatar.clear();
    Profile created;
    profiles::Error e = profiles::Error::kDuplicateName;
    for (int n = 1; n <= 20 && e == profiles::Error::kDuplicateName; ++n) {
      const std::string candidate = name.empty() ? std::string() : (n == 1 ? name : name + " (" + std::to_string(n) + ")");
      e = store().Create(candidate, color, avatar, env_.now_ms ? env_.now_ms() : 0,
                         [this](const std::string& dir) { return host_->DirExists(dir); }, &created);
      if (e == profiles::Error::kInvalidName) {
        e = store().Create("", color, avatar, env_.now_ms ? env_.now_ms() : 0,
                           [this](const std::string& dir) { return host_->DirExists(dir); }, &created);
      }
    }
    if (e != profiles::Error::kNone) return false;
    const std::string picture = LwwValue(sp.picture);
    if (!picture.empty() && profiles::IsValidPicture(picture) &&
        store().SetPicture(created.id, picture) == profiles::Error::kNone) {
      created.picture = picture;
    }
    Meta m;
    m.has_record = true;
    m.record = record;
    m.name = created.name;
    m.color = created.color;
    m.avatar = created.avatar;
    m.picture = PictureDigest(created.picture);
    store().SetSyncInfo(created.id, sp.sync_id, EncodeMeta(m));
    State s = DecodeState(store().sync_state());
    if (std::find(s.linked.begin(), s.linked.end(), sp.sync_id) == s.linked.end()) s.linked.push_back(sp.sync_id);
    store().SetSyncState(EncodeState(s));
    return true;
  }

  // Linked profiles in account order; unlinked ones keep their places.
  bool ApplyOrder() {
    std::vector<int64_t> all;
    std::vector<std::pair<std::pair<double, std::string>, int64_t>> linked;
    for (const Profile& p : store().profiles()) {
      all.push_back(p.id);
      if (p.sync_id.empty()) continue;
      Meta m = DecodeMeta(p.sync_meta);
      linked.push_back({{m.has_record ? OrderValue(m.record) : HUGE_VAL, p.sync_id}, p.id});
    }
    std::vector<std::pair<std::pair<double, std::string>, int64_t>> sorted = linked;
    std::sort(sorted.begin(), sorted.end());
    if (sorted == linked) return false;
    size_t k = 0;
    std::vector<int64_t> ids;
    for (const Profile& p : store().profiles()) ids.push_back(p.sync_id.empty() ? p.id : sorted[k++].second);
    return store().Reorder(ids) == profiles::Error::kNone;
  }

  // Local changes since the last look, as records.
  std::vector<pb::PlainRecord> Flush(const SyncStamp& st) {
    std::vector<pb::PlainRecord> out;
    State s = DecodeState(store().sync_state());
    if (!s.initial) return out;
    struct Item {
      int64_t id;
      std::string sync_id;
      Meta meta;
      bool changed = false;
    };
    std::vector<Item> items;
    for (const Profile& p : store().profiles()) {
      if (p.sync_id.empty()) continue;
      Item it{p.id, p.sync_id, DecodeMeta(p.sync_meta)};
      if (!it.meta.has_record) {
        it.meta.has_record = true;
        it.meta.record = pb::PlainRecord();
        it.meta.record.schema = kRecordSchema;
        it.meta.record.profile.emplace().sync_id = p.sync_id;
        it.meta.record.profile->created_ms = p.created_at_ms;
        it.meta.name = it.meta.color = it.meta.avatar = "\x01";  // never matches: all fields new
        it.meta.picture.clear();  // "no picture": a new account profile carries one only if it has one
        it.changed = true;
      }
      pb::SyncProfile& sp = *it.meta.record.profile;
      auto field = [&](std::optional<pb::LwwString>* f, const std::string& now, std::string* seen) {
        if (now == *seen) return;
        *f = Lww(now, st.hlc, st.device_id);
        *seen = now;
        it.changed = true;
      };
      field(&sp.name, p.name, &it.meta.name);
      field(&sp.color, p.color, &it.meta.color);
      field(&sp.avatar, p.avatar, &it.meta.avatar);
      if (const std::string digest = PictureDigest(p.picture); digest != it.meta.picture) {
        sp.picture = Lww(p.picture, st.hlc, st.device_id);  // "" uploads the removal
        it.meta.picture = digest;
        it.changed = true;
      }
      items.push_back(std::move(it));
    }
    // Order: renumber when the local order of linked profiles differs from the account order.
    std::vector<std::pair<std::pair<double, std::string>, size_t>> by_record;
    bool missing = false;
    for (size_t i = 0; i < items.size(); ++i) {
      const double v = OrderValue(items[i].meta.record);
      missing = missing || v == HUGE_VAL;
      by_record.push_back({{v, items[i].sync_id}, i});
    }
    std::sort(by_record.begin(), by_record.end());
    bool in_order = !missing;
    for (size_t i = 0; i < by_record.size() && in_order; ++i) in_order = by_record[i].second == i;
    if (!in_order) {
      for (size_t i = 0; i < items.size(); ++i) {
        const std::string value = std::to_string(i);
        pb::SyncProfile& sp = *items[i].meta.record.profile;
        if (sp.order && sp.order->value == value) continue;
        sp.order = Lww(value, st.hlc, st.device_id);
        items[i].changed = true;
      }
    }
    std::set<std::string> present;
    for (Item& it : items) {
      present.insert(it.sync_id);
      if (!it.changed) continue;
      it.meta.record.schema = kRecordSchema;
      it.meta.record.hlc = st.hlc;
      it.meta.record.device_id = st.device_id;
      store().SetSyncInfo(it.id, it.sync_id, EncodeMeta(it.meta));
      out.push_back(it.meta.record);
    }
    // Linked profiles deleted locally: tombstones.
    for (const std::string& id : s.linked) {
      if (present.count(id)) continue;
      pb::PlainRecord t;
      t.schema = kRecordSchema;
      t.deleted = true;
      t.hlc = st.hlc;
      t.device_id = st.device_id;
      t.profile.emplace().sync_id = id;
      auto known = known_.find(id);
      known_[id] = known == known_.end() ? t : MergeProfile(known->second, t);
      out.push_back(known_[id]);
    }
    s = DecodeState(store().sync_state());
    s.linked.assign(present.begin(), present.end());
    store().SetSyncState(EncodeState(s));
    return out;
  }

  void Emit(const std::vector<pb::PlainRecord>& records) {
    if (!started_ || !sink_) return;
    for (const pb::PlainRecord& r : records) sink_(MakeOutgoing(r.profile->sync_id, r));
  }

  void ScheduleFlush() {
    if (flush_scheduled_) return;
    flush_scheduled_ = true;
    auto alive = alive_;
    env_.post_ui([this, alive] {
      if (!*alive) return;
      flush_scheduled_ = false;
      if (started_) Emit(Flush(MakeStamp(clock_, env_)));
    });
  }

  std::shared_ptr<ProfileListHost> host_;
  AdapterEnv env_;
  SyncClock* clock_ = nullptr;
  std::function<void(OutgoingRecord)> sink_;
  bool started_ = false;
  int observer_id_ = 0;
  bool flush_scheduled_ = false;
  std::map<std::string, pb::PlainRecord> known_;  // account profiles seen in downloads
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

}  // namespace

std::vector<AccountProfile> AccountProfilesFromRecords(const std::vector<IncomingRecord>& records) {
  std::map<std::string, pb::PlainRecord> latest;
  for (const pb::PlainRecord& r : DecodeIncoming(records, nullptr)) {
    if (!r.profile || !IsValidSyncId(r.profile->sync_id)) continue;
    auto it = latest.find(r.profile->sync_id);
    latest[r.profile->sync_id] = it == latest.end() ? MergeProfile(r, r) : MergeProfile(it->second, r);
  }
  std::vector<std::pair<std::pair<double, std::string>, AccountProfile>> list;
  for (const auto& [id, r] : latest) {
    if (r.deleted) continue;
    AccountProfile a;
    a.sync_id = id;
    a.name = LwwValue(r.profile->name);
    a.color = LwwValue(r.profile->color);
    a.avatar = LwwValue(r.profile->avatar);
    a.order = LwwValue(r.profile->order);
    list.push_back({{OrderValue(r), id}, std::move(a)});
  }
  std::sort(list.begin(), list.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
  std::vector<AccountProfile> out;
  for (auto& e : list) out.push_back(std::move(e.second));
  return out;
}

void SetFirstSyncProfileMapping(const ProfileMapping& mapping) { PendingMapping() = mapping; }

std::vector<AccountProfile> KnownAccountProfiles() {
  return Instance() ? Instance()->Known() : std::vector<AccountProfile>();
}

bool LinkProfile(int64_t profile_id, const std::string& sync_id) {
  return Instance() && Instance()->Link(profile_id, sync_id);
}

bool UnlinkProfile(int64_t profile_id) { return Instance() && Instance()->UnlinkApi(profile_id); }

std::string SyncIdForProfileDirIn(const profiles::ProfileStore& store, const std::string& dir) {
  for (const Profile& p : store.profiles()) {
    if (p.dir == dir) return p.sync_id;
  }
  return {};
}

std::string ProfileDirForSyncIdIn(const profiles::ProfileStore& store, const std::string& sync_id) {
  const Profile* p = store.FindBySyncId(sync_id);
  return p ? p->dir : std::string();
}

std::unique_ptr<CollectionAdapter> CreateProfilesAdapterWith(std::shared_ptr<ProfileListHost> host, AdapterEnv env) {
  return std::make_unique<ProfilesAdapter>(std::move(host), std::move(env));
}

}  // namespace veyra::sync
