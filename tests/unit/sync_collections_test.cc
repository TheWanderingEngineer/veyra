// Covers: SYNC-008 (HLC use), SYNC-011 (open tabs), SYNC-041 (convergence), SYNC-042 (bookmark
// merge, first-sync dedupe), SYNC-043 (history and delete rules), SYNC-044/045 (settings,
// passwords merge), SYNC-048 (tombstones), SYNC-049 (deterministic simulation), PRF (profiles in
// one account).
//
// Scenario tests drive real adapters on real stores (in-memory SQLite) through the in-memory
// server of tests/unit/sync_sim_harness.h; the simulation at the end runs random interleavings.

#include <map>
#include <random>
#include <set>
#include <string>
#include <vector>

#include "tests/gtest/include/gtest/gtest.h"
#include "tests/unit/sync_sim_harness.h"

namespace veyra::sync::sim {
namespace {

using bookmarks::BookmarkStore;
using bookmarks::Node;
using bookmarks::Status;

class World {
 public:
  explicit World(int n, std::vector<int64_t> skews = {}) {
    SeedIdsForTesting(12345);
    for (int i = 0; i < n; ++i) {
      const int64_t skew = i < static_cast<int>(skews.size()) ? skews[static_cast<size_t>(i)] : 0;
      devices.push_back(std::make_unique<Device>(i, &server, &now, skew));
    }
    for (auto& d : devices) d->StartAll();
  }
  Device& operator[](int i) { return *devices[static_cast<size_t>(i)]; }
  bool Settle() { return sim::Settle(devices); }
  void Tick(int64_t ms) { now += ms; }

