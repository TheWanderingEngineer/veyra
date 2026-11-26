#include "app/features/sync/collections/core/passwords_sync.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <utility>

#include "app/features/passwords/password_sync_source.h"
#include "app/features/sync/collections/core/merge.h"
#include "app/features/sync/collections/core/sync_util.h"

namespace veyra::sync {
namespace {

using passwords::PasswordSyncSource;
using passwords::SyncedPassword;

// Short keyed fingerprint of a secret: enough to notice a change, too short to confirm a guess.
uint32_t Fingerprint(const std::string& entry_id, const std::string& value) {
  uint32_t h = 2166136261u;
  auto mix = [&h](char c) {
    h ^= static_cast<uint8_t>(c);
    h *= 16777619u;
  };
  for (char c : entry_id) mix(c);
  mix('\0');
  for (char c : value) mix(c);
  return h;
}

struct Meta {
  bool has = false;
  pb::PlainRecord record;  // merged record without secrets
  uint32_t password_hash = 0;
  uint32_t notes_hash = 0;
};

std::string Hex32(uint32_t v) {
  char buf[9];
  std::snprintf(buf, sizeof(buf), "%08x", v);
  return buf;
}

std::string EncodeMeta(const Meta& m) {
  return HexEncode(pb::EncodeToString(m.record)) + ":" + Hex32(m.password_hash) + ":" + Hex32(m.notes_hash);
}

Meta DecodeMeta(const std::string& text) {
  Meta m;
  const size_t a = text.find(':');
  const size_t b = a == std::string::npos ? std::string::npos : text.find(':', a + 1);
  if (b == std::string::npos) return m;
  std::string bytes;
  if (!HexDecode(text.substr(0, a), &bytes) || !pb::Decode(bytes, &m.record) || !m.record.password) return Meta();
  m.password_hash = static_cast<uint32_t>(std::strtoul(text.substr(a + 1, b - a - 1).c_str(), nullptr, 16));
  m.notes_hash = static_cast<uint32_t>(std::strtoul(text.substr(b + 1).c_str(), nullptr, 16));
  m.has = true;
  return m;
}

pb::PlainRecord Strip(const pb::PlainRecord& r) {
  pb::PlainRecord out = r;
  if (out.password) {
    if (out.password->password) out.password->password->value.clear();
    if (out.password->notes) out.password->notes->value.clear();
    out.password->history.clear();
  }
  return out;
}

// Field stamp for the values of an entry sync has never seen: when the entry last changed
// (modified_ms, else created_ms), at most now; now if neither is known. So on a first sync the
// newer of two passwords wins, not the one synced last.
uint64_t FirstSeenStamp(const SyncedPassword& e, const SyncStamp& st) {
  const int64_t ms = e.modified_ms > 0 ? e.modified_ms : e.created_ms;
  return ms > 0 ? std::min(HlcFromMs(ms), st.hlc) : st.hlc;
}

// The record of a local entry, with new HLCs for the fields changed since sync last looked.
pb::PlainRecord ToRecord(const SyncedPassword& e, const SyncStamp& st, bool* changed) {
  *changed = false;
  const Meta meta = DecodeMeta(e.sync_meta);
  pb::PlainRecord r;
  if (meta.has) {
    r = meta.record;
  } else {
    r.schema = kRecordSchema;
    pb::PasswordEntry& p = r.password.emplace();
    p.entry_id = e.entry_id;
    p.origin = e.origin;
    p.username = e.username;
    p.created_ms = e.created_ms;
    *changed = true;
  }
  if (r.deleted) return r;  // Deletes are final.
  if (e.deleted) {
    pb::PlainRecord tomb;
    tomb.schema = kRecordSchema;
    tomb.deleted = true;
    tomb.hlc = st.hlc;
    tomb.device_id = st.device_id;
    tomb.password.emplace().entry_id = e.entry_id;
    *changed = true;
    return MergePassword(r, tomb);
  }
  pb::PasswordEntry& p = *r.password;
  if (p.created_ms == 0) p.created_ms = e.created_ms;
  const uint64_t field_hlc = meta.has ? st.hlc : FirstSeenStamp(e, st);
  if (!meta.has || Fingerprint(e.entry_id, e.password) != meta.password_hash || !p.password) {
    p.password = Lww(e.password, field_hlc, st.device_id);
    *changed = true;
  } else {
    p.password->value = e.password;
  }
  if (!meta.has || Fingerprint(e.entry_id, e.notes) != meta.notes_hash || !p.notes) {
    p.notes = Lww(e.notes, field_hlc, st.device_id);
    *changed = true;
  } else {
    p.notes->value = e.notes;
  }
  p.history.clear();
  for (const passwords::PreviousPassword& h : e.history) {
    pb::PasswordHistory ph;
    ph.password = h.password;
    ph.replaced_ms = h.replaced_ms;
    p.history.push_back(std::move(ph));
  }
  if (*changed) {
    r.schema = kRecordSchema;
    r.hlc = st.hlc;
    r.device_id = st.device_id;
  }
  return MergePassword(r, r);  // normal form (history with the current password, sorted)
}

SyncedPassword FromRecord(const pb::PlainRecord& r, const SyncedPassword* base) {
  SyncedPassword e;
  if (base) e = *base;
  const pb::PasswordEntry& p = *r.password;
  e.entry_id = p.entry_id;
  e.deleted = r.deleted;
  if (!r.deleted) {
    e.origin = p.origin;
    e.username = p.username;
    e.password = p.password ? p.password->value : std::string();
    e.notes = p.notes ? p.notes->value : std::string();
    e.history.clear();
    for (const pb::PasswordHistory& h : p.history) {
      if (h.password == e.password || e.history.size() >= kMaxPasswordHistory) continue;
      e.history.push_back({h.password, h.replaced_ms});
    }
    if (p.created_ms) e.created_ms = p.created_ms;
  } else {
    e.password.clear();
    e.notes.clear();
    e.history.clear();
  }
  e.modified_ms = HlcPhysicalMs(r.hlc);
  Meta m;
  m.has = true;
  m.record = Strip(r);
  m.password_hash = Fingerprint(e.entry_id, e.password);
  m.notes_hash = Fingerprint(e.entry_id, e.notes);
  e.sync_meta = EncodeMeta(m);
  return e;
}

// The password manager rejects longer origins (ApplyFromSync fails); such records are skipped
// like records that do not parse, so they cannot block the collection.
constexpr size_t kMaxOriginSize = 2048;

// A deleted entry that was never synced: nobody else knows its ID, so it is never uploaded.
bool NeverSyncedTombstone(const SyncedPassword& e) { return e.deleted && e.sync_meta.empty(); }

// |base| (a downloaded live record) with the values of a never-synced local entry of the same
// origin and username, each stamped with the time that entry last changed (not now: the newer
// password wins), written as this device. MergePassword(Overlay(base, l), base) is then the
// per-field LWW of both, with the losing password and both histories in history.
pb::PlainRecord Overlay(const pb::PlainRecord& base, const SyncedPassword& l, const SyncStamp& st) {
  pb::PlainRecord r = base;
  pb::PasswordEntry& p = *r.password;
  const uint64_t at = FirstSeenStamp(l, st);
  if (!l.password.empty() && (!p.password || p.password->value != l.password)) {
    p.password = Lww(l.password, at, st.device_id);
  }
  if (!l.notes.empty() && (!p.notes || p.notes->value != l.notes)) p.notes = Lww(l.notes, at, st.device_id);
  p.history.clear();
  for (const passwords::PreviousPassword& h : l.history) {
    pb::PasswordHistory ph;
    ph.password = h.password;
    ph.replaced_ms = h.replaced_ms;
    p.history.push_back(std::move(ph));
  }
  if (l.created_ms > 0) p.created_ms = l.created_ms;  // the earlier one is kept
  return r;
}

// ApplyRemoteResult completes when the last ApplyFromSync has reported back.
struct PendingWrites {
  int left = 1;  // the batch itself
  bool ok = true;
  std::vector<OutgoingRecord> upload;
  std::function<void(ApplyResult)> done;
  void Finish() {
    if (--left > 0 || !done) return;
    ApplyResult r;
    r.applied = ok;
    if (ok) r.upload = std::move(upload);
    std::function<void(ApplyResult)> d = std::move(done);
    done = nullptr;
    d(std::move(r));
  }
};

bool SameEntry(const SyncedPassword& a, const SyncedPassword& b) {
  if (a.history.size() != b.history.size()) return false;
  for (size_t i = 0; i < a.history.size(); ++i) {
    if (a.history[i].password != b.history[i].password || a.history[i].replaced_ms != b.history[i].replaced_ms) {
      return false;
    }
  }
  return a.entry_id == b.entry_id && a.origin == b.origin && a.username == b.username && a.password == b.password &&
         a.notes == b.notes && a.deleted == b.deleted && a.sync_meta == b.sync_meta;
}

class PasswordsAdapter final : public CollectionAdapter {
 public:
  PasswordsAdapter(std::function<PasswordSyncSource*()> find_source, AdapterEnv env)
      : find_source_(std::move(find_source)), env_(std::move(env)) {}
  ~PasswordsAdapter() override {
    *alive_ = false;
    Stop();
  }

