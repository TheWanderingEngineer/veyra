// Covers: AMB-011 (ambient mixes sync, SYNC_PROTOCOL 13.1 "Ambient mixes"): the AmbientItem codec (PlainRecord field
// 21), validation, the whole-record merge, wire specs, and ReconcileAmbient on two or three in-memory ambient.db
// files that exchange records through a tiny server: add, rename, change, delete, YouTube sources and the mixes that
// use them, the same mix on two devices before their first sync, two different mixes with one name, deletes against
// older edits, the default mix, and another account.

#include <algorithm>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "app/features/ambient/core/ambient_model.h"
#include "app/features/ambient/core/ambient_store.h"
#include "app/features/sync/collections/core/ambient_sync.h"
#include "app/features/sync/collections/core/plain_record.h"
#include "app/features/sync/collections/core/sync_util.h"
#include "app/services/db/database.h"
#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::sync {
namespace {

using ambient::Mix;

Mix MakeMix(std::vector<std::pair<std::string, float>> layers, float master = 0.8f) {
  Mix m;
  for (auto& [sound, volume] : layers) m.layers.push_back({sound, volume});
  m.master = master;
  return m;
}

pb::PlainRecord MixRecord(const std::string& id, const std::string& name, const std::string& spec, uint64_t hlc,
                          const std::string& dev) {
  pb::PlainRecord r;
  r.schema = 1;
  r.hlc = hlc;
  r.device_id = dev;
  pb::AmbientItem& m = r.ambient.emplace();
  m.item_id = id;
  m.kind = kAmbientKindMix;
  m.name = name;
  m.spec = spec;
  m.created_ms = 1'800'000'000'000;
  return r;
}

// ------------------------------------------------------------------ codec, validation, merge

TEST(SyncAmbient, CodecRoundTrip) {
  pb::PlainRecord r = MixRecord(std::string(32, 'a'), "Rain & wind", "master=0.80;rain=0.60", 77, "dev0");
  pb::PlainRecord back;
  ASSERT_TRUE(pb::Decode(pb::Encode(r), &back));
  EXPECT_EQ(back, r);
  ASSERT_TRUE(back.ambient);
  EXPECT_EQ(back.ambient->name, "Rain & wind");

  pb::PlainRecord src;
  src.schema = 1;
  src.hlc = 5;
  src.device_id = "d";
  pb::AmbientItem& s = src.ambient.emplace();
  s.item_id = std::string(32, 'b');
  s.kind = kAmbientKindSource;
  s.video_id = "dQw4w9WgXcQ";
  s.name = "Lofi";
  s.title = "lofi hip hop radio";
  s.duration_ms = 3'600'000;
  s.options = "loop=all";
  s.thumb = "data:image/jpeg;base64,AAAA";
  s.created_ms = 123;
  ASSERT_TRUE(pb::Decode(pb::Encode(src), &back));
  EXPECT_EQ(back, src);

  pb::PlainRecord def;
  def.schema = 1;
  def.ambient.emplace();
  def.ambient->item_id = kAmbientDefaultItemId;
  def.ambient->kind = kAmbientKindDefault;
  def.ambient->value = "mix:" + std::string(32, 'c');
  ASSERT_TRUE(pb::Decode(pb::Encode(def), &back));
  EXPECT_EQ(back.ambient->value, def.ambient->value);
  EXPECT_FALSE(back.shared_group);
  EXPECT_FALSE(back.clipboard);
}

TEST(SyncAmbient, Validation) {
  const std::string id(32, 'a');
  EXPECT_TRUE(ValidAmbientRecord(MixRecord(id, "Focus", "master=0.80;rain=0.60", 1, "d")));
  EXPECT_FALSE(ValidAmbientRecord(MixRecord("ABC", "Focus", "master=0.80;rain=0.60", 1, "d")));  // not a hex id
  EXPECT_FALSE(ValidAmbientRecord(MixRecord(id, "", "master=0.80;rain=0.60", 1, "d")));         // no name
  EXPECT_FALSE(ValidAmbientRecord(MixRecord(id, "Focus", "this is not a mix", 1, "d")));
  pb::PlainRecord wrong_default = MixRecord(kAmbientDefaultItemId, "Focus", "master=0.80;rain=0.60", 1, "d");
  EXPECT_FALSE(ValidAmbientRecord(wrong_default));  // "default" is the default item only
  pb::PlainRecord tomb;
  tomb.deleted = true;
  tomb.hlc = 3;
  tomb.ambient.emplace();
  tomb.ambient->item_id = id;
  tomb.ambient->kind = kAmbientKindMix;
  EXPECT_TRUE(ValidAmbientRecord(tomb));
  pb::PlainRecord none;
  EXPECT_FALSE(ValidAmbientRecord(none));
}

TEST(SyncAmbient, MergeIsLastWriterWinsAndDeletesWinOverOlderEdits) {
  const std::string id(32, 'a');
  const pb::PlainRecord a = MixRecord(id, "Old", "master=0.80;rain=0.60", 10, "dev0");
  const pb::PlainRecord b = MixRecord(id, "New", "master=0.80;rain=0.60", 20, "dev1");
  EXPECT_EQ(MergeAmbient(a, b).ambient->name, "New");
  EXPECT_EQ(MergeAmbient(b, a).ambient->name, "New");
  EXPECT_EQ(MergeAmbient(b, b), b);
  pb::PlainRecord tomb;
  tomb.deleted = true;
  tomb.hlc = 15;
  tomb.device_id = "dev2";
  tomb.ambient.emplace();
  tomb.ambient->item_id = id;
  tomb.ambient->kind = kAmbientKindMix;
  EXPECT_TRUE(MergeAmbient(a, tomb).deleted);   // newer delete wins
  EXPECT_TRUE(MergeAmbient(tomb, a).deleted);
  EXPECT_FALSE(MergeAmbient(tomb, b).deleted);  // a later write brings it back
  EXPECT_EQ(MergeAmbient(MergeAmbient(a, tomb), b), MergeAmbient(a, MergeAmbient(tomb, b)));
}

TEST(SyncAmbient, WireSpecs) {
  Mix m = MakeMix({{"rain", 0.6f}});
  m.yt.push_back({12, 0.5f, true, false});
  m.yt.push_back({13, 0.4f, false, false});
  const std::string item(32, 'f');
  const std::string wire = AmbientWireSpec(m, [&](int64_t local) { return local == 12 ? item : std::string(); });
  EXPECT_NE(wire.find("yt:" + item), std::string::npos);
  EXPECT_EQ(wire.find("yt:13"), std::string::npos) << "a source that is not synced is left out";
  ASSERT_TRUE(CanonicalAmbientSpec(wire));
  EXPECT_EQ(*CanonicalAmbientSpec(wire), wire);
  EXPECT_FALSE(CanonicalAmbientSpec("yt:nothex=0.5"));
}

// ------------------------------------------------------------------ devices

struct ServerRecord {
  uint64_t version = 0;
  pb::PlainRecord rec;
};

class Server {
 public:
  std::map<std::string, ServerRecord> records;
  uint64_t head = 0;
  void Put(const std::string& id, const pb::PlainRecord& r) {
    auto it = records.find(id);
    ServerRecord& s = records[id];
    s.rec = it == records.end() || s.version == 0 ? r : MergeAmbient(s.rec, r);
    s.version = ++head;
  }
};

class Dev {
 public:
  Dev(std::string name, Server* server, int64_t* now) : name_(std::move(name)), server_(server), now_(now) {
    db_ = db::Database::Open(":memory:");
    db_->Migrate(ambient::Migrations());
  }

