// Covers: mirrored tab groups (SYNC_PROTOCOL 13.1 "Mirrored tab groups"; SYNC-041 convergence, SYNC-049
// deterministic simulation): the SharedGroupItem codec, the merge rules, the view (order, caps, concurrent
// duplicates) and the model with a fake tab strip per device, synced through the in-memory server of
// tests/unit/sync_sim_harness.h: scenarios (mirror, open, close, move, navigate, rename, stop mirroring, focus
// rules, windows closing, offline devices, another account) and random interleavings on 3 devices.

#include <algorithm>
#include <cstdlib>
#include <deque>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "app/features/sync/collections/core/merge.h"
#include "app/features/sync/collections/core/shared_groups_sync.h"
#include "app/features/sync/collections/core/sync_meta_store.h"
#include "app/features/sync/collections/core/sync_util.h"
#include "tests/gtest/include/gtest/gtest.h"
#include "tests/unit/sync_sim_harness.h"

namespace veyra::sync {
namespace {

constexpr char kColl[] = "sharedgroups_k7q29xmd";

// ------------------------------------------------------------------ fake tab strip (one window)

struct FTab {
  int id = 0;
  std::string mirror;
  std::string url;
  std::string title;
  std::string favicon;
  bool sleeping = false;
};

struct FGroup {
  int id = 0;
  std::string mirror;
  std::string title;
  std::string color = "blue";
  std::vector<FTab> tabs;
};

class FakeLocal : public SharedGroupsLocal {
 public:
  std::vector<FGroup> groups;  // every group of the window (mirrored or not)
  std::vector<FTab> loose;     // tabs outside groups
  int active = 0;              // the active tab (0: none of these)
  bool window = true;
  int ejected_full = 0;
  int next_id = 1;

  LocalMirrorState Snapshot() override {
    LocalMirrorState s;
    s.has_window = window;
    for (const FGroup& g : groups) {
      if (g.mirror.empty()) {
        for (const FTab& t : g.tabs) {
          if (!t.mirror.empty()) s.strays.push_back(ToLocal(t));
        }
        continue;
      }
      LocalMirrorGroup lg{g.id, 1, g.mirror, g.title, g.color, {}};
      for (const FTab& t : g.tabs) lg.tabs.push_back(ToLocal(t));
      s.groups.push_back(std::move(lg));
    }
    for (const FTab& t : loose) {
      if (!t.mirror.empty()) s.strays.push_back(ToLocal(t));
    }
    return s;
  }
  int CreateGroup(const std::string& mirror_id, const std::string& title, const std::string& color,
                  const std::vector<NewMirrorTab>& tabs) override {
    if (!window) return 0;
    FGroup g;
    g.id = next_id++;
    g.mirror = mirror_id;
    g.title = title;
    g.color = color;
    for (const NewMirrorTab& t : tabs) g.tabs.push_back(FTab{next_id++, t.mirror_id, t.url, t.title, t.favicon, true});
    groups.push_back(std::move(g));
    ++created_groups;
    return groups.back().id;
  }
  int AddTab(int group_id, int index, const NewMirrorTab& tab) override {
    FGroup* g = Group(group_id);
    if (!g) return 0;
    const int id = next_id++;
    Insert(g, index, FTab{id, tab.mirror_id, tab.url, tab.title, tab.favicon, true});
    return id;
  }
  void CloseTab(int tab_id) override {
    EXPECT_NE(tab_id, active) << "the active tab is never closed by a remote change";
    Take(tab_id);
    ++remote_closes;
  }
  bool MoveTab(int tab_id, int group_id, int index) override {
    if (!Group(group_id)) return false;
    std::optional<FTab> t = Take(tab_id, false);
    if (!t) return false;
    Insert(Group(group_id), index, std::move(*t));
    Prune();
    return true;
  }
  bool Navigate(int tab_id, const NewMirrorTab& tab) override {
    if (tab_id == active) return false;  // the user is on it: later
    FTab* t = Tab(tab_id);
    if (!t) return false;
    t->url = tab.url;
    t->title = tab.title;
    t->favicon = tab.favicon;
    t->sleeping = true;  // retargeted placeholder
    return true;
  }
  void UpdateGroup(int group_id, const std::string& title, const std::string& color) override {
    if (FGroup* g = Group(group_id)) {
      g->title = title;
      g->color = color;
    }
  }
  void SetGroupMirrorId(int group_id, const std::string& mirror_id) override {
    FGroup* g = Group(group_id);
    if (!g) return;
    g->mirror = mirror_id;
    if (mirror_id.empty()) {
      for (FTab& t : g->tabs) t.mirror.clear();
    }
  }
  void SetTabMirrorId(int tab_id, const std::string& mirror_id) override {
    if (FTab* t = Tab(tab_id)) t->mirror = mirror_id;
  }
  void EjectTabs(const std::vector<int>& tab_ids, bool group_full) override {
    for (int id : tab_ids) {
      std::optional<FTab> t = Take(id);
      if (!t) continue;
      t->mirror.clear();
      loose.push_back(std::move(*t));
    }
    if (group_full) ++ejected_full;
  }