  std::string type() const override { return "passwords"; }

  void Start(SyncClock* clock, std::function<void(OutgoingRecord)> sink) override {
    clock_ = clock;
    sink_ = std::move(sink);
    started_ = true;
    PasswordSyncSource* source = Source();
    if (!source) return;
    auto alive = alive_;
    // Changes made while sync was not running.
    source->GetAll([this, alive](std::vector<SyncedPassword> entries) {
      if (!*alive || !started_) return;
      for (const SyncedPassword& e : entries) {
        if (!e.sync_meta.empty()) OnLocalChange(e);
      }
    });
  }

  void Stop() override {
    started_ = false;
    sink_ = nullptr;
    if (observed_ && Source() == observed_) observed_->SetLocalChangeObserver(nullptr);
    observed_ = nullptr;
  }

  void ApplyRemoteResult(std::vector<IncomingRecord> records, std::function<void(ApplyResult)> done) override {
    auto decoded = std::make_shared<std::vector<pb::PlainRecord>>(DecodeIncoming(records, clock_));
    PasswordSyncSource* source = Source();
    if (!source) {
      done(ApplyResult{{}, false});
      return;
    }
    auto alive = alive_;
    source->GetAll([this, alive, decoded, done = std::move(done)](std::vector<SyncedPassword> entries) mutable {
      PasswordSyncSource* source = *alive ? Source() : nullptr;
      if (!source) {
        done(ApplyResult{{}, false});
        return;
      }
      // Done once every write has reported back; any failed write = not applied.
      auto writes = std::make_shared<PendingWrites>();
      writes->done = std::move(done);
      auto write = [source, writes](const SyncedPassword& e) {
        ++writes->left;
        source->ApplyFromSync(e, [writes](bool ok) {
          writes->ok = writes->ok && ok;
          writes->Finish();
        });
      };
      std::map<std::string, SyncedPassword> local;
      for (SyncedPassword& e : entries) local[e.entry_id] = std::move(e);
      const SyncStamp st = MakeStamp(clock_, env_);
      std::map<std::string, pb::PlainRecord> upload;
      for (const pb::PlainRecord& in : *decoded) {
        if (!in.password || !IsHexId(in.password->entry_id)) continue;
        if (!in.deleted && (in.password->origin.empty() || in.password->origin.size() > kMaxOriginSize)) continue;
        const std::string id = in.password->entry_id;
        const pb::PlainRecord remote = MergePassword(in, in);
        auto it = local.find(id);
        pb::PlainRecord merged = remote;
        if (it != local.end()) {
          bool changed = false;
          merged = MergePassword(ToRecord(it->second, st, &changed), remote);
        }
        // First-sync dedupe: never-synced local entries with the same origin and username are
        // folded into the downloaded entry and removed locally.
        std::vector<const SyncedPassword*> folded;
        if (!merged.deleted) {
          for (const auto& [lid, l] : local) {
            if (lid == id || l.deleted || !l.sync_meta.empty() || l.origin != merged.password->origin ||
                l.username != merged.password->username) {
              continue;
            }
            merged = MergePassword(Overlay(merged, l, st), merged);
            folded.push_back(&l);
          }
        }
        const bool differs = pb::EncodeToString(merged) != pb::EncodeToString(remote);
        if (!folded.empty() && differs) {
          merged.schema = std::max<uint32_t>(merged.schema, kRecordSchema);
          merged.hlc = st.hlc;
          merged.device_id = st.device_id;
        }
        const SyncedPassword* base = it != local.end() ? &it->second : (folded.empty() ? nullptr : folded.front());
        const SyncedPassword target = FromRecord(merged, base);
        // A tombstone for an unknown entry is stored too, so the ID stays dead here.
        if (it == local.end() || !SameEntry(it->second, target)) {
          write(target);
          local[id] = target;
        }
        for (const SyncedPassword* l : folded) {
          // Never uploaded (no sync_meta: CollectAll and OnLocalChange skip such tombstones).
          SyncedPassword gone = *l;
          gone.deleted = true;
          gone.password.clear();
          gone.notes.clear();
          gone.history.clear();
          gone.sync_meta.clear();
          gone.modified_ms = st.now_ms;
          write(gone);
          local[gone.entry_id] = gone;  // |l| points into |local|: assigned last
        }
        if (differs) {
          upload[id] = merged;
        } else {
          upload.erase(id);
        }
      }
      for (auto& [id, r] : upload) writes->upload.push_back(MakeOutgoing(id, r));
      writes->Finish();
    });
  }