  // One engine round: download what changed, reconcile, upload.
  void Sync() {
    AmbientReconcileIn in;
    for (const auto& [id, s] : server_->records) {
      if (s.version > seen_) in.incoming.push_back(s.rec);
    }
    const uint64_t head = server_->head;
    in.local_default = default_mix;
    in.first = Stamp();
    in.second = Stamp();
    in.sync_id = sync_id;
    in.collect_all = !collected_;
    AmbientReconcileOut out = ReconcileAmbient(*db_, in);
    ASSERT_TRUE(out.ok);
    collected_ = true;
    seen_ = head;
    if (out.default_mix) default_mix = *out.default_mix;
    if (out.library_changed) ++library_reloads;
    for (const OutgoingRecord& o : out.upload) {
      pb::PlainRecord r;
      ASSERT_TRUE(pb::Decode(o.plain_record, &r));
      EXPECT_EQ(o.natural_id, r.ambient->item_id);
      pending_[o.natural_id] = r;
    }
    for (const auto& [id, r] : pending_) server_->Put(id, r);
    pending_.clear();
  }

  // The adapter's scan right after a local change, while the device is offline: stamped now, uploaded at the next
  // Sync.
  void Scan() {
    AmbientReconcileIn in;
    in.local_default = default_mix;
    in.first = Stamp();
    in.second = Stamp();
    in.sync_id = sync_id;
    AmbientReconcileOut out = ReconcileAmbient(*db_, in);
    ASSERT_TRUE(out.ok);
    for (const OutgoingRecord& o : out.upload) {
      pb::PlainRecord r;
      ASSERT_TRUE(pb::Decode(o.plain_record, &r));
      pending_[o.natural_id] = r;
    }
  }

