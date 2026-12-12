// Covers: NTP-003 (live backgrounds: the pinned catalog, cache housekeeping, byte ranges of veyra://livebg/),
// NTP-001 (only files of the catalog, from the configured feed), NTP-006 (library: collections, tags, previews),
// NTP-007 (only the clip in use stays on the device; the preview cache)

#include "app/features/newtab/core/live_catalog.h"

#include <algorithm>
#include <iterator>
#include <set>
#include <string>

#include "app/features/newtab/core/newtab_config.h"
#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra::newtab;

namespace {

const char kHashC[] = "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff";
const char kHashA[] = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
const char kHashB[] = "fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210";

LiveBackground Entry(const std::string& id) {
  return {id,     "Rainy window", "rainy-days", "rain window night", id + "-v1.webm", 1000, kHashA,
          id + "-v1.webp", 100, kHashB, id + "-p1.webm", 50, kHashC, 1920, 1080, "dark", 20};
}

std::string CatalogJson(const std::string& items) { return "{\"items\": [" + items + "]}"; }

const char kItem[] =
    R"({"id": "rain", "name": "Rain", "collection": "rainy-days", "tags": "rain glass", "file": "rain-v1.webm",
        "bytes": 1000, "sha256": "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef",
        "poster": "rain-v1.webp", "posterBytes": 100,
        "posterSha256": "fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210",
        "preview": "rain-p1.webm", "previewBytes": 60,
        "previewSha256": "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff",
        "width": 1920, "height": 1080, "tone": "dark", "seconds": 24})";

}  // namespace

TEST(NewtabLive, BuiltInCatalogIsValidAndUnique) {
  // Every compiled-in line validates (an invalid one would be dropped silently at run time): the table has as many
  // entries as live_catalog_entries.inc has lines.
  static const LiveBackground kLines[] = {
#include "app/features/newtab/core/live_catalog_entries.inc"
  };
  EXPECT_EQ(BuiltInLiveCatalog().size(), std::size(kLines));
  std::set<std::string> ids, files;
  for (const LiveBackground& e : kLines) {
    std::string why;
    EXPECT_TRUE(IsValidLiveEntry(e, &why)) << why;
    EXPECT_FALSE(e.tags.empty()) << e.id << ": no search words";
    EXPECT_TRUE(ids.insert(e.id).second) << e.id;
    EXPECT_TRUE(files.insert(e.file).second) << e.file;
    EXPECT_TRUE(files.insert(e.poster).second) << e.poster;
    if (!e.preview.empty()) EXPECT_TRUE(files.insert(e.preview).second) << e.preview;
  }
}

TEST(NewtabLive, CollectionsTable) {
  // live_collections.inc: every line valid, ids unique, in display order; the catalog only names these.
  static const LiveCollection kLines[] = {
#include "app/features/newtab/core/live_collections.inc"
  };
  ASSERT_EQ(LiveCollections().size(), std::size(kLines));
  EXPECT_GE(LiveCollections().size(), 3u);
  for (size_t i = 0; i < std::size(kLines); ++i) {
    EXPECT_EQ(LiveCollections()[i].id, kLines[i].id);
    EXPECT_TRUE(IsValidLiveId(kLines[i].id)) << kLines[i].id;
    EXPECT_FALSE(kLines[i].name.empty());
    EXPECT_FALSE(kLines[i].description.empty());
  }
  EXPECT_TRUE(IsLiveCollection("cozy-rooms"));
  EXPECT_FALSE(IsLiveCollection("anime"));
  EXPECT_FALSE(IsLiveCollection(""));
  for (const LiveBackground& e : BuiltInLiveCatalog()) EXPECT_TRUE(IsLiveCollection(e.collection)) << e.id;
}