  int64_t now = 1'800'000'000'000;
  FakeServer server;
  std::vector<std::unique_ptr<Device>> devices;
};

int64_t AddUrl(Device& d, int64_t parent, const std::string& title, const std::string& url, int index = -1) {
  int64_t id = 0;
  EXPECT_EQ(d.Bookmarks().AddBookmark(parent, index, title, url, &id), Status::kOk);
  d.BookmarksChanged();
  return id;
}
int64_t AddFolder(Device& d, int64_t parent, const std::string& title) {
  int64_t id = 0;
  EXPECT_EQ(d.Bookmarks().AddFolder(parent, -1, title, &id), Status::kOk);
  d.BookmarksChanged();
  return id;
}
std::string GuidOf(Device& d, int64_t id) { return d.Bookmarks().Get(id)->guid; }
std::optional<Node> ByGuid(Device& d, const std::string& guid) {
  std::optional<Node> n = d.Bookmarks().GetByGuid(guid);
  if (n && n->deleted) return std::nullopt;
  return n;
}
int64_t IdOf(Device& d, const std::string& guid) {
  std::optional<Node> n = ByGuid(d, guid);
  return n ? n->id : 0;
}

// ------------------------------------------------------------------ bookmarks

TEST(SyncBookmarks, EditsAndMovesConverge) {
  World w(2);
  ASSERT_TRUE(w.Settle());
  const int64_t folder = AddFolder(w[0], bookmarks::kBookmarksBarId, "Folder");
  const int64_t b = AddUrl(w[0], bookmarks::kBookmarksBarId, "Page", "https://page.test/");
  const std::string fg = GuidOf(w[0], folder), bg = GuidOf(w[0], b);
  ASSERT_TRUE(w.Settle());
  ASSERT_TRUE(ByGuid(w[1], bg));
  EXPECT_GT(w[1].bookmark_changes_from_sync(), 0);
  // Concurrent: device 1 renames, device 0 moves into the folder.
  w[1].online = false;
  EXPECT_EQ(w[1].Bookmarks().Update(IdOf(w[1], bg), std::string("Renamed"), std::nullopt), Status::kOk);
  w[1].BookmarksChanged();
  w.Tick(1000);
  EXPECT_EQ(w[0].Bookmarks().Move({b}, folder, 0), Status::kOk);
  w[0].BookmarksChanged();
  ASSERT_TRUE(w.Settle());
  EXPECT_EQ(BookmarkTreeText(w[0]), BookmarkTreeText(w[1]));
  const std::optional<Node> n = ByGuid(w[1], bg);
  ASSERT_TRUE(n);
  EXPECT_EQ(n->title, "Renamed");
  EXPECT_EQ(n->parent_id, IdOf(w[1], fg));
}

TEST(SyncBookmarks, DeleteWinsAndTheEditedCopyIsInRecentlyDeleted) {
  World w(2);
  const int64_t b = AddUrl(w[0], bookmarks::kOtherBookmarksId, "Page", "https://page.test/");
  const std::string guid = GuidOf(w[0], b);
  ASSERT_TRUE(w.Settle());
  w[0].online = false;
  w.Tick(1000);
  EXPECT_EQ(w[1].Bookmarks().Remove({IdOf(w[1], guid)}), Status::kOk);
  w[1].BookmarksChanged();
  w[1].SyncAll();
  w.Tick(60'000);  // The edit is later than the delete, and still loses.
  EXPECT_EQ(w[0].Bookmarks().Update(b, std::string("Edited offline"), std::nullopt), Status::kOk);
  w[0].BookmarksChanged();
  ASSERT_TRUE(w.Settle());
  EXPECT_FALSE(ByGuid(w[0], guid));
  EXPECT_FALSE(ByGuid(w[1], guid));
  bool found = false;
  for (const Node& n : w[0].Bookmarks().RecentlyDeleted()) found = found || n.title == "Edited offline";
  EXPECT_TRUE(found);
  EXPECT_EQ(BookmarkTreeText(w[0]), BookmarkTreeText(w[1]));
  // Restoring it brings it back as a new bookmark everywhere.
  const std::vector<Node> trash = w[0].Bookmarks().RecentlyDeleted();
  ASSERT_FALSE(trash.empty());
  EXPECT_EQ(w[0].Bookmarks().Restore({trash.front().id}), Status::kOk);
  w[0].BookmarksChanged();
  ASSERT_TRUE(w.Settle());
  EXPECT_EQ(BookmarkTreeText(w[0]), BookmarkTreeText(w[1]));
  EXPECT_NE(BookmarkTreeText(w[1]).find("Edited offline"), std::string::npos);
}

TEST(SyncBookmarks, CycleIsBrokenTheSameWayEverywhere) {
  World w(2);
  const int64_t a = AddFolder(w[0], bookmarks::kBookmarksBarId, "A");
  const int64_t b = AddFolder(w[0], bookmarks::kBookmarksBarId, "B");
  const std::string ag = GuidOf(w[0], a), bg = GuidOf(w[0], b);
  ASSERT_TRUE(w.Settle());
  w[0].online = w[1].online = false;
  EXPECT_EQ(w[0].Bookmarks().Move({a}, b, -1), Status::kOk);  // A into B
  w[0].BookmarksChanged();
  w.Tick(1000);
  EXPECT_EQ(w[1].Bookmarks().Move({IdOf(w[1], bg)}, IdOf(w[1], ag), -1), Status::kOk);  // B into A, later
  w[1].BookmarksChanged();
  ASSERT_TRUE(w.Settle());
  const std::string tree = BookmarkTreeText(w[0]);
  EXPECT_EQ(tree, BookmarkTreeText(w[1]));
  // The newer move (B into A) lost: B is in Recovered items, A inside it.
  const size_t recovered = tree.find("[recovered]");
  ASSERT_NE(recovered, std::string::npos);
  EXPECT_NE(tree.find(bg + " B", recovered), std::string::npos);
  EXPECT_NE(tree.find(ag + " A", recovered), std::string::npos);
}

TEST(SyncBookmarks, OrphansWaitInRecoveredItemsForTheirParent) {
  World w(2);
  ASSERT_TRUE(w.Settle());
  const int64_t folder = AddFolder(w[0], bookmarks::kOtherBookmarksId, "Parent");
  const int64_t child = AddUrl(w[0], folder, "Child", "https://child.test/");
  // Upload order follows the natural ID: make the child come first.
  ASSERT_EQ(w[0].Bookmarks().SetSyncIdentity(folder, "ffffffff-0000-4000-8000-00000000000f", 0), Status::kOk);
  ASSERT_EQ(w[0].Bookmarks().SetSyncIdentity(child, "00000001-0000-4000-8000-000000000001", 0), Status::kOk);
  w[0].BookmarksChanged();
  w[0].SyncAll();
  // Device 1 downloads one record at a time and looks after the first.
  w[1].SyncPage("bookmarks", 1);
  std::string tree = BookmarkTreeText(w[1]);
  EXPECT_NE(tree.find("[recovered]\n  00000001-0000-4000-8000-000000000001 Child"), std::string::npos) << tree;
  ASSERT_TRUE(w.Settle());
  tree = BookmarkTreeText(w[1]);
  EXPECT_EQ(tree, BookmarkTreeText(w[0]));
  EXPECT_EQ(tree.find("[recovered]\n  0"), std::string::npos) << tree;
  EXPECT_EQ(ByGuid(w[1], "00000001-0000-4000-8000-000000000001")->parent_id,
            IdOf(w[1], "ffffffff-0000-4000-8000-00000000000f"));
}

TEST(SyncBookmarks, FirstSyncDedupesSameUrlInSameParentPath) {
  World w(2);
  const int64_t f0 = AddFolder(w[0], bookmarks::kBookmarksBarId, "News");
  AddUrl(w[0], f0, "Daily", "https://news.test/");
  w[0].SyncAll();
  // Device 1 has the same before its first sync, plus one of its own.
  const int64_t f1 = AddFolder(w[1], bookmarks::kBookmarksBarId, "News");
  AddUrl(w[1], f1, "Daily (mine)", "https://news.test/");
  AddUrl(w[1], f1, "Other", "https://other.test/");
  ASSERT_TRUE(w.Settle());
  EXPECT_EQ(BookmarkTreeText(w[0]), BookmarkTreeText(w[1]));
  std::vector<Node> bar = w[1].Bookmarks().Children(bookmarks::kBookmarksBarId);
  ASSERT_EQ(bar.size(), 1u);  // one "News" folder, not two
  EXPECT_EQ(bar[0].guid, GuidOf(w[0], f0));
  std::vector<Node> news = w[1].Bookmarks().Children(bar[0].id);
  ASSERT_EQ(news.size(), 2u);
  EXPECT_EQ(news[0].url, "https://news.test/");
  EXPECT_EQ(news[0].title, "Daily");  // the account's copy wins on first sync
  EXPECT_EQ(news[1].url, "https://other.test/");
}

TEST(SyncBookmarks, ReorderUploadsOnlyTheMovedNode) {
  World w(2);
  std::vector<int64_t> ids;
  for (int i = 0; i < 6; ++i) {
    ids.push_back(AddUrl(w[0], bookmarks::kBookmarksBarId, "B" + std::to_string(i), "https://b" + std::to_string(i) + ".test/"));
  }
  ASSERT_TRUE(w.Settle());
  std::map<std::string, uint64_t> before;
  for (const auto& [id, r] : w.server.Records("bookmarks")) before[id] = r.version;
  EXPECT_EQ(w[0].Bookmarks().Move({ids.back()}, bookmarks::kBookmarksBarId, 0), Status::kOk);
  w[0].BookmarksChanged();
  ASSERT_TRUE(w.Settle());
  int changed = 0;
  for (const auto& [id, r] : w.server.Records("bookmarks")) changed += before[id] != r.version ? 1 : 0;
  EXPECT_EQ(changed, 1);
  EXPECT_EQ(BookmarkTreeText(w[0]), BookmarkTreeText(w[1]));
  EXPECT_EQ(w[1].Bookmarks().Children(bookmarks::kBookmarksBarId).front().title, "B5");
}

// ------------------------------------------------------------------ history

std::multiset<std::pair<std::string, int64_t>> Visits(Device& d) {
  std::multiset<std::pair<std::string, int64_t>> out;
  auto s = d.history_db().Prepare("SELECT u.url, v.time FROM visits v JOIN urls u ON u.id = v.url_id;");
  while (s->Step()) out.insert({s->ColumnText(0), s->ColumnInt64(1)});
  return out;
}

TEST(SyncHistory, VisitsUnionAndDeleteRulesCoverLateVisits) {
  World w(2);
  const std::string url = "https://site.test/page";
  for (int i = 0; i < 3; ++i) {
    w[0].History().RecordVisit(url, history::Transition::kLink, w[0].clock().wall());
    w.Tick(1000);
  }
  w[0].History().SetTitle(url, "Site");
  w[0].HistoryChanged();
  for (int i = 0; i < 2; ++i) {
    w[1].History().RecordVisit(url, history::Transition::kTyped, w[1].clock().wall());
    w.Tick(1000);
  }
  w[1].HistoryChanged();
  ASSERT_TRUE(w.Settle());
  EXPECT_EQ(Visits(w[0]).size(), 5u);
  EXPECT_EQ(Visits(w[0]), Visits(w[1]));
  EXPECT_EQ(w[1].History().Search("Site", -1, 0, 10).items.size(), 5u);  // title synced
  // Device 1 is offline: one visit before the delete, one after.
  w[1].online = false;
  w[1].History().RecordVisit(url, history::Transition::kLink, w[1].clock().wall());
  w[1].HistoryChanged();
  w.Tick(1000);
  ASSERT_TRUE(w[0].History().DeleteUrl(url));
  w[0].HistoryChanged();
  w[0].SyncAll();
  w.Tick(1000);
  const int64_t late = w[1].clock().wall();
  w[1].History().RecordVisit(url, history::Transition::kLink, late);
  w[1].HistoryChanged();
  ASSERT_TRUE(w.Settle());
  EXPECT_EQ(Visits(w[0]), Visits(w[1]));
  ASSERT_EQ(Visits(w[1]).size(), 1u);
  EXPECT_EQ(Visits(w[1]).begin()->second, late);
  // The server copy holds no deleted visit.
  pb::PlainRecord page;
  ASSERT_TRUE(pb::Decode(w.server.Records("history").at(url).payload, &page));
  EXPECT_EQ(page.history->visits.size(), 1u);
}

TEST(SyncHistory, TimeRangeAndClearAll) {
  World w(2);
  const int64_t t0 = w.now;
  for (int i = 0; i < 4; ++i) {
    w[0].History().RecordVisit("https://a.test/" + std::to_string(i), history::Transition::kLink, w.now);
    w.Tick(10'000);
  }
  w[0].HistoryChanged();
  ASSERT_TRUE(w.Settle());
  EXPECT_EQ(Visits(w[1]).size(), 4u);
  ASSERT_TRUE(w[1].History().DeleteRange(t0 + 5'000, t0 + 25'000));  // visits 1 and 2
  w[1].HistoryChanged();
  ASSERT_TRUE(w.Settle());
  EXPECT_EQ(Visits(w[0]).size(), 2u);
  EXPECT_EQ(Visits(w[0]), Visits(w[1]));
  ASSERT_TRUE(w[0].History().ClearAll());
  w[0].HistoryChanged();
  ASSERT_TRUE(w.Settle());
  EXPECT_TRUE(Visits(w[1]).empty());
  for (const auto& [id, r] : w.server.Records("history")) EXPECT_TRUE(r.deleted) << id;
}

// ------------------------------------------------------------------ settings

TEST(SyncSettings, SyncedKeysFollowLwwAndDeviceLocalKeysStay) {
  World w(3);
  w[2].online = false;  // joins later
  w[0].prefs().Set("appearance.theme", std::string("dark"));
  w[0].prefs().Set("window.sidebarWidth", int64_t{333});
  w[0].prefs().Set("sounds.volume", int64_t{10});
  ASSERT_TRUE(sim::Settle(w.devices));
  EXPECT_EQ(w[1].prefs().GetString("appearance.theme"), "dark");
  EXPECT_EQ(w[2].prefs().GetString("appearance.theme"), "dark");  // defaults did not win
  EXPECT_EQ(w[1].prefs().GetInt("window.sidebarWidth"), 240);
  EXPECT_EQ(w[1].prefs().GetInt("sounds.volume"), 70);
  for (const auto& [key, r] : w.server.Records("settings")) EXPECT_TRUE(IsSyncedSettingKey(key)) << key;
  EXPECT_FALSE(w.server.Records("settings").count("window.sidebarWidth"));
  // Concurrent changes: the later one wins.
  w[0].online = false;
  w[0].prefs().Set("appearance.theme", std::string("light"));
  w.Tick(5000);
  w[1].prefs().Set("appearance.theme", std::string("system"));
  ASSERT_TRUE(w.Settle());
  for (auto& d : w.devices) EXPECT_EQ(d->prefs().GetString("appearance.theme"), "system");
  // Invalid values from another device are not applied (and not echoed back).
  pb::PlainRecord bad;
  bad.schema = 1;
  bad.hlc = w[1].clock().Now() + 100;
  bad.device_id = "devX";
  bad.setting.emplace().key = "appearance.theme";
  bad.setting->value_json = "\"neon\"";
  FakeServer::Record cur;
  const uint64_t version = w.server.Records("settings").at("appearance.theme").version;
  ASSERT_TRUE(w.server.Put("settings", "appearance.theme", version, pb::Encode(bad), false, &cur));
  ASSERT_TRUE(w.Settle());
  EXPECT_EQ(w[0].prefs().GetString("appearance.theme"), "system");
  EXPECT_EQ(w.server.Records("settings").at("appearance.theme").version, cur.version);
}

TEST(SyncSettings, KeyPolicy) {
  for (const char* k : {"appearance.theme", "appearance.glossy.sheen", "search.engine", "shields.level",
                        "privacy.referrerPolicy", "memory.sleepAfter", "sounds.enabled", "sounds.on.download",
                        "ambient.duckMode", "bookmarks.showBar", "downloads.askWhere", "window.sidebarExpandOnHover"}) {
    EXPECT_TRUE(IsSyncedSettingKey(k)) << k;
  }
  for (const char* k : {"downloads.directory", "window.sidebarWidth", "window.sidebarCollapsed", "window.lastPlacement",
                        "sounds.volume", "sounds.level.download", "ambient.lastMix", "ambient.lastSource",
                        "ambient.defaultMix", "palette.recentCommands", "hardware_acceleration", "startup_mode",
                        "update.channel", "sync.enabled", "profile.cookie_controls_mode"}) {
    EXPECT_FALSE(IsSyncedSettingKey(k)) << k;
  }
}

// ------------------------------------------------------------------ tabs

session::SavedTab Tab(const std::string& url, const std::string& title) {
  session::SavedTab t;
  t.url = url;
  t.title = title;
  return t;
}

TEST(SyncTabs, OwnerWritesOthersRead) {
  World w(2);
  session::SavedWindow win;
  win.tabs = {Tab("https://a.test/", "A"), Tab("file:///C:/secret.txt", "local"), Tab("http://b.test/", "B")};
  win.tabs[2].group = 1;
  win.groups = {{1, "Group", "blue", false}};
  w[0].session().data.windows = {win};
  w[0].session().Changed();
  w[0].Pump();
  ASSERT_TRUE(w.Settle());
  std::vector<RemoteDeviceTabs> other = TabsFromOtherDevices(w[1].profile_key());
  ASSERT_EQ(other.size(), 1u);
  EXPECT_EQ(other[0].device_id, "dev0");
  EXPECT_EQ(other[0].tabs.device_name, "Device 0");
  ASSERT_EQ(other[0].tabs.windows.size(), 1u);
  ASSERT_EQ(other[0].tabs.windows[0].tabs.size(), 2u);  // the file:// tab stays local
  EXPECT_EQ(other[0].tabs.windows[0].groups.size(), 1u);
  // A write to device 0's record by someone else is replaced by the owner.
  pb::PlainRecord forged;
  forged.schema = 1;
  forged.hlc = w[0].clock().Now() + 1000;
  forged.device_id = "dev0";
  forged.tabs.emplace().device_name = "forged";
  FakeServer::Record cur;
  ASSERT_TRUE(w.server.Put("tabs", "dev0", w.server.Records("tabs").at("dev0").version, pb::Encode(forged), false, &cur));
  ASSERT_TRUE(w.Settle());
  other = TabsFromOtherDevices(w[1].profile_key());
  ASSERT_EQ(other.size(), 1u);
  EXPECT_EQ(other[0].tabs.device_name, "Device 0");
  EXPECT_TRUE(TabsFromOtherDevices("unknown profile").empty());
}

// ------------------------------------------------------------------ passwords

TEST(SyncPasswords, PerFieldLwwHistoryAndFinalDeletes) {
  World w(2);
  const std::string id = w[0].passwords().Add("https://login.test", "me", "p1", w.now);
  w[0].Pump();
  ASSERT_TRUE(w.Settle());
  ASSERT_TRUE(w[1].passwords().entries.count(id));
  EXPECT_EQ(w[1].passwords().entries[id].password, "p1");
  // Concurrent: device 0 changes the password, device 1 the notes and (later) the password.
  w[0].online = false;
  w[0].passwords().SetPassword(id, "p2", w.now);
  w.Tick(1000);
  w[1].passwords().SetNotes(id, "note", w.now);
  w[1].passwords().SetPassword(id, "p3", w.now);
  ASSERT_TRUE(w.Settle());
  for (auto& d : w.devices) {
    const passwords::SyncedPassword& e = d->passwords().entries[id];
    EXPECT_EQ(e.password, "p3");
    EXPECT_EQ(e.notes, "note");
    std::set<std::string> history;
    for (const auto& h : e.history) history.insert(h.password);
    EXPECT_TRUE(history.count("p1"));
    EXPECT_TRUE(history.count("p2"));
    EXPECT_EQ(e.sync_meta.find("p3"), std::string::npos);  // no secret in the sync state
  }
  // Delete wins over a concurrent edit.
  w[1].online = false;
  w[1].passwords().SetPassword(id, "p4", w.now);
  w.Tick(1000);
  w[0].passwords().Delete(id, w.now);
  ASSERT_TRUE(w.Settle());
  for (auto& d : w.devices) EXPECT_TRUE(d->passwords().entries[id].deleted);
  pb::PlainRecord r;
  ASSERT_TRUE(pb::Decode(w.server.Records("passwords").at(id).payload, &r));
  EXPECT_TRUE(r.deleted);
  EXPECT_FALSE(r.password->password);  // no secret in the tombstone
}

// ------------------------------------------------------------------ profiles

TEST(SyncProfiles, SignInLinksDefaultCreatesMissingAndUnlinksDeleted) {
  int64_t now = 1'800'000'000'000;
  FakeServer server;
  std::vector<std::unique_ptr<Device>> devices;
  devices.push_back(std::make_unique<Device>(0, &server, &now, 0));
  devices.push_back(std::make_unique<Device>(1, &server, &now, 0));
  Device& a = *devices[0];
  Device& b = *devices[1];
  profiles::Profile work;
  ASSERT_EQ(a.profiles().store().Create("Work", "teal", "", now, nullptr, &work), profiles::Error::kNone);
  for (auto& d : devices) d->StartAll();
  ProfileMapping first;
  first.link_other_profiles = true;
  SetFirstSyncProfileMapping(first);
  a.Sync("profiles");
  const std::string default_id = a.profiles().store().Find(profiles::kDefaultProfileId)->sync_id;
  const std::string work_id = a.profiles().store().Find(work.id)->sync_id;
  EXPECT_TRUE(IsValidSyncId(default_id));
  EXPECT_TRUE(IsValidSyncId(work_id));
  // Device 1 signs in: preview, then default mapping.
  std::vector<IncomingRecord> preview;
  for (const auto& [id, r] : server.Records("profiles")) preview.push_back({r.payload, r.deleted});
  std::vector<AccountProfile> account = AccountProfilesFromRecords(preview);
  ASSERT_EQ(account.size(), 2u);
  EXPECT_EQ(account[0].sync_id, default_id);
  b.Sync("profiles");
  EXPECT_EQ(b.profiles().store().Find(profiles::kDefaultProfileId)->sync_id, default_id);
  const profiles::Profile* bw = b.profiles().store().FindBySyncId(work_id);
  ASSERT_TRUE(bw);
  EXPECT_EQ(bw->name, "Work");
  EXPECT_EQ(bw->color, "teal");
  EXPECT_EQ(SyncIdForProfileDirIn(b.profiles().store(), bw->dir), work_id);
  EXPECT_EQ(ProfileDirForSyncIdIn(b.profiles().store(), work_id), bw->dir);
  // Rename on device 1 reaches device 0.
  ASSERT_EQ(b.profiles().store().Update(bw->id, std::string("Job"), std::nullopt, std::nullopt), profiles::Error::kNone);
  b.Pump();
  ASSERT_TRUE(Settle(devices));
  EXPECT_EQ(a.profiles().store().Find(work.id)->name, "Job");
  // Delete on device 0: device 1 keeps its copy, unlinked, and tells the user.
  ASSERT_EQ(a.profiles().store().Remove(work.id), profiles::Error::kNone);
  a.Pump();
  ASSERT_TRUE(Settle(devices));
  const profiles::Profile* kept = b.profiles().store().FindByNameOrDir("Job");
  ASSERT_TRUE(kept);
  EXPECT_TRUE(kept->sync_id.empty());
  ASSERT_EQ(b.profiles().unlinked.size(), 1u);
  EXPECT_EQ(b.profiles().unlinked[0], "Job");
  EXPECT_TRUE(server.Records("profiles").at(work_id).deleted);
}

// ------------------------------------------------------------------ simulation (SYNC-049)

struct SimStats {
  int ops = 0;
  int syncs = 0;
};

class Simulation {
 public:
  Simulation(uint64_t seed, int devices) : rng_(seed), world_(devices, Skews(seed, devices)) {
    SeedIdsForTesting(seed);
  }

  static std::vector<int64_t> Skews(uint64_t seed, int n) {
    std::mt19937_64 r(seed ^ 0x5eed);
    std::vector<int64_t> out;
    for (int i = 0; i < n; ++i) out.push_back(static_cast<int64_t>(r() % 1'200'000) - 600'000);  // +-10 min
    return out;
  }

  void Run(int steps) {
    for (int step = 0; step < steps; ++step) {
      world_.Tick(1 + static_cast<int64_t>(rng_() % 30'000));
      Device& d = world_[static_cast<int>(rng_() % world_.devices.size())];
      const int what = static_cast<int>(rng_() % 100);
      if (what < 30) {
        BookmarkOp(d);
      } else if (what < 45) {
        HistoryOp(d);
      } else if (what < 52) {
        SettingOp(d);
      } else if (what < 60) {
        PasswordOp(d);
      } else if (what < 64) {
        TabsOp(d);
      } else if (what < 67) {
        ProfileOp(d);
      } else if (what < 72) {
        d.online = !d.online;
      } else {
        // Download and upload separately, so other devices write in between (conflicts).
        const auto colls = Device::Collections();
        const std::string& coll = colls[rng_() % colls.size()];
        switch (rng_() % 3) {
          case 0: d.Sync(coll, 1 + rng_() % 6); break;
          case 1: d.Download(coll, 1 + rng_() % 6); break;
          default: d.Upload(coll); break;
        }
        ++stats.syncs;
      }
      ++stats.ops;
    }
  }

  World& world() { return world_; }
  SimStats stats;

 private:
  template <typename T>
  const T& Pick(const std::vector<T>& v) {
    return v[rng_() % v.size()];
  }

  void BookmarkOp(Device& d) {
    BookmarkStore store = d.Bookmarks();
    std::vector<Node> folders, nodes;
    std::function<void(const std::vector<bookmarks::TreeNode>&)> walk = [&](const std::vector<bookmarks::TreeNode>& list) {
      for (const bookmarks::TreeNode& t : list) {
        if (t.node.is_folder()) folders.push_back(t.node);
        if (!t.node.is_root()) nodes.push_back(t.node);
        walk(t.children);
      }
    };
    walk(store.Tree());
    const int op = static_cast<int>(rng_() % 10);
    const Node& folder = Pick(folders);
    int64_t id = 0;
    if (op < 3 || nodes.empty()) {
      const int n = static_cast<int>(rng_() % 12);
      if (store.AddBookmark(folder.id, static_cast<int>(rng_() % 4) - 1, "Site " + std::to_string(n),
                            "https://site" + std::to_string(n) + ".test/", &id) == Status::kOk) {
        store.SetSyncIdentity(id, NewGuidish(), 0);
      }
    } else if (op < 4) {
      if (store.AddFolder(folder.id, -1, "Folder " + std::to_string(rng_() % 5), &id) == Status::kOk) {
        store.SetSyncIdentity(id, NewGuidish(), 0);
      }
    } else if (op < 6) {
      const Node& n = Pick(nodes);
      store.Update(n.id, "Title " + std::to_string(rng_() % 7), std::nullopt);
    } else if (op < 8) {
      const Node& n = Pick(nodes);
      store.Move({n.id}, folder.id, static_cast<int>(rng_() % 5) - 1);
    } else if (op < 9) {
      store.Remove({Pick(nodes).id});
    } else {
      std::vector<Node> trash = store.RecentlyDeleted();
      if (!trash.empty()) store.Restore({Pick(trash).id});
    }
    d.BookmarksChanged();
  }

  std::string NewGuidish() {
    const std::string h = HexEncode(RandomBytes(16));
    return h.substr(0, 8) + "-" + h.substr(8, 4) + "-4" + h.substr(13, 3) + "-8" + h.substr(17, 3) + "-" + h.substr(20, 12);
  }

  void HistoryOp(Device& d) {
    const std::string url = "https://h" + std::to_string(rng_() % 6) + ".test/p";
    const int op = static_cast<int>(rng_() % 20);
    if (op < 13) {
      d.History().RecordVisit(url, static_cast<history::Transition>(rng_() % 4), d.clock().wall());
    } else if (op < 16) {
      d.History().SetTitle(url, "Title " + std::to_string(rng_() % 5));
    } else if (op < 18) {
      d.History().DeleteUrl(url);
    } else if (op < 19) {
      d.History().DeleteHost("h" + std::to_string(rng_() % 6) + ".test");
    } else {
      const int64_t now = d.clock().wall();
      d.History().DeleteRange(now - 600'000, now);
    }
    d.HistoryChanged();
  }

  void SettingOp(Device& d) {
    static const std::vector<std::string> themes = {"system", "light", "dark"};
    switch (rng_() % 4) {
      case 0: d.prefs().Set("appearance.theme", Pick(themes)); break;
      case 1: d.prefs().Set("appearance.stickyNewTab", rng_() % 2 == 0); break;
      case 2: d.prefs().Set("window.sidebarWidth", static_cast<int64_t>(200 + rng_() % 100)); break;
      default: d.prefs().Set("memory.sleepAfter", std::string(rng_() % 2 ? "1h" : "never")); break;
    }
    d.Pump();
  }

  void PasswordOp(Device& d) {
    FakePasswords& p = d.passwords();
    std::vector<std::string> live;
    for (const auto& [id, e] : p.entries) {
      if (!e.deleted) live.push_back(id);
    }
    const int op = static_cast<int>(rng_() % 10);
    const int64_t now = d.clock().wall();
    if (op < 3 || live.empty()) {
      p.Add("https://site" + std::to_string(rng_() % 4) + ".test", "user", "pw" + std::to_string(rng_() % 100), now);
    } else if (op < 6) {
      p.SetPassword(Pick(live), "pw" + std::to_string(rng_() % 100), now);
    } else if (op < 9) {
      p.SetNotes(Pick(live), "notes " + std::to_string(rng_() % 10), now);
    } else {
      p.Delete(Pick(live), now);
    }
    d.Pump();
  }

  void TabsOp(Device& d) {
    session::SessionData data;
    const int windows = 1 + static_cast<int>(rng_() % 2);
    for (int w = 0; w < windows; ++w) {
      session::SavedWindow win;
      const int tabs = 1 + static_cast<int>(rng_() % 4);
      for (int t = 0; t < tabs; ++t) win.tabs.push_back(Tab("https://t" + std::to_string(rng_() % 9) + ".test/", "T"));
      win.active_index = static_cast<int>(rng_() % static_cast<uint64_t>(tabs));
      data.windows.push_back(win);
    }
    d.session().data = data;
    d.session().Changed();
    d.Pump();
  }

  void ProfileOp(Device& d) {
    profiles::ProfileStore& store = d.profiles().store();
    const int64_t id = store.profiles()[rng_() % store.profiles().size()].id;
    static const std::vector<std::string> colors = {"indigo", "blue", "teal", "green"};
    if (rng_() % 2) {
      store.Update(id, "Name " + std::to_string(rng_() % 6), std::nullopt, std::nullopt);
    } else {
      store.Update(id, std::nullopt, Pick(colors), std::nullopt);
    }
    d.Pump();
  }

  std::mt19937_64 rng_;
  World world_;
};

// Everything every device should agree on once all are synced.
void ExpectConverged(World& w, uint64_t seed) {
  SCOPED_TRACE("seed " + std::to_string(seed));
  Device& ref = w[0];
  const std::string tree = BookmarkTreeText(ref);
  const auto visits = Visits(ref);
  std::map<std::string, std::string> passwords_ref;
  for (const auto& [id, e] : ref.passwords().entries) {
    passwords_ref[id] = e.deleted ? "<deleted>" : e.password + "|" + e.notes + "|" + std::to_string(e.history.size());
  }
  auto profile_view = [](Device& d) {
    std::vector<std::string> out;
    for (const profiles::Profile& p : d.profiles().store().profiles()) {
      if (!p.sync_id.empty()) out.push_back(p.sync_id + ":" + p.color);
    }
    return out;
  };
  for (auto& dp : w.devices) {
    Device& d = *dp;
    SCOPED_TRACE("device " + std::to_string(d.index()));
    EXPECT_EQ(BookmarkTreeText(d), tree);
    EXPECT_EQ(Visits(d), visits);
    for (const char* key : {"appearance.theme", "appearance.stickyNewTab", "memory.sleepAfter"}) {
      EXPECT_EQ(ValueToJson(*d.prefs().Find(key)), ValueToJson(*ref.prefs().Find(key))) << key;
    }
    std::map<std::string, std::string> pw;
    for (const auto& [id, e] : d.passwords().entries) {
      pw[id] = e.deleted ? "<deleted>" : e.password + "|" + e.notes + "|" + std::to_string(e.history.size());
    }
    EXPECT_EQ(pw, passwords_ref);
    EXPECT_EQ(profile_view(d), profile_view(ref));
    // Other devices' tabs are their current ones.
    for (const RemoteDeviceTabs& other : TabsFromOtherDevices(d.profile_key())) {
      const int owner = other.device_id.back() - '0';
      size_t expected = 0;
      for (const auto& win : w[owner].session().data.windows) expected += win.tabs.size();
      size_t got = 0;
      for (const auto& win : other.tabs.windows) got += win.tabs.size();
      EXPECT_EQ(got, expected) << "tabs of " << other.device_id;
    }
  }
  // Device-local keys never reached the server.
  for (const auto& [key, r] : w.server.Records("settings")) EXPECT_TRUE(IsSyncedSettingKey(key)) << key;
  // Server bookmark records match every device's tree (no live record left unshown).
  for (const auto& [id, r] : w.server.Records("bookmarks")) {
    pb::PlainRecord rec;
    ASSERT_TRUE(pb::Decode(r.payload, &rec));
    EXPECT_EQ(rec.deleted, r.deleted);
    if (!rec.deleted) EXPECT_NE(tree.find(id), std::string::npos) << id;
  }
}

void RunSimulations(uint64_t first_seed, int seeds, int devices, int steps) {
  int total_conflicts = 0;
  int writes = 0;
  for (uint64_t seed = first_seed; seed < first_seed + static_cast<uint64_t>(seeds); ++seed) {
    Simulation sim(seed, devices);
    sim.Run(steps);
    ASSERT_TRUE(sim.world().Settle()) << "seed " << seed << " did not settle";
    ExpectConverged(sim.world(), seed);
    for (auto& d : sim.world().devices) {
      total_conflicts += d->conflicts;
      EXPECT_EQ(d->missing_done, 0);
    }
    writes += sim.world().server.writes();
    if (::testing::Test::HasFailure()) break;
  }
  std::printf("[ sim      ] %d seeds x %d devices x %d steps: %d server writes, %d conflicts merged\n", seeds, devices,
              steps, writes, total_conflicts);
  // The interleavings do produce conflicts (otherwise the test proves little).
  EXPECT_GT(total_conflicts, 0);
}

TEST(SyncSimulation, RandomInterleavingsConvergeThreeDevices) { RunSimulations(1, 30, 3, 300); }

TEST(SyncSimulation, RandomInterleavingsConvergeFiveDevices) { RunSimulations(1001, 8, 5, 400); }

}  // namespace
}  // namespace veyra::sync::sim