  SyncStamp Stamp() {
    SyncStamp s;
    s.now_ms = *now_;
    const uint64_t physical = HlcFromMs(*now_);
    last_ = physical > last_ ? physical : last_ + 1;
    s.hlc = last_;
    s.device_id = name_;
    return s;
  }

  // ---- the user, through the ambient store (as the feature does)
  int64_t Save(const std::string& name, const Mix& mix) {
    ambient::SaveResult r = ambient::SaveMix(*db_, name, mix);
    EXPECT_EQ(r.error, ambient::StoreError::kNone);
    return r.saved.id;
  }
  void Rename(int64_t id, const std::string& name) {
    EXPECT_EQ(ambient::RenameMix(*db_, id, name).error, ambient::StoreError::kNone);
  }
  void Delete(int64_t id) { EXPECT_EQ(ambient::DeleteMix(*db_, id), ambient::StoreError::kNone); }
  int64_t AddSource(const std::string& video, const std::string& name) {
    ambient::YtSource s;
    s.video_id = video;
    s.name = name;
    s.title = "Title of " + video;
    s.duration_s = 600;
    ambient::YtSourceResult r = ambient::AddYtSource(*db_, s);
    EXPECT_EQ(r.error, ambient::StoreError::kNone);
    return r.source.id;
  }
  void DeleteSource(int64_t id) { EXPECT_EQ(ambient::DeleteYtSource(*db_, id), ambient::StoreError::kNone); }

  std::vector<ambient::SavedMix> Mixes() { return ambient::ListMixes(*db_); }
  std::vector<ambient::YtSource> Sources() { return ambient::ListYtSources(*db_); }
  const ambient::SavedMix* Find(const std::string& name) {
    cache_ = Mixes();
    for (const auto& m : cache_) {
      if (m.name == name) return &m;
    }
    return nullptr;
  }
  // "name=spec with sources as video ids" sorted, comparable across devices.
  std::string Text() {
    std::map<int64_t, std::string> video;
    for (const auto& s : Sources()) video[s.id] = s.video_id + "/" + s.name;
    std::vector<std::string> lines;
    for (const auto& m : Mixes()) {
      std::string line = m.name + "=" + ambient::SerializeMix(Mix{m.mix.layers, {}, m.mix.master});
      for (const auto& y : m.mix.yt) line += "|yt:" + video[y.source];
      lines.push_back(line);
    }
    for (const auto& [id, v] : video) lines.push_back("source:" + v);
    std::sort(lines.begin(), lines.end());
    std::string out;
    for (const auto& l : lines) out += l + "\n";
    return out;
  }

  std::string default_mix = "focus";
  std::string sync_id = "k7q29xmd";
  int library_reloads = 0;

