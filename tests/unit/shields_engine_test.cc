// Covers: SHLD-001 (engine via the Rust C ABI: network rules, exceptions,
// $third-party, $important, redirect resources, cosmetic rules), SHLD-008
// (serialized cache, compile off the caller thread), SHLD-002 (bundled lists
// compile), SHLD-005 (level policy).

#include "app/services/shields/engine.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "app/services/shields/shields_ffi.h"
#include "app/services/shields/shields_service.h"
#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra::shields;

namespace {

std::unique_ptr<Engine> Make(const std::string& rules) {
  return Engine::FromLists({rules});
}

std::string Utf8(const std::filesystem::path& p) {
  const auto s = p.u8string();
  return std::string(s.begin(), s.end());
}

std::filesystem::path TempDir(const char* name) {
  std::random_device rd;
  auto dir = std::filesystem::temp_directory_path() /
             (std::string("veyra-shields-") + name + "-" + std::to_string(rd()));
  std::filesystem::create_directories(dir);
  return dir;
}

}  // namespace

TEST(ShieldsEngine, AbiVersion) {
  EXPECT_EQ(veyra_shields_abi_version(), 1u);
}

// The FFI smoke test from the task: ||ads.example^ blocks
// https://ads.example/x.js from https://site.test/ and allows others.
TEST(ShieldsEngine, FfiSmokeBlocksMatchingRequestOnly) {
  auto engine = Make("||ads.example^");
  ASSERT_TRUE(engine);
  MatchResult m = engine->Check("https://ads.example/x.js", "https://site.test/", "script");
  EXPECT_TRUE(m.valid);
  EXPECT_TRUE(m.matched);
  EXPECT_TRUE(m.block);
  EXPECT_TRUE(m.third_party);
  EXPECT_FALSE(m.exception);
  EXPECT_TRUE(m.redirect.empty());

  m = engine->Check("https://cdn.example/x.js", "https://site.test/", "script");
  EXPECT_TRUE(m.valid);
  EXPECT_FALSE(m.block);
  m = engine->Check("https://site.test/app.js", "https://site.test/", "script");
  EXPECT_FALSE(m.block);
  EXPECT_FALSE(m.third_party);
}

TEST(ShieldsEngine, ExceptionsImportantAndOptions) {
  auto engine = Make(
      "||tracker.example^\n"
      "@@||tracker.example/allowed.js\n"
      "||strong.example^$important\n"
      "@@||strong.example^\n"
      "||only3p.example^$third-party\n"
      "||images.example^$image\n");
  ASSERT_TRUE(engine);
  EXPECT_TRUE(engine->Check("https://tracker.example/t.js", "https://a.test/", "script").block);
  MatchResult m = engine->Check("https://tracker.example/allowed.js", "https://a.test/", "script");
  EXPECT_TRUE(m.matched);
  EXPECT_TRUE(m.exception);
  EXPECT_FALSE(m.block);
  m = engine->Check("https://strong.example/x", "https://a.test/", "xhr");
  EXPECT_TRUE(m.block);
  EXPECT_TRUE(m.important);
  EXPECT_TRUE(engine->Check("https://only3p.example/x", "https://a.test/", "script").block);
  EXPECT_FALSE(
      engine->Check("https://only3p.example/x", "https://only3p.example/", "script").block);
  EXPECT_TRUE(engine->Check("https://images.example/a.png", "https://a.test/", "image").block);
  EXPECT_FALSE(engine->Check("https://images.example/a.js", "https://a.test/", "script").block);
}

TEST(ShieldsEngine, RedirectResources) {
  auto engine = Make(
      "||r.example^$script,redirect=noop.js\n"
      "||pix.example^$image,redirect=1x1.gif\n"
      "||missing.example^$script,redirect=does-not-exist.js\n");
  ASSERT_TRUE(engine);
  MatchResult m = engine->Check("https://r.example/a.js", "https://a.test/", "script");
  EXPECT_TRUE(m.block);
  EXPECT_EQ(m.redirect.rfind("data:application/javascript;base64,", 0), 0u) << m.redirect;
  m = engine->Check("https://pix.example/p.gif", "https://a.test/", "image");
  EXPECT_TRUE(m.block);
  EXPECT_EQ(m.redirect.rfind("data:image/gif;base64,", 0), 0u) << m.redirect;
  // A redirect to an unknown resource still blocks, without a redirect.
  m = engine->Check("https://missing.example/a.js", "https://a.test/", "script");
  EXPECT_TRUE(m.block);
  EXPECT_TRUE(m.redirect.empty());
  // Without asking for redirects, none is returned.
  m = engine->Check("https://r.example/a.js", "https://a.test/", "script", false);
  EXPECT_TRUE(m.redirect.empty());
}

