#include "app/features/readinglist/core/reading_list_url.h"

#include <algorithm>
#include <cctype>
#include <cstdint>

#include "app/services/update/sha256.h"

namespace veyra::readinglist {
namespace {

char Lower(char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); }

bool StartsWithNoCase(std::string_view s, std::string_view prefix) {
  if (s.size() < prefix.size()) return false;
  for (size_t i = 0; i < prefix.size(); ++i) {
    if (Lower(s[i]) != prefix[i]) return false;
  }
  return true;
}

// Index just past "scheme://" for http(s), 0 if neither.
size_t AuthorityStart(std::string_view url) {
  if (StartsWithNoCase(url, "https://")) return 8;
  if (StartsWithNoCase(url, "http://")) return 7;
  return 0;
}

// End of the authority (first '/', '?' or '#' after |start|, or the end).
size_t AuthorityEnd(std::string_view url, size_t start) {
  const size_t end = url.find_first_of("/?#", start);
  return end == std::string_view::npos ? url.size() : end;
}

std::string_view HostOf(std::string_view url) {
  const size_t start = AuthorityStart(url);
  if (!start) return {};
  std::string_view authority = url.substr(start, AuthorityEnd(url, start) - start);
  if (const size_t at = authority.rfind('@'); at != std::string_view::npos) authority.remove_prefix(at + 1);
  if (!authority.empty() && authority.front() == '[') {
    const size_t close = authority.find(']');
    return close == std::string_view::npos ? std::string_view() : authority.substr(0, close + 1);
  }
  if (const size_t colon = authority.find(':'); colon != std::string_view::npos) authority = authority.substr(0, colon);
  return authority;
}

}  // namespace

bool IsSaveableUrl(std::string_view url) {
  if (url.empty() || url.size() > kMaxUrlBytes || !AuthorityStart(url)) return false;
  for (char c : url) {
    const auto u = static_cast<unsigned char>(c);
    if (u <= 0x20 || u == 0x7F) return false;
  }
  return !HostOf(url).empty();
}

std::string NormalizeUrl(std::string_view url) {
  if (!IsSaveableUrl(url)) return {};
  const size_t start = AuthorityStart(url);
  const size_t end = AuthorityEnd(url, start);
  std::string out;
  out.reserve(url.size());
  for (size_t i = 0; i < end; ++i) {
    // Scheme and authority lowercase; userinfo is rare and lowercased with it (as synced history does).
    out.push_back(Lower(url[i]));
  }
  std::string_view rest = url.substr(end);
  if (const size_t hash = rest.find('#'); hash != std::string_view::npos) rest = rest.substr(0, hash);
  out.append(rest);
  return out;
}

std::string ItemIdForUrl(std::string_view url) {
  const std::string normalized = NormalizeUrl(url);
  if (normalized.empty()) return {};
  update::Sha256 h;
  h.Update("readinglist:");
  h.Update(normalized);
  const update::Sha256Digest d = h.Final();
  static constexpr char kHex[] = "0123456789abcdef";
  std::string out;
  out.reserve(32);
  for (size_t i = 0; i < 16; ++i) {
    out.push_back(kHex[d[i] >> 4]);
    out.push_back(kHex[d[i] & 15]);
  }
  return out;
}

bool IsItemId(std::string_view id) {
  if (id.size() != 32) return false;
  for (char c : id) {
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  }
  return true;
}

std::string SiteOfUrl(std::string_view url) {
  std::string host;
  for (char c : HostOf(url)) host.push_back(Lower(c));
  if (host.rfind("www.", 0) == 0 && host.size() > 4) host.erase(0, 4);
  return host;
}

std::string CleanText(std::string_view text, size_t max_bytes) {
  std::string out;
  out.reserve(std::min(text.size(), max_bytes));
  bool space = false;
  for (size_t i = 0; i < text.size();) {
    const auto u = static_cast<unsigned char>(text[i]);
    // Length of this UTF-8 sequence (invalid lead bytes count as one byte and are dropped).
    size_t n = u < 0x80 ? 1 : (u >> 5) == 0x6 ? 2 : (u >> 4) == 0xE ? 3 : (u >> 3) == 0x1E ? 4 : 0;
    if (n == 0 || i + n > text.size()) {
      ++i;
      continue;
    }
    bool valid = true;
    for (size_t k = 1; k < n; ++k) valid = valid && (static_cast<unsigned char>(text[i + k]) >> 6) == 0x2;
    if (!valid) {
      ++i;
      continue;
    }
    const bool is_space = n == 1 && (u == ' ' || u == '\t' || u == '\n' || u == '\r' || u == '\f');
    // U+00A0 (no-break space) counts as a space too.
    const bool nbsp = n == 2 && u == 0xC2 && static_cast<unsigned char>(text[i + 1]) == 0xA0;
    if (is_space || nbsp) {
      space = !out.empty();
      i += n;
      continue;
    }
    if (n == 1 && (u < 0x20 || u == 0x7F)) {
      ++i;
      continue;
    }
    const size_t need = n + (space ? 1 : 0);
    if (out.size() + need > max_bytes) break;
    if (space) out.push_back(' ');
    space = false;
    out.append(text.substr(i, n));
    i += n;
  }
  return out;
}

}  // namespace veyra::readinglist
