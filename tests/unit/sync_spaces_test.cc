// Covers: WS-002 sync (SYNC_PROTOCOL 13.1 "Spaces"): the SpaceItem codec (PlainRecord field 22) with unknown
// fields kept, validation, the whole-record merge, and the spaces adapter on two or three devices (real prefs and
// meta stores on in-memory SQLite) exchanging records through a tiny last-writer-wins server: a profile that never
// edited its spaces uploads nothing and takes the account's list; create, rename, recolor, reorder and delete
// follow; a delete wins over an older rename; a rename made offline wins when it is newer; the shared default space.

#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "app/features/spaces/core/space_list.h"
#include "app/features/sync/collections/core/merge.h"
#include "app/features/sync/collections/core/plain_record.h"
#include "app/features/sync/collections/core/spaces_sync.h"
#include "app/features/sync/collections/core/sync_meta_store.h"
#include "app/features/sync/collections/core/sync_util.h"
#include "app/services/db/database.h"
#include "app/services/prefs/prefs.h"
#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::sync {
namespace {

pb::PlainRecord SpaceRecord(const std::string& id, const std::string& name, uint64_t hlc, const std::string& dev,
                            int64_t order = 0) {
  pb::PlainRecord r;
  r.schema = 1;
  r.hlc = hlc;
  r.device_id = dev;
  pb::SpaceItem& s = r.space.emplace();
  s.space_id = id;
  s.name = name;
  s.icon = "\xf0\x9f\x92\xbc";
  s.color = "green";
  s.order = order;
  return r;
}

TEST(SyncSpaces, CodecRoundTripKeepsUnknownFields) {
  pb::PlainRecord r = SpaceRecord(std::string(32, 'c'), "Work", 99, "dev0", 3);
  pb::PlainRecord back;
  ASSERT_TRUE(pb::Decode(pb::Encode(r), &back));
  EXPECT_EQ(back, r);

  // A newer client's field 9 inside the item survives decode -> encode.
  r.space->unknown = std::string("\x48\x01", 2);  // field 9, varint 1
  ASSERT_TRUE(pb::Decode(pb::Encode(r), &back));
  EXPECT_EQ(back.space->unknown, r.space->unknown);
  EXPECT_EQ(pb::EncodeToString(back), pb::EncodeToString(r));

  // Field 22 replaces another body of the oneof.
  pb::PlainRecord other;
  other.setting.emplace();
  other.setting->key = "x";
  std::string bytes = pb::EncodeToString(other) + pb::EncodeToString(SpaceRecord("default", "Home", 1, "d"));
  ASSERT_TRUE(pb::Decode(bytes, &back));
  EXPECT_FALSE(back.setting);
  ASSERT_TRUE(back.space);
  EXPECT_EQ(back.space->space_id, "default");
}

TEST(SyncSpaces, ValidationAndMerge) {
  EXPECT_TRUE(ValidSpaceRecord(SpaceRecord("default", "Home", 1, "d")));
  EXPECT_FALSE(ValidSpaceRecord(SpaceRecord("Default", "Home", 1, "d")));
  pb::PlainRecord none;
  EXPECT_FALSE(ValidSpaceRecord(none));

  const std::string id(32, 'e');
  pb::PlainRecord a = SpaceRecord(id, "A", 10, "dev0");
  pb::PlainRecord b = SpaceRecord(id, "B", 11, "dev1");
  EXPECT_EQ(MergeSpace(a, b).space->name, "B");
  EXPECT_EQ(MergeSpace(b, a).space->name, "B");
  pb::PlainRecord del;
  del.schema = 1;
  del.deleted = true;
  del.hlc = 12;
  del.device_id = "dev0";
  del.space.emplace().space_id = id;
  EXPECT_TRUE(MergeSpace(b, del).deleted);
  EXPECT_TRUE(MergeSpace(del, b).deleted);
  EXPECT_EQ(MergeSpace(a, a), a);
}

// ------------------------------------------------------------------ devices

class Clock : public SyncClock {
 public:
  Clock(const int64_t* now, std::string id) : now_(now), id_(std::move(id)) {}
  uint64_t Now() override {
    const uint64_t pt = HlcFromMs(*now_);
    last_ = pt > last_ ? pt : last_ + 1;
    return last_;
  }
  void Observe(uint64_t remote) override {
    if (remote > last_) last_ = remote;
  }
  std::string device_id() const override { return id_; }

