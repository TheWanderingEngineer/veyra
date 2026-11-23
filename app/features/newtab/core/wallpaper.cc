#include "app/features/newtab/core/wallpaper.h"

#include <algorithm>
#include <initializer_list>

#include "app/services/update/crypto.h"

namespace veyra::newtab {
namespace {

// Base64 of kMaxWallpaperBytes, rounded up to whole quads.
constexpr size_t kMaxBase64Chars = (kMaxWallpaperBytes + 2) / 3 * 4;

bool IsBase64Char(char c) {
  return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
         (c >= '0' && c <= '9') || c == '+' || c == '/';
}

bool IsTokenChar(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z'); }

bool StartsWith(const std::vector<uint8_t>& b, size_t offset,
                std::initializer_list<uint8_t> sig) {
  if (b.size() < offset + sig.size()) return false;
  return std::equal(sig.begin(), sig.end(), b.begin() + static_cast<std::ptrdiff_t>(offset));
}

// Decodes |base64| and returns the sniffed type, or "" if it is not a valid
// image within the limit. |bytes| gets the decoded size.
std::string_view Check(std::string_view base64, size_t* bytes) {
  if (base64.empty() || base64.size() > kMaxBase64Chars) return {};
  std::vector<uint8_t> decoded;
  if (!update::Base64Decode(base64, &decoded)) return {};
  if (decoded.size() > kMaxWallpaperBytes) return {};
  if (bytes) *bytes = decoded.size();
  return SniffImageType(decoded);
}

}  // namespace

std::string_view SniffImageType(const std::vector<uint8_t>& b) {
  if (StartsWith(b, 0, {0xFF, 0xD8, 0xFF})) return "image/jpeg";
  if (StartsWith(b, 0, {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A})) return "image/png";
  if (StartsWith(b, 0, {'R', 'I', 'F', 'F'}) && StartsWith(b, 8, {'W', 'E', 'B', 'P'})) {
    return "image/webp";
  }
  return {};
}

bool IsValidWallpaper(std::string_view mime, std::string_view base64) {
  const std::string_view type = Check(base64, nullptr);
  return !type.empty() && type == mime;
}

WallpaperUpload::Status WallpaperUpload::Add(std::string_view token, int64_t part,
                                             int64_t parts, std::string_view data,
                                             std::string* error) {
  auto fail = [&](const char* why) {
    Reset();
    if (error) *error = why;
    return Status::kInvalid;
  };
  if (token.empty() || token.size() > 32 ||
      !std::all_of(token.begin(), token.end(), IsTokenChar)) {
    return fail("invalid token");
  }
  if (parts < 1 || parts > kMaxWallpaperParts || part < 0 || part >= parts) {
    return fail("invalid part");
  }
  if (token != token_) {
    // A new upload (or the first): it must start at part 0.
    Reset();
    if (part != 0) return fail("upload must start at part 0");
    token_ = std::string(token);
    parts_ = parts;
  }
  if (part != next_ || parts != parts_) return fail("parts out of order");
  if (data.empty() || data.size() > kMaxWallpaperChunkChars) return fail("invalid chunk size");
  // '=' padding only at the very end of the last chunk.
  const bool last = part == parts - 1;
  size_t body = data.size();
  if (last) {
    while (body > 0 && data.size() - body < 2 && data[body - 1] == '=') --body;
  }
  if (!std::all_of(data.begin(), data.begin() + static_cast<std::ptrdiff_t>(body), IsBase64Char) ||
      (!last && data.size() % 4 != 0)) {
    return fail("invalid chunk data");
  }
  if (data_.size() + data.size() > kMaxBase64Chars) return fail("image too large");
  data_.append(data);
  ++next_;
  if (!last) return Status::kPartial;

  size_t bytes = 0;
  const std::string_view type = Check(data_, &bytes);
  if (type.empty()) return fail("not a JPEG, PNG or WebP image within 3 MB");
  mime_ = std::string(type);
  bytes_ = bytes;
  return Status::kComplete;
}

std::string WallpaperUpload::TakeData() {
  std::string out = std::move(data_);
  Reset();
  return out;
}

void WallpaperUpload::Reset() {
  token_.clear();
  next_ = 0;
  parts_ = 0;
  data_.clear();
  data_.shrink_to_fit();
  mime_.clear();
  bytes_ = 0;
}

}  // namespace veyra::newtab
