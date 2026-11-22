// Covers: SHLD-004 (per-site toggle), SHLD-005 (global and per-site levels),
// SHLD-011 (custom allowlist / blocklist, validation), INC-007 (private
// windows at least "standard"), storage in shields.db.

#include "app/features/shields/core/site_policy.h"

#include <string>

#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra::shields;
using veyra::db::Database;

TEST(ShieldsSites, HostOfUrlAndSiteKey) {
  EXPECT_EQ(HostOfUrl("https://www.Example.com/path?q#f"), "www.example.com");
  EXPECT_EQ(HostOfUrl("http://user:pw@host.test:8080/x"), "host.test");
  EXPECT_EQ(HostOfUrl("HTTPS://A.B.C./"), "a.b.c");
  EXPECT_EQ(HostOfUrl("https://[::1]:8443/"), "[::1]");
  EXPECT_EQ(HostOfUrl("file:///C:/x.html"), "");
  EXPECT_EQ(HostOfUrl("veyra://settings/"), "");
  EXPECT_EQ(HostOfUrl("data:text/html,hi"), "");
  EXPECT_EQ(SiteKeyForUrl("https://www.example.com/"), "example.com");
  EXPECT_EQ(SiteKeyForUrl("https://news.example.com/"), "news.example.com");
  EXPECT_EQ(SiteKeyForUrl("https://www/"), "www");
  EXPECT_EQ(SiteKeyForUrl("chrome://version"), "");
}

TEST(ShieldsSites, NormalizeHost) {
  EXPECT_EQ(NormalizeHost("  Example.COM ", false), "example.com");
  EXPECT_EQ(NormalizeHost("www.example.com", true), "example.com");
  EXPECT_EQ(NormalizeHost("www.example.com", false), "www.example.com");
  EXPECT_EQ(NormalizeHost("https://www.ads.example/path?x", true), "ads.example");
  EXPECT_EQ(NormalizeHost("tracker.example:443", false), "tracker.example");
  EXPECT_EQ(NormalizeHost("tracker.example.", false), "tracker.example");
  EXPECT_EQ(NormalizeHost("localhost", false), "localhost");
  EXPECT_EQ(NormalizeHost("10.0.0.1", false), "10.0.0.1");
  EXPECT_EQ(NormalizeHost("[2001:db8::1]", false), "[2001:db8::1]");
  EXPECT_EQ(NormalizeHost("a_b.example", false), "a_b.example");
  EXPECT_FALSE(NormalizeHost("", false));
  EXPECT_FALSE(NormalizeHost("   ", false));
  EXPECT_FALSE(NormalizeHost("exa mple.com", false));
  EXPECT_FALSE(NormalizeHost("a..b", false));
  EXPECT_FALSE(NormalizeHost(".example", false));
  EXPECT_FALSE(NormalizeHost("ex*ample.com", false));
  EXPECT_FALSE(NormalizeHost("<script>", false));
  EXPECT_FALSE(NormalizeHost(std::string(64, 'a') + ".com", false));
  EXPECT_FALSE(NormalizeHost("[zz::1]", false));
  EXPECT_FALSE(NormalizeHost("[::1", false));
}

TEST(ShieldsSites, HostMatchesSubdomains) {
  std::set<std::string, std::less<>> set = {"example.com", "ads.test"};
  EXPECT_TRUE(HostMatches(set, "example.com"));
  EXPECT_TRUE(HostMatches(set, "a.b.example.com"));
  EXPECT_FALSE(HostMatches(set, "notexample.com"));
  EXPECT_FALSE(HostMatches(set, "com"));
  EXPECT_FALSE(HostMatches(set, ""));
  EXPECT_FALSE(HostMatches({}, "example.com"));
}

TEST(ShieldsSites, NormalizeHostList) {
  const HostListResult r = NormalizeHostList(
      {"b.example", "A.example", "www.c.example", "bad host", "a.example", ""}, true, 10);
  EXPECT_EQ(r.hosts, (std::vector<std::string>{"a.example", "b.example", "c.example"}));
  EXPECT_EQ(r.rejected, (std::vector<std::string>{"bad host", ""}));
  const HostListResult capped = NormalizeHostList({"a.x", "b.x", "c.x"}, false, 2);
  EXPECT_EQ(capped.hosts.size(), 2u);
  EXPECT_EQ(capped.rejected.size(), 1u);
}