  OutgoingRecord MergeConflict(const OutgoingRecord& local, const IncomingRecord& server) override {
    pb::PlainRecord l, s;
    if (!pb::Decode(local.plain_record, &l) || !pb::Decode(server.plain_record, &s)) return local;
    if (server.server_deleted) s.deleted = true;
    return MakeOutgoing(local.natural_id, MergePassword(l, s));
  }

  void CollectAll(std::function<void(std::vector<OutgoingRecord>)> done) override {
    PasswordSyncSource* source = Source();
    if (!source) {
      done({});
      return;
    }
    auto alive = alive_;
    source->GetAll([this, alive, done = std::move(done)](std::vector<SyncedPassword> entries) {
      std::vector<OutgoingRecord> out;
      if (!*alive) {
        done(std::move(out));
        return;
      }
      const SyncStamp st = MakeStamp(clock_, env_);
      PasswordSyncSource* source = Source();
      for (const SyncedPassword& e : entries) {
        if (NeverSyncedTombstone(e)) continue;
        bool changed = false;
        const pb::PlainRecord r = ToRecord(e, st, &changed);
        if (changed && source) source->ApplyFromSync(FromRecord(r, &e), [](bool) {});
        out.push_back(MakeOutgoing(e.entry_id, r));
      }
      done(std::move(out));
    });
  }