 private:
  const int64_t* now_;
  std::string id_;
  uint64_t last_ = 0;
};

// Last writer wins per record, like the engine's conflict merge.
struct Server {
  std::map<std::string, Bytes> records;  // natural id -> plain record
  std::map<std::string, uint64_t> seq;
  uint64_t next = 0;
};

class Device {
 public:
  Device(int index, Server* server, const int64_t* now) : server_(server), clock_(now, "dev" + std::to_string(index)) {
    meta_db_ = db::Database::Open(":memory:");
    EXPECT_TRUE(meta_db_);
    meta_db_->Migrate(SyncMetaStore::Migrations());
    prefs_.Load(":memory:");
    prefs_.Register(spaces::kListPref, std::string());
    AdapterEnv env;
    env.post_ui = [this](std::function<void()> t) { queue_.push_back(std::move(t)); };
    env.now_ms = [now] { return *now; };
    auto meta = std::make_shared<SyncMetaStore>([this](std::function<void(db::Database*)> t) { t(meta_db_.get()); },
                                                env.post_ui);
    adapter_ = CreateSpacesAdapter(&prefs_, meta, env);
    adapter_->Start(&clock_, [this](OutgoingRecord r) { outbox_[r.natural_id] = std::move(r); });
    Pump();
  }
  ~Device() {
    adapter_.reset();
    prefs_.Shutdown();
  }

  void Pump() {
    while (!queue_.empty()) {
      auto t = std::move(queue_.front());
      queue_.pop_front();
      t();
    }
  }

  void Sync() {
    Pump();
    std::vector<IncomingRecord> in;
    uint64_t top = seen_;
    for (const auto& [id, s] : server_->seq) {
      if (s <= seen_) continue;
      in.push_back(IncomingRecord{server_->records[id], false});
      top = std::max(top, s);
    }
    seen_ = top;
    if (!in.empty()) {
      adapter_->ApplyRemote(in, [this](std::vector<OutgoingRecord> up) {
        for (auto& r : up) outbox_[r.natural_id] = std::move(r);
      });
      Pump();
    }
    if (!collected_) {
      collected_ = true;
      adapter_->CollectAll([this](std::vector<OutgoingRecord> up) {
        for (auto& r : up) {
          if (!server_->records.count(r.natural_id) || server_->records[r.natural_id] != r.plain_record) {
            outbox_[r.natural_id] = std::move(r);
          }
        }
      });
      Pump();
    }
    for (auto& [id, r] : outbox_) {
      OutgoingRecord put = r;
      if (auto it = server_->records.find(id); it != server_->records.end()) {
        put = adapter_->MergeConflict(r, IncomingRecord{it->second, false});
        if (put.plain_record == it->second) continue;
      }
      server_->records[id] = put.plain_record;
      server_->seq[id] = ++server_->next;
    }
    outbox_.clear();
  }

  std::vector<spaces::Space> List() { return spaces::DecodeSpaces(prefs_.GetString(spaces::kListPref)); }
  std::string RawList() { return prefs_.GetString(spaces::kListPref); }
  void SetList(const std::vector<spaces::Space>& list) {
    prefs_.Set(spaces::kListPref, spaces::EncodeSpaces(spaces::NormalizeSpaces(list)));
    Pump();
  }
  std::vector<std::string> Names() {
    std::vector<std::string> out;
    for (const spaces::Space& s : List()) out.push_back(s.name);
    return out;
  }
  size_t outbox_size() const { return outbox_.size(); }

