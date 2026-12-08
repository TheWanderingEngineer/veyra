#include "app/features/history/core/history_url.h"

#include "app/core/internal_pages.h"


namespace veyra::history {
namespace {

char Lower(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

std::string ToLower(std::string_view s) {
  std::string out(s);
  for (char& c : out) c = Lower(c);
  return out;
}

bool StartsWithNoCase(std::string_view s, std::string_view prefix) {
  if (s.size() < prefix.size()) return false;
  for (size_t i = 0; i < prefix.size(); ++i) {
    if (Lower(s[i]) != Lower(prefix[i])) return false;
  }
  return true;
}

bool IsSpace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; }
bool IsAsciiAlnum(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

// Authority ("user@host:port") of a "scheme://authority/..." URL, or nullopt-ish
// (|ok| false) if the URL is not hierarchical.
std::string_view AuthorityOf(std::string_view url, bool* ok) {
  *ok = false;
  const std::string scheme = SchemeOf(url);
  if (scheme.empty()) return {};
  std::string_view rest = url.substr(scheme.size() + 1);
  if (rest.substr(0, 2) != "//") return {};
  rest.remove_prefix(2);
  const size_t end = rest.find_first_of("/?#\\");
  *ok = true;
  return rest.substr(0, end);
}

}  // namespace

std::string SchemeOf(std::string_view url) {
  if (url.empty() || !((url[0] >= 'a' && url[0] <= 'z') || (url[0] >= 'A' && url[0] <= 'Z'))) {
    return {};
  }
  for (size_t i = 1; i < url.size() && i < 32; ++i) {
    const char c = url[i];
    if (c == ':') return ToLower(url.substr(0, i));
    if (!IsAsciiAlnum(c) && c != '+' && c != '-' && c != '.') return {};
  }
  return {};
}

std::string HostOf(std::string_view url) {
  bool ok = false;
  std::string_view authority = AuthorityOf(url, &ok);
  if (!ok) return {};
  if (const size_t at = authority.rfind('@'); at != std::string_view::npos) {
    authority.remove_prefix(at + 1);
  }
  if (!authority.empty() && authority[0] == '[') {
    const size_t close = authority.find(']');
    return close == std::string_view::npos ? std::string() : ToLower(authority.substr(0, close + 1));
  }
  return ToLower(authority.substr(0, authority.find(':')));
}

bool IsLiveTitle(std::string_view url, std::string_view title) {
  if (!IsWorkspaceDocUrl(url)) return false;
  // [h:]m:ss followed by " · " (U+00B7).
  size_t i = 0;
  int groups = 0;
  while (true) {
    const size_t start = i;
    while (i < title.size() && title[i] >= '0' && title[i] <= '9') ++i;
    if (i == start || i - start > 2) return false;
    ++groups;
    if (i < title.size() && title[i] == ':' && groups < 3) {
      ++i;
      continue;
    }
    break;
  }
  return groups >= 2 && title.substr(i).starts_with(" \xC2\xB7 ");
}

bool ShouldRecordUrl(std::string_view url) {
  if (url.empty() || url.size() > kMaxUrlBytes) return false;
  // WRK-001: workspace documents (veyra://kanban/?id=...) are kept with their title, like pages.
  if (IsWorkspaceDocUrl(url)) return true;
  const std::string scheme = SchemeOf(url);
  if (scheme == "file") return StartsWithNoCase(url, "file://");
  if (scheme != "http" && scheme != "https") return false;
  bool ok = false;
  const std::string_view authority = AuthorityOf(url, &ok);
  if (!ok || authority.empty()) return false;
  // Never store credentials embedded in the URL.
  if (authority.find('@') != std::string_view::npos) return false;
  return !HostOf(url).empty();
}

std::string UrlKey(std::string_view url) {
  const std::string scheme = SchemeOf(url);
  if (scheme.empty()) return std::string(url);
  std::string_view rest = url.substr(scheme.size() + 1);
  if (rest.substr(0, 2) == "//") rest.remove_prefix(2);
  if ((scheme == "http" || scheme == "https") && StartsWithNoCase(rest, "www.")) rest.remove_prefix(4);
  return std::string(rest);
}

std::string NormalizeTypedText(std::string_view text) {
  while (!text.empty() && IsSpace(text.front())) text.remove_prefix(1);
  if (StartsWithNoCase(text, "https://")) {
    text.remove_prefix(8);
  } else if (StartsWithNoCase(text, "http://")) {
    text.remove_prefix(7);
  }
  if (StartsWithNoCase(text, "www.")) text.remove_prefix(4);
  return std::string(text);
}

bool HostMatches(std::string_view host, std::string_view pattern) {
  if (pattern.empty() || host.size() < pattern.size()) return false;
  if (host == pattern) return true;
  return host.size() > pattern.size() && host.substr(host.size() - pattern.size()) == pattern &&
         host[host.size() - pattern.size() - 1] == '.';
}

std::string NormalizeHostInput(std::string_view input) {
  while (!input.empty() && IsSpace(input.front())) input.remove_prefix(1);
  while (!input.empty() && IsSpace(input.back())) input.remove_suffix(1);
  if (input.empty() || input.size() > kMaxUrlBytes) return {};
  std::string host;
  if (input.find("://") != std::string_view::npos) {
    host = HostOf(input);
  } else {
    // Bare host, maybe with a path or port: "example.com/x", "localhost:3000".
    std::string_view h = input.substr(0, input.find_first_of("/?#"));
    if (!h.empty() && h[0] == '[') {
      const size_t close = h.find(']');
      if (close == std::string_view::npos) return {};
      h = h.substr(0, close + 1);
    } else {
      h = h.substr(0, h.find(':'));
    }
    host = ToLower(h);
  }
  while (!host.empty() && host.back() == '.') host.pop_back();
  if (host.empty() || host.size() > kMaxHostBytes) return {};
  const bool ipv6 = host.front() == '[';
  if (ipv6 && (host.size() < 3 || host.back() != ']')) return {};
  for (size_t i = 0; i < host.size(); ++i) {
    const char c = host[i];
    const bool ok = IsAsciiAlnum(c) || c == '.' || c == '-' || c == '_' ||
                    (ipv6 && (c == ':' || ((c == '[') && i == 0) || ((c == ']') && i == host.size() - 1)));
    if (!ok) return {};
  }
  if (host.front() == '.' || host.find("..") != std::string::npos) return {};
  return host;
}

std::string BuildFtsQuery(std::string_view text) {
  std::string out;
  std::string word;
  int words = 0;
  auto flush = [&] {
    if (word.empty()) return;
    if (words < 8) {
      if (!out.empty()) out += ' ';
      // Words only contain alphanumerics and non-ASCII bytes, so no quote can
      // appear inside; quoting makes FTS operators (AND, NEAR, *) literal.
      out += '"';
      out += word;
      out += "\"*";
      ++words;
    }
    word.clear();
  };
  for (const char c : text) {
    if (IsAsciiAlnum(c) || static_cast<unsigned char>(c) >= 0x80) {
      word += c;
    } else {
      flush();
    }
  }
  flush();
  return out;
}

std::string TruncateUtf8(std::string_view text, size_t max_bytes) {
  if (text.size() <= max_bytes) return std::string(text);
  size_t end = max_bytes;
  // Back up over continuation bytes (10xxxxxx) to the start of a sequence.
  while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) --end;
  return std::string(text.substr(0, end));
}

bool IsValidUtf8(std::string_view text) {
  size_t i = 0;
  while (i < text.size()) {
    const auto c = static_cast<unsigned char>(text[i]);
    size_t len = 0;
    unsigned min = 0;
    unsigned cp = 0;
    if (c < 0x80) {
      ++i;
      continue;
    } else if ((c & 0xE0) == 0xC0) {
      len = 2, min = 0x80, cp = c & 0x1F;
    } else if ((c & 0xF0) == 0xE0) {
      len = 3, min = 0x800, cp = c & 0x0F;
    } else if ((c & 0xF8) == 0xF0) {
      len = 4, min = 0x10000, cp = c & 0x07;
    } else {
      return false;
    }
    if (i + len > text.size()) return false;
    for (size_t k = 1; k < len; ++k) {
      const auto cc = static_cast<unsigned char>(text[i + k]);
      if ((cc & 0xC0) != 0x80) return false;
      cp = (cp << 6) | (cc & 0x3F);
    }
    if (cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return false;
    i += len;
  }
  return true;
}

}  // namespace veyra::history
