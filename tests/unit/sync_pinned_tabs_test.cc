// Covers: SYNC-020 (pinned tabs on every device): the "pinnedtabs" collection, which runs the mirrored groups model
// (shared_groups_sync.h) with MirrorModelOptions::pinned over one fixed group. A fake window of pinned and unpinned
// tabs per device, synced through the in-memory server of tests/unit/sync_sim_harness.h: pin, unpin, close,
// reorder, navigate, focus rules, the first sync of two devices that pinned the same pages, restarts, the sync
// switch off, pages that never sync, and the mirror ID helpers.

#include <algorithm>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "app/features/sync/collections/core/merge.h"
#include "app/features/sync/collections/core/pinned_tabs_sync.h"
#include "app/features/sync/collections/core/shared_groups_sync.h"
#include "app/features/sync/collections/core/sync_meta_store.h"
#include "app/features/sync/collections/core/sync_util.h"
#include "tests/gtest/include/gtest/gtest.h"
#include "tests/unit/sync_sim_harness.h"

namespace veyra::sync {
namespace {

constexpr char kColl[] = "pinnedtabs_k7q29xmd";

// ------------------------------------------------------------------ fake window (pinned tabs first)

struct PTab {
  int id = 0;
  std::string mirror;  // the model's tab ID (the glue stores "p" + it)
  std::string url;
  std::string title;
  bool pinned = false;
  bool sleeping = false;
};

class FakePinned : public SharedGroupsLocal {
 public:
  std::vector<PTab> tabs;
  int active = 0;
  bool window = true;
  int next_id = 1;
  int remote_closes = 0;
  int unpinned_by_sync = 0;

  LocalMirrorState Snapshot() override {
    LocalMirrorState s;
    s.has_window = window;
    LocalMirrorGroup g{1, 1, kPinnedTabsGroupId, "", "", {}};
    for (const PTab& t : tabs) {
      LocalMirrorTab lt{t.id, t.mirror, t.url, t.title, "", t.id == active, t.sleeping};
      if (t.pinned) {
        g.tabs.push_back(std::move(lt));
      } else if (!t.mirror.empty()) {
        s.strays.push_back(std::move(lt));
      }
    }
    if (window) s.groups.push_back(std::move(g));
    return s;
  }
  int CreateGroup(const std::string&, const std::string&, const std::string&,
                  const std::vector<NewMirrorTab>& list) override {
    if (!window) return 0;
    for (const NewMirrorTab& t : list) Insert(1 << 20, PTab{next_id++, t.mirror_id, t.url, t.title, true, true});
    return 1;
  }
  int AddTab(int, int index, const NewMirrorTab& tab) override {
    const int id = next_id++;
    Insert(index, PTab{id, tab.mirror_id, tab.url, tab.title, true, true});
    return id;
  }
  void CloseTab(int tab_id) override {
    EXPECT_NE(tab_id, active) << "the active tab is never closed by a remote change";
    Take(tab_id);
    ++remote_closes;
  }
  bool MoveTab(int tab_id, int, int index) override {
    std::optional<PTab> t = Take(tab_id);
    if (!t) return false;
    Insert(index, std::move(*t));
    return true;
  }
  bool Navigate(int tab_id, const NewMirrorTab& tab) override {
    if (tab_id == active) return false;
    PTab* t = Tab(tab_id);
    if (!t) return false;
    t->url = tab.url;
    t->title = tab.title;
    t->sleeping = true;
    return true;
  }
  void UpdateGroup(int, const std::string&, const std::string&) override {}
  void SetGroupMirrorId(int, const std::string& mirror_id) override {
    if (!mirror_id.empty()) return;
    for (PTab& t : tabs) t.mirror.clear();
  }
  void SetTabMirrorId(int tab_id, const std::string& mirror_id) override {
    if (PTab* t = Tab(tab_id)) t->mirror = mirror_id;
  }
  void EjectTabs(const std::vector<int>& ids, bool) override {
    for (int id : ids) {
      std::optional<PTab> t = Take(id);
      if (!t) continue;
      t->mirror.clear();
      t->pinned = false;
      tabs.insert(tabs.begin() + static_cast<std::ptrdiff_t>(PinnedCount()), std::move(*t));
      ++unpinned_by_sync;
    }
  }

