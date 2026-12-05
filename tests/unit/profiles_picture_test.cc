// Covers: PRF-003 (profile pictures: validation by signature and size, storage in profiles.db, migration of a
// version 2 file). Sync of the picture: tests/unit/sync_collections_test.cc (SyncProfiles.Picture*).

#include <chrono>
#include <filesystem>
#include <string>
#include <vector>

#include "app/services/db/database.h"
#include "app/services/db/db_worker.h"
#include "app/services/profiles/profile_store.h"
#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::profiles {
namespace {

std::string Base64(const std::string& in) {
  static constexpr char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  size_t i = 0;
  for (; i + 2 < in.size(); i += 3) {
    const uint32_t n = (static_cast<uint8_t>(in[i]) << 16) | (static_cast<uint8_t>(in[i + 1]) << 8) |
                       static_cast<uint8_t>(in[i + 2]);
    for (int k = 18; k >= 0; k -= 6) out += kAlphabet[(n >> k) & 63];
  }
  if (in.size() - i == 1) {
    const uint32_t n = static_cast<uint8_t>(in[i]) << 16;
    out += kAlphabet[(n >> 18) & 63];
    out += kAlphabet[(n >> 12) & 63];
    out += "==";
  } else if (in.size() - i == 2) {
    const uint32_t n = (static_cast<uint8_t>(in[i]) << 16) | (static_cast<uint8_t>(in[i + 1]) << 8);
    out += kAlphabet[(n >> 18) & 63];
    out += kAlphabet[(n >> 12) & 63];
    out += kAlphabet[(n >> 6) & 63];
    out += '=';
  }
  return out;
}

std::string Webp(size_t size, char fill = 'x') {
  std::string bytes = std::string("RIFF") + std::string("\x10\x00\x00\x00", 4) + "WEBPVP8 ";
  bytes.resize(size, fill);
  return bytes;
}
std::string Png(size_t size) {
  std::string bytes("\x89PNG\r\n\x1a\n\0\0\0\rIHDR", 16);
  bytes.resize(size, 'p');
  return bytes;
}
std::string Jpeg(size_t size) {
  std::string bytes("\xff\xd8\xff\xe0", 4);
  bytes.resize(size, 'j');
  return bytes;
}
std::string Url(const std::string& mime, const std::string& bytes) { return "data:" + mime + ";base64," + Base64(bytes); }

std::filesystem::path TempDir() {
  const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
  std::filesystem::path dir =
      std::filesystem::temp_directory_path() / ("veyra_profiles_picture_test_" + std::to_string(stamp));
  std::filesystem::create_directories(dir);
  return dir;
}

struct ScopedDir {
  std::filesystem::path path = TempDir();
  ~ScopedDir() {
    std::error_code ec;
    std::filesystem::remove_all(path, ec);
  }
  std::string db() const { return (path / "profiles.db").string(); }
};

TEST(ProfilesPicture, ValidatesFormatSignatureAndSize) {
  EXPECT_TRUE(IsValidPicture(""));
  EXPECT_TRUE(IsValidPicture(Url("image/webp", Webp(4000))));
  EXPECT_TRUE(IsValidPicture(Url("image/png", Png(4000))));
  EXPECT_TRUE(IsValidPicture(Url("image/jpeg", Jpeg(4001))));
  EXPECT_TRUE(IsValidPicture(Url("image/webp", Webp(kMaxPictureBytes))));
  EXPECT_TRUE(IsValidPicture(Url("image/webp", Webp(kMaxPictureBytes - 1))));
  EXPECT_TRUE(IsValidPicture(Url("image/webp", Webp(kMaxPictureBytes - 2))));
  EXPECT_LE(Url("image/jpeg", Jpeg(kMaxPictureBytes)).size(), kMaxPictureDataUrlBytes);
  // The data URL of the largest picture still fits in one 64 KiB bridge request with its JSON around it.
  EXPECT_LT(kMaxPictureDataUrlBytes + 200, 64u * 1024u);

  // Too large.
  EXPECT_FALSE(IsValidPicture(Url("image/webp", Webp(kMaxPictureBytes + 1))));
  // The signature decides, not the declared type.
  EXPECT_FALSE(IsValidPicture(Url("image/png", Webp(4000))));
  EXPECT_FALSE(IsValidPicture(Url("image/webp", Png(4000))));
  EXPECT_FALSE(IsValidPicture(Url("image/jpeg", std::string(4000, 'x'))));
  std::string riff_only = Webp(4000);
  riff_only.replace(8, 4, "AVI ");
  EXPECT_FALSE(IsValidPicture(Url("image/webp", riff_only)));
  // Other formats and URL kinds.
  EXPECT_FALSE(IsValidPicture(Url("image/gif", "GIF89a" + std::string(100, 'g'))));
  EXPECT_FALSE(IsValidPicture(Url("image/svg+xml", "<svg xmlns='http://www.w3.org/2000/svg'/>")));
  EXPECT_FALSE(IsValidPicture("https://example.com/me.webp"));
  EXPECT_FALSE(IsValidPicture("data:image/webp," + Webp(100)));
  EXPECT_FALSE(IsValidPicture("DATA:image/webp;base64," + Base64(Webp(100))));
  // Malformed base64: whitespace, URL-safe alphabet, missing padding, data after padding, non-canonical bits.
  const std::string good = Url("image/webp", Webp(100));  // 100 bytes: ends in "=="
  ASSERT_TRUE(IsValidPicture(good));
  EXPECT_FALSE(IsValidPicture(good.substr(0, 40) + " " + good.substr(40)));
  EXPECT_FALSE(IsValidPicture(good.substr(0, good.size() - 2)));
  EXPECT_FALSE(IsValidPicture(good + "AAAA"));
  std::string url_safe = Url("image/webp", Webp(300, '\xfb'));
  ASSERT_TRUE(IsValidPicture(url_safe));
  for (char& c : url_safe) {
    if (c == '+') c = '-';
    if (c == '/') c = '_';
  }
  EXPECT_FALSE(IsValidPicture(url_safe));
  std::string loose = good;
  loose[loose.size() - 3] = 'B';  // "..B==" leaves bits set in the padding
  EXPECT_FALSE(IsValidPicture(loose));
  EXPECT_FALSE(IsValidPicture("data:image/webp;base64,"));
  EXPECT_FALSE(IsValidPicture("data:image/webp;base64,UklGRg=="));  // "RIFF" only: too short
}

TEST(ProfilesPicture, SetPersistRemove) {
  ScopedDir dir;
  const std::string pic = Url("image/webp", Webp(9000));
  {
    ProfileStore store;
    ASSERT_TRUE(store.Load(dir.db(), 10));
    int notified = 0;
    store.AddObserver([&notified] { ++notified; });
    Profile work;
    ASSERT_EQ(store.Create("Work", "teal", "", 20, nullptr, &work), Error::kNone);
    EXPECT_TRUE(work.picture.empty());
    notified = 0;
    EXPECT_EQ(store.SetPicture(work.id, pic), Error::kNone);
    EXPECT_EQ(notified, 1);
    EXPECT_EQ(store.SetPicture(work.id, pic), Error::kNone);  // unchanged: no notification
    EXPECT_EQ(notified, 1);
    EXPECT_EQ(store.SetPicture(work.id, "data:image/gif;base64,R0lGODlh"), Error::kInvalidPicture);
    EXPECT_EQ(store.SetPicture(999, pic), Error::kNotFound);
    EXPECT_EQ(store.Find(work.id)->picture, pic);
    EXPECT_EQ(store.SetPicture(kDefaultProfileId, Url("image/png", Png(500))), Error::kNone);
    store.Shutdown();
  }
  {
    ProfileStore store;
    ASSERT_TRUE(store.Load(dir.db(), 30));
    const Profile* work = store.FindByNameOrDir("Work");
    ASSERT_NE(work, nullptr);
    EXPECT_EQ(work->picture, pic);
    EXPECT_EQ(store.Find(kDefaultProfileId)->picture, Url("image/png", Png(500)));
    // Other changes keep it.
    ASSERT_EQ(store.Update(work->id, std::string("Job"), std::nullopt, std::nullopt), Error::kNone);
    store.Touch(work->id, 40);
    EXPECT_EQ(store.Find(work->id)->picture, pic);
    // Remove.
    EXPECT_EQ(store.SetPicture(work->id, ""), Error::kNone);
    EXPECT_TRUE(store.Find(work->id)->picture.empty());
    store.Shutdown();
  }
  ProfileStore store;
  ASSERT_TRUE(store.Load(dir.db(), 50));
  EXPECT_TRUE(store.FindByNameOrDir("Job")->picture.empty());
  EXPECT_FALSE(store.Find(kDefaultProfileId)->picture.empty());
}

// A profiles.db written by 0.2.5 (schema version 2) gains the column; its rows and sync links are kept.
TEST(ProfilesPicture, MigratesVersion2File) {
  ScopedDir dir;
  {
    const std::vector<db::Migration> v2 = {
        {1,
         "CREATE TABLE profiles (id INTEGER PRIMARY KEY, name TEXT NOT NULL, color TEXT NOT NULL,"
         " avatar TEXT NOT NULL DEFAULT '', dir TEXT NOT NULL UNIQUE, ord INTEGER NOT NULL DEFAULT 0,"
         " created_at INTEGER NOT NULL DEFAULT 0, last_used INTEGER NOT NULL DEFAULT 0);"
         "CREATE TABLE meta (key TEXT PRIMARY KEY NOT NULL, value TEXT NOT NULL) WITHOUT ROWID;"
         "CREATE TABLE pending_deletions (dir TEXT PRIMARY KEY NOT NULL) WITHOUT ROWID;"},
        {2,
         "ALTER TABLE profiles ADD COLUMN sync_id TEXT NOT NULL DEFAULT '';"
         "ALTER TABLE profiles ADD COLUMN sync_meta TEXT NOT NULL DEFAULT '';"},
    };
    db::DbWorker worker(dir.db(), v2);
    worker.Post([](db::Database& db) {
      db.Execute(
          "INSERT INTO profiles (id, name, color, avatar, dir, ord, sync_id, sync_meta) VALUES"
          " (1, 'Default', 'indigo', '', 'Default', 0, 'abcdefgh', ':00:00:00'),"
          " (2, 'Work', 'teal', '', 'Profile-work', 1, '', '');");
    });
    worker.Flush();
    worker.Shutdown();
  }
  ProfileStore store;
  ASSERT_TRUE(store.Load(dir.db(), 10));
  EXPECT_FALSE(store.recovered_from_corruption());
  EXPECT_FALSE(store.unavailable());
  ASSERT_EQ(store.profiles().size(), 2u);
  EXPECT_EQ(store.Find(1)->sync_id, "abcdefgh");
  EXPECT_TRUE(store.Find(2)->picture.empty());
  const std::string pic = Url("image/jpeg", Jpeg(2000));
  ASSERT_EQ(store.SetPicture(2, pic), Error::kNone);
  store.Shutdown();
  ProfileStore again;
  ASSERT_TRUE(again.Load(dir.db(), 20));
  EXPECT_EQ(again.Find(2)->picture, pic);
}

}  // namespace
}  // namespace veyra::profiles