TEST(ShieldsSites, EffectiveLevel) {
  SiteSettings s;
  s.allow = {"broken.example"};
  s.levels = {{"strict.example", Level::kAggressive}, {"mild.example", Level::kStandard}};
  EXPECT_EQ(EffectiveLevel(Level::kStandard, s, "news.test", false), Level::kStandard);
  EXPECT_EQ(EffectiveLevel(Level::kAggressive, s, "news.test", false), Level::kAggressive);
  EXPECT_EQ(EffectiveLevel(Level::kStandard, s, "broken.example", false), Level::kOff);
  EXPECT_EQ(EffectiveLevel(Level::kStandard, s, "shop.broken.example", false), Level::kOff);
  EXPECT_EQ(EffectiveLevel(Level::kStandard, s, "strict.example", false), Level::kAggressive);
  EXPECT_EQ(EffectiveLevel(Level::kStandard, s, "m.strict.example", false), Level::kAggressive);
  EXPECT_EQ(EffectiveLevel(Level::kAggressive, s, "mild.example", false), Level::kStandard);
  // Per-site level overrides a global "off".
  EXPECT_EQ(EffectiveLevel(Level::kOff, s, "strict.example", false), Level::kAggressive);
  EXPECT_EQ(EffectiveLevel(Level::kOff, s, "news.test", false), Level::kOff);
  // INC-007: private windows at least standard, but the user's per-site
  // "off" still wins.
  EXPECT_EQ(EffectiveLevel(Level::kOff, s, "news.test", true), Level::kStandard);
  EXPECT_EQ(EffectiveLevel(Level::kAggressive, s, "news.test", true), Level::kAggressive);
  EXPECT_EQ(EffectiveLevel(Level::kOff, s, "broken.example", true), Level::kOff);
  // Most specific per-site level wins.
  s.levels["sub.strict.example"] = Level::kStandard;
  EXPECT_EQ(s.SiteLevel("a.sub.strict.example"), Level::kStandard);
  EXPECT_EQ(s.SiteLevel("other.strict.example"), Level::kAggressive);
  EXPECT_FALSE(s.SiteLevel("nothing.test"));
}

TEST(ShieldsSites, BlockedHosts) {
  SiteSettings s;
  s.block = {"tracker.example"};
  EXPECT_TRUE(s.IsBlockedHost("tracker.example"));
  EXPECT_TRUE(s.IsBlockedHost("cdn.tracker.example"));
  EXPECT_FALSE(s.IsBlockedHost("example"));
  EXPECT_FALSE(s.IsBlockedHost("mytracker.example"));
}

TEST(ShieldsSites, DatabaseRoundTrip) {
  auto db = Database::Open(":memory:");
  ASSERT_TRUE(db);
  std::string error;
  ASSERT_TRUE(db->Migrate(ShieldsDbMigrations(), &error)) << error;
  SiteSettings s;
  s.allow = {"a.example", "b.example"};
  s.block = {"t.example"};
  s.levels = {{"c.example", Level::kAggressive}, {"d.example", Level::kStandard}};
  ASSERT_TRUE(SaveSiteSettings(*db, s));
  SiteSettings r = LoadSiteSettings(*db);
  EXPECT_EQ(r.allow, s.allow);
  EXPECT_EQ(r.block, s.block);
  EXPECT_EQ(r.levels, s.levels);
  // Saving replaces everything.
  s.allow.clear();
  s.levels.erase("c.example");
  ASSERT_TRUE(SaveSiteSettings(*db, s));
  r = LoadSiteSettings(*db);
  EXPECT_TRUE(r.allow.empty());
  EXPECT_EQ(r.levels.size(), 1u);
  // An invalid stored level is ignored.
  ASSERT_TRUE(db->Execute("INSERT INTO site_levels(host, level) VALUES('x.example', 'bogus')"));
  EXPECT_EQ(LoadSiteSettings(*db).levels.size(), 1u);
}