  size_t PinnedCount() const {
    return static_cast<size_t>(std::count_if(tabs.begin(), tabs.end(), [](const PTab& t) { return t.pinned; }));
  }
  PTab* Tab(int id) {
    for (PTab& t : tabs) {
      if (t.id == id) return &t;
    }
    return nullptr;
  }
  PTab* ByUrl(const std::string& url) {
    for (PTab& t : tabs) {
      if (t.url == url) return &t;
    }
    return nullptr;
  }
  std::optional<PTab> Take(int id) {
    for (auto it = tabs.begin(); it != tabs.end(); ++it) {
      if (it->id == id) {
        PTab t = std::move(*it);
        tabs.erase(it);
        return t;
      }
    }
    return std::nullopt;
  }
  // At |index| among the pinned tabs (clamped).
  void Insert(int index, PTab t) {
    t.pinned = true;
    const auto at = std::clamp<std::ptrdiff_t>(index, 0, static_cast<std::ptrdiff_t>(PinnedCount()));
    tabs.insert(tabs.begin() + at, std::move(t));
  }
};

// ------------------------------------------------------------------ device: model + fake window + mini engine

class PinDevice {
 public:
  PinDevice(int index, sim::FakeServer* server, const int64_t* now, bool start)
      : server_(server), clock_(now, 0, "dev" + std::to_string(index)) {
    db_ = sim::OpenMigrated(SyncMetaStore::Migrations());
    Build();
    if (start) Start();
  }
  ~PinDevice() {
    adapter_.reset();
    model_.reset();
  }

  void Build() {
    AdapterEnv env;
    env.post_ui = [this](std::function<void()> t) { queue_.push_back(std::move(t)); };
    env.now_ms = [this] { return clock_.wall(); };
    env.post_delayed = [this](int64_t ms, std::function<void()> t) { delayed_.push_back({clock_.wall() + ms, std::move(t)}); };
    store_ = std::make_shared<SyncMetaStore>([this](std::function<void(db::Database*)> t) { t(db_.get()); },
                                             env.post_ui);
    model_ = std::make_unique<SharedGroupsModel>(store_, env, PinnedTabsModelOptions());
    model_->set_close_delay_ms(0);
    model_->SetLocal(&local);
    model_->SetLocalReady(true);
    adapter_ = CreatePinnedTabsAdapter([this] { return model_.get(); }, [this] { return sync_id; });
    Pump();
  }
  void Restart() {
    const bool was_started = started_;
    adapter_.reset();
    model_.reset();
    started_ = false;
    Build();
    if (was_started) Start();
  }
  void Start() {
    adapter_->Start(&clock_, [this](OutgoingRecord r) { outbox_[r.natural_id] = std::move(r); });
    started_ = true;
    Pump();
  }
  void Stop() {
    adapter_->Stop();
    started_ = false;
  }

  void Pump() {
    for (auto it = delayed_.begin(); it != delayed_.end();) {
      if (it->first > clock_.wall()) {
        ++it;
        continue;
      }
      queue_.push_back(std::move(it->second));
      it = delayed_.erase(it);
    }
    for (int guard = 0; guard < 100000 && !queue_.empty(); ++guard) {
      auto t = std::move(queue_.front());
      queue_.pop_front();
      t();
    }
  }

