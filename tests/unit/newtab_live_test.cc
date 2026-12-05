// Covers: NTP-003 (live backgrounds: the pinned catalog, cache housekeeping, byte ranges of veyra://livebg/),
// NTP-001 (only files of the catalog, from the configured feed)

#include "app/features/newtab/core/live_catalog.h"

#include <algorithm>
#include <set>
#include <string>

#include "app/features/newtab/core/newtab_config.h"
#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra::newtab;

namespace {

const char kHashA[] = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
const char kHashB[] = "fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210";

LiveBackground Entry(const std::string& id) {
  return {id, "Rainy window", "rain", id + "-v1.webm", 1000, kHashA, id + "-v1.webp", 100, kHashB, 1920, 1080, "dark"};
}

std::string CatalogJson(const std::string& items) { return "{\"items\": [" + items + "]}"; }

const char kItem[] =
    R"({"id": "rain", "name": "Rain", "category": "rain", "file": "rain-v1.webm", "bytes": 1000,
        "sha256": "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef",
        "poster": "rain-v1.webp", "posterBytes": 100,
        "posterSha256": "fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210",
        "width": 1920, "height": 1080, "tone": "dark"})";

}  // namespace

TEST(NewtabLive, BuiltInCatalogIsValidAndUnique) {
  // Every compiled-in entry validates (an invalid one would be dropped silently at run time).
  std::set<std::string> ids, files;
  for (const LiveBackground& e : BuiltInLiveCatalog()) {
    std::string why;
    EXPECT_TRUE(IsValidLiveEntry(e, &why)) << why;
    EXPECT_TRUE(ids.insert(e.id).second) << e.id;
    EXPECT_TRUE(files.insert(e.file).second) << e.file;
    EXPECT_TRUE(files.insert(e.poster).second) << e.poster;
  }
}

TEST(NewtabLive, EntryValidation) {
  std::string why;
  EXPECT_TRUE(IsValidLiveEntry(Entry("rain"), &why)) << why;
  auto bad = [](auto change) {
    LiveBackground e = Entry("rain");
    change(e);
    return !IsValidLiveEntry(e);
  };
  EXPECT_TRUE(bad([](LiveBackground& e) { e.id = "Rain"; }));
  EXPECT_TRUE(bad([](LiveBackground& e) { e.id = "-rain"; }));
  EXPECT_TRUE(bad([](LiveBackground& e) { e.id = std::string(33, 'a'); }));
  EXPECT_TRUE(bad([](LiveBackground& e) { e.name = ""; }));
  EXPECT_TRUE(bad([](LiveBackground& e) { e.name = "Bad\x01name"; }));
  EXPECT_TRUE(bad([](LiveBackground& e) { e.category = "horror"; }));
  EXPECT_TRUE(bad([](LiveBackground& e) { e.file = "../x.webm"; }));
  EXPECT_TRUE(bad([](LiveBackground& e) { e.file = "x.mp4"; }));
  EXPECT_TRUE(bad([](LiveBackground& e) { e.file = "X.webm"; }));
  EXPECT_TRUE(bad([](LiveBackground& e) { e.poster = "x.png"; }));
  EXPECT_TRUE(bad([](LiveBackground& e) { e.bytes = 0; }));
  EXPECT_TRUE(bad([](LiveBackground& e) { e.bytes = kMaxLiveVideoBytes + 1; }));
  EXPECT_TRUE(bad([](LiveBackground& e) { e.poster_bytes = kMaxLivePosterBytes + 1; }));
  EXPECT_TRUE(bad([](LiveBackground& e) { e.sha256 = std::string(64, 'A'); }));
  EXPECT_TRUE(bad([](LiveBackground& e) { e.poster_sha256 = "abc"; }));
  EXPECT_TRUE(bad([](LiveBackground& e) { e.width = 8000; }));
  EXPECT_TRUE(bad([](LiveBackground& e) { e.tone = "adaptive"; }));
}

TEST(NewtabLive, ConfigAcceptsLiveValuesOnBackgroundKeysOnly) {
  std::string error;
  EXPECT_TRUE(IsLiveBackgroundValue("live:rainy-window"));
  EXPECT_FALSE(IsLiveBackgroundValue("live:"));
  EXPECT_FALSE(IsLiveBackgroundValue("live:Bad"));
  EXPECT_FALSE(IsLiveBackgroundValue("rain"));
  EXPECT_TRUE(ValidateConfigValue("search.background", ConfigValue(std::string("live:rain")), &error));
  EXPECT_TRUE(ValidateConfigValue("clock.background", ConfigValue(std::string("live:rain")), &error));
  EXPECT_TRUE(ValidateConfigValue("minimal.background", ConfigValue(std::string("live:rain")), &error));
  EXPECT_FALSE(ValidateConfigValue("search.background", ConfigValue(std::string("live:../x")), &error));
  EXPECT_FALSE(ValidateConfigValue("style", ConfigValue(std::string("live:rain")), &error));
  EXPECT_FALSE(ValidateConfigValue("backdrop.motion", ConfigValue(std::string("live:rain")), &error));
  // The device-local sync switch.
  EXPECT_TRUE(std::get<bool>(DefaultConfig().at("syncBackground")));
}

