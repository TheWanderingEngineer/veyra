// Covers: NTP-003 (new tab backgrounds and appearance options, custom background image), NTP-004 (widget toggles),
// NTP-001 (the image stays local: validated and stored in the profile database)

#include "app/features/newtab/core/wallpaper.h"

#include <string>
#include <vector>

#include "app/features/newtab/core/newtab_config.h"
#include "app/features/newtab/core/newtab_store.h"
#include "app/services/update/crypto.h"
#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra::newtab;
using veyra::db::Database;

namespace {

std::string B64(const std::vector<uint8_t>& bytes) {
  return veyra::update::Base64Encode(bytes.data(), bytes.size());
}

// A minimal byte string with the given signature (only the signature is checked).
std::vector<uint8_t> Jpeg(size_t size = 64) {
  std::vector<uint8_t> b(size, 0x11);
  b[0] = 0xFF;
  b[1] = 0xD8;
  b[2] = 0xFF;
  return b;
}
std::vector<uint8_t> Webp(size_t size = 64) {
  std::vector<uint8_t> b(size, 0x22);
  const char riff[] = "RIFF";
  const char webp[] = "WEBP";
  for (int i = 0; i < 4; ++i) {
    b[i] = static_cast<uint8_t>(riff[i]);
    b[8 + i] = static_cast<uint8_t>(webp[i]);
  }
  return b;
}

// Sends |base64| in chunks of |chunk| characters; returns the last status.
WallpaperUpload::Status Upload(WallpaperUpload& up, const std::string& base64, size_t chunk,
                               std::string* error, const char* token = "abc123") {
  const int64_t parts = static_cast<int64_t>((base64.size() + chunk - 1) / chunk);
  WallpaperUpload::Status status = WallpaperUpload::Status::kInvalid;
  for (int64_t i = 0; i < parts; ++i) {
    status = up.Add(token, i, parts, std::string_view(base64).substr(i * chunk, chunk), error);
    if (status == WallpaperUpload::Status::kInvalid) break;
  }
  return status;
}

std::unique_ptr<Database> OpenMigrated() {
  auto db = Database::Open(":memory:");
  EXPECT_TRUE(db);
  std::string error;
  EXPECT_TRUE(db->Migrate(Migrations(), &error)) << error;
  return db;
}

}  // namespace

TEST(NewtabWallpaper, SniffsOnlyAcceptedTypes) {
  EXPECT_EQ(SniffImageType(Jpeg()), "image/jpeg");
  EXPECT_EQ(SniffImageType(Webp()), "image/webp");
  std::vector<uint8_t> png = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A, 0, 0};
  EXPECT_EQ(SniffImageType(png), "image/png");
  const std::string svg = "<svg xmlns='http://www.w3.org/2000/svg'/>";
  EXPECT_EQ(SniffImageType(std::vector<uint8_t>(svg.begin(), svg.end())), "");
  EXPECT_EQ(SniffImageType({}), "");
  EXPECT_EQ(SniffImageType({0xFF, 0xD8}), "");
  std::vector<uint8_t> riff_wave = Webp();
  riff_wave[8] = 'W';
  riff_wave[9] = 'A';
  riff_wave[10] = 'V';
  riff_wave[11] = 'E';
  EXPECT_EQ(SniffImageType(riff_wave), "");
}

TEST(NewtabWallpaper, ChunkedUploadCompletes) {
  WallpaperUpload up;
  std::string error;
  const std::string data = B64(Webp(200 * 1024));
  ASSERT_EQ(Upload(up, data, kMaxWallpaperChunkChars, &error), WallpaperUpload::Status::kComplete) << error;
  EXPECT_EQ(up.mime(), "image/webp");
  EXPECT_EQ(up.bytes(), 200u * 1024);
  EXPECT_EQ(up.TakeData(), data);
  EXPECT_TRUE(up.mime().empty());  // Taken: reset.
  EXPECT_TRUE(IsValidWallpaper("image/webp", data));
  EXPECT_FALSE(IsValidWallpaper("image/jpeg", data));  // Type must match the signature.
}