  FGroup* Group(int id) {
    for (FGroup& g : groups) {
      if (g.id == id) return &g;
    }
    return nullptr;
  }
  FGroup* GroupByMirror(const std::string& mirror) {
    for (FGroup& g : groups) {
      if (!mirror.empty() && g.mirror == mirror) return &g;
    }
    return nullptr;
  }
  FTab* Tab(int id) {
    for (FGroup& g : groups) {
      for (FTab& t : g.tabs) {
        if (t.id == id) return &t;
      }
    }
    for (FTab& t : loose) {
      if (t.id == id) return &t;
    }
    return nullptr;
  }
  // |prune| false: an emptied group stays until Prune() (a move within it).
  std::optional<FTab> Take(int id, bool prune = true) {
    for (FGroup& g : groups) {
      for (auto it = g.tabs.begin(); it != g.tabs.end(); ++it) {
        if (it->id == id) {
          FTab t = std::move(*it);
          g.tabs.erase(it);
          if (prune) Prune();
          return t;
        }
      }
    }
    for (auto it = loose.begin(); it != loose.end(); ++it) {
      if (it->id == id) {
        FTab t = std::move(*it);
        loose.erase(it);
        return t;
      }
    }
    return std::nullopt;
  }
  static void Insert(FGroup* g, int index, FTab t) {
    const auto at = std::clamp<std::ptrdiff_t>(index, 0, static_cast<std::ptrdiff_t>(g->tabs.size()));
    g->tabs.insert(g->tabs.begin() + at, std::move(t));
  }
  // A group exists only while it has tabs (like TabStripModel).
  void Prune() {
    groups.erase(std::remove_if(groups.begin(), groups.end(), [](const FGroup& g) { return g.tabs.empty(); }),
                 groups.end());
  }
  LocalMirrorTab ToLocal(const FTab& t) const {
    return LocalMirrorTab{t.id, t.mirror, t.url, t.title, t.favicon, t.id == active, t.sleeping};
  }

  int created_groups = 0;
  int remote_closes = 0;
};

// ------------------------------------------------------------------ device: model + fake strip + mini engine

class SgDevice {
 public:
  SgDevice(int index, sim::FakeServer* server, const int64_t* now, int64_t skew)
      : index_(index), server_(server), clock_(now, skew, "dev" + std::to_string(index)) {
    db_ = sim::OpenMigrated(SyncMetaStore::Migrations());
    Build();
    Start();
  }
  ~SgDevice() { adapter_.reset(); model_.reset(); }

  void Build() {
    AdapterEnv env;
    env.post_ui = [this](std::function<void()> t) { queue_.push_back(std::move(t)); };
    env.now_ms = [this] { return clock_.wall(); };
    env.post_delayed = [this](int64_t ms, std::function<void()> t) { delayed_.push_back({clock_.wall() + ms, std::move(t)}); };
    store_ = std::make_shared<SyncMetaStore>([this](std::function<void(db::Database*)> t) { t(db_.get()); },
                                             env.post_ui);
    model_ = std::make_unique<SharedGroupsModel>(store_, env);
    model_->set_close_delay_ms(0);
    model_->SetLocal(&local);
    model_->SetLocalReady(true);
    adapter_ = CreateSharedGroupsAdapter([this] { return model_.get(); }, [this] { return sync_id; });
    Pump();
  }
  // The app restarts: the model and adapter are created anew on the same store (the tab strip is the restored
  // session; |local| keeps its state).
  void Restart() {
    adapter_.reset();
    model_.reset();
    Build();
    Start();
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
    // Delayed tasks that are due (the world's clock moves with Tick).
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

  void Download(size_t page = 5, int max_pages = -1) {
    Pump();
    if (!online || !started_) return;
    bool more = true;
    bool failed = false;
    for (int pages = 0; more && pages != max_pages; ++pages) {
      uint64_t next = 0;
      std::vector<sim::FakeServer::Change> changes = server_->Changes(kColl, last_seq_, page, &next, &more);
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
    if (!online || !started_) return;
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
        ++conflicts;
      }
    }
  }

  void Sync() {
    Download();
    Upload();
  }
  bool Idle() const { return outbox_.empty() && queue_.empty(); }
  bool CaughtUp() const { return server_->Head(kColl) == last_seq_; }

  // ---- user actions on the tab strip (each tells the model, like the glue's debounced LocalChanged)
  int NewGroup(const std::vector<std::string>& urls, const std::string& title = "Trip") {
    FGroup g;
    g.id = local.next_id++;
    g.title = title;
    for (const std::string& u : urls) g.tabs.push_back(FTab{local.next_id++, "", u, "T " + u, "", false});
    local.groups.push_back(g);
    Changed();
    return g.id;
  }
  SharedGroupsModel::MirrorResult Mirror(int group_id) {
    auto r = model_->MirrorGroup(group_id);
    Pump();
    return r;
  }
  int OpenTab(int group_id, int index, const std::string& url) {
    FGroup* g = local.Group(group_id);
    if (!g) return 0;
    const int id = local.next_id++;
    FakeLocal::Insert(g, index, FTab{id, "", url, "T " + url, "", false});
    Changed();
    return id;
  }
  void CloseTab(int tab_id) {
    FTab* t = local.Tab(tab_id);
    if (!t) return;
    const std::string mirror = t->mirror;
    local.Take(tab_id);
    if (!mirror.empty()) model_->TabsClosedByUser({mirror});
    Changed();
  }
  void MoveTab(int tab_id, int group_id, int index) {
    if (!local.Group(group_id)) return;
    std::optional<FTab> t = local.Take(tab_id, false);
    if (!t) return;
    FakeLocal::Insert(local.Group(group_id), index, std::move(*t));
    local.Prune();
    Changed();
  }
  void Navigate(int tab_id, const std::string& url) {
    FTab* t = local.Tab(tab_id);
    if (!t) return;
    t->url = url;
    t->title = "T " + url;
    t->sleeping = false;
    Changed();
  }
  void Rename(int group_id, const std::string& title) {
    if (FGroup* g = local.Group(group_id)) g->title = title;
    Changed();
  }
  void Recolor(int group_id, const std::string& color) {
    if (FGroup* g = local.Group(group_id)) g->color = color;
    Changed();
  }
  void DragOut(int tab_id) {
    std::optional<FTab> t = local.Take(tab_id);
    if (!t) return;
    local.loose.push_back(std::move(*t));
    Changed();
  }
  // The window with the groups closes (not the app): the tabs disappear without close events.
  void CloseWindow() {
    local.groups.clear();
    local.window = false;
    Changed();
  }
  void OpenWindow() {
    local.window = true;
    Changed();
  }
  void Changed() {
    model_->LocalChanged();
    Pump();
  }