  void Download() {
    Pump();
    if (!started_) return;
    bool more = true;
    bool failed = false;
    while (more) {
      uint64_t next = 0;
      std::vector<sim::FakeServer::Change> changes = server_->Changes(kColl, last_seq_, 5, &next, &more);
      if (changes.empty()) {
        last_seq_ = next;
        break;
      }
      std::vector<IncomingRecord> in;
      for (const auto& ch : changes) in.push_back(IncomingRecord{ch.record.payload, ch.record.deleted});
      ApplyResult result;
      bool called = false;
      adapter_->ApplyRemoteResult(in, [&](ApplyResult r) {
        result = std::move(r);
        called = true;
      });
      Pump();
      if (!called || !result.applied) {
        failed = true;
        break;
      }
      std::set<std::string> returned;
      for (const auto& ch : changes) versions_[ch.id] = ch.record.version;
      for (OutgoingRecord& r : result.upload) {
        returned.insert(r.natural_id);
        outbox_[r.natural_id] = std::move(r);
      }
      for (const auto& ch : changes) {
        auto pending = outbox_.find(ch.id);
        if (pending == outbox_.end() || returned.count(ch.id)) continue;
        OutgoingRecord rebased = adapter_->MergeConflict(pending->second, IncomingRecord{ch.record.payload, ch.record.deleted});
        if (sim::Device::SameRecord(rebased.plain_record, ch.record.payload)) {
          outbox_.erase(pending);
        } else {
          pending->second = std::move(rebased);
        }
      }
      last_seq_ = next;
    }
    if (!collected_ && !failed) {
      collected_ = true;
      adapter_->CollectAll([&](std::vector<OutgoingRecord> out) {
        for (OutgoingRecord& r : out) {
          const auto& recs = server_->Records(kColl);
          auto sr = recs.find(r.natural_id);
          if (sr != recs.end() && sim::Device::SameRecord(r.plain_record, sr->second.payload)) continue;
          outbox_[r.natural_id] = std::move(r);
        }
      });
      Pump();
    }
  }

  void Upload() {
    Pump();
    if (!started_) return;
    std::vector<std::string> ids;
    for (const auto& [id, r] : outbox_) ids.push_back(id);
    for (const std::string& id : ids) {
      OutgoingRecord& r = outbox_[id];
      sim::FakeServer::Record current;
      const uint64_t expected = versions_.count(id) ? versions_[id] : 0;
      if (server_->Put(kColl, id, expected, r.plain_record, r.deleted, &current)) {
        versions_[id] = current.version;
        outbox_.erase(id);
      } else {
        r = adapter_->MergeConflict(r, IncomingRecord{current.payload, current.deleted});
        versions_[id] = current.version;
      }
    }
  }

  void Sync() {
    Download();
    Upload();
  }
  bool Idle() const { return outbox_.empty() && queue_.empty(); }
  bool CaughtUp() const { return !started_ || server_->Head(kColl) == last_seq_; }

  // ---- user actions
  int Pin(const std::string& url) {
    const int id = local.next_id++;
    local.Insert(1 << 20, PTab{id, "", url, "T " + url, true, false});
    Changed();
    return id;
  }
  int OpenUnpinned(const std::string& url) {
    const int id = local.next_id++;
    local.tabs.push_back(PTab{id, "", url, "T " + url, false, false});
    Changed();
    return id;
  }
  void Unpin(int id) {
    std::optional<PTab> t = local.Take(id);
    if (!t) return;
    t->pinned = false;
    local.tabs.insert(local.tabs.begin() + static_cast<std::ptrdiff_t>(local.PinnedCount()), std::move(*t));
    Changed();
  }
  void Close(int id) {
    PTab* t = local.Tab(id);
    if (!t) return;
    const std::string mirror = t->mirror;
    local.Take(id);
    if (!mirror.empty()) model_->TabsClosedByUser({mirror});
    Changed();
  }
  void Move(int id, int index) {
    std::optional<PTab> t = local.Take(id);
    if (!t) return;
    local.Insert(index, std::move(*t));
    Changed();
  }
  void Navigate(int id, const std::string& url) {
    PTab* t = local.Tab(id);
    if (!t) return;
    t->url = url;
    t->title = "T " + url;
    t->sleeping = false;
    Changed();
  }
  void Activate(int id) {
    local.active = id;
    if (PTab* t = local.Tab(id)) t->sleeping = false;
    Changed();
  }
  void Changed() {
    model_->LocalChanged();
    Pump();
  }

