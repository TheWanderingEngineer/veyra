// Covers: SYNC-012 (send tab to device: encode/decode, target filtering, delete after open, TTL,
// persistence across restarts, delivery profile), SYNC-011 (tabs upload debounce and the final write
// on Stop). Real adapters on in-memory SQLite (tests/unit/sync_sim_harness.h for the clock, session and
// database helpers); single-threaded, every "post to UI" runs at once.

#include <deque>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "app/features/sync/collections/core/send_tab_sync.h"
#include "tests/gtest/include/gtest/gtest.h"
#include "tests/unit/sync_sim_harness.h"

namespace veyra::sync::sim {
namespace {

constexpr int64_t kDay = 24LL * 3600 * 1000;
constexpr char kUrl[] = "https://example.org/article?id=7";

// One install's send_tab adapter on its own meta database.
class SendTabDevice {
 public:
  SendTabDevice(const std::string& id, int64_t* now, db::Database* meta_db = nullptr)
      : clock_(now, 0, id), now_(now) {
    if (!meta_db) {
      own_db_ = OpenMigrated(SyncMetaStore::Migrations());
      meta_db = own_db_.get();
    }
    db_ = meta_db;
    Create();
  }

  void Create() {
    AdapterEnv env;
    env.post_ui = [](std::function<void()> t) { t(); };
    env.now_ms = [this] { return *now_; };
    auto meta = std::make_shared<SyncMetaStore>([this](std::function<void(db::Database*)> t) { t(db_); }, env.post_ui);
    adapter_ = std::make_unique<SendTabAdapter>(meta, env);
  }
  void Start() {
    adapter_->Start(&clock_, [this](OutgoingRecord r) { out.push_back(std::move(r)); });
  }
  // Simulates a restart of the install on the same database.
  void Restart() {
    adapter_.reset();
    Create();
    Start();
  }

  // Applies |records| as downloaded; returns what the adapter wants uploaded.
  std::vector<OutgoingRecord> Apply(const std::vector<OutgoingRecord>& records) {
    std::vector<IncomingRecord> in;
    for (const OutgoingRecord& r : records) in.push_back({r.plain_record, r.deleted});
    std::vector<OutgoingRecord> result;
    bool called = false;
    adapter_->ApplyRemote(in, [&](std::vector<OutgoingRecord> o) {
      result = std::move(o);
      called = true;
    });
    EXPECT_TRUE(called);
    return result;
  }

  SendTabAdapter& operator*() { return *adapter_; }
  SendTabAdapter* operator->() { return adapter_.get(); }
  db::Database* db() { return db_; }

  std::vector<OutgoingRecord> out;