  // Mirrored groups of the strip as text: "id|title|color|[tab:url,...]" sorted by mirror ID.
  std::string LocalText() {
    std::vector<std::string> lines;
    for (const FGroup& g : local.groups) {
      if (g.mirror.empty()) continue;
      std::string line = g.mirror + "|" + g.title + "|" + g.color + "|";
      for (const FTab& t : g.tabs) {
        if (!t.mirror.empty()) line += t.mirror + ":" + t.url + ",";
      }
      lines.push_back(line);
    }
    std::sort(lines.begin(), lines.end());
    std::string out;
    for (const std::string& l : lines) out += l + "\n";
    return out;
  }
  // The same for the model's view (groups with tabs only: an empty group is not in a strip).
  size_t ViewGroups() const { return model_->View().groups.size(); }
  std::string ViewText() const {
    std::vector<std::string> lines;
    for (const MirroredGroupView& g : model_->View().groups) {
      if (g.tabs.empty()) continue;
      std::string line = g.id + "|" + g.title + "|" + g.color + "|";
      for (const MirroredTabView& t : g.tabs) line += t.id + ":" + t.url + ",";
      lines.push_back(line);
    }
    std::sort(lines.begin(), lines.end());
    std::string out;
    for (const std::string& l : lines) out += l + "\n";
    return out;
  }

  FakeLocal local;
  std::string sync_id = "k7q29xmd";
  bool online = true;
  int conflicts = 0;
  SharedGroupsModel& model() { return *model_; }
  sim::FakeClock& clock() { return clock_; }
  size_t outbox_size() const { return outbox_.size(); }