  // The pinned tabs that sync, in order: "id:url,".
  std::string LocalText() const {
    std::string out;
    for (const PTab& t : local.tabs) {
      if (t.pinned && !t.mirror.empty()) out += t.mirror + ":" + t.url + ",";
    }
    return out;
  }
  std::string ViewText() const {
    std::string out;
    for (const MirroredGroupView& g : model_->View().groups) {
      if (g.id != kPinnedTabsGroupId) continue;
      for (const MirroredTabView& t : g.tabs) out += t.id + ":" + t.url + ",";
    }
    return out;
  }
  // The pinned URLs in order (synced or not).
  std::vector<std::string> PinnedUrls() const {
    std::vector<std::string> out;
    for (const PTab& t : local.tabs) {
      if (t.pinned) out.push_back(t.url);
    }
    return out;
  }
  size_t outbox_size() const { return outbox_.size(); }
  SharedGroupsModel& model() { return *model_; }

  FakePinned local;
  std::string sync_id = "k7q29xmd";

 private:
  sim::FakeServer* server_;
  sim::FakeClock clock_;
  std::unique_ptr<db::Database> db_;
  std::shared_ptr<SyncMetaStore> store_;
  std::unique_ptr<SharedGroupsModel> model_;
  std::unique_ptr<CollectionAdapter> adapter_;
  std::deque<std::function<void()>> queue_;
  std::vector<std::pair<int64_t, std::function<void()>>> delayed_;
  bool started_ = false;
  uint64_t last_seq_ = 0;
  bool collected_ = false;
  std::map<std::string, uint64_t> versions_;
  std::map<std::string, OutgoingRecord> outbox_;
};

class PinWorld {
 public:
  explicit PinWorld(int n, bool start = true) {
    SeedIdsForTesting(4242);
    server.set_clock(&now);
    for (int i = 0; i < n; ++i) devices.push_back(std::make_unique<PinDevice>(i, &server, &now, start));
  }
  PinDevice& operator[](int i) { return *devices[static_cast<size_t>(i)]; }
  bool Settle(int rounds = 40) {
    for (int r = 0; r < rounds; ++r) {
      for (auto& d : devices) d->Sync();
      bool quiet = true;
      for (auto& d : devices) quiet = quiet && d->Idle() && d->CaughtUp();
      if (quiet) return true;
    }
    return false;
  }
  void ExpectConverged() {
    const std::string view = devices[0]->ViewText();
    for (auto& d : devices) {
      EXPECT_EQ(d->ViewText(), view);
      EXPECT_EQ(d->LocalText(), view);
    }
  }
  void Tick(int64_t ms) { now += ms; }