TEST(NewtabLive, Tags) {
  EXPECT_TRUE(IsValidLiveTags(""));
  EXPECT_TRUE(IsValidLiveTags("rain night cat window anime lamp blue"));
  EXPECT_TRUE(IsValidLiveTags("2b nier-automata snow"));
  EXPECT_TRUE(IsValidLiveTags(std::string(160, 'a')));
  EXPECT_FALSE(IsValidLiveTags(std::string(161, 'a')));
  EXPECT_FALSE(IsValidLiveTags("Rain"));
  EXPECT_FALSE(IsValidLiveTags("rain  night"));
  EXPECT_FALSE(IsValidLiveTags(" rain"));
  EXPECT_FALSE(IsValidLiveTags("rain "));
  EXPECT_FALSE(IsValidLiveTags("rain,night"));
  EXPECT_FALSE(IsValidLiveTags("caf\xc3\xa9"));
  EXPECT_FALSE(IsValidLiveTags("rain	night"));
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
  EXPECT_TRUE(bad([](LiveBackground& e) { e.collection = "horror"; }));
  EXPECT_TRUE(bad([](LiveBackground& e) { e.collection = ""; }));
  EXPECT_TRUE(bad([](LiveBackground& e) { e.tags = "Rain"; }));
  EXPECT_TRUE(bad([](LiveBackground& e) { e.preview = "x.webp"; }));
  EXPECT_TRUE(bad([](LiveBackground& e) { e.preview = "../x.webm"; }));
  EXPECT_TRUE(bad([](LiveBackground& e) { e.preview_bytes = 0; }));
  EXPECT_TRUE(bad([](LiveBackground& e) { e.preview_bytes = kMaxLivePreviewBytes + 1; }));
  EXPECT_TRUE(bad([](LiveBackground& e) { e.preview_sha256 = ""; }));
  EXPECT_TRUE(bad([](LiveBackground& e) { e.seconds = 0; }));
  EXPECT_TRUE(bad([](LiveBackground& e) { e.seconds = kMaxLiveSeconds + 1; }));
  // No preview: "" with 0 bytes and no hash, nothing else.
  EXPECT_FALSE(bad([](LiveBackground& e) {
    e.preview.clear();
    e.preview_bytes = 0;
    e.preview_sha256.clear();
  }));
  EXPECT_TRUE(bad([](LiveBackground& e) {
    e.preview.clear();
    e.preview_sha256.clear();
  }));
  EXPECT_TRUE(bad([](LiveBackground& e) {
    e.preview.clear();
    e.preview_bytes = 0;
  }));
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
  EXPECT_EQ((*catalog)[0].collection, "rainy-days");
  EXPECT_EQ((*catalog)[0].tags, "rain glass");
  EXPECT_EQ((*catalog)[0].preview, "rain-p1.webm");
  EXPECT_EQ((*catalog)[0].preview_bytes, 60u);
  EXPECT_EQ((*catalog)[0].seconds, 24);
  // Tags and the preview may be left out.
  std::string bare = kItem;
  bare.replace(bare.find("\"tags\""), std::string("\"tags\": \"rain glass\", ").size(), "");
  const size_t p = bare.find("\"preview\"");
  bare.erase(p, bare.find("\"width\"") - p);
  catalog = ParseLiveCatalog(CatalogJson(bare), &error);
  ASSERT_TRUE(catalog) << error << " " << bare;
  EXPECT_EQ((*catalog)[0].tags, "");
  EXPECT_EQ((*catalog)[0].preview, "");
  // A preview file named like another file, an unknown collection: refused.
  std::string same = kItem;
  same.replace(same.find("rain-p1.webm"), 12, "rain-v1.webm");
  EXPECT_FALSE(ParseLiveCatalog(CatalogJson(same), &error));
  std::string other = kItem;
  other.replace(other.find("rainy-days"), 10, "anime");
  EXPECT_FALSE(ParseLiveCatalog(CatalogJson(other), &error));
  EXPECT_NE(error.find("collection"), std::string::npos);
  // Up to kMaxLiveItems entries.
  std::string many;
  for (int i = 0; i < 70; ++i) {
    std::string one = kItem;
    for (size_t at; (at = one.find("rain-")) != std::string::npos;) one.replace(at, 5, "c" + std::to_string(i) + "-");
    one.replace(one.find("\"id\": \"rain\""), 12, "\"id\": \"c" + std::to_string(i) + "\"");
    many += (i ? "," : "") + one;
  }
  catalog = ParseLiveCatalog(CatalogJson(many), &error);
  ASSERT_TRUE(catalog) << error;
  EXPECT_EQ(catalog->size(), 70u);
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
  EXPECT_EQ(video->kind, LiveFileKind::kVideo);
  EXPECT_FALSE(video->small());
  EXPECT_EQ(video->bytes(), 1000u);
  auto poster = FindLiveFile(catalog, "snow-v1.webp");
  ASSERT_TRUE(poster);
  EXPECT_TRUE(poster->poster());
  EXPECT_TRUE(poster->small());
  EXPECT_EQ(poster->bytes(), 100u);
  EXPECT_EQ(poster->sha256(), kHashB);
  auto preview = FindLiveFile(catalog, "snow-p1.webm");
  ASSERT_TRUE(preview);
  EXPECT_EQ(preview->kind, LiveFileKind::kPreview);
  EXPECT_TRUE(preview->small());
  EXPECT_EQ(preview->bytes(), 50u);
  EXPECT_EQ(preview->sha256(), kHashC);
  EXPECT_EQ(LiveFileUrl("http://host:1/", "snow-p1.webm"), "http://host:1/backgrounds/snow-p1.webm");
  // A clip without a preview never matches "".
  std::vector<LiveBackground> bare = {Entry("fog")};
  bare[0].preview.clear();
  EXPECT_FALSE(FindLiveFile(bare, ""));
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

TEST(NewtabLive, CacheKeepsPreviews) {
  const std::vector<LiveBackground> catalog = {Entry("rain")};
  EXPECT_TRUE(StaleLiveFiles(catalog, {{"rain-p1.webm", 50}, {"rain-v1.webp", 100}}).empty());
  EXPECT_EQ(StaleLiveFiles(catalog, {{"rain-p1.webm", 49}}), (std::vector<std::string>{"rain-p1.webm"}));
  EXPECT_TRUE(StaleLiveFiles(catalog, {{"rain-p1.webm.part", 10}}).empty());
}

TEST(NewtabLive, OnlyTheClipsInUseStay) {
  // What the profiles show: search/minimal/clock backgrounds of every profile on the device.
  const std::set<std::string> in_use =
      LiveIdsInUse({"live:rain", "dusk", "live:snow", "image", "live:rain", "live:Bad", "live:", "rain"});
  EXPECT_EQ(in_use, (std::set<std::string>{"rain", "snow"}));
  EXPECT_TRUE(LiveIdsInUse({}).empty());

  const std::vector<LiveBackground> catalog = {Entry("rain"), Entry("snow"), Entry("fog"), Entry("sea")};
  // Profile 1 shows rain (search) and snow (clock), profile 2 just applied fog; sea was downloaded earlier.
  EXPECT_EQ(UnusedLiveVideos(catalog, {"rain", "snow", "fog", "sea"}, in_use, {"fog"}),
            (std::vector<std::string>{"sea"}));
  // Nothing in use any more (every profile went back to a scene): every download goes, except the one kept.
  EXPECT_EQ(UnusedLiveVideos(catalog, {"rain", "sea"}, {}, {}), (std::vector<std::string>{"rain", "sea"}));
  EXPECT_EQ(UnusedLiveVideos(catalog, {"rain", "sea"}, {}, {"sea"}), (std::vector<std::string>{"rain"}));
  // A clip still downloading is passed in |keep| by the caller; ids not in the catalog are left to the scan.
  EXPECT_TRUE(UnusedLiveVideos(catalog, {"gone"}, {}, {}).empty());
  EXPECT_TRUE(UnusedLiveVideos(catalog, {}, in_use, {}).empty());
}

TEST(NewtabLive, PreviewCacheIsLru) {
  const uint64_t mb = 1024 * 1024;
  std::vector<PreviewUse> previews = {
      {"a-p1.webm", 10 * mb, 5}, {"b-p1.webm", 10 * mb, 1}, {"c-p1.webm", 10 * mb, 9}, {"d-p1.webm", 10 * mb, 3}};
  // 40 MB in a 32 MB cache: the least recently used goes (b), then the rest fit.
  EXPECT_EQ(PreviewsToEvict(previews, 32 * mb, ""), (std::vector<std::string>{"b-p1.webm"}));
  // 20 MB cap: b then d.
  EXPECT_EQ(PreviewsToEvict(previews, 20 * mb, ""), (std::vector<std::string>{"b-p1.webm", "d-p1.webm"}));
  // The one just asked for is never evicted, even when it is the oldest.
  EXPECT_EQ(PreviewsToEvict(previews, 32 * mb, "b-p1.webm"), (std::vector<std::string>{"d-p1.webm"}));
  // Under the cap: nothing.
  EXPECT_TRUE(PreviewsToEvict(previews, 40 * mb, "").empty());
  EXPECT_TRUE(PreviewsToEvict({}, 0, "").empty());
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
