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
#include <sstream>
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
    server.set_clock(&now);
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

// New nodes get a GUID from the seeded ID generator (SeedIdsForTesting) instead of the store's own
// random one, so every run of a test uploads in the same order (reproducible).
int64_t AddUrl(Device& d, int64_t parent, const std::string& title, const std::string& url, int index = -1) {
  int64_t id = 0;
  EXPECT_EQ(d.Bookmarks().AddBookmark(parent, index, title, url, &id), Status::kOk);
  EXPECT_EQ(d.Bookmarks().SetSyncIdentity(id, NewBookmarkGuid(), 0), Status::kOk);
  d.BookmarksChanged();
  return id;
}
int64_t AddFolder(Device& d, int64_t parent, const std::string& title) {
  int64_t id = 0;
  EXPECT_EQ(d.Bookmarks().AddFolder(parent, -1, title, &id), Status::kOk);
  EXPECT_EQ(d.Bookmarks().SetSyncIdentity(id, NewBookmarkGuid(), 0), Status::kOk);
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

TEST(SyncBookmarks, UnavailableDatabaseIsRetriedLater) {
  World w(2);
  ASSERT_TRUE(w.Settle());
  const int64_t b = AddUrl(w[0], bookmarks::kBookmarksBarId, "Page", "https://page.test/");
  const std::string guid = GuidOf(w[0], b);
  w[0].SyncAll();
  w[1].bookmark_access().available = false;
  const uint64_t seq = w[1].last_seq("bookmarks");
  w[1].Sync("bookmarks");
  w[1].Sync("bookmarks");
  EXPECT_EQ(w[1].not_applied, 2);
  EXPECT_EQ(w[1].last_seq("bookmarks"), seq);  // the cursor did not move
  EXPECT_FALSE(ByGuid(w[1], guid));
  // Meanwhile the bookmark is edited.
  w.Tick(1000);
  EXPECT_EQ(w[0].Bookmarks().Update(b, std::string("Edited"), std::nullopt), Status::kOk);
  w[0].BookmarksChanged();
  w[0].SyncAll();
  w[1].bookmark_access().available = true;
  ASSERT_TRUE(w.Settle());
  ASSERT_TRUE(ByGuid(w[1], guid));
  EXPECT_EQ(ByGuid(w[1], guid)->title, "Edited");
  EXPECT_EQ(BookmarkTreeText(w[0]), BookmarkTreeText(w[1]));
  EXPECT_EQ(w[1].missing_done, 0);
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

// Keys of the stored delete rules (rule IDs, or "c..." content keys of old-format rules).
std::vector<std::string> RuleKeys(Device& d) {
  std::vector<std::string> out;
  auto s = d.history_db().Prepare("SELECT rule_id FROM sync_rules ORDER BY rule_id;");
  while (s && s->Step()) out.push_back(s->ColumnText(0));
  return out;
}

TEST(SyncHistory, NewDeleteRulesCarryTheirRuleId) {
  World w(2);
  const std::string url = "https://site.test/page";
  w[0].History().RecordVisit(url, history::Transition::kLink, w.now);
  w[0].HistoryChanged();
  ASSERT_TRUE(w.Settle());
  ASSERT_EQ(Visits(w[1]).size(), 1u);
  w.Tick(1000);
  ASSERT_TRUE(w[0].History().DeleteUrl(url));
  w[0].HistoryChanged();
  ASSERT_TRUE(w.Settle());
  const auto& rules = w.server.Records("history_deletes");
  ASSERT_EQ(rules.size(), 1u);
  pb::PlainRecord r;
  ASSERT_TRUE(pb::Decode(rules.begin()->second.payload, &r));
  ASSERT_TRUE(r.history_delete);
  const std::string id = r.history_delete->rule_id;
  EXPECT_TRUE(IsHexId(id)) << id;
  EXPECT_EQ(rules.begin()->first, id);  // the record's natural ID
  EXPECT_EQ(RuleKeys(w[0]), std::vector<std::string>{id});
  EXPECT_EQ(RuleKeys(w[1]), std::vector<std::string>{id});
  EXPECT_TRUE(Visits(w[1]).empty());
  // The rule arrives again (reset and full resync, as after a key rotation: device 0 re-uploads
  // its own rules): not stored twice.
  w.server.Reset("history_deletes");
  for (auto& d : w.devices) d->ForceFullResync("history_deletes");
  ASSERT_TRUE(w.Settle());
  EXPECT_EQ(w.server.Records("history_deletes").size(), 1u);
  EXPECT_EQ(RuleKeys(w[0]), std::vector<std::string>{id});
  EXPECT_EQ(RuleKeys(w[1]), std::vector<std::string>{id});
}

TEST(SyncHistory, OldDeleteRulesWithoutRuleIdAreStillApplied) {
  World w(2);
  const std::string url = "https://site.test/page";
  for (int i = 0; i < 3; ++i) {
    w[0].History().RecordVisit(url, history::Transition::kLink, w.now);
    w.Tick(1000);
  }
  w[0].HistoryChanged();
  ASSERT_TRUE(w.Settle());
  ASSERT_EQ(Visits(w[1]).size(), 3u);
  // A rule from a client before rule_id existed, twice under different record IDs (two old
  // clients made the same delete).
  pb::PlainRecord old;
  old.schema = 1;
  old.hlc = HlcFromMs(w.now);
  old.device_id = "old-client";
  pb::HistoryDeleteRule& rule = old.history_delete.emplace();
  rule.kind = pb::HistoryDeleteRule::kUrl;
  rule.url = url;
  rule.to_us = (w.now + 1) * 1000;
  rule.created_hlc = old.hlc;
  FakeServer::Record cur;
  ASSERT_TRUE(w.server.Put("history_deletes", "0123456789abcdef0123456789abcdef", 0, pb::Encode(old), false, &cur));
  ASSERT_TRUE(w.server.Put("history_deletes", "fedcba9876543210fedcba9876543210", 0, pb::Encode(old), false, &cur));
  ASSERT_TRUE(w.Settle());
  EXPECT_TRUE(Visits(w[0]).empty());
  EXPECT_TRUE(Visits(w[1]).empty());
  for (auto& d : w.devices) {
    const std::vector<std::string> keys = RuleKeys(*d);
    ASSERT_EQ(keys.size(), 1u);  // identified by content: one rule
    EXPECT_EQ(keys[0][0], 'c') << keys[0];
  }
  // Nobody re-uploads it (not their own rule), and the records are unchanged.
  ASSERT_EQ(w.server.Records("history_deletes").size(), 2u);
  for (const auto& [id, r] : w.server.Records("history_deletes")) EXPECT_EQ(r.version, 1u) << id;
  pb::PlainRecord page;
  ASSERT_TRUE(pb::Decode(w.server.Records("history").at(url).payload, &page));
  EXPECT_TRUE(page.history->visits.empty());
  // A visit after the rule is kept.
  w.Tick(1000);
  w[1].History().RecordVisit(url, history::Transition::kTyped, w[1].clock().wall());
  w[1].HistoryChanged();
  ASSERT_TRUE(w.Settle());
  EXPECT_EQ(Visits(w[0]).size(), 1u);
  EXPECT_EQ(Visits(w[0]), Visits(w[1]));
}

TEST(SyncHistory, UnavailableDatabaseIsRetriedLater) {
  World w(2);
  ASSERT_TRUE(w.Settle());
  const std::string url = "https://site.test/page";
  w[0].History().RecordVisit(url, history::Transition::kLink, w.now);
  w[0].HistoryChanged();
  w[0].SyncAll();
  w[1].history_access().available = false;
  const uint64_t seq = w[1].last_seq("history");
  w[1].Sync("history");
  EXPECT_GT(w[1].not_applied, 0);
  EXPECT_EQ(w[1].last_seq("history"), seq);
  EXPECT_TRUE(Visits(w[1]).empty());
  w[1].history_access().available = true;
  ASSERT_TRUE(w.Settle());
  EXPECT_EQ(Visits(w[1]).size(), 1u);
  EXPECT_EQ(Visits(w[0]), Visits(w[1]));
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
                        "ambient.duckMode", "bookmarks.showBar", "downloads.askWhere", "window.sidebarExpandOnHover",
                        "tabs.linkClick"}) {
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

constexpr int64_t kDay = 24LL * 3600 * 1000;

std::set<std::string> HistoryOf(const passwords::SyncedPassword& e) {
  std::set<std::string> out;
  for (const auto& h : e.history) out.insert(h.password);
  return out;
}

TEST(SyncPasswords, FirstSyncMergesTheSameLoginSavedOnSeveralDevices) {
  World w(3);
  // Saved on each device before sync was set up.
  const std::string a = w[0].passwords().AddUnsynced("https://login.test", "me", "old", w.now - 10 * kDay);
  const std::string b = w[1].passwords().AddUnsynced("https://login.test", "me", "newest", w.now - 1 * kDay, "note");
  const std::string other_user = w[1].passwords().AddUnsynced("https://login.test", "other", "x", w.now - 3 * kDay);
  const std::string c = w[2].passwords().AddUnsynced("https://login.test", "me", "middle", w.now - 5 * kDay);
  const std::string other_site = w[2].passwords().AddUnsynced("https://other.test", "me", "y", w.now - 3 * kDay);
  w[0].SyncAll();  // device 0 syncs first: its entry is the account's
  ASSERT_TRUE(w.Settle());
  for (auto& d : w.devices) {
    SCOPED_TRACE("device " + std::to_string(d->index()));
    const auto& entries = d->passwords().entries;
    ASSERT_TRUE(entries.count(a));
    const passwords::SyncedPassword& e = entries.at(a);
    EXPECT_FALSE(e.deleted);
    EXPECT_EQ(e.password, "newest");  // the newest password wins ...
    EXPECT_EQ(HistoryOf(e), (std::set<std::string>{"old", "middle"}));  // ... the others are in history
    EXPECT_EQ(e.notes, "note");
    EXPECT_EQ(e.created_ms, w.now - 10 * kDay);
    int same_login = 0;
    for (const std::string& id : d->passwords().Live()) {
      const auto& l = entries.at(id);
      same_login += l.origin == "https://login.test" && l.username == "me" ? 1 : 0;
    }
    EXPECT_EQ(same_login, 1);
    EXPECT_EQ(d->passwords().Live().size(), 3u);
    EXPECT_TRUE(entries.count(other_user) && !entries.at(other_user).deleted);
    EXPECT_TRUE(entries.count(other_site) && !entries.at(other_site).deleted);
  }
  // The folded entries are gone locally, and their IDs never reached the server.
  EXPECT_TRUE(w[1].passwords().entries.at(b).deleted);
  EXPECT_TRUE(w[2].passwords().entries.at(c).deleted);
  EXPECT_FALSE(w.server.Records("passwords").count(b));
  EXPECT_FALSE(w.server.Records("passwords").count(c));
  EXPECT_EQ(w.server.Records("passwords").size(), 3u);
  // A full resync later (reset and key rotation) does not upload them either.
  w.server.Reset("passwords");
  for (auto& d : w.devices) d->ForceFullResync("passwords");
  ASSERT_TRUE(w.Settle());
  EXPECT_FALSE(w.server.Records("passwords").count(b));
  EXPECT_FALSE(w.server.Records("passwords").count(c));
  EXPECT_EQ(w.server.Records("passwords").size(), 3u);
  // The merged entry syncs normally afterwards.
  w.Tick(1000);
  w[2].passwords().SetPassword(a, "later", w.now);
  ASSERT_TRUE(w.Settle());
  for (auto& d : w.devices) EXPECT_EQ(d->passwords().entries.at(a).password, "later");
}

TEST(SyncPasswords, FirstSyncDedupeKeepsTheAccountPasswordWhenTheLocalOneIsOlder) {
  World w(2);
  const std::string a = w[0].passwords().AddUnsynced("https://login.test", "me", "account", w.now - 1 * kDay, "n0");
  const std::string b = w[1].passwords().AddUnsynced("https://login.test", "me", "local", w.now - 9 * kDay);
  w[0].SyncAll();
  ASSERT_TRUE(w.Settle());
  for (auto& d : w.devices) {
    const passwords::SyncedPassword& e = d->passwords().entries.at(a);
    EXPECT_EQ(e.password, "account");
    EXPECT_EQ(e.notes, "n0");  // empty local notes do not replace them
    EXPECT_EQ(HistoryOf(e), std::set<std::string>{"local"});
    EXPECT_EQ(d->passwords().Live().size(), 1u);
  }
  EXPECT_TRUE(w[1].passwords().entries.at(b).deleted);
  EXPECT_EQ(w.server.Records("passwords").size(), 1u);
}

TEST(SyncPasswords, UnavailableVaultIsRetriedAndNothingIsLost) {
  World w(2);
  const std::string p1 = w[0].passwords().Add("https://a.test", "me", "p1", w.now);
  const std::string p2 = w[0].passwords().Add("https://b.test", "me", "p2", w.now);
  w[0].SyncAll();
  // Device 1 has a login of its own (saved before sync) and no password manager yet.
  const std::string mine = w[1].passwords().AddUnsynced("https://c.test", "me", "p3", w.now);
  w[1].passwords_available = false;
  w[1].Sync("passwords");
  EXPECT_EQ(w[1].not_applied, 1);
  EXPECT_EQ(w[1].last_seq("passwords"), 0u);
  EXPECT_FALSE(w[1].passwords().entries.count(p1));
  // Meanwhile device 0 edits one and deletes the other.
  w.Tick(1000);
  w[0].passwords().SetPassword(p1, "p1b", w.now);
  w[0].passwords().Delete(p2, w.now);
  w[0].SyncAll();
  // The source is back but its vault is locked: GetAll returns nothing and every write fails.
  w[1].passwords_available = true;
  w[1].passwords().locked = true;
  w[1].Sync("passwords");
  EXPECT_EQ(w[1].not_applied, 2);
  EXPECT_EQ(w[1].last_seq("passwords"), 0u);
  EXPECT_FALSE(w.server.Records("passwords").count(mine));  // CollectAll waits for a complete first sync
  // Unlocked: everything arrives, and device 1's own login is uploaded.
  w[1].passwords().locked = false;
  ASSERT_TRUE(w.Settle());
  const auto& e1 = w[1].passwords().entries;
  ASSERT_TRUE(e1.count(p1));
  EXPECT_EQ(e1.at(p1).password, "p1b");
  EXPECT_EQ(HistoryOf(e1.at(p1)), std::set<std::string>{"p1"});
  ASSERT_TRUE(e1.count(p2));
  EXPECT_TRUE(e1.at(p2).deleted);
  ASSERT_TRUE(w[0].passwords().entries.count(mine));
  EXPECT_EQ(w[0].passwords().entries.at(mine).password, "p3");
  EXPECT_EQ(w[1].missing_done, 0);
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

// PRF-003: profile pictures (SyncProfile.picture = 7, per-field LWW like the name).
std::string PictureUrl(char fill, size_t size = 3000) {
  std::string bytes = std::string("RIFF") + std::string("\x10\x00\x00\x00", 4) + "WEBPVP8 ";
  bytes.resize(size, fill);
  static constexpr char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string b64;
  size_t i = 0;
  for (; i + 2 < bytes.size(); i += 3) {
    const uint32_t n = (static_cast<uint32_t>(static_cast<uint8_t>(bytes[i])) << 16) |
                       (static_cast<uint32_t>(static_cast<uint8_t>(bytes[i + 1])) << 8) |
                       static_cast<uint8_t>(bytes[i + 2]);
    for (int k = 18; k >= 0; k -= 6) b64 += kAlphabet[(n >> k) & 63];
  }
  const size_t rest = bytes.size() - i;
  if (rest > 0) {
    uint32_t n = static_cast<uint32_t>(static_cast<uint8_t>(bytes[i])) << 16;
    if (rest == 2) n |= static_cast<uint32_t>(static_cast<uint8_t>(bytes[i + 1])) << 8;
    b64 += kAlphabet[(n >> 18) & 63];
    b64 += kAlphabet[(n >> 12) & 63];
    b64 += rest == 2 ? kAlphabet[(n >> 6) & 63] : '=';
    b64 += '=';
  }
  return "data:image/webp;base64," + b64;
}

// Two linked devices with a synced "Work" profile; returns its sync ID.
std::string SetUpTwoDevicesWithWork(FakeServer& server, std::vector<std::unique_ptr<Device>>& devices, int64_t* now,
                                    int64_t* work_id_a) {
  devices.push_back(std::make_unique<Device>(0, &server, now, 0));
  devices.push_back(std::make_unique<Device>(1, &server, now, 0));
  profiles::Profile work;
  EXPECT_EQ(devices[0]->profiles().store().Create("Work", "teal", "", *now, nullptr, &work), profiles::Error::kNone);
  *work_id_a = work.id;
  for (auto& d : devices) d->StartAll();
  ProfileMapping first;
  first.link_other_profiles = true;
  SetFirstSyncProfileMapping(first);
  devices[0]->Sync("profiles");
  devices[1]->Sync("profiles");
  EXPECT_TRUE(Settle(devices));
  return devices[0]->profiles().store().Find(work.id)->sync_id;
}

TEST(SyncProfiles, PictureSetReplaceRemoveAcrossDevices) {
  int64_t now = 1'800'000'000'000;
  FakeServer server;
  std::vector<std::unique_ptr<Device>> devices;
  int64_t wa = 0;
  const std::string work_id = SetUpTwoDevicesWithWork(server, devices, &now, &wa);
  Device& a = *devices[0];
  Device& b = *devices[1];
  ASSERT_TRUE(IsValidSyncId(work_id));
  const profiles::Profile* bw = b.profiles().store().FindBySyncId(work_id);
  ASSERT_TRUE(bw);
  const int64_t wb = bw->id;
  EXPECT_TRUE(bw->picture.empty());
  // A record without a picture carries no picture field at all (what 0.2.5 clients wrote).
  {
    pb::PlainRecord r;
    ASSERT_TRUE(pb::Decode(server.Records("profiles").at(work_id).payload, &r));
    EXPECT_FALSE(r.profile->picture.has_value());
  }

  // Set on A -> B.
  const std::string p1 = PictureUrl('1');
  ASSERT_EQ(a.profiles().store().SetPicture(wa, p1), profiles::Error::kNone);
  a.Pump();
  ASSERT_TRUE(Settle(devices));
  EXPECT_EQ(b.profiles().store().Find(wb)->picture, p1);
  EXPECT_EQ(b.profiles().store().Find(wb)->name, "Work");
  const size_t record_bytes = server.Records("profiles").at(work_id).payload.size();
  EXPECT_LT(record_bytes, p1.size() + 400);  // one copy of the picture plus the other fields

  // Replace on B -> A; a rename on A at the same time keeps both (per-field LWW).
  now += 1000;
  const std::string p2 = PictureUrl('2', 5000);
  ASSERT_EQ(b.profiles().store().SetPicture(wb, p2), profiles::Error::kNone);
  ASSERT_EQ(a.profiles().store().Update(wa, std::string("Job"), std::nullopt, std::nullopt), profiles::Error::kNone);
  a.Pump();
  b.Pump();
  ASSERT_TRUE(Settle(devices));
  EXPECT_EQ(a.profiles().store().Find(wa)->picture, p2);
  EXPECT_EQ(b.profiles().store().Find(wb)->picture, p2);
  EXPECT_EQ(b.profiles().store().Find(wb)->name, "Job");

  // Concurrent replace on both: the later write wins on both devices.
  now += 1000;
  ASSERT_EQ(a.profiles().store().SetPicture(wa, PictureUrl('a')), profiles::Error::kNone);
  a.Pump();
  now += 1000;
  ASSERT_EQ(b.profiles().store().SetPicture(wb, PictureUrl('b')), profiles::Error::kNone);
  b.Pump();
  ASSERT_TRUE(Settle(devices));
  EXPECT_EQ(a.profiles().store().Find(wa)->picture, PictureUrl('b'));
  EXPECT_EQ(b.profiles().store().Find(wb)->picture, PictureUrl('b'));

  // Remove on A -> B (an empty value with a newer stamp).
  now += 1000;
  ASSERT_EQ(a.profiles().store().SetPicture(wa, ""), profiles::Error::kNone);
  a.Pump();
  ASSERT_TRUE(Settle(devices));
  EXPECT_TRUE(b.profiles().store().Find(wb)->picture.empty());
  {
    pb::PlainRecord r;
    ASSERT_TRUE(pb::Decode(server.Records("profiles").at(work_id).payload, &r));
    ASSERT_TRUE(r.profile->picture.has_value());
    EXPECT_EQ(r.profile->picture->value, "");
  }

  // Set again on B; a profile created from the account on a third device arrives with its picture.
  now += 1000;
  ASSERT_EQ(b.profiles().store().SetPicture(wb, p1), profiles::Error::kNone);
  b.Pump();
  ASSERT_TRUE(Settle(devices));
  ASSERT_EQ(a.profiles().store().Find(wa)->picture, p1);
  devices.push_back(std::make_unique<Device>(2, &server, &now, 0));
  devices[2]->StartAll();
  ASSERT_TRUE(Settle(devices));
  const profiles::Profile* cw = devices[2]->profiles().store().FindBySyncId(work_id);
  ASSERT_TRUE(cw);
  EXPECT_EQ(cw->picture, p1);
  EXPECT_EQ(cw->name, "Job");
  const int64_t wc = cw->id;

  // A picture this device would refuse (wrong signature, e.g. from a buggy or hostile client) is not taken and
  // not echoed back; the local one stays.
  {
    const FakeServer::Record cur = server.Records("profiles").at(work_id);
    pb::PlainRecord r;
    ASSERT_TRUE(pb::Decode(cur.payload, &r));
    r.profile->picture = pb::LwwString{"data:image/svg+xml;base64,PHN2Zy8+", r.profile->picture->hlc + 1000000,
                                       "evil-device", {}};
    r.hlc = r.profile->picture->hlc;
    FakeServer::Record out;
    ASSERT_TRUE(server.Put("profiles", work_id, cur.version, pb::Encode(r), false, &out));
  }
  const uint64_t version = server.Records("profiles").at(work_id).version;
  ASSERT_TRUE(Settle(devices));
  EXPECT_EQ(a.profiles().store().Find(wa)->picture, p1);
  EXPECT_EQ(b.profiles().store().Find(wb)->picture, p1);
  EXPECT_EQ(devices[2]->profiles().store().Find(wc)->picture, p1);
  EXPECT_EQ(server.Records("profiles").at(work_id).version, version);  // nothing echoed
}

// Compatibility with clients that do not know the picture field (0.2.5): they keep field 7 as an unknown field
// and write it back, so their edits never drop the picture; fields newer than this client are kept too.
TEST(SyncProfiles, PictureSurvivesClientsWithoutTheField) {
  int64_t now = 1'800'000'000'000;
  FakeServer server;
  std::vector<std::unique_ptr<Device>> devices;
  int64_t wa = 0;
  const std::string work_id = SetUpTwoDevicesWithWork(server, devices, &now, &wa);
  Device& a = *devices[0];
  Device& b = *devices[1];
  const std::string pic = PictureUrl('p');
  ASSERT_EQ(a.profiles().store().SetPicture(wa, pic), profiles::Error::kNone);
  a.Pump();
  ASSERT_TRUE(Settle(devices));

  // What a 0.2.5 client sees: the picture is an unknown field of SyncProfile (raw tag 7, length, LwwString).
  const FakeServer::Record cur = server.Records("profiles").at(work_id);
  pb::PlainRecord seen;
  ASSERT_TRUE(pb::Decode(cur.payload, &seen));
  ASSERT_TRUE(seen.profile->picture.has_value());
  const std::string lww = pb::EncodeLww(*seen.profile->picture);
  std::string raw7 = "\x3a";  // field 7, wire type 2
  for (size_t n = lww.size(); ; n >>= 7) {
    if (n < 0x80) {
      raw7 += static_cast<char>(n);
      break;
    }
    raw7 += static_cast<char>((n & 0x7f) | 0x80);
  }
  raw7 += lww;
  pb::PlainRecord old = seen;
  old.profile->picture.reset();
  old.profile->unknown = raw7;
  // The old encoder writes the unknown bytes after its known fields: the same bytes the new one writes.
  EXPECT_EQ(pb::EncodeToString(old), pb::EncodeToString(seen));
  // Plus a field from a client newer than this one (SyncProfile field 15, a string).
  const std::string raw15 = std::string("\x7a\x05", 2) + "hello";

  // The old client renames the profile later: its record is the one it decoded, with a newer name and stamp.
  const uint64_t later = seen.hlc + 1'000'000;
  old.profile->name = pb::LwwString{"Renamed on 0.2.5", later, "old-device", {}};
  old.profile->unknown += raw15;
  old.hlc = later;
  old.device_id = "old-device";
  FakeServer::Record out;
  ASSERT_TRUE(server.Put("profiles", work_id, cur.version, pb::Encode(old), false, &out));

  ASSERT_TRUE(Settle(devices));
  const profiles::Profile* bw = b.profiles().store().FindBySyncId(work_id);
  ASSERT_TRUE(bw);
  EXPECT_EQ(a.profiles().store().Find(wa)->name, "Renamed on 0.2.5");
  EXPECT_EQ(bw->name, "Renamed on 0.2.5");
  EXPECT_EQ(a.profiles().store().Find(wa)->picture, pic);
  EXPECT_EQ(bw->picture, pic);

  // A later picture change here keeps the newer client's field 15 on the server.
  now += 1000;
  ASSERT_EQ(b.profiles().store().SetPicture(bw->id, ""), profiles::Error::kNone);
  b.Pump();
  ASSERT_TRUE(Settle(devices));
  pb::PlainRecord after;
  ASSERT_TRUE(pb::Decode(server.Records("profiles").at(work_id).payload, &after));
  EXPECT_EQ(after.profile->unknown, raw15);
  ASSERT_TRUE(after.profile->picture.has_value());
  EXPECT_EQ(after.profile->picture->value, "");
  EXPECT_TRUE(a.profiles().store().Find(wa)->picture.empty());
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
    // Logins saved before sync was set up, often the same login on several devices (first-sync
    // dedupe at whichever moment each device first downloads the passwords).
    for (auto& d : world_.devices) {
      for (int i = 0; i < 2; ++i) {
        const int64_t at = world_.now - static_cast<int64_t>(rng_() % 1000) * 60'000;
        d->passwords().AddUnsynced("https://site" + std::to_string(rng_() % 4) + ".test", "user",
                                   "pre" + std::to_string(rng_() % 100), at, rng_() % 2 ? "pre notes" : "");
      }
    }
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
    const uint64_t what = rng_() % 3;
    if (what == 0) {
      store.Update(id, "Name " + std::to_string(rng_() % 6), std::nullopt, std::nullopt);
    } else if (what == 1) {
      store.Update(id, std::nullopt, Pick(colors), std::nullopt);
    } else {
      const uint64_t pic = rng_() % 3;  // remove, or one of two pictures
      store.SetPicture(id, pic == 0 ? std::string() : PictureUrl(pic == 1 ? 'x' : 'y', 600));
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
  // Entries folded into another by the first-sync dedupe are local tombstones that never synced.
  auto password_view = [](Device& d) {
    std::map<std::string, std::string> out;
    for (const auto& [id, e] : d.passwords().entries) {
      if (e.deleted && e.sync_meta.empty()) continue;
      out[id] = e.deleted ? "<deleted>" : e.password + "|" + e.notes + "|" + std::to_string(e.history.size());
    }
    return out;
  };
  const std::map<std::string, std::string> passwords_ref = password_view(ref);
  auto profile_view = [](Device& d) {
    std::vector<std::string> out;
    for (const profiles::Profile& p : d.profiles().store().profiles()) {
      if (!p.sync_id.empty()) out.push_back(p.sync_id + ":" + p.color + ":" + p.picture);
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
    EXPECT_EQ(password_view(d), passwords_ref);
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
  int folded = 0;
  for (uint64_t seed = first_seed; seed < first_seed + static_cast<uint64_t>(seeds); ++seed) {
    Simulation sim(seed, devices);
    sim.Run(steps);
    ASSERT_TRUE(sim.world().Settle()) << "seed " << seed << " did not settle";
    ExpectConverged(sim.world(), seed);
    for (auto& d : sim.world().devices) {
      total_conflicts += d->conflicts;
      EXPECT_EQ(d->missing_done, 0);
      for (const auto& [id, e] : d->passwords().entries) folded += e.deleted && e.sync_meta.empty() ? 1 : 0;
    }
    writes += sim.world().server.writes();
    if (::testing::Test::HasFailure()) break;
  }
  std::printf("[ sim      ] %d seeds x %d devices x %d steps: %d server writes, %d conflicts merged, %d local-only password tombstones (dedupe folds, deletes before the first sync)\n",
              seeds, devices, steps, writes, total_conflicts, folded);
  // The interleavings do produce conflicts and first-sync dedupes (otherwise the test proves little).
  EXPECT_GT(total_conflicts, 0);
  EXPECT_GT(folded, 0);
}

TEST(SyncSimulation, RandomInterleavingsConvergeThreeDevices) { RunSimulations(1, 30, 3, 300); }

TEST(SyncSimulation, RandomInterleavingsConvergeFiveDevices) { RunSimulations(1001, 8, 5, 400); }

// Everything observable after a run: server records, every device's bookmark tree (GUIDs
// included), visits, passwords, counters.
std::string RunFingerprint(uint64_t seed, int devices, int steps) {
  Simulation sim(seed, devices);
  sim.Run(steps);
  EXPECT_TRUE(sim.world().Settle());
  std::string out = "writes " + std::to_string(sim.world().server.writes()) + "\n";
  for (const std::string& coll : Device::Collections()) {
    for (const auto& [id, r] : sim.world().server.Records(coll)) {
      out += coll + "/" + id + " v" + std::to_string(r.version) + " s" + std::to_string(r.seq) + (r.deleted ? " d " : " ") +
             HexEncode(std::string(r.payload.begin(), r.payload.end())) + "\n";
    }
  }
  for (auto& d : sim.world().devices) {
    out += "device " + std::to_string(d->index()) + " conflicts " + std::to_string(d->conflicts) + "\n" +
           BookmarkTreeText(*d);
    for (const auto& [url, t] : Visits(*d)) out += url + " " + std::to_string(t) + "\n";
    for (const auto& [id, e] : d->passwords().entries) out += id + " " + e.password + " " + e.notes + "\n";
  }
  return out;
}

TEST(SyncSimulation, SameSeedSameRun) {
  const std::string first = RunFingerprint(7, 3, 250);
  const std::string second = RunFingerprint(7, 3, 250);
  if (first != second) {
    // Report the first differing line, not two multi-kilobyte dumps.
    std::istringstream a(first), b(second);
    std::string la, lb;
    int line = 0;
    while (true) {
      const bool ha = static_cast<bool>(std::getline(a, la));
      const bool hb = static_cast<bool>(std::getline(b, lb));
      ++line;
      if (!ha && !hb) break;
      if (la != lb || ha != hb) {
        ADD_FAILURE() << "runs differ at line " << line << "\n  first:  " << la.substr(0, 300)
                      << "\n  second: " << lb.substr(0, 300);
        break;
      }
    }
  }
  EXPECT_NE(first, RunFingerprint(8, 3, 250));
}

// ------------------------------------------------------------------ compaction, 410, long offline

// Syncs only |which| (the others stay offline) until they are quiet.
bool SettleSome(World& w, const std::vector<int>& which, int max_rounds = 30) {
  for (int i : which) w[i].online = true;
  for (int round = 0; round < max_rounds; ++round) {
    for (int i : which) w[i].SyncAll();
    bool quiet = true;
    for (int i : which) quiet = quiet && w[i].Idle() && w[i].CaughtUp();
    if (quiet) return true;
  }
  return false;
}

// Live state every device must agree on (tombstones a device never saw are left out: after a
// compaction a device that was away has no copy of them).
void ExpectSameLiveState(World& w) {
  auto live_passwords = [](Device& d) {
    std::map<std::string, std::string> out;
    for (const auto& [id, e] : d.passwords().entries) {
      if (!e.deleted) out[id] = e.origin + "|" + e.password + "|" + e.notes + "|" + std::to_string(e.history.size());
    }
    return out;
  };
  for (auto& d : w.devices) {
    SCOPED_TRACE("device " + std::to_string(d->index()));
    EXPECT_EQ(BookmarkTreeText(*d), BookmarkTreeText(w[0]));
    EXPECT_EQ(Visits(*d), Visits(w[0]));
    EXPECT_EQ(live_passwords(*d), live_passwords(w[0]));
    EXPECT_EQ(d->prefs().GetString("appearance.theme"), w[0].prefs().GetString("appearance.theme"));
  }
}

TEST(SyncResync, CompactionSendsADeviceBehindTheHorizonIntoAFullResync) {
  World w(3);
  const int64_t keep = AddUrl(w[0], bookmarks::kBookmarksBarId, "Keep", "https://keep.test/");
  const int64_t later = AddUrl(w[0], bookmarks::kBookmarksBarId, "Deleted later", "https://later.test/");
  const std::string keep_g = GuidOf(w[0], keep), later_g = GuidOf(w[0], later);
  const std::string pw = w[0].passwords().Add("https://login.test", "me", "p1", w.now);
  ASSERT_TRUE(w.Settle());
  // Device 2 goes away. The others add and delete things it never sees.
  w[2].online = false;
  w.Tick(kDay);
  const int64_t brief = AddUrl(w[0], bookmarks::kOtherBookmarksId, "Brief", "https://brief.test/");
  const std::string brief_g = GuidOf(w[0], brief);
  const std::string brief_pw = w[1].passwords().Add("https://brief.test", "me", "b", w.now);
  ASSERT_TRUE(SettleSome(w, {0, 1}));
  w.Tick(1000);
  EXPECT_EQ(w[0].Bookmarks().Remove({brief}), Status::kOk);
  w[0].BookmarksChanged();
  w[1].passwords().Delete(brief_pw, w.now);
  ASSERT_TRUE(SettleSome(w, {0, 1}));
  const int64_t cutoff = w.now + 1;  // compaction removes the tombstones written so far
  w.Tick(kDay);
  // A delete after the horizon: its tombstone stays, device 2 must still learn about it.
  EXPECT_EQ(w[1].Bookmarks().Remove({IdOf(w[1], later_g)}), Status::kOk);
  w[1].BookmarksChanged();
  ASSERT_TRUE(SettleSome(w, {0, 1}));
  // Device 2, offline: changes of its own.
  EXPECT_EQ(w[2].Bookmarks().Update(IdOf(w[2], keep_g), std::string("Keep (renamed offline)"), std::nullopt), Status::kOk);
  w[2].BookmarksChanged();
  const int64_t mine = AddUrl(w[2], bookmarks::kOtherBookmarksId, "Mine", "https://mine.test/");
  const std::string mine_g = GuidOf(w[2], mine);
  const std::string mine_pw = w[2].passwords().Add("https://mine.test", "me", "m", w.now);
  w[2].passwords().SetNotes(pw, "offline note", w.now);
  w[2].History().RecordVisit("https://visited.test/", history::Transition::kTyped, w[2].clock().wall());
  w[2].HistoryChanged();
  EXPECT_EQ(w.server.Compact("bookmarks", cutoff), 1);
  EXPECT_EQ(w.server.Compact("passwords", cutoff), 1);
  EXPECT_GT(w.server.PurgedSeq("bookmarks"), w[2].last_seq("bookmarks"));
  ASSERT_TRUE(w.Settle());
  EXPECT_EQ(w[2].resyncs, 2);                  // bookmarks and passwords
  EXPECT_EQ(w[0].resyncs + w[1].resyncs, 0);  // they had read past the removed tombstones
  ExpectSameLiveState(w);
  for (auto& d : w.devices) {
    SCOPED_TRACE("device " + std::to_string(d->index()));
    ASSERT_TRUE(ByGuid(*d, keep_g));
    EXPECT_EQ(ByGuid(*d, keep_g)->title, "Keep (renamed offline)");
    EXPECT_TRUE(ByGuid(*d, mine_g));
    EXPECT_FALSE(ByGuid(*d, later_g));  // the delete it had missed
    EXPECT_FALSE(ByGuid(*d, brief_g));  // never seen there, gone elsewhere
    const auto& e = d->passwords().entries;
    EXPECT_EQ(e.at(pw).notes, "offline note");
    EXPECT_EQ(e.at(mine_pw).password, "m");
    EXPECT_TRUE(!e.count(brief_pw) || e.at(brief_pw).deleted);
    EXPECT_EQ(Visits(*d).size(), 1u);
  }
  EXPECT_FALSE(w.server.Records("passwords").count(brief_pw));  // not brought back
}

TEST(SyncResync, EmptiedServerIsRefilledNotMirrored) {
  World w(3);
  AddUrl(w[0], bookmarks::kBookmarksBarId, "A", "https://a.test/");
  AddUrl(w[1], bookmarks::kOtherBookmarksId, "B", "https://b.test/");
  w[2].passwords().Add("https://c.test", "me", "c", w.now);
  ASSERT_TRUE(w.Settle());
  const size_t bookmarks_before = w.server.Records("bookmarks").size();
  const std::string tree = BookmarkTreeText(w[0]);
  // Reset sync on device 0 / a key rotation empties the server: device 0 and device 1 (keys
  // event) resync in full, device 2 (cursor at the head, no 410) just keeps syncing. Nobody
  // deletes what the server no longer has; the data comes back.
  w.server.Reset("bookmarks");
  w.server.Reset("passwords");
  for (int i : {0, 1}) {
    w[i].ForceFullResync("bookmarks");
    w[i].ForceFullResync("passwords");
  }
  ASSERT_TRUE(w.Settle());
  ExpectSameLiveState(w);
  EXPECT_EQ(BookmarkTreeText(w[2]), tree);
  EXPECT_EQ(w.server.Records("bookmarks").size(), bookmarks_before);
  EXPECT_EQ(w.server.Records("passwords").size(), 1u);
  for (auto& d : w.devices) EXPECT_EQ(d->passwords().Live().size(), 1u);
}

// SYNC_PROTOCOL 6 says a device offline > 120 days "merges instead of resurrecting". What the
// adapters actually do is pinned down here: items deleted elsewhere whose tombstones have expired
// everywhere (server compaction after 120 days, the devices' own tombstones: bookmarks after
// 120 days, the vault after 90) come back from the returning device's full resync, because
// "absent on the server" cannot mean "deleted" (a collection reset or key rotation also empties
// the server, and then devices must upload). Edits made meanwhile still win by HLC, and deletes
// whose evidence still exists (history delete rules live 180 days) still apply.
TEST(SyncResync, DeviceOfflineLongerThanTombstoneRetention) {
  World w(3);
  const int64_t x = AddUrl(w[0], bookmarks::kBookmarksBarId, "X", "https://x.test/");
  const int64_t y = AddUrl(w[0], bookmarks::kBookmarksBarId, "Y", "https://y.test/");
  const std::string xg = GuidOf(w[0], x), yg = GuidOf(w[0], y);
  const std::string p = w[0].passwords().Add("https://p.test", "me", "p", w.now);
  const std::string q = w[0].passwords().Add("https://q.test", "me", "q", w.now);
  const std::string url = "https://visited.test/page";
  w[0].History().RecordVisit(url, history::Transition::kLink, w.now);
  w[0].HistoryChanged();
  ASSERT_TRUE(w.Settle());
  ASSERT_EQ(Visits(w[2]).size(), 1u);
  w[2].online = false;  // away for 125 days
  w.Tick(kDay);
  EXPECT_EQ(w[0].Bookmarks().Remove({x}), Status::kOk);
  w[0].BookmarksChanged();
  w[0].passwords().Delete(p, w.now);
  w[1].passwords().SetPassword(q, "q2", w.now);
  ASSERT_TRUE(w[0].History().DeleteUrl(url));
  w[0].HistoryChanged();
  ASSERT_TRUE(SettleSome(w, {0, 1}));
  w.Tick(kDay);
  EXPECT_EQ(w[2].Bookmarks().Update(IdOf(w[2], yg), std::string("Y offline"), std::nullopt), Status::kOk);
  w[2].BookmarksChanged();
  w.Tick(98 * kDay);
  EXPECT_EQ(w[0].Bookmarks().Update(y, std::string("Y newer"), std::nullopt), Status::kOk);
  w[0].BookmarksChanged();
  ASSERT_TRUE(SettleSome(w, {0, 1}));
  w.Tick(22 * kDay);  // 122 days after the deletes
  for (int i : {0, 1}) {
    w[i].passwords().PurgeTombstones(w.now - 90 * kDay);  // the vault keeps tombstones 90 days
    w[i].BookmarksChanged();                              // a flush drops tombstone rows > 120 days
  }
  // Device 0 restarted meanwhile (the bookmarks feature empties Recently deleted after 30 days);
  // device 1 did not: X is still in its Recently deleted.
  w[0].Bookmarks().PurgeExpired();
  ASSERT_TRUE(w[1].Bookmarks().GetByGuid(xg) && w[1].Bookmarks().GetByGuid(xg)->deleted);
  ASSERT_TRUE(SettleSome(w, {0, 1}));
  EXPECT_GE(w.server.CompactAll(w.now - kTombstoneRetentionMs), 3);  // X, P and the history page
  w.Tick(3 * kDay);
  ASSERT_TRUE(w.Settle());
  EXPECT_GE(w[2].resyncs, 3);
  ExpectSameLiveState(w);
  for (auto& d : w.devices) {
    SCOPED_TRACE("device " + std::to_string(d->index()));
    // Resurrected: the returning device still had them and the tombstones are gone everywhere.
    ASSERT_TRUE(ByGuid(*d, xg));
    EXPECT_EQ(ByGuid(*d, xg)->title, "X");
    ASSERT_TRUE(d->passwords().entries.count(p));
    EXPECT_FALSE(d->passwords().entries.at(p).deleted);
    EXPECT_EQ(d->passwords().entries.at(p).password, "p");
    // Not resurrected: newer edits win, and the history delete rule (180 days) still applies.
    EXPECT_EQ(ByGuid(*d, yg)->title, "Y newer");
    EXPECT_EQ(d->passwords().entries.at(q).password, "q2");
    EXPECT_TRUE(Visits(*d).empty());
  }
}

}  // namespace
}  // namespace veyra::sync::sim