TEST(NewtabWallpaper, RejectsBadChunks) {
  std::string error;
  const std::string data = B64(Jpeg(100));
  {
    WallpaperUpload up;
    EXPECT_EQ(up.Add("", 0, 1, data, &error), WallpaperUpload::Status::kInvalid);
    EXPECT_EQ(up.Add("BAD TOKEN", 0, 1, data, &error), WallpaperUpload::Status::kInvalid);
    EXPECT_EQ(up.Add("abc", 0, 0, data, &error), WallpaperUpload::Status::kInvalid);
    EXPECT_EQ(up.Add("abc", 0, kMaxWallpaperParts + 1, data, &error), WallpaperUpload::Status::kInvalid);
    EXPECT_EQ(up.Add("abc", 1, 2, data, &error), WallpaperUpload::Status::kInvalid);  // Must start at 0.
    EXPECT_EQ(up.Add("abc", 0, 1, "", &error), WallpaperUpload::Status::kInvalid);
    EXPECT_EQ(up.Add("abc", 0, 1, std::string(kMaxWallpaperChunkChars + 4, 'A'), &error),
              WallpaperUpload::Status::kInvalid);
    EXPECT_EQ(up.Add("abc", 0, 1, "AAA*", &error), WallpaperUpload::Status::kInvalid);
  }
  {
    // Out of order, a changed part count, and padding before the last chunk.
    WallpaperUpload up;
    EXPECT_EQ(up.Add("abc", 0, 3, "AAAA", &error), WallpaperUpload::Status::kPartial);
    EXPECT_EQ(up.Add("abc", 2, 3, "AAAA", &error), WallpaperUpload::Status::kInvalid);
    EXPECT_EQ(error, "parts out of order");
    EXPECT_EQ(up.Add("abc", 0, 3, "AAAA", &error), WallpaperUpload::Status::kPartial);
    EXPECT_EQ(up.Add("abc", 1, 4, "AAAA", &error), WallpaperUpload::Status::kInvalid);
    EXPECT_EQ(up.Add("abc", 0, 2, "AA==", &error), WallpaperUpload::Status::kInvalid);
    EXPECT_EQ(up.Add("abc", 0, 2, "AAA", &error), WallpaperUpload::Status::kInvalid);  // Not a quad.
  }
  {
    // Valid base64 but not an image.
    WallpaperUpload up;
    const std::string text = "hello, this is not an image";
    EXPECT_EQ(up.Add("abc", 0, 1, B64(std::vector<uint8_t>(text.begin(), text.end())), &error),
              WallpaperUpload::Status::kInvalid);
  }
  {
    // A new token starts over.
    WallpaperUpload up;
    EXPECT_EQ(up.Add("one", 0, 2, data.substr(0, 4), &error), WallpaperUpload::Status::kPartial);
    EXPECT_EQ(Upload(up, data, 64, &error, "two"), WallpaperUpload::Status::kComplete) << error;
    EXPECT_EQ(up.mime(), "image/jpeg");
  }
}

TEST(NewtabWallpaper, RejectsTooLarge) {
  WallpaperUpload up;
  std::string error;
  const std::string data = B64(Jpeg(kMaxWallpaperBytes + 3));
  EXPECT_EQ(Upload(up, data, kMaxWallpaperChunkChars, &error), WallpaperUpload::Status::kInvalid);
  EXPECT_FALSE(IsValidWallpaper("image/jpeg", data));
  // Exactly at the limit is fine.
  const std::string max = B64(Jpeg(kMaxWallpaperBytes));
  EXPECT_EQ(Upload(up, max, kMaxWallpaperChunkChars, &error), WallpaperUpload::Status::kComplete) << error;
}

