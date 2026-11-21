#include "app/features/downloads/core/file_names.h"

#include <algorithm>
#include <cctype>
#include <utility>

namespace veyra::downloads {

namespace {

std::string Lower(std::string_view s) {
  std::string out(s);
  for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return out;
}

bool IsReservedDeviceName(std::string_view name) {
  // The part before the first dot, without trailing spaces ("nul .txt").
  std::string_view stem = name.substr(0, name.find('.'));
  while (!stem.empty() && stem.back() == ' ') stem.remove_suffix(1);
  const std::string s = Lower(stem);
  if (s == "con" || s == "prn" || s == "aux" || s == "nul" || s == "conin$" || s == "conout$") {
    return true;
  }
  return s.size() == 4 && (s.compare(0, 3, "com") == 0 || s.compare(0, 3, "lpt") == 0) &&
         s[3] >= '0' && s[3] <= '9';
}

void TrimEnd(std::string& s) {
  while (!s.empty() && (s.back() == '.' || s.back() == ' ')) s.pop_back();
}

// Cuts |s| to at most |max| bytes without splitting a UTF-8 sequence.
void TruncateUtf8(std::string& s, size_t max) {
  if (s.size() <= max) return;
  size_t cut = max;
  while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80) --cut;
  s.resize(cut);
}

// Splits "name.ext" into ("name", ".ext"); compound archive extensions stay
// together. No extension: ("name", "").
std::pair<std::string, std::string> SplitExtension(const std::string& name) {
  const std::string lower = Lower(name);
  for (const char* compound : {".tar.gz", ".tar.bz2", ".tar.xz", ".tar.zst"}) {
    const std::string_view c(compound);
    if (lower.size() > c.size() && lower.compare(lower.size() - c.size(), c.size(), c) == 0) {
      return {name.substr(0, name.size() - c.size()), name.substr(name.size() - c.size())};
    }
  }
  const size_t dot = name.rfind('.');
  if (dot == std::string::npos || dot == 0) return {name, ""};
  return {name.substr(0, dot), name.substr(dot)};
}

}  // namespace

std::string SanitizeFileName(std::string_view name) {
  const size_t slash = name.find_last_of("/\\");
  if (slash != std::string_view::npos) name.remove_prefix(slash + 1);

  std::string out;
  out.reserve(name.size());
  for (size_t i = 0; i < name.size(); ++i) {
    const unsigned char c = static_cast<unsigned char>(name[i]);
    // Bidirectional controls: U+200E/F, U+202A..U+202E, U+2066..U+2069.
    if (c == 0xE2 && i + 2 < name.size()) {
      const unsigned char c1 = static_cast<unsigned char>(name[i + 1]);
      const unsigned char c2 = static_cast<unsigned char>(name[i + 2]);
      if ((c1 == 0x80 && (c2 == 0x8E || c2 == 0x8F || (c2 >= 0xAA && c2 <= 0xAE))) ||
          (c1 == 0x81 && c2 >= 0xA6 && c2 <= 0xA9)) {
        i += 2;
        continue;
      }
    }
    if (c < 0x20 || c == 0x7F) continue;
    if (std::string_view("<>:\"/\\|?*").find(static_cast<char>(c)) != std::string_view::npos) {
      out.push_back('_');
      continue;
    }
    out.push_back(static_cast<char>(c));
  }

  // No leading spaces, no trailing dots/spaces (Windows drops them silently).
  const size_t first = out.find_first_not_of(' ');
  out.erase(0, first == std::string::npos ? out.size() : first);
  TrimEnd(out);
  if (out.empty()) return "download";
  if (IsReservedDeviceName(out)) out.insert(0, "_");

  if (out.size() > kMaxFileNameBytes) {
    auto [stem, ext] = SplitExtension(out);
    if (ext.size() > 32) {  // Not a real extension: cut the whole name.
      stem = out;
      ext.clear();
    }
    TruncateUtf8(stem, kMaxFileNameBytes - ext.size());
    TrimEnd(stem);
    out = (stem.empty() ? std::string("download") : stem) + ext;
  }
  return out;
}

std::string UniquePath(std::string_view dir, std::string_view name,
                       const std::function<bool(const std::string&)>& taken) {
  std::string prefix(dir);
  if (!prefix.empty() && prefix.back() != '/' && prefix.back() != '\\') prefix.push_back('/');
  const std::string file(name);
  std::string candidate = prefix + file;
  if (!taken(candidate)) return candidate;
  const auto [stem, ext] = SplitExtension(file);
  for (int i = 1; i < 10000; ++i) {
    candidate = prefix + stem + " (" + std::to_string(i) + ")" + ext;
    if (!taken(candidate)) return candidate;
  }
  return candidate;  // 10000 copies: give up and let the download overwrite.
}

std::string SanitizeUrlForMotw(std::string_view url) {
  if (url.size() > 8192) return {};
  for (char c : url) {
    if (static_cast<unsigned char>(c) <= 0x20 || c == 0x7F) return {};
  }
  const std::string lower = Lower(url.substr(0, 8));
  std::string scheme;
  if (lower.compare(0, 7, "http://") == 0) {
    scheme = "http";
  } else if (lower.compare(0, 8, "https://") == 0) {
    scheme = "https";
  } else {
    return {};
  }
  std::string_view rest = url.substr(scheme.size() + 3);
  const size_t hash = rest.find('#');
  if (hash != std::string_view::npos) rest = rest.substr(0, hash);
  const size_t authority_end = std::min(rest.find_first_of("/?"), rest.size());
  std::string_view authority = rest.substr(0, authority_end);
  const size_t at = authority.rfind('@');
  if (at != std::string_view::npos) authority.remove_prefix(at + 1);
  if (authority.empty()) return {};
  return scheme + "://" + std::string(authority) + std::string(rest.substr(authority_end));
}

std::string BuildZoneIdentifier(std::string_view host_url, std::string_view referrer_url,
                                bool is_private) {
  std::string out = "[ZoneTransfer]\r\nZoneId=3\r\n";
  const std::string host = is_private ? std::string() : SanitizeUrlForMotw(host_url);
  const std::string referrer = is_private ? std::string() : SanitizeUrlForMotw(referrer_url);
  if (!referrer.empty() && !host.empty()) out += "ReferrerUrl=" + referrer + "\r\n";
  out += "HostUrl=" + (host.empty() ? std::string("about:internet") : host) + "\r\n";
  return out;
}

}  // namespace veyra::downloads