 private:
  int index_;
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

class SgWorld {
 public:
  explicit SgWorld(int n, std::vector<int64_t> skews = {}) {
    SeedIdsForTesting(777);
    server.set_clock(&now);
    for (int i = 0; i < n; ++i) {
      const int64_t skew = i < static_cast<int>(skews.size()) ? skews[static_cast<size_t>(i)] : 0;
      devices.push_back(std::make_unique<SgDevice>(i, &server, &now, skew));
    }
  }
  SgDevice& operator[](int i) { return *devices[static_cast<size_t>(i)]; }
  bool Settle(int rounds = 40) {
    for (auto& d : devices) d->online = true;
    for (int r = 0; r < rounds; ++r) {
      for (auto& d : devices) d->Sync();
      bool quiet = true;
      for (auto& d : devices) quiet = quiet && d->Idle() && d->CaughtUp();
      if (quiet) return true;
    }
    return false;
  }
  // Every device shows the same mirrored groups, and the strips show exactly the view.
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
  std::vector<std::unique_ptr<SgDevice>> devices;
};

const FGroup* OnlyMirrored(SgDevice& d) {
  const FGroup* out = nullptr;
  int n = 0;
  for (const FGroup& g : d.local.groups) {
    if (!g.mirror.empty()) {
      out = &g;
      ++n;
    }
  }
  return n == 1 ? out : nullptr;
}

std::vector<std::string> Urls(const FGroup* g) {
  std::vector<std::string> out;
  if (g) {
    for (const FTab& t : g->tabs) out.push_back(t.url);
  }
  return out;
}

pb::PlainRecord Item(const std::string& tab, const std::string& url, uint64_t hlc, const std::string& dev) {
  pb::PlainRecord r;
  r.schema = 1;
  r.hlc = hlc;
  r.device_id = dev;
  pb::SharedGroupItem& item = r.shared_group.emplace();
  item.tab_id = tab;
  item.url = Lww(url, hlc, dev);
  item.title = Lww("t" + url, hlc, dev);
  pb::Placement p;
  p.parent_guid = std::string(32, 'a');
  p.position = "m";
  p.hlc = hlc;
  p.device_id = dev;
  item.placement = p;
  item.created_ms = HlcPhysicalMs(hlc);
  return r;
}

// ------------------------------------------------------------------ codec and merge

TEST(SyncSharedGroups, RecordRoundTripsAndKeepsUnknownFields) {
  pb::PlainRecord r = Item(std::string(32, 'b'), "https://a.test/", HlcFromMs(1000), "d1");
  r.shared_group->favicon = Lww("data:image/png;base64,AA==", 5, "d1");
  r.shared_group->unknown = std::string("\xa0\x06\x01", 3);  // field 100, varint 1
  const std::string bytes = pb::EncodeToString(r);
  pb::PlainRecord back;
  ASSERT_TRUE(pb::Decode(bytes, &back));
  EXPECT_EQ(back, r);
  EXPECT_EQ(pb::EncodeToString(back), bytes);
  EXPECT_EQ(MirrorNaturalId(back), "t" + std::string(32, 'b'));
  pb::PlainRecord group;
  group.shared_group.emplace().group_id = std::string(32, 'c');
  EXPECT_EQ(MirrorNaturalId(group), "g" + std::string(32, 'c'));
  group.shared_group->group_id = "not-hex";
  EXPECT_EQ(MirrorNaturalId(group), "");
}

TEST(SyncSharedGroups, MergeIsCommutativeAssociativeIdempotentAndDeletesAreFinal) {
  std::mt19937_64 rng(42);
  const std::string id(32, 'd');
  auto random_record = [&](int dev) {
    pb::PlainRecord r = Item(id, "https://x.test/" + std::to_string(rng() % 3), HlcFromMs(1000 + rng() % 5),
                             "d" + std::to_string(dev));
    if (rng() % 2) r.shared_group->title = Lww("title" + std::to_string(rng() % 3), HlcFromMs(rng() % 9), "d" + std::to_string(dev));
    if (rng() % 3 == 0) {
      r.deleted = true;
      r.shared_group->keep_open = rng() % 2;
    }
    return r;
  };
  for (int i = 0; i < 300; ++i) {
    const pb::PlainRecord a = random_record(1), b = random_record(2), c = random_record(3);
    EXPECT_EQ(MergeSharedGroupItem(a, b), MergeSharedGroupItem(b, a));
    EXPECT_EQ(MergeSharedGroupItem(MergeSharedGroupItem(a, b), c), MergeSharedGroupItem(a, MergeSharedGroupItem(b, c)));
    EXPECT_EQ(MergeSharedGroupItem(a, a), MergeSharedGroupItem(MergeSharedGroupItem(a, a), a));
    if (a.deleted || b.deleted) {
      const pb::PlainRecord m = MergeSharedGroupItem(a, b);
      EXPECT_TRUE(m.deleted);
      EXPECT_FALSE(m.shared_group->url.has_value());
      EXPECT_EQ(m.shared_group->keep_open, (a.deleted && a.shared_group->keep_open) || (b.deleted && b.shared_group->keep_open));
    }
  }
}

TEST(SyncSharedGroups, ViewOrdersTabsHidesConcurrentDuplicatesAndCaps) {
  std::map<std::string, pb::PlainRecord> recs;
  const std::string gid(32, 'a');
  pb::PlainRecord g;
  g.shared_group.emplace().group_id = gid;
  g.shared_group->title = Lww("Trip", 1, "d1");
  g.shared_group->created_ms = 1;
  recs[MirrorGroupNaturalId(gid)] = g;
  // Same URL from two devices 3 s apart, both never navigated: one tab.
  pb::PlainRecord t1 = Item(std::string(31, '1') + "1", "https://same.test/#a", HlcFromMs(10'000), "d1");
  pb::PlainRecord t2 = Item(std::string(31, '2') + "2", "https://same.test/#b", HlcFromMs(13'000), "d2");
  // Same device, same URL: the user's own duplicate stays.
  pb::PlainRecord t3 = Item(std::string(31, '3') + "3", "https://same.test/", HlcFromMs(14'000), "d1");
  t3.shared_group->placement->position = "n";
  recs[MirrorTabNaturalId(t1.shared_group->tab_id)] = t1;
  recs[MirrorTabNaturalId(t2.shared_group->tab_id)] = t2;
  recs[MirrorTabNaturalId(t3.shared_group->tab_id)] = t3;
  SharedGroupsView v = DeriveSharedGroupsView(recs);
  ASSERT_EQ(v.groups.size(), 1u);
  ASSERT_EQ(v.groups[0].tabs.size(), 2u);
  EXPECT_EQ(v.groups[0].tabs[0].id, t1.shared_group->tab_id);
  EXPECT_EQ(v.groups[0].tabs[1].id, t3.shared_group->tab_id);
  EXPECT_EQ(v.duplicate_of.at(t2.shared_group->tab_id), t1.shared_group->tab_id);
  // Navigated (its URL stamp is not its creation): not a duplicate any more.
  recs[MirrorTabNaturalId(t2.shared_group->tab_id)].shared_group->url = Lww("https://same.test/", HlcFromMs(20'000), "d2");
  v = DeriveSharedGroupsView(recs);
  EXPECT_EQ(v.groups[0].tabs.size(), 3u);
  // Caps: tabs per group.
  for (size_t i = 0; i < kMaxMirroredTabsPerGroup + 5; ++i) {
    std::string id = HexEncode(std::string(15, 'x') + static_cast<char>(i));
    pb::PlainRecord t = Item(id, "https://n.test/" + std::to_string(i), HlcFromMs(100'000 + static_cast<int64_t>(i)), "d1");
    recs[MirrorTabNaturalId(id)] = t;
  }
  v = DeriveSharedGroupsView(recs);
  EXPECT_EQ(v.groups[0].tabs.size(), kMaxMirroredTabsPerGroup);
}

// ------------------------------------------------------------------ scenarios

TEST(SyncSharedGroups, MirroredGroupAppearsEverywhereAndEditsConverge) {
  SgWorld w(3);
  SgDevice& a = w[0];
  SgDevice& b = w[1];
  SgDevice& c = w[2];
  const int ga = a.NewGroup({"https://one.test/", "https://two.test/"}, "Trip");
  // A normal group never leaves the device.
  a.NewGroup({"https://private-plan.test/"}, "Local");
  ASSERT_EQ(a.Mirror(ga), SharedGroupsModel::MirrorResult::kOk);
  ASSERT_TRUE(w.Settle());
  w.ExpectConverged();
  const FGroup* gb = OnlyMirrored(b);
  ASSERT_TRUE(gb);
  EXPECT_EQ(gb->title, "Trip");
  EXPECT_EQ(Urls(gb), (std::vector<std::string>{"https://one.test/", "https://two.test/"}));
  for (const FTab& t : gb->tabs) EXPECT_TRUE(t.sleeping) << "remote tabs open asleep";
  EXPECT_EQ(b.local.groups.size(), 1u);

  // B opens a tab in the group, C renames it, A recolors it.
  const int gbid = gb->id;
  b.OpenTab(gbid, 1, "https://three.test/");
  ASSERT_TRUE(w.Settle());
  c.Rename(OnlyMirrored(c)->id, "Japan");
  a.Recolor(ga, "red");
  ASSERT_TRUE(w.Settle());
  w.ExpectConverged();
  EXPECT_EQ(Urls(OnlyMirrored(a)), (std::vector<std::string>{"https://one.test/", "https://three.test/", "https://two.test/"}));
  EXPECT_EQ(OnlyMirrored(a)->title, "Japan");
  EXPECT_EQ(OnlyMirrored(b)->color, "red");

  // C moves the last tab first, A navigates the middle one, B closes the first.
  const FGroup* gc = OnlyMirrored(c);
  c.MoveTab(gc->tabs[2].id, gc->id, 0);
  ASSERT_TRUE(w.Settle());
  EXPECT_EQ(Urls(OnlyMirrored(a)), (std::vector<std::string>{"https://two.test/", "https://one.test/", "https://three.test/"}));
  const FGroup* g = OnlyMirrored(a);
  a.Navigate(g->tabs[1].id, "https://one.test/next");
  ASSERT_TRUE(w.Settle());
  EXPECT_EQ(Urls(OnlyMirrored(b))[1], "https://one.test/next");
  b.CloseTab(OnlyMirrored(b)->tabs[0].id);
  ASSERT_TRUE(w.Settle());
  w.ExpectConverged();
  EXPECT_EQ(Urls(OnlyMirrored(c)), (std::vector<std::string>{"https://one.test/next", "https://three.test/"}));
  // Nothing echoed: settled devices have nothing left to write.
  for (auto& d : w.devices) EXPECT_EQ(d->outbox_size(), 0u);
}

TEST(SyncSharedGroups, ClosingTheLastTabDeletesTheGroupEverywhere) {
  SgWorld w(2);
  const int ga = w[0].NewGroup({"https://one.test/"});
  w[0].Mirror(ga);
  ASSERT_TRUE(w.Settle());
  w[1].CloseTab(OnlyMirrored(w[1])->tabs[0].id);
  ASSERT_TRUE(w.Settle());
  EXPECT_EQ(OnlyMirrored(w[0]), nullptr);
  EXPECT_TRUE(w[0].model().View().groups.empty()) << "the group record is a tombstone too";
}

TEST(SyncSharedGroups, StopMirroringKeepsOrClosesElsewhere) {
  for (bool close_elsewhere : {false, true}) {
    SgWorld w(2);
    const int ga = w[0].NewGroup({"https://one.test/", "https://two.test/"}, "Work");
    w[0].Mirror(ga);
    ASSERT_TRUE(w.Settle());
    ASSERT_TRUE(w[0].model().StopMirroring(ga, close_elsewhere));
    w[0].Pump();
    ASSERT_TRUE(w.Settle());
    // Here: a normal group with both tabs.
    ASSERT_TRUE(w[0].local.Group(ga));
    EXPECT_TRUE(w[0].local.Group(ga)->mirror.empty());
    EXPECT_EQ(w[0].local.Group(ga)->tabs.size(), 2u);
    for (const FTab& t : w[0].local.Group(ga)->tabs) EXPECT_TRUE(t.mirror.empty());
    // Elsewhere: closed, or kept as a normal group.
    EXPECT_EQ(OnlyMirrored(w[1]), nullptr);
    if (close_elsewhere) {
      EXPECT_TRUE(w[1].local.groups.empty());
    } else {
      ASSERT_EQ(w[1].local.groups.size(), 1u);
      EXPECT_EQ(w[1].local.groups[0].title, "Work");
      EXPECT_EQ(w[1].local.groups[0].tabs.size(), 2u);
    }
    EXPECT_TRUE(w[0].model().View().groups.empty());
    EXPECT_TRUE(w[1].model().View().groups.empty());
  }
}

TEST(SyncSharedGroups, TheTabTheUserIsOnIsNeitherNavigatedNorClosed) {
  SgWorld w(2);
  const int ga = w[0].NewGroup({"https://one.test/", "https://two.test/"});
  w[0].Mirror(ga);
  ASSERT_TRUE(w.Settle());
  SgDevice& b = w[1];
  const FGroup* gb = OnlyMirrored(b);
  const int on = gb->tabs[0].id;
  b.local.active = on;
  w[0].Navigate(OnlyMirrored(w[0])->tabs[0].id, "https://one.test/moved");
  ASSERT_TRUE(w.Settle());
  EXPECT_EQ(b.local.Tab(on)->url, "https://one.test/") << "waits while the user is on it";
  EXPECT_EQ(b.model().View().groups[0].tabs[0].url, "https://one.test/moved");
  // A local reload (same URL) or a strip change does not write the old URL back.
  b.Changed();
  ASSERT_TRUE(w.Settle());
  EXPECT_EQ(w[0].local.Tab(OnlyMirrored(w[0])->tabs[0].id)->url, "https://one.test/moved");
  // The user leaves the tab: it follows.
  b.local.active = 0;
  b.Changed();
  EXPECT_EQ(b.local.Tab(on)->url, "https://one.test/moved");
  // A remote close of the tab the user is on takes it out of the group instead.
  b.local.active = on;
  w[0].CloseTab(OnlyMirrored(w[0])->tabs[0].id);
  ASSERT_TRUE(w.Settle());
  ASSERT_TRUE(b.local.Tab(on));
  EXPECT_TRUE(b.local.Tab(on)->mirror.empty());
  EXPECT_EQ(Urls(OnlyMirrored(b)), (std::vector<std::string>{"https://two.test/"}));
  ASSERT_TRUE(w.Settle());
  w.ExpectConverged();
}

TEST(SyncSharedGroups, SameUrlOpenedOnTwoDevicesAtOnceIsOneTab) {
  SgWorld w(3);
  const int ga = w[0].NewGroup({"https://one.test/"});
  w[0].Mirror(ga);
  ASSERT_TRUE(w.Settle());
  w.Tick(60'000);
  // A and B open the same page in the group 2 s apart, before they hear of each other.
  const int ta = w[0].OpenTab(OnlyMirrored(w[0])->id, 1, "https://news.test/");
  w.Tick(2000);
  const int tb = w[1].OpenTab(OnlyMirrored(w[1])->id, 1, "https://news.test/");
  w[1].local.active = tb;  // B's user is on the new tab
  ASSERT_TRUE(w.Settle());
  w.ExpectConverged();
  EXPECT_EQ(Urls(OnlyMirrored(w[2])), (std::vector<std::string>{"https://one.test/", "https://news.test/"}));
  // B's tab stays (the same tab now, by the ID of A's).
  ASSERT_TRUE(w[1].local.Tab(tb));
  EXPECT_EQ(w[1].local.Tab(tb)->mirror, w[0].local.Tab(ta)->mirror);
  EXPECT_EQ(w[1].local.remote_closes, 0);
}

TEST(SyncSharedGroups, AClosedWindowReopensTheGroupInsteadOfClosingItElsewhere) {
  SgWorld w(2);
  const int ga = w[0].NewGroup({"https://one.test/", "https://two.test/"});
  w[0].Mirror(ga);
  ASSERT_TRUE(w.Settle());
  w[1].CloseWindow();
  ASSERT_TRUE(w.Settle());
  EXPECT_EQ(Urls(OnlyMirrored(w[0])).size(), 2u) << "no close events: nothing closed on A";
  w[1].OpenWindow();
  ASSERT_TRUE(w.Settle());
  w.ExpectConverged();
  EXPECT_EQ(Urls(OnlyMirrored(w[1])).size(), 2u);
}

TEST(SyncSharedGroups, DraggingATabOutClosesItElsewhereAndKeepsItHere) {
  SgWorld w(2);
  const int ga = w[0].NewGroup({"https://one.test/", "https://two.test/"});
  w[0].Mirror(ga);
  ASSERT_TRUE(w.Settle());
  const int t = OnlyMirrored(w[0])->tabs[0].id;
  w[0].DragOut(t);
  ASSERT_TRUE(w.Settle());
  ASSERT_TRUE(w[0].local.Tab(t));
  EXPECT_TRUE(w[0].local.Tab(t)->mirror.empty());
  EXPECT_EQ(Urls(OnlyMirrored(w[1])), (std::vector<std::string>{"https://two.test/"}));
  w.ExpectConverged();
}

TEST(SyncSharedGroups, OfflineDeviceReturnsAndEverythingConverges) {
  SgWorld w(3, {0, 90'000, -45'000});
  const int ga = w[0].NewGroup({"https://a.test/", "https://b.test/", "https://c.test/"});
  w[0].Mirror(ga);
  ASSERT_TRUE(w.Settle());
  w[2].online = false;
  // C (offline) closes b, renames, opens d; A navigates b (closed on C: delete wins), moves c first; B opens e.
  const FGroup* gc = OnlyMirrored(w[2]);
  w[2].CloseTab(gc->tabs[1].id);
  w[2].Rename(OnlyMirrored(w[2])->id, "Offline name");
  w[2].OpenTab(OnlyMirrored(w[2])->id, 0, "https://d.test/");
  w.Tick(5000);
  const FGroup* g0 = OnlyMirrored(w[0]);
  w[0].Navigate(g0->tabs[1].id, "https://b.test/2");
  w[0].MoveTab(OnlyMirrored(w[0])->tabs[2].id, OnlyMirrored(w[0])->id, 0);
  w[0].Rename(OnlyMirrored(w[0])->id, "Online name");
  w[1].OpenTab(OnlyMirrored(w[1])->id, 3, "https://e.test/");
  for (int i = 0; i < 3; ++i) {
    w[0].Sync();
    w[1].Sync();
  }
  w.Tick(60'000);
  ASSERT_TRUE(w.Settle());
  w.ExpectConverged();
  const std::vector<std::string> urls = Urls(OnlyMirrored(w[1]));
  EXPECT_EQ(std::count(urls.begin(), urls.end(), "https://b.test/2"), 0) << "the close wins over the navigation";
  EXPECT_EQ(std::count(urls.begin(), urls.end(), "https://d.test/"), 1);
  EXPECT_EQ(std::count(urls.begin(), urls.end(), "https://e.test/"), 1);
}

TEST(SyncSharedGroups, ChangesWhileSyncIsOffGoOutLaterAndARestartKeepsTheBase) {
  SgWorld w(2);
  const int ga = w[0].NewGroup({"https://one.test/", "https://two.test/"});
  w[0].Mirror(ga);
  ASSERT_TRUE(w.Settle());
  w[0].Stop();  // the type switch is off
  w[0].Navigate(OnlyMirrored(w[0])->tabs[0].id, "https://one.test/offline");
  w[0].CloseTab(OnlyMirrored(w[0])->tabs[1].id);
  w[0].Restart();  // and the app restarted meanwhile (same store, same strip)
  // B renamed it meanwhile.
  w[1].Rename(OnlyMirrored(w[1])->id, "From B");
  ASSERT_TRUE(w.Settle());
  w.ExpectConverged();
  EXPECT_EQ(Urls(OnlyMirrored(w[1])), (std::vector<std::string>{"https://one.test/offline"}));
  EXPECT_EQ(OnlyMirrored(w[0])->title, "From B");
}

TEST(SyncSharedGroups, AnotherAccountTurnsTheGroupsIntoNormalGroups) {
  SgWorld w(1);
  const int ga = w[0].NewGroup({"https://one.test/"});
  w[0].Mirror(ga);
  ASSERT_TRUE(w.Settle());
  w[0].Stop();
  w[0].sync_id = "zzzzzzzz";
  w[0].Start();
  w[0].Pump();
  ASSERT_TRUE(w[0].local.Group(ga));
  EXPECT_TRUE(w[0].local.Group(ga)->mirror.empty());
  EXPECT_TRUE(w[0].model().records().empty());
}

TEST(SyncSharedGroups, CapsOnGroupsAndTabs) {
  SgWorld w(1);
  SgDevice& d = w[0];
  for (size_t i = 0; i < kMaxMirroredGroups; ++i) {
    ASSERT_EQ(d.Mirror(d.NewGroup({"https://g" + std::to_string(i) + ".test/"})), SharedGroupsModel::MirrorResult::kOk);
  }
  EXPECT_EQ(d.Mirror(d.NewGroup({"https://more.test/"})), SharedGroupsModel::MirrorResult::kTooMany);
  const int g = d.local.GroupByMirror(d.model().View().groups[0].id)->id;
  for (size_t i = 0; i < kMaxMirroredTabsPerGroup + 3; ++i) d.OpenTab(g, 100000, "https://t" + std::to_string(i) + ".test/");
  EXPECT_EQ(d.model().View().groups[0].tabs.size(), kMaxMirroredTabsPerGroup);
  EXPECT_GT(d.local.ejected_full, 0);
  EXPECT_EQ(d.local.loose.size(), 4u);  // 1 + 103 tabs, 100 fit
}

// The real close delay (kMirrorCloseDelayMs): a strip change before the close is due must not open the tab again
// from the view (the e2e run found this; the other tests close at once).
TEST(SyncSharedGroups, AClosedTabStaysClosedWhileItsCloseWaits) {
  SgWorld w(2);
  w[0].Mirror(w[0].NewGroup({"https://a.test/", "https://b.test/"}));
  ASSERT_TRUE(w.Settle());
  w[0].model().set_close_delay_ms(kMirrorCloseDelayMs);
  w[0].CloseTab(OnlyMirrored(w[0])->tabs[0].id);
  w.Tick(200);
  w[0].Changed();  // another strip change, before the close is due
  ASSERT_TRUE(w.Settle());
  EXPECT_EQ(OnlyMirrored(w[0])->tabs.size(), 1u);
  w.Tick(kMirrorCloseDelayMs);
  w[0].Changed();
  ASSERT_TRUE(w.Settle());
  w.ExpectConverged();
  ASSERT_NE(OnlyMirrored(w[1]), nullptr);
  EXPECT_EQ(Urls(OnlyMirrored(w[1])), std::vector<std::string>{"https://b.test/"});
}
TEST(SyncSharedGroups, TwoDevicesMirroringTheLastFreeGroupAtOnceKeepTheOlderOne) {
  SgWorld w(2);
  for (size_t i = 0; i + 1 < kMaxMirroredGroups; ++i) {
    ASSERT_EQ(w[0].Mirror(w[0].NewGroup({"https://g" + std::to_string(i) + ".test/"})),
              SharedGroupsModel::MirrorResult::kOk);
  }
  ASSERT_TRUE(w.Settle());
  w[0].online = false;
  w[1].online = false;
  const int older = w[0].NewGroup({"https://older.test/"}, "Older");
  ASSERT_EQ(w[0].Mirror(older), SharedGroupsModel::MirrorResult::kOk);
  w.Tick(1000);
  const int newer = w[1].NewGroup({"https://newer.test/"}, "Newer");
  ASSERT_EQ(w[1].Mirror(newer), SharedGroupsModel::MirrorResult::kOk);
  w.Tick(1000);
  ASSERT_TRUE(w.Settle());
  w.ExpectConverged();
  EXPECT_EQ(w[0].model().View().groups.size(), kMaxMirroredGroups);
  EXPECT_NE(w[0].ViewText().find("|Older|"), std::string::npos);
  EXPECT_EQ(w[0].ViewText().find("|Newer|"), std::string::npos);
  // The newer one stopped mirroring and stays on its device as a normal group with its tab.
  ASSERT_NE(w[1].local.Group(newer), nullptr);
  EXPECT_TRUE(w[1].local.Group(newer)->mirror.empty());
  EXPECT_EQ(w[1].local.Group(newer)->tabs.size(), 1u);
}

// ------------------------------------------------------------------ random interleavings (SYNC-049)

class SgSimulation {
 public:
  SgSimulation(uint64_t seed, int n) : rng_(seed), w_(n, Skews(seed, n)) { SeedIdsForTesting(seed); }

  static std::vector<int64_t> Skews(uint64_t seed, int n) {
    std::mt19937_64 r(seed ^ 0x5eed);
    std::vector<int64_t> out;
    for (int i = 0; i < n; ++i) out.push_back(static_cast<int64_t>(r() % 600'000) - 300'000);
    return out;
  }

  void Run(int steps) {
    // One mirrored group to start with.
    w_[0].Mirror(w_[0].NewGroup({Url(), Url()}, "Start"));
    for (int step = 0; step < steps; ++step) {
      w_.Tick(1 + static_cast<int64_t>(rng_() % 20'000));
      SgDevice& d = w_[static_cast<int>(rng_() % w_.devices.size())];
      const int what = static_cast<int>(rng_() % 100);
      std::vector<FGroup*> groups;
      for (FGroup& g : d.local.groups) {
        if (!g.mirror.empty()) groups.push_back(&g);
      }
      std::vector<std::pair<int, int>> tabs;  // (group id, tab id)
      for (FGroup* g : groups) {
        for (const FTab& t : g->tabs) tabs.push_back({g->id, t.id});
      }
      if (what < 14 && !groups.empty()) {
        FGroup* g = groups[rng_() % groups.size()];
        d.OpenTab(g->id, static_cast<int>(rng_() % (g->tabs.size() + 1)), Url());
      } else if (what < 24 && !tabs.empty()) {
        d.CloseTab(tabs[rng_() % tabs.size()].second);
      } else if (what < 34 && !tabs.empty()) {
        const auto [gid, tid] = tabs[rng_() % tabs.size()];
        FGroup* g = d.local.Group(gid);
        d.MoveTab(tid, gid, static_cast<int>(rng_() % g->tabs.size()));
      } else if (what < 40 && !tabs.empty() && groups.size() > 1) {
        FGroup* to = groups[rng_() % groups.size()];
        d.MoveTab(tabs[rng_() % tabs.size()].second, to->id, static_cast<int>(rng_() % (to->tabs.size() + 1)));
      } else if (what < 50 && !tabs.empty()) {
        d.Navigate(tabs[rng_() % tabs.size()].second, Url());
      } else if (what < 55 && !groups.empty()) {
        d.Rename(groups[rng_() % groups.size()]->id, "name" + std::to_string(rng_() % 5));
      } else if (what < 58 && !groups.empty()) {
        d.Recolor(groups[rng_() % groups.size()]->id, rng_() % 2 ? "red" : "green");
      } else if (what < 61 && groups.size() < 4) {
        d.Mirror(d.NewGroup({Url()}, "g" + std::to_string(step)));
      } else if (what < 63 && !tabs.empty()) {
        d.DragOut(tabs[rng_() % tabs.size()].second);
      } else if (what < 64 && !groups.empty()) {
        d.model().StopMirroring(groups[rng_() % groups.size()]->id, rng_() % 2);
        d.Pump();
      } else if (what < 70) {
        d.online = !d.online;
      } else {
        switch (rng_() % 3) {
          case 0: d.Sync(); break;
          case 1: d.Download(1 + rng_() % 4, 1 + static_cast<int>(rng_() % 2)); break;
          default: d.Upload(); break;
        }
      }
    }
  }

  SgWorld& world() { return w_; }

 private:
  std::string Url() { return "https://site" + std::to_string(rng_() % 12) + ".test/p" + std::to_string(rng_() % 4); }

  std::mt19937_64 rng_;
  SgWorld w_;
};

TEST(SyncSharedGroups, RandomInterleavingsConvergeOnThreeDevices) {
  int non_empty = 0;
  // VEYRA_SG_SEEDS=<n> runs more seeds (a longer local soak; 40 in CI).
  const char* env = std::getenv("VEYRA_SG_SEEDS");
  const uint64_t seeds = env && std::atoi(env) > 0 ? static_cast<uint64_t>(std::atoi(env)) : 40;
  for (uint64_t seed = 1; seed <= seeds; ++seed) {
    SgSimulation sim(seed, 3);
    sim.Run(250);
    ASSERT_TRUE(sim.world().Settle()) << "seed " << seed;
    // One more round: nothing new may come out of a settled state.
    for (auto& d : sim.world().devices) d->Changed();
    ASSERT_TRUE(sim.world().Settle()) << "seed " << seed;
    SCOPED_TRACE("seed " + std::to_string(seed));
    sim.world().ExpectConverged();
    if (!sim.world()[0].ViewText().empty()) ++non_empty;
    if (::testing::Test::HasFailure()) {
      for (auto& d : sim.world().devices) std::fprintf(stderr, "groups %zu local:\n%s\nview:\n%s\n", d->ViewGroups(), d->LocalText().c_str(), d->ViewText().c_str());
      break;
    }
  }
  EXPECT_GT(non_empty, 10) << "the runs should end with mirrored groups, not only empty states";
}

}  // namespace
}  // namespace veyra::sync