TEST(ShieldsEngine, InvalidInputIsHarmless) {
  auto engine = Make("||ads.example^");
  ASSERT_TRUE(engine);
  EXPECT_FALSE(engine->Check("not a url", "https://a.test/", "script").block);
  EXPECT_FALSE(engine->Check("", "", "").block);
  const std::string bad_utf8 = "https://ads.example/\xff\xfe";
  EXPECT_FALSE(engine->Check(bad_utf8, "https://a.test/", "script").valid);
  EXPECT_FALSE(Engine::Deserialize("garbage"));
  EXPECT_FALSE(Engine::Deserialize(""));
  // Garbage list lines are skipped, valid ones kept.
  auto mixed = Make("\x01\x02 ###\n||[[[\n||ok.example^\n");
  ASSERT_TRUE(mixed);
  EXPECT_TRUE(mixed->Check("https://ok.example/a", "https://a.test/", "script").block);
}

TEST(ShieldsEngine, CosmeticHostnameRules) {
  auto engine = Make(
      "site.test##.banner-ad\n"
      "site.test###sponsored\n"
      "other.test##.other\n"
      "site.test#@#.banner-ad\n"
      "news.test##div.promo\n");
  ASSERT_TRUE(engine);
  CosmeticResult c = engine->Cosmetic("https://news.test/article");
  ASSERT_EQ(c.selectors.size(), 1u);
  EXPECT_EQ(c.selectors[0], "div.promo");
  c = engine->Cosmetic("https://site.test/");
  // .banner-ad is excepted by #@#.
  ASSERT_EQ(c.selectors.size(), 1u);
  EXPECT_EQ(c.selectors[0], "#sponsored");
  EXPECT_TRUE(engine->Cosmetic("https://unrelated.test/").selectors.empty());
}

TEST(ShieldsEngine, SerializeRoundTrip) {
  auto engine = Make("||ads.example^\nsite.test##.ad\n||r.example^$script,redirect=noop.js\n");
  ASSERT_TRUE(engine);
  const std::string bytes = engine->Serialize();
  ASSERT_FALSE(bytes.empty());
  auto loaded = Engine::Deserialize(bytes);
  ASSERT_TRUE(loaded);
  EXPECT_TRUE(loaded->Check("https://ads.example/x.js", "https://site.test/", "script").block);
  EXPECT_EQ(loaded->Cosmetic("https://site.test/").selectors.size(), 1u);
  // Redirect resources are not serialized; the wrapper reinstalls them.
  EXPECT_FALSE(loaded->Check("https://r.example/a.js", "https://a.test/", "script").redirect.empty());
  // Truncated data is rejected (checksum).
  EXPECT_FALSE(Engine::Deserialize(std::string_view(bytes).substr(0, bytes.size() / 2)));
}

TEST(ShieldsEngine, ConcurrentChecks) {
  auto engine = Make("||ads.example^\n/banner/*$image\n");
  ASSERT_TRUE(engine);
  std::vector<std::thread> threads;
  std::atomic<int> blocked{0};
  for (int t = 0; t < 4; ++t) {
    threads.emplace_back([&] {
      for (int i = 0; i < 2000; ++i) {
        if (engine->Check("https://ads.example/" + std::to_string(i), "https://a.test/", "script")
                .block) {
          ++blocked;
        }
      }
    });
  }
  for (auto& t : threads) t.join();
  EXPECT_EQ(blocked.load(), 8000);
}

TEST(ShieldsLevel, BlockAtLevel) {
  MatchResult third;
  third.block = true;
  third.third_party = true;
  MatchResult first;
  first.block = true;
  MatchResult important = first;
  important.important = true;
  EXPECT_FALSE(BlockAtLevel(Level::kOff, third));
  EXPECT_TRUE(BlockAtLevel(Level::kStandard, third));
  EXPECT_FALSE(BlockAtLevel(Level::kStandard, first));
  EXPECT_TRUE(BlockAtLevel(Level::kStandard, important));
  EXPECT_TRUE(BlockAtLevel(Level::kAggressive, first));
  MatchResult none;
  none.third_party = true;
  EXPECT_FALSE(BlockAtLevel(Level::kAggressive, none));
}