 private:
  FakeClock clock_;
  int64_t* now_;
  std::unique_ptr<db::Database> own_db_;
  db::Database* db_;
  std::unique_ptr<SendTabAdapter> adapter_;
};

pb::PlainRecord Decode(const OutgoingRecord& r) {
  pb::PlainRecord p;
  EXPECT_TRUE(pb::Decode(r.plain_record, &p));
  return p;
}

TEST(SyncSendTab, RecordRoundTripsWithEveryField) {
  pb::PlainRecord r;
  r.schema = 1;
  r.hlc = 77;
  r.device_id = "devA";
  pb::SendTab& m = r.send_tab.emplace();
  m.target_device_id = "devB";
  m.url = kUrl;
  m.title = "Title";
  m.sent_ms = 123;
  m.sender_device_id = "devA";
  m.message_id = std::string(32, 'a');
  m.sender_profile = "k7q2wxmd";
  m.unknown = std::string("\x40\x01", 2);  // field 8, varint 1: kept as unknown
  pb::PlainRecord back;
  ASSERT_TRUE(pb::Decode(pb::Encode(r), &back));
  EXPECT_EQ(back, r);
  EXPECT_EQ(pb::EncodeToString(back), pb::EncodeToString(r));
}

TEST(SyncSendTab, SendWritesOneRecordWithTtl) {
  int64_t now = 1'800'000'000'000;
  SendTabDevice a("devA", &now);
  std::string why;
  EXPECT_FALSE(a->Send("devB", kUrl, "T", "", &why)) << "not running before Start";
  EXPECT_FALSE(why.empty());
  a.Start();
  EXPECT_TRUE(a->running());
  EXPECT_FALSE(a->Send("devB", "file:///C:/secret.txt", "T", "", &why));
  EXPECT_FALSE(a->Send("devB", "javascript:alert(1)", "T", "", &why));
  EXPECT_FALSE(a->Send("devB", "https://", "T", "", &why));
  EXPECT_FALSE(a->Send("devB", "https://a.test/" + std::string(3000, 'x'), "T", "", &why));
  EXPECT_FALSE(a->Send("devA", kUrl, "T", "", &why)) << "not to itself";
  EXPECT_FALSE(a->Send("", kUrl, "T", "", &why));
  EXPECT_TRUE(a.out.empty());

  ASSERT_TRUE(a->Send("devB", kUrl, std::string(400, 'x'), "k7q2wxmd", &why)) << why;
  ASSERT_EQ(a.out.size(), 1u);
  const OutgoingRecord& o = a.out[0];
  EXPECT_EQ(o.ttl_seconds, kSendTabTtlSeconds);
  EXPECT_FALSE(o.deleted);
  const pb::PlainRecord p = Decode(o);
  ASSERT_TRUE(p.send_tab);
  EXPECT_EQ(p.device_id, "devA");
  EXPECT_EQ(p.send_tab->message_id, o.natural_id);
  EXPECT_EQ(o.natural_id.size(), 32u);
  EXPECT_EQ(p.send_tab->target_device_id, "devB");
  EXPECT_EQ(p.send_tab->sender_device_id, "devA");
  EXPECT_EQ(p.send_tab->url, kUrl);
  EXPECT_EQ(p.send_tab->title.size(), kMaxSendTabTitleBytes);
  EXPECT_EQ(p.send_tab->sent_ms, now);
  EXPECT_EQ(p.send_tab->sender_profile, "k7q2wxmd");
  // A second send is a new message.
  ASSERT_TRUE(a->Send("devB", kUrl, "T", "not a sync id", &why));
  ASSERT_EQ(a.out.size(), 2u);
  EXPECT_NE(a.out[1].natural_id, a.out[0].natural_id);
  EXPECT_EQ(Decode(a.out[1]).send_tab->sender_profile, "");
}

TEST(SyncSendTab, OnlyTheTargetShowsIt) {
  int64_t now = 1'800'000'000'000;
  SendTabDevice a("devA", &now), b("devB", &now), c("devC", &now);
  a.Start();
  b.Start();
  c.Start();
  std::string why;
  ASSERT_TRUE(a->Send("devB", kUrl, "For B", "", &why));
  ASSERT_TRUE(a->Send("devC", "http://c.test/", "For C", "", &why));
  int notified = 0;
  const int token = b->AddObserver([&] { ++notified; });
  EXPECT_TRUE(b.Apply(a.out).empty());
  EXPECT_TRUE(c.Apply(a.out).empty());
  EXPECT_TRUE(a.Apply(a.out).empty());  // The sender's own messages are not shown to it.
  ASSERT_EQ(b->Received().size(), 1u);
  EXPECT_EQ(b->Received()[0].title, "For B");
  EXPECT_EQ(b->Received()[0].sender_device_id, "devA");
  ASSERT_EQ(c->Received().size(), 1u);
  EXPECT_EQ(c->Received()[0].url, "http://c.test/");
  EXPECT_TRUE(a->Received().empty());
  EXPECT_EQ(notified, 1);
  // The same record again changes nothing (no second notice).
  b.Apply(a.out);
  EXPECT_EQ(b->Received().size(), 1u);
  EXPECT_EQ(notified, 1);
  b->RemoveObserver(token);

  // A forged record with a non-web URL, a bad message ID or no body is ignored.
  pb::PlainRecord bad = Decode(a.out[0]);
  bad.send_tab->url = "file:///etc/passwd";
  bad.send_tab->message_id = std::string(32, 'b');
  pb::PlainRecord bad_id = Decode(a.out[0]);
  bad_id.send_tab->message_id = "short";
  pb::PlainRecord no_body = Decode(a.out[0]);
  no_body.send_tab.reset();
  b.Apply({MakeOutgoing("x", bad), MakeOutgoing("y", bad_id), MakeOutgoing("z", no_body)});
  EXPECT_EQ(b->Received().size(), 1u);
}

TEST(SyncSendTab, OpeningDeletesTheRecordForGood) {
  int64_t now = 1'800'000'000'000;
  SendTabDevice a("devA", &now), b("devB", &now);
  a.Start();
  b.Start();
  std::string why;
  ASSERT_TRUE(a->Send("devB", kUrl, "Read later", "", &why));
  const OutgoingRecord sent = a.out[0];
  b.Apply({sent});
  ASSERT_EQ(b->Received().size(), 1u);
  const std::string id = b->Received()[0].id;
  EXPECT_EQ(id, sent.natural_id);

  now += 2 * kDay;
  ReceivedTab removed;
  EXPECT_FALSE(b->Remove("unknown", &removed));
  ASSERT_TRUE(b->Remove(id, &removed));
  EXPECT_EQ(removed.url, kUrl);
  EXPECT_TRUE(b->Received().empty());
  // The delete: same natural ID, a tombstone that keeps only the message ID, the rest of the TTL.
  ASSERT_EQ(b.out.size(), 1u);
  const OutgoingRecord& tomb = b.out[0];
  EXPECT_EQ(tomb.natural_id, id);
  EXPECT_TRUE(tomb.deleted);
  const pb::PlainRecord t = Decode(tomb);
  EXPECT_TRUE(t.deleted);
  ASSERT_TRUE(t.send_tab);
  EXPECT_EQ(t.send_tab->message_id, id);
  EXPECT_TRUE(t.send_tab->url.empty());
  EXPECT_TRUE(t.send_tab->title.empty());
  EXPECT_TRUE(t.send_tab->target_device_id.empty());
  EXPECT_EQ(tomb.ttl_seconds, kSendTabTtlSeconds - 2 * 24 * 3600);
  EXPECT_FALSE(b->Remove(id)) << "only once";

  // The original copy downloaded again (full resync before the delete reached the server): not shown,
  // deleted again.
  std::vector<OutgoingRecord> again = b.Apply({sent});
  EXPECT_TRUE(b->Received().empty());
  ASSERT_EQ(again.size(), 1u);
  EXPECT_TRUE(again[0].deleted);
  EXPECT_EQ(again[0].natural_id, id);
  // Also after a restart (the "done" list is stored).
  b.Restart();
  again = b.Apply({sent});
  EXPECT_TRUE(b->Received().empty());
  EXPECT_EQ(again.size(), 1u);

  // Conflicts: a delete beats the message, whichever side has it.
  const OutgoingRecord merged = b->MergeConflict(tomb, IncomingRecord{sent.plain_record, false});
  EXPECT_TRUE(merged.deleted);
  EXPECT_GT(Decode(merged).hlc, Decode(sent).hlc);
  const OutgoingRecord kept = a->MergeConflict(sent, IncomingRecord{tomb.plain_record, true});
  EXPECT_TRUE(kept.deleted);
  // Another enrollment of the target that still lists it drops it when the tombstone arrives.
  SendTabDevice b2("devB", &now);
  b2.Start();
  b2.Apply({sent});
  ASSERT_EQ(b2->Received().size(), 1u);
  b2.Apply({tomb});
  EXPECT_TRUE(b2->Received().empty());
}

TEST(SyncSendTab, ExpiresAfterThirtyDays) {
  int64_t now = 1'800'000'000'000;
  SendTabDevice a("devA", &now), b("devB", &now);
  a.Start();
  b.Start();
  std::string why;
  ASSERT_TRUE(a->Send("devB", kUrl, "Old", "", &why));
  // Arrives after its TTL (the device was off for a month): never shown.
  now += 31 * kDay;
  b.Apply({a.out[0]});
  EXPECT_TRUE(b->Received().empty());
  // Arrives in time, then expires while not opened.
  ASSERT_TRUE(a->Send("devB", kUrl, "New", "", &why));
  b.Apply({a.out[1]});
  ASSERT_EQ(b->Received().size(), 1u);
  now += 29 * kDay;
  EXPECT_EQ(b->Received().size(), 1u);
  now += 1 * kDay + 1;
  EXPECT_TRUE(b->Received().empty());
  b.Restart();
  EXPECT_TRUE(b->Received().empty());
}

TEST(SyncSendTab, ArrivedWhileClosedShowsAtNextStart) {
  int64_t now = 1'800'000'000'000;
  SendTabDevice a("devA", &now), b("devB", &now);
  a.Start();
  b.Start();
  std::string why;
  ASSERT_TRUE(a->Send("devB", kUrl, "Persisted", "", &why));
  b.Apply({a.out[0]});
  // Restart: the engine does not download it again (last_seq moved on), the adapter kept it.
  b.Restart();
  ASSERT_EQ(b->Received().size(), 1u);
  EXPECT_EQ(b->Received()[0].title, "Persisted");
  // Not shown while signed out (Stop), and not to another device ID on the same install.
  b->Stop();
  EXPECT_TRUE(b->Received().empty());
  SendTabDevice other("devZ", &now, b.db());
  other.Start();
  EXPECT_TRUE(other->Received().empty());
}

TEST(SyncSendTab, DeliveryProfile) {
  ReceivedTab t;
  auto dirs = [](const std::string& sid) { return sid == "k7q2wxmd" ? std::string("Profile-work") : std::string(); };
  EXPECT_EQ(DeliveryProfileDir(t, dirs, "Default"), "Default");
  t.sender_profile = "k7q2wxmd";
  EXPECT_EQ(DeliveryProfileDir(t, dirs, "Default"), "Profile-work");
  t.sender_profile = "aaaaaaaa";  // Not on this device.
  EXPECT_EQ(DeliveryProfileDir(t, dirs, "Default"), "Default");
  t.sender_profile = "NOT-VALID";
  EXPECT_EQ(DeliveryProfileDir(t, dirs, "Default"), "Default");
}

// ------------------------------------------------------------------ tabs debounce

TEST(SyncTabsDebounce, QuietPeriodAndMaximumDelay) {
  TabsDebounce d;
  EXPECT_FALSE(d.pending());
  EXPECT_EQ(d.OnChange(0), kTabsQuietMs);
  EXPECT_TRUE(d.pending());
  EXPECT_EQ(d.OnChange(1000), -1);       // Timer already running.
  EXPECT_EQ(d.OnTimer(3000), 1000);      // Quiet until 4000.
  EXPECT_EQ(d.OnTimer(4000), 0);         // Upload now.
  EXPECT_FALSE(d.pending());
  // Changes every second never go quiet: the upload comes after at most kTabsMaxDelayMs.
  int64_t t = 100'000;
  EXPECT_EQ(d.OnChange(t), kTabsQuietMs);
  int64_t timer = t + kTabsQuietMs;
  int64_t uploaded = -1;
  for (int64_t now = t; now <= t + 60'000 && uploaded < 0; now += 1000) {
    if (now > t) d.OnChange(now);
    if (now == timer) {
      const int64_t next = d.OnTimer(now);
      if (next == 0) uploaded = now;
      else timer = now + next;
    }
  }
  EXPECT_EQ(uploaded, t + kTabsMaxDelayMs);
  // A clock that went back uploads at the next timer.
  EXPECT_EQ(d.OnChange(50'000), kTabsQuietMs);
  EXPECT_EQ(d.OnTimer(10'000), 0);
}

TEST(SyncTabsDebounce, AdapterUploadsAfterQuietAndOnStop) {
  int64_t now = 1'800'000'000'000;
  FakeClock clock(&now, 0, "devA");
  FakeSession session;
  std::deque<std::pair<int64_t, std::function<void()>>> timers;
  AdapterEnv env;
  env.post_ui = [](std::function<void()> t) { t(); };
  env.now_ms = [&] { return now; };
  env.post_delayed = [&](int64_t delay, std::function<void()> t) { timers.emplace_back(now + delay, std::move(t)); };
  auto run_due = [&] {
    for (bool ran = true; ran;) {
      ran = false;
      for (auto it = timers.begin(); it != timers.end(); ++it) {
        if (it->first <= now) {
          auto task = std::move(it->second);
          timers.erase(it);
          task();
          ran = true;
          break;
        }
      }
    }
  };
  std::unique_ptr<db::Database> meta_db = OpenMigrated(SyncMetaStore::Migrations());
  auto meta = std::make_shared<SyncMetaStore>([&](std::function<void(db::Database*)> t) { t(meta_db.get()); }, env.post_ui);
  std::unique_ptr<CollectionAdapter> tabs = CreateTabsAdapter([&] { return &session; }, meta, [] { return "A"; }, "", env);
  std::vector<OutgoingRecord> out;
  session::SavedWindow win;
  win.tabs.push_back({});
  win.tabs[0].url = "https://a.test/";
  win.tabs[0].title = "A";
  session.data.windows = {win};
  tabs->Start(&clock, [&](OutgoingRecord r) { out.push_back(std::move(r)); });
  ASSERT_EQ(out.size(), 1u);  // The first record at start.

  // A burst of changes: nothing until it has been quiet for kTabsQuietMs, then one record.
  for (int i = 0; i < 5; ++i) {
    session.data.windows[0].tabs[0].title = "A" + std::to_string(i);
    session.Changed();
    now += 500;
    run_due();
  }
  EXPECT_EQ(out.size(), 1u);
  now += kTabsQuietMs;
  run_due();
  ASSERT_EQ(out.size(), 2u);
  EXPECT_EQ(Decode(out[1]).tabs->windows[0].tabs[0].title, "A4");
  // A change that leaves the record as it was (no new title) sends nothing.
  session.Changed();
  now += kTabsQuietMs;
  run_due();
  EXPECT_EQ(out.size(), 2u);
  // A change still waiting when the adapter stops (window closed, quit) is handed over at once.
  session::SavedTab extra;
  extra.url = "https://b.test/";
  session.data.windows[0].tabs.push_back(extra);
  session.Changed();
  EXPECT_EQ(out.size(), 2u);
  tabs->Stop();
  ASSERT_EQ(out.size(), 3u);
  EXPECT_EQ(Decode(out[2]).tabs->windows[0].tabs.size(), 2u);
  now += kTabsQuietMs;
  run_due();  // The cancelled timer does nothing.
  EXPECT_EQ(out.size(), 3u);
}

}  // namespace
}  // namespace veyra::sync::sim