TEST(NewtabLive, ParsesTestCatalog) {
  std::string error;
  auto catalog = ParseLiveCatalog(CatalogJson(kItem), &error);
  ASSERT_TRUE(catalog) << error;
  ASSERT_EQ(catalog->size(), 1u);
  EXPECT_EQ((*catalog)[0].id, "rain");
  EXPECT_EQ((*catalog)[0].bytes, 1000u);
  EXPECT_EQ((*catalog)[0].poster_bytes, 100u);
  EXPECT_EQ((*catalog)[0].width, 1920);
  EXPECT_FALSE(ParseLiveCatalog("[]", &error));
  EXPECT_FALSE(ParseLiveCatalog("{\"items\": 3}", &error));
  EXPECT_FALSE(ParseLiveCatalog(CatalogJson(std::string(kItem) + "," + kItem), &error));  // repeated id
  EXPECT_NE(error.find("repeated"), std::string::npos);
  std::string broken = kItem;
  broken.replace(broken.find("\"bytes\": 1000"), 13, "\"bytes\": -5");
  EXPECT_FALSE(ParseLiveCatalog(CatalogJson(broken), &error));
}

TEST(NewtabLive, FindsFilesAndBuildsFeedUrls) {
  const std::vector<LiveBackground> catalog = {Entry("rain"), Entry("snow")};
  EXPECT_EQ(FindLive(catalog, "snow"), &catalog[1]);
  EXPECT_EQ(FindLive(catalog, "fog"), nullptr);
  auto video = FindLiveFile(catalog, "rain-v1.webm");
  ASSERT_TRUE(video);
  EXPECT_FALSE(video->poster);
  EXPECT_EQ(video->bytes(), 1000u);
  auto poster = FindLiveFile(catalog, "snow-v1.webp");
  ASSERT_TRUE(poster);
  EXPECT_TRUE(poster->poster);
  EXPECT_EQ(poster->bytes(), 100u);
  EXPECT_EQ(poster->sha256(), kHashB);
  EXPECT_FALSE(FindLiveFile(catalog, "other.webm"));

  EXPECT_EQ(LiveFileUrl("http://100.74.232.97:8787/", "rain-v1.webm"),
            "http://100.74.232.97:8787/backgrounds/rain-v1.webm");
  EXPECT_EQ(LiveFileUrl("http://127.0.0.1:5000/feed/", "rain-v1.webp"), "http://127.0.0.1:5000/feed/backgrounds/rain-v1.webp");
  EXPECT_EQ(LiveFileUrl("http://host:1/", "../x.webm"), "");
  EXPECT_EQ(LiveFileUrl("http://host:1", "rain-v1.webm"), "");  // base must end with "/"
  EXPECT_EQ(LiveFileUrl("ftp://host/", "rain-v1.webm"), "");
  EXPECT_EQ(LiveFileUrl("http://host/?q=1/", "rain-v1.webm"), "");
  EXPECT_EQ(LiveFileUrl("", "rain-v1.webm"), "");
}

TEST(NewtabLive, CacheHousekeeping) {
  const std::vector<LiveBackground> catalog = {Entry("rain")};
  const std::vector<CacheFile> files = {
      {"rain-v1.webm", 1000},        // complete: kept
      {"rain-v1.webp.part", 40},     // resumable: kept
      {"rain-v0.webm", 900},         // no longer in the catalog
      {"rain-v0.webm.part", 10},     // its partial download
      {"rain-v1.webp", 99},          // wrong size (the .part above would be the real one)
      {"notes.txt", 3},
  };
  std::vector<std::string> stale = StaleLiveFiles(catalog, files);
  std::sort(stale.begin(), stale.end());
  EXPECT_EQ(stale, (std::vector<std::string>{"notes.txt", "rain-v0.webm", "rain-v0.webm.part", "rain-v1.webp"}));
  // A .part as large as the file is useless.
  EXPECT_EQ(StaleLiveFiles(catalog, {{"rain-v1.webm.part", 1000}}), (std::vector<std::string>{"rain-v1.webm.part"}));
  // An empty catalog cleans everything.
  EXPECT_EQ(StaleLiveFiles({}, {{"rain-v1.webm", 1000}}).size(), 1u);
}

TEST(NewtabLive, ByteRanges) {
  bool bad = false;
  auto r = ParseByteRange("bytes=0-", 1000, &bad);
  ASSERT_TRUE(r);
  EXPECT_EQ(r->first, 0u);
  EXPECT_EQ(r->second, 999u);
  r = ParseByteRange("bytes=100-199", 1000, &bad);
  ASSERT_TRUE(r);
  EXPECT_EQ(r->first, 100u);
  EXPECT_EQ(r->second, 199u);
  r = ParseByteRange("bytes=900-5000", 1000, &bad);
  ASSERT_TRUE(r);
  EXPECT_EQ(r->second, 999u);
  r = ParseByteRange("bytes=-100", 1000, &bad);
  ASSERT_TRUE(r);
  EXPECT_EQ(r->first, 900u);
  EXPECT_EQ(r->second, 999u);
  EXPECT_FALSE(ParseByteRange("bytes=1000-", 1000, &bad));
  EXPECT_TRUE(bad);
  EXPECT_FALSE(ParseByteRange("bytes=5-1", 1000, &bad));
  EXPECT_FALSE(bad);
  EXPECT_FALSE(ParseByteRange("items=0-1", 1000, &bad));
  EXPECT_FALSE(ParseByteRange("bytes=0-1,5-6", 1000, &bad));
  EXPECT_FALSE(ParseByteRange("bytes=a-b", 1000, &bad));
  EXPECT_FALSE(ParseByteRange("", 1000, &bad));
}