// The service end to end: bundled lists compile on the worker, the engine is
// cached serialized and a second instance loads it from the cache.
TEST(ShieldsService, BundledListsCompileAndCache) {
  const std::filesystem::path data = TempDir("service");
  int64_t compile_ms = 0;
  {
    ShieldsService service;
    service.SetExtraRulesForTesting("||unit-test.example^\n");
    service.Init(VEYRA_SHIELDS_RESOURCES, Utf8(data), 0);
    service.FlushForTesting();
    ASSERT_TRUE(service.standard_ready());
    const auto stats = service.load_stats();
    ASSERT_EQ(stats.size(), 1u);
    EXPECT_FALSE(stats[0].from_cache);
    EXPECT_EQ(stats[0].lists, 8u);
    compile_ms = stats[0].millis;
    // Standard lists: a well-known tracker, third-party.
    Decision d = service.Check("https://www.google-analytics.com/analytics.js",
                               "https://news.test/", "script", Level::kStandard);
    EXPECT_TRUE(d.block);
    EXPECT_TRUE(service.Check("https://unit-test.example/a.js", "https://news.test/", "script",
                              Level::kStandard)
                    .block);
    EXPECT_FALSE(service.Check("https://unit-test.example/a.js", "https://news.test/",
                               "script", Level::kOff)
                     .block);
    EXPECT_FALSE(service.Check("https://news.test/app.js", "https://news.test/", "script",
                               Level::kStandard)
                     .block);
    // Aggressive loads the second engine on demand.
    service.Check("https://news.test/x.js", "https://news.test/", "script", Level::kAggressive);
    service.FlushForTesting();
    EXPECT_EQ(service.load_stats().size(), 2u);
    EXPECT_TRUE(std::filesystem::exists(data / "engine-standard.dat"));
    EXPECT_TRUE(std::filesystem::exists(data / "engine-aggressive.dat"));
    service.Shutdown();
  }
  {
    ShieldsService service;
    service.SetExtraRulesForTesting("||unit-test.example^\n");
    service.Init(VEYRA_SHIELDS_RESOURCES, Utf8(data), 0);
    service.FlushForTesting();
    const auto stats = service.load_stats();
    ASSERT_EQ(stats.size(), 1u);
    EXPECT_TRUE(stats[0].from_cache);
    EXPECT_LT(stats[0].millis, compile_ms);
    EXPECT_TRUE(service.Check("https://unit-test.example/a.js", "https://news.test/", "script",
                              Level::kStandard)
                    .block);
    // Disabling a list rebuilds without it (cache key changes).
    EXPECT_TRUE(service.SetListEnabled("easyprivacy", false));
    EXPECT_FALSE(service.SetListEnabled("no-such-list", false));
    service.FlushForTesting();
    const auto lists = service.Lists();
    ASSERT_EQ(lists.size(), BuiltinLists().size());
    for (const ListInfo& l : lists) {
      EXPECT_EQ(l.enabled, l.id != "easyprivacy") << l.id;
      EXPECT_FALSE(l.downloaded);
      EXPECT_GT(l.updated, 0);  // snapshot date
    }
    service.Shutdown();
  }
  {
    // The list state persisted.
    ShieldsService service;
    service.Init(VEYRA_SHIELDS_RESOURCES, Utf8(data), 0);
    service.FlushForTesting();
    for (const ListInfo& l : service.Lists()) {
      if (l.id == "easyprivacy") EXPECT_FALSE(l.enabled);
    }
    service.Shutdown();
  }
  std::error_code ec;
  std::filesystem::remove_all(data, ec);
}

TEST(ShieldsService, UpdateKeepsLastGoodCopy) {
  const std::filesystem::path data = TempDir("update");
  ShieldsService service;
  service.Init(VEYRA_SHIELDS_RESOURCES, Utf8(data), 0);
  service.FlushForTesting();
  ASSERT_TRUE(service.BeginUpdate());
  EXPECT_FALSE(service.BeginUpdate());  // Already running.
  std::string list = "! Title: test\n";
  for (int i = 0; i < 50; ++i) list += "||updated-" + std::to_string(i) + ".example^\n";
  service.OnListFetched("peter-lowe", 200, list, "", "\"etag-1\"", "Sun, 22 Nov 2026 00:00:00 GMT",
                        1000);
  service.OnListFetched("easylist", 200, "<html>captive portal</html>", "", "", "", 1000);
  service.OnListFetched("easyprivacy", 0, "", "network error -105", "", "", 1000);
  service.OnListFetched("ubo-filters", 304, "", "", "", "", 1000);
  service.EndUpdate(1000);
  service.FlushForTesting();
  EXPECT_FALSE(service.updating());
  const UpdateState state = service.update_state();
  EXPECT_TRUE(state.lists.at("peter-lowe").downloaded);
  EXPECT_EQ(state.lists.at("peter-lowe").etag, "\"etag-1\"");
  EXPECT_EQ(state.lists.at("peter-lowe").updated, 1000);
  EXPECT_FALSE(state.lists.at("easylist").downloaded);
  EXPECT_EQ(state.lists.at("easylist").error, "not a filter list");
  EXPECT_FALSE(state.lists.at("easyprivacy").error.empty());
  EXPECT_TRUE(state.lists.at("ubo-filters").error.empty());
  EXPECT_EQ(state.last_attempt, 1000);
  EXPECT_EQ(state.last_check, 0);  // Not every list succeeded.
  // The rebuilt engine uses the downloaded Peter Lowe copy.
  EXPECT_TRUE(service.Check("https://updated-7.example/x", "https://a.test/", "script",
                            Level::kStandard)
                  .block);
  EXPECT_TRUE(std::filesystem::exists(data / "lists" / "peter-lowe.txt"));
  service.Shutdown();
  std::error_code ec;
  std::filesystem::remove_all(data, ec);
}