  int64_t now = 1'800'000'000'000;
  sim::FakeServer server;
  std::vector<std::unique_ptr<PinDevice>> devices;
};

using Urls = std::vector<std::string>;

// ------------------------------------------------------------------ helpers

TEST(SyncPinnedTabs, MirrorIdHelpers) {
  const std::string id(32, 'a');
  EXPECT_EQ(PinnedMirrorId(id), "p" + id);
  EXPECT_EQ(PinnedMirrorId(""), "");
  EXPECT_TRUE(IsPinnedMirrorId("p" + id));
  EXPECT_FALSE(IsPinnedMirrorId(id));  // a mirrored group tab
  EXPECT_FALSE(IsPinnedMirrorId("p"));
  EXPECT_FALSE(IsPinnedMirrorId(""));
  EXPECT_EQ(PinnedTabId("p" + id), id);
  EXPECT_EQ(PinnedTabId(id), "");
  EXPECT_TRUE(IsHexId(kPinnedTabsGroupId));
  const MirrorModelOptions options = PinnedTabsModelOptions();
  EXPECT_TRUE(options.pinned);
  EXPECT_EQ(options.ns, "pt");
  EXPECT_EQ(CreatePinnedTabsAdapter(nullptr, nullptr)->type(), "pinnedtabs");
}

// Two tabs of the same page: an old (navigated) one of dev0 and a fresh one of dev1 an hour later. The pinned rules
// keep one; the mirrored group rules keep both (they were not opened within kMirrorDuplicateWindowMs).
TEST(SyncPinnedTabs, DuplicateRuleHasNoTimeLimit) {
  auto tab = [](const std::string& id, const std::string& url, uint64_t created_hlc, uint64_t url_hlc,
                const std::string& dev) {
    pb::PlainRecord r;
    r.schema = 1;
    r.hlc = url_hlc;
    r.device_id = dev;
    pb::SharedGroupItem& item = r.shared_group.emplace();
    item.tab_id = id;
    item.url = Lww(url, url_hlc, dev);
    pb::Placement p;
    p.parent_guid = kPinnedTabsGroupId;
    p.position = "m";
    p.hlc = url_hlc;
    p.device_id = dev;
    item.placement = p;
    item.created_ms = HlcPhysicalMs(created_hlc);
    return r;
  };
  const uint64_t t0 = HlcFromMs(1'800'000'000'000);
  const uint64_t t1 = HlcFromMs(1'800'000'060'000);
  const uint64_t t2 = HlcFromMs(1'800'003'600'000);
  std::map<std::string, pb::PlainRecord> records;
  pb::PlainRecord group;
  group.schema = 1;
  group.hlc = t0;
  group.device_id = "dev0";
  group.shared_group.emplace().group_id = kPinnedTabsGroupId;
  records[MirrorGroupNaturalId(kPinnedTabsGroupId)] = group;
  const std::string a(32, '1'), b(32, '2');
  records[MirrorTabNaturalId(a)] = tab(a, "https://mail.example/", t0, t1, "dev0");  // navigated since
  records[MirrorTabNaturalId(b)] = tab(b, "https://mail.example/#inbox", t2, t2, "dev1");  // fresh, same page
  const SharedGroupsView pinned = DeriveSharedGroupsView(records, true);
  ASSERT_EQ(pinned.groups.size(), 1u);
  EXPECT_EQ(pinned.groups[0].tabs.size(), 1u);
  EXPECT_EQ(pinned.duplicate_of.at(b), a);
  const SharedGroupsView groups = DeriveSharedGroupsView(records, false);
  EXPECT_EQ(groups.groups[0].tabs.size(), 2u);
  EXPECT_TRUE(groups.duplicate_of.empty());
}

// ------------------------------------------------------------------ scenarios

TEST(SyncPinnedTabs, PinAppearsAsSleepingPinnedTabWithoutFocus) {
  PinWorld w(2);
  const int other = w[1].OpenUnpinned("https://news.example/");
  w[1].Activate(other);
  w[0].Pin("https://mail.example/");
  ASSERT_TRUE(w.Settle());
  w.ExpectConverged();
  EXPECT_EQ(w[1].PinnedUrls(), (Urls{"https://mail.example/"}));
  const PTab* t = w[1].local.ByUrl("https://mail.example/");
  ASSERT_NE(t, nullptr);
  EXPECT_TRUE(t->sleeping);
  EXPECT_EQ(w[1].local.active, other);
}

TEST(SyncPinnedTabs, UnpinUnpinsElsewhereAndKeepsTheTab) {
  PinWorld w(2);
  const int a = w[0].Pin("https://mail.example/");
  w[0].Pin("https://cal.example/");
  ASSERT_TRUE(w.Settle());
  w[0].Unpin(a);
  ASSERT_TRUE(w.Settle());
  w.ExpectConverged();
  EXPECT_EQ(w[0].PinnedUrls(), (Urls{"https://cal.example/"}));
  EXPECT_EQ(w[1].PinnedUrls(), (Urls{"https://cal.example/"}));
  const PTab* kept = w[1].local.ByUrl("https://mail.example/");
  ASSERT_NE(kept, nullptr) << "unpinned, not closed";
  EXPECT_FALSE(kept->pinned);
  EXPECT_TRUE(kept->mirror.empty());
  EXPECT_EQ(w[1].local.remote_closes, 0);
  // The unpinned tab is a normal tab on both devices now: pinning it again is a new pinned tab everywhere.
  w[1].Unpin(w[1].local.ByUrl("https://cal.example/")->id);
  ASSERT_TRUE(w.Settle());
  EXPECT_TRUE(w[0].PinnedUrls().empty());
  EXPECT_TRUE(w[1].PinnedUrls().empty());
}

TEST(SyncPinnedTabs, CloseClosesElsewhere) {
  PinWorld w(3);
  const int a = w[0].Pin("https://mail.example/");
  w[0].Pin("https://cal.example/");
  ASSERT_TRUE(w.Settle());
  w[0].Close(a);
  ASSERT_TRUE(w.Settle());
  w.ExpectConverged();
  for (int i = 0; i < 3; ++i) {
    EXPECT_EQ(w[i].PinnedUrls(), (Urls{"https://cal.example/"}));
    EXPECT_EQ(w[i].local.ByUrl("https://mail.example/"), nullptr);
  }
  // Every pinned tab closed: the group stays (it is never deleted) and a new pin still syncs.
  w[1].Close(w[1].local.ByUrl("https://cal.example/")->id);
  ASSERT_TRUE(w.Settle());
  for (int i = 0; i < 3; ++i) EXPECT_TRUE(w[i].PinnedUrls().empty());
  const auto& recs = w.server.Records(kColl);
  auto g = recs.find(MirrorGroupNaturalId(kPinnedTabsGroupId));
  ASSERT_NE(g, recs.end());
  EXPECT_FALSE(g->second.deleted);
  w[2].Pin("https://docs.example/");
  ASSERT_TRUE(w.Settle());
  w.ExpectConverged();
  EXPECT_EQ(w[0].PinnedUrls(), (Urls{"https://docs.example/"}));
}

TEST(SyncPinnedTabs, ReorderFollows) {
  PinWorld w(2);
  w[0].Pin("https://a.example/");
  w[0].Pin("https://b.example/");
  const int c = w[0].Pin("https://c.example/");
  ASSERT_TRUE(w.Settle());
  EXPECT_EQ(w[1].PinnedUrls(), (Urls{"https://a.example/", "https://b.example/", "https://c.example/"}));
  w[0].Move(c, 0);
  ASSERT_TRUE(w.Settle());
  w.ExpectConverged();
  EXPECT_EQ(w[1].PinnedUrls(), (Urls{"https://c.example/", "https://a.example/", "https://b.example/"}));
  // And back from the other device.
  w[1].Move(w[1].local.ByUrl("https://a.example/")->id, 2);
  ASSERT_TRUE(w.Settle());
  w.ExpectConverged();
  EXPECT_EQ(w[0].PinnedUrls(), (Urls{"https://c.example/", "https://b.example/", "https://a.example/"}));
}

TEST(SyncPinnedTabs, NavigationFollowsAndWaitsForTheActiveTab) {
  PinWorld w(2);
  const int a = w[0].Pin("https://mail.example/");
  ASSERT_TRUE(w.Settle());
  w[0].Navigate(a, "https://mail.example/inbox/7");
  ASSERT_TRUE(w.Settle());
  w.ExpectConverged();
  EXPECT_EQ(w[1].PinnedUrls(), (Urls{"https://mail.example/inbox/7"}));
  // The user is on the tab on dev1: the new URL waits until they leave it.
  const int b = w[1].local.ByUrl("https://mail.example/inbox/7")->id;
  w[1].Activate(b);
  w[0].Navigate(a, "https://mail.example/inbox/8");
  ASSERT_TRUE(w.Settle());
  EXPECT_EQ(w[1].PinnedUrls(), (Urls{"https://mail.example/inbox/7"}));
  const int other = w[1].OpenUnpinned("https://news.example/");
  w[1].Activate(other);
  ASSERT_TRUE(w.Settle());
  EXPECT_EQ(w[1].PinnedUrls(), (Urls{"https://mail.example/inbox/8"}));
  w.ExpectConverged();
}

TEST(SyncPinnedTabs, RemoteCloseOfTheActiveTabUnpinsIt) {
  PinWorld w(2);
  const int a = w[0].Pin("https://mail.example/");
  ASSERT_TRUE(w.Settle());
  const int b = w[1].local.ByUrl("https://mail.example/")->id;
  w[1].Activate(b);
  w[0].Close(a);
  ASSERT_TRUE(w.Settle());
  const PTab* t = w[1].local.Tab(b);
  ASSERT_NE(t, nullptr) << "the tab the user is on stays";
  EXPECT_FALSE(t->pinned);
  EXPECT_TRUE(w[1].PinnedUrls().empty());
}

TEST(SyncPinnedTabs, FirstSyncMergesTheSamePagesWithoutDuplicates) {
  PinWorld w(2, /*start=*/false);
  // Both devices had pinned tabs before sync was on: nothing is written yet.
  w[0].Pin("https://mail.example/");
  w[0].Pin("https://cal.example/");
  w[1].Pin("https://mail.example/");
  w[1].Pin("https://music.example/");
  EXPECT_EQ(w[0].outbox_size(), 0u);
  EXPECT_TRUE(w[0].model().records().empty());
  w[0].Start();
  ASSERT_TRUE(w.Settle());
  w.Tick(3'600'000);  // dev1 joins an hour later
  w[1].Start();
  ASSERT_TRUE(w.Settle());
  ASSERT_TRUE(w.Settle());
  w.ExpectConverged();
  for (int i = 0; i < 2; ++i) {
    Urls urls = w[i].PinnedUrls();
    std::sort(urls.begin(), urls.end());
    EXPECT_EQ(urls, (Urls{"https://cal.example/", "https://mail.example/", "https://music.example/"})) << "device " << i;
  }
}

TEST(SyncPinnedTabs, RestartDoesNotDuplicate) {
  PinWorld w(2);
  w[0].Pin("https://mail.example/");
  w[1].Pin("https://cal.example/");
  ASSERT_TRUE(w.Settle());
  const std::string before = w[0].ViewText();
  // Session restore brings the same tabs back with their IDs; the model starts again on the same store.
  w[0].Restart();
  w[1].Restart();
  ASSERT_TRUE(w.Settle());
  w.ExpectConverged();
  EXPECT_EQ(w[0].ViewText(), before);
  EXPECT_EQ(w[0].PinnedUrls().size(), 2u);
  EXPECT_EQ(w[1].PinnedUrls().size(), 2u);
}

TEST(SyncPinnedTabs, SwitchOffStopsIt) {
  PinWorld w(2);
  w[0].Pin("https://mail.example/");
  ASSERT_TRUE(w.Settle());
  w[1].Stop();  // "Pinned tabs" off on dev1
  w[0].Pin("https://cal.example/");
  w[1].Pin("https://local.example/");
  ASSERT_TRUE(w.Settle());
  EXPECT_EQ(w[1].PinnedUrls(), (Urls{"https://mail.example/", "https://local.example/"}));
  EXPECT_EQ(w[0].PinnedUrls(), (Urls{"https://mail.example/", "https://cal.example/"}));
  EXPECT_EQ(w[1].outbox_size(), 0u) << "nothing is written while the type is off";
  // On again: both sides merge.
  w[1].Start();
  ASSERT_TRUE(w.Settle());
  w.ExpectConverged();
  EXPECT_EQ(w[0].PinnedUrls().size(), 3u);
  EXPECT_EQ(w[1].PinnedUrls().size(), 3u);
}

TEST(SyncPinnedTabs, InternalAndFilePagesStayLocal) {
  PinWorld w(2);
  w[0].Pin("veyra://newtab/");
  w[0].Pin("veyra://kanban/?id=12");
  w[0].Pin("file:///C:/notes.txt");
  w[0].Pin("https://mail.example/");
  ASSERT_TRUE(w.Settle());
  w.ExpectConverged();
  EXPECT_EQ(w[1].PinnedUrls(), (Urls{"https://mail.example/"}));
  EXPECT_EQ(w[0].PinnedUrls().size(), 4u);
}

TEST(SyncPinnedTabs, AnotherAccountStartsOver) {
  PinWorld w(1);
  w[0].Pin("https://mail.example/");
  ASSERT_TRUE(w.Settle());
  EXPECT_FALSE(w[0].LocalText().empty());
  w[0].Stop();
  w[0].sync_id = "otheracc";
  w[0].Start();
  // The tab stays pinned; it gets a new ID in the new account (nothing of the old account carries over).
  EXPECT_EQ(w[0].PinnedUrls(), (Urls{"https://mail.example/"}));
}

}  // namespace
}  // namespace veyra::sync
