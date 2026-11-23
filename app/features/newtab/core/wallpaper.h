// The new tab page's "your own image" background (NTP-003): validation of the
// image the page uploads in chunks (newtab.setWallpaper). The page decodes,
// scales and re-encodes the user's file before sending it, so only compact
// JPEG/PNG/WebP data up to kMaxWallpaperBytes is accepted; the bytes are
// checked against the real file signature, never trusted from the page.
// Nothing here touches the network. CEF-free, unit tested.
// Covers: NTP-001 (local data only), NTP-003 (custom background image)

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace veyra::newtab {

// Decoded image size limit (the page re-encodes to stay below it).
inline constexpr size_t kMaxWallpaperBytes = 3 * 1024 * 1024;
// Base64 characters per chunk (the bridge takes at most 64 KB per message).
inline constexpr size_t kMaxWallpaperChunkChars = 48 * 1024;
// Enough parts for kMaxWallpaperBytes in full chunks, with room to spare.
inline constexpr int kMaxWallpaperParts = 96;

// "image/jpeg", "image/png" or "image/webp" from the file signature, or ""
// for anything else.
std::string_view SniffImageType(const std::vector<uint8_t>& bytes);

// True if |text| is a well-formed, non-empty base64 image of an accepted type
// within the size limit (used for data read back from storage too).
bool IsValidWallpaper(std::string_view mime, std::string_view base64);

// Collects the chunks of one upload. Chunks arrive in order (0..parts-1) with
// the same token; a new token starts over. On the last chunk the whole image
// is decoded and checked.
class WallpaperUpload {
 public:
  enum class Status { kPartial, kComplete, kInvalid };

  // |token|: 1..32 characters [0-9a-z]. |error| gets a short message on
  // kInvalid (the upload is then dropped).
  Status Add(std::string_view token, int64_t part, int64_t parts,
             std::string_view data, std::string* error);

  // After kComplete: the image type (from the signature), its base64 text and
  // decoded size. Taking the data resets the upload.
  const std::string& mime() const { return mime_; }
  size_t bytes() const { return bytes_; }
  std::string TakeData();

  void Reset();

 private:
  std::string token_;
  int64_t next_ = 0;
  int64_t parts_ = 0;
  std::string data_;
  std::string mime_;
  size_t bytes_ = 0;
};

}  // namespace veyra::newtab