 private:
  std::string name_;
  Server* server_;
  int64_t* now_;
  std::unique_ptr<db::Database> db_;
  uint64_t seen_ = 0;
  uint64_t last_ = 0;
  bool collected_ = false;
  std::map<std::string, pb::PlainRecord> pending_;
  std::vector<ambient::SavedMix> cache_;
};

class World {
 public:
  explicit World(int n) {
    SeedIdsForTesting(99);
    for (int i = 0; i < n; ++i) devs.push_back(std::make_unique<Dev>("dev" + std::to_string(i), &server, &now));
  }
  Dev& operator[](int i) { return *devs[static_cast<size_t>(i)]; }
  void Settle(int rounds = 4) {
    for (int r = 0; r < rounds; ++r) {
      for (auto& d : devs) {
        now += 10;
        d->Sync();
      }
    }
  }
  void ExpectSame() {
    const std::string text = devs[0]->Text();
    for (auto& d : devs) EXPECT_EQ(d->Text(), text);
  }
  int64_t now = 1'800'000'000'000;
  Server server;
  std::vector<std::unique_ptr<Dev>> devs;
};

TEST(SyncAmbient, AddRenameChangeDeleteFollow) {
  World w(2);
  w.Settle();
  const int64_t id = w[0].Save("Focus rain", MakeMix({{"rain", 0.6f}, {"wind", 0.3f}}));
  w.Settle();
  w.ExpectSame();
  ASSERT_NE(w[1].Find("Focus rain"), nullptr);
  EXPECT_EQ(w[1].Find("Focus rain")->mix, MakeMix({{"rain", 0.6f}, {"wind", 0.3f}}));

  w[0].Rename(id, "Deep focus");
  w.Settle();
  w.ExpectSame();
  EXPECT_EQ(w[1].Find("Focus rain"), nullptr);
  ASSERT_NE(w[1].Find("Deep focus"), nullptr);

  // Other volumes under the same name (SaveMix replaces it): the change follows.
  w[1].Save("Deep focus", MakeMix({{"rain", 0.9f}}, 0.5f));
  w.Settle();
  w.ExpectSame();
  EXPECT_EQ(w[0].Find("Deep focus")->mix, MakeMix({{"rain", 0.9f}}, 0.5f));

  w[0].Delete(w[0].Find("Deep focus")->id);
  w.Settle();
  w.ExpectSame();
  EXPECT_TRUE(w[1].Mixes().empty());
  EXPECT_GT(w[1].library_reloads, 0);
}

TEST(SyncAmbient, YoutubeSourceAndTheMixThatUsesIt) {
  World w(2);
  w.Settle();
  const int64_t src = w[0].AddSource("dQw4w9WgXcQ", "Lofi");
  Mix m = MakeMix({{"rain", 0.4f}});
  m.yt.push_back({src, 0.7f, false, false});
  w[0].Save("Lofi rain", m);
  w.Settle();
  w.ExpectSame();
  const std::vector<ambient::YtSource> sources = w[1].Sources();
  ASSERT_EQ(sources.size(), 1u);
  EXPECT_EQ(sources[0].video_id, "dQw4w9WgXcQ");
  EXPECT_EQ(sources[0].name, "Lofi");
  const ambient::SavedMix* mix = w[1].Find("Lofi rain");
  ASSERT_NE(mix, nullptr);
  ASSERT_EQ(mix->mix.yt.size(), 1u);
  EXPECT_EQ(mix->mix.yt[0].source, sources[0].id) << "the layer names dev1's own row";
  EXPECT_FLOAT_EQ(mix->mix.yt[0].volume, 0.7f);

  // The source is deleted on dev1: it leaves the mix there and everywhere.
  w[1].DeleteSource(sources[0].id);
  w.Settle();
  w.ExpectSame();
  EXPECT_TRUE(w[0].Sources().empty());
  ASSERT_NE(w[0].Find("Lofi rain"), nullptr);
  EXPECT_TRUE(w[0].Find("Lofi rain")->mix.yt.empty());
}

TEST(SyncAmbient, SameMixOnBothDevicesBeforeTheFirstSyncIsOne) {
  World w(2);
  w[0].Save("Evening", MakeMix({{"fire", 0.7f}}));
  w[1].Save("Evening", MakeMix({{"fire", 0.7f}}));
  w[0].AddSource("dQw4w9WgXcQ", "Lofi");
  w[1].AddSource("dQw4w9WgXcQ", "Lofi");
  w.Settle(6);
  w.ExpectSame();
  EXPECT_EQ(w[0].Mixes().size(), 1u);
  EXPECT_EQ(w[1].Mixes().size(), 1u);
  EXPECT_EQ(w[0].Sources().size(), 1u);
  EXPECT_EQ(w[1].Sources().size(), 1u);
  // Still one after more rounds and a rename.
  w[1].Rename(w[1].Find("Evening")->id, "Evening fire");
  w.Settle();
  w.ExpectSame();
  EXPECT_EQ(w[0].Mixes().size(), 1u);
  EXPECT_NE(w[0].Find("Evening fire"), nullptr);
}

TEST(SyncAmbient, DifferentMixesWithOneNameAreBothKept) {
  World w(2);
  w[0].Save("Night", MakeMix({{"crickets", 0.7f}}));
  w[1].Save("Night", MakeMix({{"waves", 0.7f}}));
  w.Settle(6);
  w.ExpectSame();
  EXPECT_EQ(w[0].Mixes().size(), 2u);
  EXPECT_NE(w[0].Find("Night"), nullptr);
  EXPECT_NE(w[0].Find("Night (2)"), nullptr);
}

TEST(SyncAmbient, DeleteWinsOverAnOlderRename) {
  World w(2);
  const int64_t id = w[0].Save("Storm", MakeMix({{"storm", 0.8f}}));
  w.Settle();
  w[0].Rename(id, "Big storm");  // older (dev0 is offline)
  w[0].Scan();
  w.now += 1000;
  w[1].Delete(w[1].Find("Storm")->id);  // newer
  w.now += 1000;
  w[1].Sync();  // the delete reaches the server first
  w.Settle();
  w.ExpectSame();
  EXPECT_TRUE(w[0].Mixes().empty());
  EXPECT_TRUE(w[1].Mixes().empty());
}

TEST(SyncAmbient, DefaultMixFollowsInLocalForm) {
  World w(2);
  w.Settle();
  // A device that never chose keeps "focus" and does not overwrite the account.
  w[0].Save("Mine", MakeMix({{"rain", 0.5f}}));
  w.Settle();
  const int64_t local0 = w[0].Find("Mine")->id;
  w[0].default_mix = "mix:" + std::to_string(local0);
  w.Settle();
  const int64_t local1 = w[1].Find("Mine")->id;
  EXPECT_EQ(w[1].default_mix, "mix:" + std::to_string(local1));
  // A preset as the default.
  w[1].default_mix = "rainy-night";
  w.Settle();
  EXPECT_EQ(w[0].default_mix, "rainy-night");
  // A third device joins with the built-in default: it takes the account's choice.
  w.devs.push_back(std::make_unique<Dev>("dev2", &w.server, &w.now));
  w.Settle();
  EXPECT_EQ(w[2].default_mix, "rainy-night");
  EXPECT_EQ(w[0].default_mix, "rainy-night");
}

TEST(SyncAmbient, AnotherAccountStartsOverWithoutDeleting) {
  World w(1);
  w[0].Save("Mine", MakeMix({{"rain", 0.5f}}));
  w.Settle();
  ASSERT_FALSE(w.server.records.empty());
  Dev& d = w[0];
  d.sync_id = "otheracc";
  // The local mix stays and goes to the new account as a new item (nothing is deleted anywhere). The new account's
  // server starts after the old one's last version (the test device remembers versions, not accounts).
  const uint64_t head = w.server.head;
  w.server = Server();
  w.server.head = head;
  w.Settle();
  EXPECT_EQ(d.Mixes().size(), 1u);
  bool live_mix = false;
  for (const auto& [id, s] : w.server.records) {
    live_mix = live_mix || (!s.rec.deleted && s.rec.ambient && s.rec.ambient->kind == kAmbientKindMix);
  }
  EXPECT_TRUE(live_mix);
}

}  // namespace
}  // namespace veyra::sync
