// Live (video) backgrounds of the new tab page (NTP-003): the catalog compiled into the app, and the rules the
// downloader and the veyra://livebg/ file origin follow. CEF-free, unit tested (tests/unit/newtab_live_test.cc).
//
// A live background is a short seamless WebM loop (VP9/AV1, no audio; the macOS build has no H.264) plus a still
// poster (WebP), both hosted on the update feed server under <feed>/backgrounds/<file> and downloaded on demand by
// the browser process (app/features/newtab/live_backgrounds.h). The catalog pins every file's size and SHA-256:
// a download is kept only if both match, so the feed (plain HTTP on the owner's tailnet) cannot hand out anything
// else. Adding a clip: tools/design/encode_background.ps1 prints the entry for live_catalog_entries.inc, then
// tools/release/publish_backgrounds.ps1 copies the files to the feed (docs/bridge/newtab.md, "Live backgrounds").
// Covers: NTP-003 (live backgrounds)

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace veyra::newtab {

struct LiveBackground {
  std::string id;        // [a-z0-9-]{1,32}; the config value is "live:<id>"
  std::string name;      // display name, <= 40 characters
  std::string category;  // one of kLiveCategories
  std::string file;      // the loop: [a-z0-9-]{1,64}.webm
  uint64_t bytes = 0;    // its exact size (1 .. kMaxLiveVideoBytes)
  std::string sha256;    // 64 lowercase hex characters
  std::string poster;    // the still: [a-z0-9-]{1,64}.webp
  uint64_t poster_bytes = 0;  // 1 .. kMaxLivePosterBytes
  std::string poster_sha256;
  int width = 0;         // of the video, 320..3840
  int height = 0;        // 180..2160
  std::string tone;      // "dark" (light text) or "light" (dark text), as the page's toneOf()
};

inline constexpr uint64_t kMaxLiveVideoBytes = 64ull * 1024 * 1024;
inline constexpr uint64_t kMaxLivePosterBytes = 1024ull * 1024;
inline constexpr std::string_view kLiveCategories[] = {"anime", "cozy", "rain", "nature", "pixel", "city", "space"};
// The config value prefix of a live background ("live:<id>").
inline constexpr std::string_view kLivePrefix = "live:";
// Folder of the files below the feed URL.
inline constexpr std::string_view kLiveFeedFolder = "backgrounds/";

// The catalog compiled into this build (live_catalog_entries.inc), validated once: an invalid entry is left out
// (and fails the unit test that checks the table).
const std::vector<LiveBackground>& BuiltInLiveCatalog();

bool IsValidLiveId(std::string_view id);
// "live:<valid id>".
bool IsLiveBackgroundValue(std::string_view value);
// Checks every field of |entry|; |why| (optional) gets the first problem.
bool IsValidLiveEntry(const LiveBackground& entry, std::string* why = nullptr);

// A catalog in JSON ({"items": [{"id", "name", "category", "file", "bytes", "sha256", "poster", "posterBytes",
// "posterSha256", "width", "height", "tone"}, ...]}), as the test switch --veyra-livebg-catalog-test reads it.
// nullopt (and |error|) if the document or any entry is invalid, or ids / file names repeat.
std::optional<std::vector<LiveBackground>> ParseLiveCatalog(std::string_view json, std::string* error = nullptr);

const LiveBackground* FindLive(const std::vector<LiveBackground>& catalog, std::string_view id);

// A file name of the catalog: the entry and whether it is the poster.
struct LiveFile {
  const LiveBackground* entry = nullptr;
  bool poster = false;
  uint64_t bytes() const { return poster ? entry->poster_bytes : entry->bytes; }
  const std::string& sha256() const { return poster ? entry->poster_sha256 : entry->sha256; }
};
std::optional<LiveFile> FindLiveFile(const std::vector<LiveBackground>& catalog, std::string_view name);

// <base>backgrounds/<file> for a valid feed base URL (http(s), ending in "/", no query); "" otherwise.
std::string LiveFileUrl(std::string_view base, std::string_view file);

// Cache folder housekeeping: which of the files found in the folder (name, size) to delete. Kept: a catalog file
// with its exact size, and "<catalog file>.part" smaller than it (a resumable download). Everything else goes:
// files no longer in the catalog (and their .part), finished files of the wrong size, oversized .part files.
struct CacheFile {
  std::string name;
  uint64_t size = 0;
};
std::vector<std::string> StaleLiveFiles(const std::vector<LiveBackground>& catalog,
                                        const std::vector<CacheFile>& files);

// HTTP Range for a file of |size| bytes ("bytes=first-[last]" or "bytes=-suffix"; one range only). nullopt for an
// absent or unparseable header (serve the whole file); |unsatisfiable| set when it starts past the end (416).
// Returns the inclusive byte range.
std::optional<std::pair<uint64_t, uint64_t>> ParseByteRange(std::string_view header, uint64_t size,
                                                            bool* unsatisfiable);


}  // namespace veyra::newtab