TEST(NewtabWallpaper, StoreSavesLoadsAndClears) {
  auto db = OpenMigrated();
  EXPECT_FALSE(LoadWallpaper(*db));
  const std::string data = B64(Jpeg(5000));
  EXPECT_FALSE(SaveWallpaper(*db, "image/png", data));  // Mismatched type.
  EXPECT_FALSE(SaveWallpaper(*db, "image/jpeg", "not base64!"));
  ASSERT_TRUE(SaveWallpaper(*db, "image/jpeg", data));
  auto w = LoadWallpaper(*db);
  ASSERT_TRUE(w);
  EXPECT_EQ(w->mime, "image/jpeg");
  EXPECT_EQ(w->base64, data);
  // Replacing keeps a single row.
  const std::string webp = B64(Webp(300));
  ASSERT_TRUE(SaveWallpaper(*db, "image/webp", webp));
  EXPECT_EQ(LoadWallpaper(*db)->base64, webp);
  // A row that no longer validates (hand-edited file) reads as none.
  ASSERT_TRUE(db->Prepare("UPDATE wallpaper SET mime = 'image/svg+xml';")->Run());
  EXPECT_FALSE(LoadWallpaper(*db));
  ASSERT_TRUE(ClearWallpaper(*db));
  EXPECT_FALSE(LoadWallpaper(*db));
}

TEST(NewtabConfigAppearance, NewKeysValidate) {
  std::string error;
  const auto str = [](const char* s) { return ConfigValue(std::string(s)); };
  for (const char* bg : {"aurora", "flow", "bokeh", "night", "rain", "snow", "fireflies", "clouds", "lava",
                         "waves", "embers", "lagoon", "mist", "dune", "sage", "plum", "midnight", "linen",
                         "image"}) {
    EXPECT_TRUE(ValidateConfigValue("search.background", str(bg), &error)) << bg;
    EXPECT_TRUE(ValidateConfigValue("minimal.background", str(bg), &error)) << bg;
    EXPECT_TRUE(ValidateConfigValue("clock.background", str(bg), &error)) << bg;
  }
  EXPECT_FALSE(ValidateConfigValue("search.background", str("video"), &error));
  EXPECT_TRUE(ValidateConfigValue("backdrop.dim", ConfigValue(int64_t{80}), &error));
  EXPECT_FALSE(ValidateConfigValue("backdrop.dim", ConfigValue(int64_t{81}), &error));
  EXPECT_FALSE(ValidateConfigValue("backdrop.blur", ConfigValue(int64_t{-1}), &error));
  EXPECT_FALSE(ValidateConfigValue("backdrop.brightness", ConfigValue(int64_t{49}), &error));
  EXPECT_TRUE(ValidateConfigValue("backdrop.brightness", ConfigValue(int64_t{150}), &error));
  EXPECT_TRUE(ValidateConfigValue("backdrop.motion", str("off"), &error));
  EXPECT_FALSE(ValidateConfigValue("backdrop.motion", str("fast"), &error));
  EXPECT_TRUE(ValidateConfigValue("layout.align", str("center"), &error));
  EXPECT_TRUE(ValidateConfigValue("layout.searchBox", str("glass"), &error));
  EXPECT_TRUE(ValidateConfigValue("tiles.shape", str("circle"), &error));
  EXPECT_FALSE(ValidateConfigValue("tiles.labels", str("no"), &error));
  EXPECT_TRUE(ValidateConfigValue("clock.weight", str("thin"), &error));
  EXPECT_FALSE(ValidateConfigValue("clock.size", str("huge"), &error));
  EXPECT_TRUE(ValidateConfigValue("widgets.quote", ConfigValue(true), &error));
  EXPECT_FALSE(ValidateConfigValue("focus.day", ConfigValue(int64_t{100000000}), &error));
  auto note = ValidateConfigValue("focus.text", str("  Write \x01 the   report  "), &error);
  ASSERT_TRUE(note);
  EXPECT_EQ(std::get<std::string>(*note), "Write the report");
  // Defaults keep the page looking as before the new options.
  const Config d = DefaultConfig();
  EXPECT_EQ(std::get<int64_t>(d.at("backdrop.dim")), 0);
  EXPECT_EQ(std::get<int64_t>(d.at("backdrop.brightness")), 100);
  EXPECT_EQ(std::get<std::string>(d.at("layout.align")), "top");
  EXPECT_EQ(std::get<std::string>(d.at("clock.weight")), "light");
  EXPECT_TRUE(std::get<bool>(d.at("tiles.labels")));
  EXPECT_FALSE(std::get<bool>(d.at("widgets.focus")));
}