 private:
  PasswordSyncSource* Source() {
    PasswordSyncSource* source = find_source_ ? find_source_() : nullptr;
    if (started_ && source && source != observed_) {
      observed_ = source;
      auto alive = alive_;
      source->SetLocalChangeObserver([this, alive](const SyncedPassword& e) {
        if (*alive) OnLocalChange(e);
      });
    }
    return source;
  }

  void OnLocalChange(const SyncedPassword& e) {
    if (!started_ || NeverSyncedTombstone(e)) return;
    const SyncStamp st = MakeStamp(clock_, env_);
    bool changed = false;
    const pb::PlainRecord r = ToRecord(e, st, &changed);
    if (!changed) return;
    if (PasswordSyncSource* source = Source()) source->ApplyFromSync(FromRecord(r, &e), [](bool) {});
    if (sink_) sink_(MakeOutgoing(e.entry_id, r));
  }

  std::function<PasswordSyncSource*()> find_source_;
  AdapterEnv env_;
  SyncClock* clock_ = nullptr;
  std::function<void(OutgoingRecord)> sink_;
  bool started_ = false;
  PasswordSyncSource* observed_ = nullptr;
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

}  // namespace

std::unique_ptr<CollectionAdapter> CreatePasswordsAdapter(std::function<passwords::PasswordSyncSource*()> find_source,
                                                          AdapterEnv env) {
  return std::make_unique<PasswordsAdapter>(std::move(find_source), std::move(env));
}

}  // namespace veyra::sync