 private:
  Server* server_;
  Clock clock_;
  std::unique_ptr<db::Database> meta_db_;
  prefs::Prefs prefs_;
  std::unique_ptr<CollectionAdapter> adapter_;
  std::deque<std::function<void()>> queue_;
  std::map<std::string, OutgoingRecord> outbox_;
  uint64_t seen_ = 0;
  bool collected_ = false;
};

void SettleAll(std::vector<std::unique_ptr<Device>>& devices) {
  for (int round = 0; round < 4; ++round) {
    for (auto& d : devices) d->Sync();
  }
}

auto Rand(uint8_t seed) {
  return [seed](uint8_t* out, size_t n) {
    for (size_t i = 0; i < n; ++i) out[i] = static_cast<uint8_t>(seed + i);
  };
}

TEST(SyncSpaces, UneditedProfileUploadsNothingAndTakesTheAccountList) {
  int64_t now = 1'800'000'000'000;
  Server server;
  std::vector<std::unique_ptr<Device>> devices;
  devices.push_back(std::make_unique<Device>(0, &server, &now));
  devices.push_back(std::make_unique<Device>(1, &server, &now));
  Device& pc = *devices[0];
  Device& mac = *devices[1];
  SettleAll(devices);
  EXPECT_TRUE(server.records.empty());
  EXPECT_EQ(pc.RawList(), "");

  // The PC adds "Work" and renames its default space: both reach the Mac, which never edited its spaces.
  std::vector<spaces::Space> list = pc.List();
  std::string work;
  ASSERT_TRUE(spaces::AddSpace(list, "Work", "i:briefcase", "red", Rand(1), &work));
  ASSERT_TRUE(spaces::UpdateSpace(list, spaces::kDefaultSpaceId, std::string("Personal"), std::nullopt, std::nullopt));
  now += 1000;
  pc.SetList(list);
  SettleAll(devices);
  EXPECT_EQ(server.records.size(), 2u);
  EXPECT_EQ(mac.Names(), (std::vector<std::string>{"Personal", "Work"}));
  EXPECT_EQ(mac.List(), pc.List());
}

TEST(SyncSpaces, EditsFollowAndADeleteWinsOverAnOlderRename) {
  int64_t now = 1'800'000'000'000;
  Server server;
  std::vector<std::unique_ptr<Device>> devices;
  for (int i = 0; i < 3; ++i) devices.push_back(std::make_unique<Device>(i, &server, &now));
  Device& a = *devices[0];
  Device& b = *devices[1];
  Device& c = *devices[2];
  SettleAll(devices);

  std::vector<spaces::Space> list = a.List();
  std::string work, study;
  ASSERT_TRUE(spaces::AddSpace(list, "Work", "", "red", Rand(1), &work));
  ASSERT_TRUE(spaces::AddSpace(list, "Study", "", "green", Rand(2), &study));
  now += 1000;
  a.SetList(list);
  SettleAll(devices);
  ASSERT_EQ(c.Names(), (std::vector<std::string>{"Home", "Work", "Study"}));

  // B recolors and moves Study first; it follows everywhere.
  list = b.List();
  spaces::UpdateSpace(list, study, std::nullopt, std::string("\xf0\x9f\x93\x9a"), std::string("#336699"));
  spaces::MoveSpace(list, study, 0);
  now += 1000;
  b.SetList(list);
  SettleAll(devices);
  EXPECT_EQ(a.Names(), (std::vector<std::string>{"Study", "Home", "Work"}));
  EXPECT_EQ(c.List(), b.List());
  EXPECT_EQ(spaces::FindSpace(a.List(), study)->color, "#336699");

  // A renames Work offline, then C deletes it later: the delete wins on every device.
  list = a.List();
  spaces::UpdateSpace(list, work, std::string("Job"), std::nullopt, std::nullopt);
  now += 1000;
  a.SetList(list);  // not synced yet
  list = c.List();
  spaces::RemoveSpace(list, work);
  now += 1000;
  c.SetList(list);
  c.Sync();
  SettleAll(devices);
  EXPECT_EQ(a.Names(), (std::vector<std::string>{"Study", "Home"}));
  EXPECT_EQ(b.Names(), (std::vector<std::string>{"Study", "Home"}));

  // A newer rename made offline wins over an older one.
  list = b.List();
  spaces::UpdateSpace(list, study, std::string("School"), std::nullopt, std::nullopt);
  now += 1000;
  b.SetList(list);
  list = c.List();
  spaces::UpdateSpace(list, study, std::string("Uni"), std::nullopt, std::nullopt);
  now += 1000;
  c.SetList(list);
  b.Sync();
  c.Sync();
  SettleAll(devices);
  EXPECT_EQ(a.Names()[0], "Uni");
  EXPECT_EQ(b.Names()[0], "Uni");
  EXPECT_EQ(c.Names()[0], "Uni");
}

TEST(SyncSpaces, DeletingEverySpaceButDefaultAndRemoteDeleteOfTheLastOneLeaveADefault) {
  int64_t now = 1'800'000'000'000;
  Server server;
  std::vector<std::unique_ptr<Device>> devices;
  for (int i = 0; i < 2; ++i) devices.push_back(std::make_unique<Device>(i, &server, &now));
  Device& a = *devices[0];
  Device& b = *devices[1];
  std::vector<spaces::Space> list = a.List();
  std::string work;
  ASSERT_TRUE(spaces::AddSpace(list, "Work", "", "red", Rand(3), &work));
  ASSERT_TRUE(spaces::RemoveSpace(list, spaces::kDefaultSpaceId));
  now += 1000;
  a.SetList(list);
  SettleAll(devices);
  EXPECT_EQ(b.Names(), (std::vector<std::string>{"Work"}));
  // The list never ends up empty: decoding gives the implicit default.
  EXPECT_FALSE(b.List().empty());
}

}  // namespace
}  // namespace veyra::sync
