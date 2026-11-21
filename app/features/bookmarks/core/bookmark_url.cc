#include "app/features/bookmarks/core/bookmark_url.h"

#include <array>

#include "app/core/internal_pages.h"

namespace veyra::bookmarks {
namespace {

bool IsSpace(char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

std::string_view Trim(std::string_view s) {
  while (!s.empty() && IsSpace(s.front())) s.remove_prefix(1);
  while (!s.empty() && IsSpace(s.back())) s.remove_suffix(1);
  return s;
}

char Lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

// Lowercased scheme ("https") if |url| starts with "<scheme>:", else "".
std::string SchemeOf(std::string_view url) {
  if (url.empty()) return {};
  const char first = Lower(url.front());
  if (first < 'a' || first > 'z') return {};
  std::string scheme;
  for (char c : url) {
    if (c == ':') return scheme;
    c = Lower(c);
    const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '+' ||
                    c == '-' || c == '.';
    if (!ok) return {};
    scheme.push_back(c);
  }
  return {};  // No colon.
}

}  // namespace

bool IsBookmarkableUrl(std::string_view url) {
  if (url.empty() || url.size() > kMaxUrlBytes) return false;
  for (char c : url) {
    if (static_cast<unsigned char>(c) <= 0x20 || c == 0x7F) return false;
  }
  const std::string scheme = SchemeOf(url);
  if (scheme == "veyra") return !InternalPageHost(url).empty();
  static constexpr std::array<std::string_view, 4> kAllowed = {"http", "https", "file",
                                                               "ftp"};
  for (std::string_view allowed : kAllowed) {
    if (scheme == allowed) {
      // Something after "scheme:" (a bare "https:" is not a URL).
      return url.size() > scheme.size() + 1;
    }
  }
  return false;
}

std::string FixupTypedUrl(std::string_view text) {
  text = Trim(text);
  if (text.empty()) return {};
  const std::string scheme = SchemeOf(text);
  if (!scheme.empty()) {
    const std::string_view rest = text.substr(scheme.size() + 1);
    // "example.com:8080/x" is a host with a port, not a scheme.
    static constexpr std::array<std::string_view, 6> kOpaque = {
        "javascript", "data", "about", "mailto", "blob", "vbscript"};
    bool opaque = false;
    for (std::string_view s : kOpaque) opaque = opaque || scheme == s;
    if (opaque || (!rest.empty() && rest.front() == '/')) return std::string(text);
  }
  return "https://" + std::string(text);
}

std::string CleanTitle(std::string_view title) {
  std::string out;
  out.reserve(title.size());
  for (char c : title) {
    const auto u = static_cast<unsigned char>(c);
    out.push_back(u < 0x20 || u == 0x7F ? ' ' : c);
  }
  std::string_view trimmed = Trim(out);
  if (trimmed.size() > kMaxTitleBytes) {
    size_t cut = kMaxTitleBytes;
    // Do not split a UTF-8 sequence: back up over continuation bytes.
    while (cut > 0 && (static_cast<unsigned char>(trimmed[cut]) & 0xC0) == 0x80) --cut;
    trimmed = Trim(trimmed.substr(0, cut));
  }
  return std::string(trimmed);
}

}  // namespace veyra::bookmarks
