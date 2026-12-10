#include "app/core/tabs/smart_title.h"

#include <algorithm>
#include <array>
#include <optional>
#include <utility>
#include <vector>

namespace veyra::tabs {
namespace {

// ---------------------------------------------------------------------------
// UTF-8 <-> code points

std::u32string Decode(std::string_view s) {
  std::u32string out;
  out.reserve(s.size());
  size_t i = 0;
  while (i < s.size()) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    char32_t cp = 0xFFFD;
    size_t len = 1;
    if (c < 0x80) {
      cp = c;
    } else if ((c >> 5) == 0x6 && i + 1 < s.size()) {
      len = 2;
      cp = ((c & 0x1Fu) << 6) | (static_cast<unsigned char>(s[i + 1]) & 0x3Fu);
      if (cp < 0x80) cp = 0xFFFD;
    } else if ((c >> 4) == 0xE && i + 2 < s.size()) {
      len = 3;
      cp = ((c & 0x0Fu) << 12) | ((static_cast<unsigned char>(s[i + 1]) & 0x3Fu) << 6) |
           (static_cast<unsigned char>(s[i + 2]) & 0x3Fu);
      if (cp < 0x800) cp = 0xFFFD;
    } else if ((c >> 3) == 0x1E && i + 3 < s.size()) {
      len = 4;
      cp = ((c & 0x07u) << 18) | ((static_cast<unsigned char>(s[i + 1]) & 0x3Fu) << 12) |
           ((static_cast<unsigned char>(s[i + 2]) & 0x3Fu) << 6) | (static_cast<unsigned char>(s[i + 3]) & 0x3Fu);
      if (cp < 0x10000 || cp > 0x10FFFF) cp = 0xFFFD;
    }
    for (size_t k = 1; k < len; ++k) {
      if ((static_cast<unsigned char>(s[i + k]) & 0xC0) != 0x80) {
        cp = 0xFFFD;
        len = k;
        break;
      }
    }
    out.push_back(cp);
    i += len;
  }
  return out;
}

std::string Encode(std::u32string_view s) {
  std::string out;
  out.reserve(s.size());
  for (char32_t cp : s) {
    if (cp < 0x80) {
      out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
      out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
      out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
      out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
  }
  return out;
}

bool IsSpace(char32_t c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v' || c == 0xA0 ||
         (c >= 0x2000 && c <= 0x200B) || c == 0x202F || c == 0x205F || c == 0x3000 || c == 0x1680;
}

// Emoji, pictographs and decorative symbols (the clutter of rule 1).
bool IsDecoration(char32_t c) {
  return (c >= 0x1F000 && c <= 0x1FAFF) || (c >= 0x2600 && c <= 0x27BF) || (c >= 0x2B00 && c <= 0x2BFF) ||
         (c >= 0x25A0 && c <= 0x25FF) || (c >= 0x2300 && c <= 0x23FF) || c == 0x2022 || c == 0x00B7 ||
         c == 0x2023 || c == 0x2043;
}

// Parts of an emoji sequence: variation selectors, joiner, keycap, tags.
bool IsEmojiPart(char32_t c) {
  return c == 0xFE0F || c == 0xFE0E || c == 0x200D || c == 0x20E3 || (c >= 0xE0020 && c <= 0xE007F);
}

bool IsDecorationOrPart(char32_t c) { return IsDecoration(c) || IsEmojiPart(c); }

std::u32string CollapseSpaces(std::u32string_view s) {
  std::u32string out;
  bool space = false;
  for (char32_t c : s) {
    if (IsSpace(c) || c < 0x20 || c == 0x7F) {
      space = !out.empty();
      continue;
    }
    if (space) out.push_back(' ');
    space = false;
    out.push_back(c);
  }
  return out;
}

void Trim(std::u32string& s) {
  while (!s.empty() && s.back() == ' ') s.pop_back();
  size_t i = 0;
  while (i < s.size() && s[i] == ' ') ++i;
  s.erase(0, i);
}

bool IsAsciiDigit(char32_t c) { return c >= '0' && c <= '9'; }

char32_t Lower(char32_t c) { return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c; }

std::string LowerAscii(std::string_view s) {
  std::string out(s);
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return out;
}

// ---------------------------------------------------------------------------
// Rule 1: counters, emoji, punctuation

// "(236)", "(99+)", "(1.2k)", "[3]": digits with an optional "+" / "k".
bool IsCounter(std::u32string_view s) {
  if (s.size() < 3) return false;
  const char32_t open = s.front();
  const char32_t close = s.back();
  if (!((open == '(' && close == ')') || (open == '[' && close == ']'))) return false;
  const std::u32string_view inner = s.substr(1, s.size() - 2);
  if (inner.empty() || !IsAsciiDigit(inner.front())) return false;
  for (char32_t c : inner) {
    if (!IsAsciiDigit(c) && c != '+' && c != 'k' && c != 'K' && c != '.' && c != ',') return false;
  }
  return true;
}

void StripCounters(std::u32string& s) {
  for (bool again = true; again;) {
    again = false;
    if (!s.empty() && (s.front() == '(' || s.front() == '[')) {
      const size_t end = s.find(s.front() == '(' ? U')' : U']');
      if (end != std::u32string::npos && end + 1 < s.size() && s[end + 1] == ' ' &&
          IsCounter(std::u32string_view(s).substr(0, end + 1))) {
        s.erase(0, end + 2);
        again = true;
      }
    }
    if (!s.empty() && (s.back() == ')' || s.back() == ']')) {
      const size_t open = s.find_last_of(s.back() == ')' ? U'(' : U'[');
      if (open != std::u32string::npos && open > 0 && s[open - 1] == ' ' &&
          IsCounter(std::u32string_view(s).substr(open))) {
        s.erase(open - 1);
        again = true;
      }
    }
  }
}

void StripDecoration(std::u32string& s) {
  // At either end: emoji and symbols (with the spaces next to them).
  size_t i = 0;
  while (i < s.size() && (IsDecorationOrPart(s[i]) || s[i] == ' ')) ++i;
  s.erase(0, i);
  while (!s.empty() && (IsDecorationOrPart(s.back()) || s.back() == ' ')) s.pop_back();
  // Inside: a run of several emoji keeps the first one (with its skin tone,
  // variation selector or joined parts).
  std::u32string out;
  out.reserve(s.size());
  bool in_run = false;   // The last character was part of an emoji.
  bool skipping = false; // ...of one that is dropped.
  char32_t prev = 0;
  for (char32_t c : s) {
    const bool part = IsEmojiPart(c) || (c >= 0x1F3FB && c <= 0x1F3FF) || prev == 0x200D ||
                      (c >= 0x1F1E6 && c <= 0x1F1FF && prev >= 0x1F1E6 && prev <= 0x1F1FF);
    prev = c;
    if (in_run && part) {
      if (!skipping) out.push_back(c);
      continue;
    }
    if (IsDecoration(c) && c != 0x00B7 && c != 0x2022) {
      skipping = in_run;
      in_run = true;
      if (!skipping) out.push_back(c);
      continue;
    }
    in_run = skipping = false;
    out.push_back(c);
  }
  s = std::move(out);
  // "!!!" -> "!", "???" -> "?".
  std::u32string tidy;
  for (char32_t c : s) {
    if ((c == '!' || c == '?') && !tidy.empty() && tidy.back() == c) continue;
    tidy.push_back(c);
  }
  s = std::move(tidy);
  Trim(s);
}

// ---------------------------------------------------------------------------
// Addresses

struct UrlParts {
  std::string scheme;
  std::string host;  // Lower case, no "www." / "m.", no port.
  std::string path;  // From the first "/" (or empty).
  std::string query;
};

UrlParts ParseUrl(std::string_view url) {
  UrlParts p;
  const size_t colon = url.find("://");
  if (colon == std::string_view::npos) return p;
  p.scheme = LowerAscii(url.substr(0, colon));
  std::string_view rest = url.substr(colon + 3);
  const size_t hash = rest.find('#');
  if (hash != std::string_view::npos) rest = rest.substr(0, hash);
  const size_t host_end = rest.find_first_of("/?");
  std::string_view authority = rest.substr(0, host_end);
  rest = host_end == std::string_view::npos ? std::string_view() : rest.substr(host_end);
  if (const size_t at = authority.rfind('@'); at != std::string_view::npos) authority = authority.substr(at + 1);
  if (const size_t port = authority.rfind(':'); port != std::string_view::npos && authority.find(']') == std::string_view::npos) {
    authority = authority.substr(0, port);
  }
  p.host = LowerAscii(authority);
  for (const char* prefix : {"www.", "m.", "mobile."}) {
    if (p.host.rfind(prefix, 0) == 0 && p.host.size() > std::char_traits<char>::length(prefix) + 3) {
      p.host.erase(0, std::char_traits<char>::length(prefix));
      break;
    }
  }
  const size_t q = rest.find('?');
  p.path = std::string(rest.substr(0, q));
  if (q != std::string_view::npos) p.query = std::string(rest.substr(q + 1));
  return p;
}

std::vector<std::string> Labels(const std::string& host) {
  std::vector<std::string> out;
  size_t start = 0;
  while (start <= host.size()) {
    const size_t dot = host.find('.', start);
    out.push_back(host.substr(start, dot == std::string::npos ? std::string::npos : dot - start));
    if (dot == std::string::npos) break;
    start = dot + 1;
  }
  return out;
}

// The registrable name of the host: "stackoverflow" for stackoverflow.com,
// "bbc" for bbc.co.uk, "wikipedia" for ar.wikipedia.org.
std::string MainLabel(const std::string& host) {
  const std::vector<std::string> labels = Labels(host);
  const size_t n = labels.size();
  if (n == 0) return {};
  if (n == 1) return labels[0];
  static const std::array<std::string_view, 10> kSecondLevel = {"co", "com", "org", "net", "gov", "ac", "edu", "or", "ne", "go"};
  if (n >= 3 && labels[n - 1].size() == 2 &&
      std::find(kSecondLevel.begin(), kSecondLevel.end(), labels[n - 2]) != kSecondLevel.end()) {
    return labels[n - 3];
  }
  return labels[n - 2];
}

bool HostIs(const std::string& host, std::string_view domain) {
  return host == domain || (host.size() > domain.size() && host.ends_with(domain) &&
                            host[host.size() - domain.size() - 1] == '.');
}

int HexValue(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

std::string UnescapeQueryValue(std::string_view v) {
  std::string out;
  for (size_t i = 0; i < v.size(); ++i) {
    if (v[i] == '+') {
      out.push_back(' ');
    } else if (v[i] == '%' && i + 2 < v.size() && HexValue(v[i + 1]) >= 0 && HexValue(v[i + 2]) >= 0) {
      out.push_back(static_cast<char>(HexValue(v[i + 1]) * 16 + HexValue(v[i + 2])));
      i += 2;
    } else {
      out.push_back(v[i]);
    }
  }
  return out;
}

std::optional<std::string> QueryParam(const std::string& query, std::string_view name) {
  size_t start = 0;
  while (start <= query.size()) {
    size_t end = query.find('&', start);
    if (end == std::string::npos) end = query.size();
    const std::string_view pair = std::string_view(query).substr(start, end - start);
    const size_t eq = pair.find('=');
    if (eq != std::string_view::npos && pair.substr(0, eq) == name) return UnescapeQueryValue(pair.substr(eq + 1));
    start = end + 1;
  }
  return std::nullopt;
}

// Rule 2: the query of a search results page, if |url| is one.
std::optional<std::string> SearchQuery(const UrlParts& p) {
  if (p.scheme != "https" && p.scheme != "http") return std::nullopt;
  const std::string& h = p.host;
  const std::string main = MainLabel(h);
  const char* param = nullptr;
  if (main == "google" && p.path.rfind("/search", 0) == 0) param = "q";
  else if (HostIs(h, "bing.com") && p.path.rfind("/search", 0) == 0) param = "q";
  else if (HostIs(h, "duckduckgo.com")) param = "q";
  else if (h == "search.brave.com" && p.path.rfind("/search", 0) == 0) param = "q";
  else if (HostIs(h, "ecosia.org") && p.path.rfind("/search", 0) == 0) param = "q";
  else if (HostIs(h, "kagi.com") && p.path.rfind("/search", 0) == 0) param = "q";
  else if (HostIs(h, "mojeek.com") && p.path.rfind("/search", 0) == 0) param = "q";
  else if (HostIs(h, "qwant.com")) param = "q";
  else if (HostIs(h, "search.yahoo.com") && p.path.rfind("/search", 0) == 0) param = "p";
  else if (main == "yandex" && p.path.rfind("/search", 0) == 0) param = "text";
  else if (HostIs(h, "youtube.com") && p.path == "/results") param = "search_query";
  else if (HostIs(h, "startpage.com") && p.path.find("search") != std::string::npos) {
    if (auto v = QueryParam(p.query, "query")) return v;
    param = "q";
  }
  if (!param) return std::nullopt;
  return QueryParam(p.query, param);
}

// ---------------------------------------------------------------------------
// Rule 3: segments and site names

constexpr std::u32string_view kSeparators[] = {
    U" :: ", U" - ", U" – ", U" — ", U" ― ", U" | ", U" ｜ ", U" · ", U" • ", U" ⋅ ", U" » ", U" « ", U" › ", U" ‹ ",
    U" : ", U" / ", U" ~ "};

struct Segment {
  std::u32string text;
  std::u32string sep_before;  // The separator in front of it ("" for the first).
};

std::vector<Segment> Split(const std::u32string& s) {
  std::vector<Segment> out;
  Segment current;
  size_t i = 0;
  while (i < s.size()) {
    bool matched = false;
    for (std::u32string_view sep : kSeparators) {
      if (s.compare(i, sep.size(), sep) == 0 && !current.text.empty()) {
        out.push_back(std::move(current));
        current = Segment{};
        current.sep_before = std::u32string(sep);
        i += sep.size();
        matched = true;
        break;
      }
    }
    if (!matched) current.text.push_back(s[i++]);
  }
  if (!current.text.empty()) out.push_back(std::move(current));
  // A separator at the very end ("Title -") leaves nothing after it.
  for (Segment& seg : out) Trim(seg.text);
  std::erase_if(out, [](const Segment& seg) { return seg.text.empty(); });
  if (!out.empty()) out.front().sep_before.clear();
  return out;
}

std::u32string Join(const std::vector<Segment>& segs) {
  std::u32string out;
  for (size_t i = 0; i < segs.size(); ++i) {
    if (i) out += segs[i].sep_before.empty() ? std::u32string(U" · ") : segs[i].sep_before;
    out += segs[i].text;
  }
  return out;
}

// Letters and digits only, ASCII in lower case ("Stack Overflow" ->
// "stackoverflow", "BBC News عربي" -> "bbcnewsعربي").
std::u32string Norm(std::u32string_view s) {
  std::u32string out;
  for (char32_t c : s) {
    if (c < 0x80) {
      if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || IsAsciiDigit(c)) out.push_back(Lower(c));
    } else if (!IsSpace(c) && !IsDecorationOrPart(c) && !(c >= 0x2000 && c <= 0x206F) && c != 0x0640) {
      out.push_back(c);
    }
  }
  return out;
}

size_t Words(std::u32string_view s) {
  size_t n = s.empty() ? 0 : 1;
  for (char32_t c : s) n += c == ' ' ? 1 : 0;
  return n;
}

// Names of sites whose title name is not their address (Arabic names, Gmail).
struct KnownSite {
  std::string_view domain;
  std::u32string_view name;
};
constexpr KnownSite kKnownSites[] = {
    {"mail.google.com", U"Gmail"},
    {"ar.wikipedia.org", U"ويكيبيديا"},
    {"aljazeera.net", U"الجزيرة نت"},
    {"aljazeera.net", U"الجزيرة"},
    {"alarabiya.net", U"العربية"},
    {"alarabiya.net", U"العربية نت"},
    {"skynewsarabia.com", U"سكاي نيوز عربية"},
    {"youm7.com", U"اليوم السابع"},
    {"masrawy.com", U"مصراوي"},
    {"mawdoo3.com", U"موضوع"},
    {"almasryalyoum.com", U"المصري اليوم"},
    {"aawsat.com", U"الشرق الأوسط"},
    {"twitter.com", U"X"},
    {"x.com", U"X"},
    {"news.ycombinator.com", U"Hacker News"},
    {"developer.mozilla.org", U"MDN"},
    {"nytimes.com", U"The New York Times"},
    {"theguardian.com", U"The Guardian"},
    {"docs.google.com", U"Google Docs"},
};

// Well-known names that end titles on any address (Medium on its custom
// domains, embedded viewers, ...).
constexpr std::u32string_view kBrands[] = {
    U"YouTube",       U"Medium",        U"GitHub",        U"Wikipedia",      U"Wikipedia, the free encyclopedia",
    U"Reddit",        U"Google Docs",   U"Google Sheets", U"Google Slides",  U"Google Drive",
    U"Gmail",         U"Stack Overflow", U"DuckDuckGo",   U"Brave Search",   U"Bing",
    U"Startpage",     U"Ecosia",        U"Kagi",          U"Twitch",         U"Netflix",
    U"Spotify",       U"LinkedIn",      U"Facebook",      U"Instagram",      U"Substack",
    U"Notion",        U"Figma",         U"Discord",       U"Slack",          U"MDN Web Docs",
    U"ويكيبيديا",     U"Google Search", U"Wikipédia",     U"Outlook",        U"npm",
};

bool StartsWith(std::u32string_view s, std::u32string_view prefix) {
  return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}
bool EndsWith(std::u32string_view s, std::u32string_view suffix) {
  return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

bool NamesSite(const std::u32string& seg, const UrlParts& url) {
  const std::u32string n = Norm(seg);
  if (n.empty() || Words(seg) > 4) return false;
  for (const KnownSite& k : kKnownSites) {
    if (HostIs(url.host, k.domain) && Norm(k.name) == n) return true;
  }
  const std::u32string main = Decode(MainLabel(url.host));
  if (main.size() >= 2) {
    if (n == main) return true;
    if (main.size() >= 3 && n.size() > main.size() && StartsWith(n, main) && Words(seg) <= 3) return true;
    if (n.size() >= 4 && main.size() > n.size() && (EndsWith(main, n) || StartsWith(main, n))) return true;
  }
  return false;
}

bool IsBrand(const std::u32string& seg) {
  const std::u32string n = Norm(seg);
  if (n.empty()) return false;
  for (std::u32string_view b : kBrands) {
    if (Norm(b) == n) return true;
  }
  return false;
}

bool IsEmail(const std::u32string& seg) {
  const size_t at = seg.find('@');
  return at != std::u32string::npos && at > 0 && seg.find('.', at) != std::u32string::npos &&
         seg.find(' ') == std::u32string::npos;
}

bool IsByline(const std::u32string& seg) {
  return (StartsWith(seg, U"by ") || StartsWith(seg, U"By ")) && Words(seg) <= 5;
}

// ---------------------------------------------------------------------------
// Rule 4: length

constexpr std::u32string_view kDanglingWords[] = {
    U"a",   U"an",   U"the", U"of",  U"in", U"on",  U"for", U"to",   U"and", U"or", U"with",
    U"at",  U"by",   U"from", U"is", U"are", U"vs", U"vs.", U"&",    U"de",  U"la", U"le",
    U"في",  U"من",   U"على", U"إلى", U"عن", U"و",   U"مع",  U"أو",   U"ثم"};

bool IsTrailingPunct(char32_t c) {
  return c == ' ' || c == ',' || c == ';' || c == ':' || c == '-' || c == 0x2013 || c == 0x2014 || c == '|' ||
         c == 0x00B7 || c == '(' || c == '[' || c == '/' || c == 0x060C /* Arabic comma */ || c == '.';
}

std::u32string CutAtWord(std::u32string s, size_t max) {
  if (s.size() <= max) return s;
  const size_t limit = max - 1;  // Room for "…".
  size_t cut = limit;
  const size_t space = s.rfind(' ', limit);
  if (space != std::u32string::npos && space >= limit / 2) cut = space;
  // A sentence: at the end of a clause (", " or "; ") when one ends in the
  // last part of what fits, rather than in the middle of the next clause.
  for (const char32_t mark : {U',', U';', char32_t{0x060C}}) {
    const size_t at = s.rfind(mark, limit - 1);
    if (at != std::u32string::npos && at + 1 < s.size() && s[at + 1] == ' ' && at >= (limit * 3) / 5) {
      cut = at;
      break;
    }
  }
  s.erase(cut);
  for (bool again = true; again;) {
    again = false;
    while (!s.empty() && IsTrailingPunct(s.back())) {
      s.pop_back();
      again = true;
    }
    const size_t sp = s.rfind(' ');
    if (sp != std::u32string::npos && sp > 0) {
      std::u32string last = s.substr(sp + 1);
      for (char32_t& c : last) c = Lower(c);
      if (std::find(std::begin(kDanglingWords), std::end(kDanglingWords), last) != std::end(kDanglingWords)) {
        s.erase(sp);
        again = true;
      }
    }
  }
  s.push_back(0x2026);
  return s;
}

// A trailing "(...)" or "[...]" (Official Video, 4K, 2024): dropped when the
// title is too long and enough is left.
bool DropTrailingBrackets(std::u32string& s) {
  if (s.empty() || (s.back() != ')' && s.back() != ']')) return false;
  const size_t open = s.find_last_of(s.back() == ')' ? U'(' : U'[');
  if (open == std::u32string::npos || open < 12) return false;
  s.erase(open);
  Trim(s);
  while (!s.empty() && IsTrailingPunct(s.back())) s.pop_back();
  return true;
}

// Words that name what a page about a place is (the end of "Unayzah,
// Al-Qassim, Saudi Arabia Weather Forecast"), lower case.
constexpr std::u32string_view kTopicWords[] = {
    U"weather",  U"forecast", U"forecasts", U"hourly",   U"daily",      U"weekly",   U"monthly",  U"radar",
    U"map",      U"maps",     U"local",     U"current",  U"conditions", U"today",    U"tomorrow", U"tonight",
    U"time",     U"news",     U"hotels",    U"hotel",    U"restaurants", U"things",  U"to",       U"do",
    U"attractions", U"travel", U"guide",    U"temperature", U"air",     U"quality",  U"report",   U"sunrise",
    U"sunset",   U"prayer",   U"times",     U"flights",  U"events",     U"and",      U"&",        U"homes",
    U"for",      U"sale",     U"rent",      U"jobs",     U"climate",    U"rain",     U"snow",     U"wind",
    U"طقس",      U"الطقس",    U"حالة",      U"توقعات",   U"مواقيت",     U"الصلاة",   U"أخبار",    U"خريطة"};
// At least one of these (or a word containing it: "10-Day") makes the end of
// a title a topic.
constexpr std::u32string_view kStrongTopicWords[] = {
    U"weather", U"forecast", U"radar", U"map", U"hotel", U"restaurant", U"attraction", U"things", U"temperature",
    U"prayer", U"sunrise", U"sunset", U"flights", U"air", U"climate", U"-day", U"-hour", U"طقس", U"توقعات",
    U"مواقيت", U"خريطة"};
// Words a topic must not start with ("to Do" alone, "for Sale").
constexpr std::u32string_view kTopicJoiners[] = {U"to", U"for", U"and", U"&", U"do"};

bool IsTopicWord(std::u32string w) {
  for (char32_t& c : w) c = Lower(c);
  while (!w.empty() && (w.back() == '.' || w.back() == ',' || w.back() == ':')) w.pop_back();
  // "10-Day", "14-day", "48-Hour".
  size_t digits = 0;
  while (digits < w.size() && IsAsciiDigit(w[digits])) ++digits;
  if (digits > 0 && digits < w.size() && w[digits] == '-') {
    const std::u32string unit = w.substr(digits + 1);
    if (unit == U"day" || unit == U"days" || unit == U"hour" || unit == U"hours" || unit == U"week") return true;
  }
  return std::find(std::begin(kTopicWords), std::end(kTopicWords), w) != std::end(kTopicWords);
}

std::vector<std::u32string> SplitWords(const std::u32string& s) {
  std::vector<std::u32string> out;
  size_t start = 0;
  while (start <= s.size()) {
    const size_t end = std::min(s.find(' ', start), s.size());
    if (end > start) out.push_back(s.substr(start, end - start));
    start = end + 1;
  }
  return out;
}

// A title that starts with a list of places ("Unayzah, Al-Qassim, Saudi
// Arabia Weather Forecast", "Weather for Unayzah, Al Qassim, Saudi Arabia")
// keeps its first place and what the page is about ("Unayzah Weather
// Forecast"), else the places that fit ("Weather for Unayzah, Al Qassim").
// nullopt when |s| is not such a list.
std::optional<std::u32string> ShortenPlaceList(const std::u32string& s, size_t max) {
  std::vector<std::u32string> parts;
  size_t start = 0;
  for (size_t at = s.find(U", "); at != std::u32string::npos; at = s.find(U", ", start)) {
    parts.push_back(s.substr(start, at - start));
    start = at + 2;
  }
  parts.push_back(s.substr(start));
  if (parts.size() < 3) return std::nullopt;  // "City, Region, Country" at least.
  for (size_t i = 0; i + 1 < parts.size(); ++i) {
    const std::u32string& p = parts[i];
    // Places are short names, not clauses.
    if (p.empty() || Words(p) > 3 || p.size() > 28 || IsAsciiDigit(p.front())) return std::nullopt;
  }
  const std::vector<std::u32string> last = SplitWords(parts.back());
  size_t topic = last.size();
  while (topic > 0 && IsTopicWord(last[topic - 1])) --topic;
  while (topic < last.size()) {
    std::u32string w = last[topic];
    for (char32_t& c : w) c = Lower(c);
    if (std::find(std::begin(kTopicJoiners), std::end(kTopicJoiners), w) == std::end(kTopicJoiners)) break;
    ++topic;
  }
  // The last part is a place name too (at most 3 words) before its topic:
  // a headline with commas is not a list of places.
  if (topic == 0 || topic > 3) return std::nullopt;
  if (topic < last.size()) {
    // A real topic, not only "today" or "news" (a headline's last words).
    bool strong = false;
    for (size_t i = topic; i < last.size(); ++i) {
      std::u32string w = last[i];
      for (char32_t& c : w) c = Lower(c);
      for (std::u32string_view k : kStrongTopicWords) strong = strong || w.find(k) != std::u32string::npos;
    }
    if (!strong) return std::nullopt;
    std::u32string out = parts.front();
    for (size_t i = topic; i < last.size(); ++i) out += U" " + last[i];
    if (out.size() <= max) return out;
  }
  std::u32string out = parts.front();
  if (out.size() > max) return std::nullopt;
  for (size_t i = 1; i < parts.size(); ++i) {
    const std::u32string next = out + U", " + parts[i];
    if (next.size() > max) break;
    out = next;
  }
  return out;
}

std::u32string Shorten(const std::vector<Segment>& segs, size_t max) {
  std::u32string joined = Join(segs);
  if (joined.size() <= max) return joined;
  // Leading segments while they fit (at least something meaningful).
  std::vector<Segment> kept;
  for (const Segment& seg : segs) {
    std::vector<Segment> next = kept;
    next.push_back(seg);
    if (Join(next).size() > max) break;
    kept = std::move(next);
  }
  if (!kept.empty() && Join(kept).size() >= 12) return Join(kept);
  std::u32string s = segs.size() > 1 && segs.front().text.size() >= 12 ? segs.front().text : joined;
  if (s.size() > max) {
    if (std::optional<std::u32string> places = ShortenPlaceList(s, max)) return *places;
  }
  // "Head: subtitle" keeps its head.
  if (s.size() > max) {
    const size_t colon = s.find(U": ");
    if (colon != std::u32string::npos && colon >= 8 && colon <= max) return s.substr(0, colon);
  }
  if (s.size() > max) DropTrailingBrackets(s);
  return CutAtWord(std::move(s), max);
}

bool LooksLikeAddress(const std::u32string& s, std::string_view url) {
  if (s.find(' ') != std::u32string::npos) return false;
  if (s.find(U"://") != std::u32string::npos) return true;
  const std::string text = Encode(s);
  if (!url.empty() && (url == text || url.find(text) != std::string_view::npos)) return true;
  return s.find('.') != std::u32string::npos && s.find('/') != std::u32string::npos;
}

}  // namespace

SmartTitle ShortenTitle(std::string_view title, std::string_view url) {
  SmartTitle out;
  out.text = std::string(title);
  const UrlParts parts = ParseUrl(url);
  std::u32string s = CollapseSpaces(Decode(title));
  Trim(s);

  // Rule 2: search results show the query.
  if (std::optional<std::string> query = SearchQuery(parts)) {
    std::u32string q = CollapseSpaces(Decode(*query));
    Trim(q);
    if (!q.empty()) {
      out.text = Encode(CutAtWord(std::move(q), kSmartTitleMax));
      out.search = true;
      out.changed = out.text != title;
      return out;
    }
  }
  if (s.empty() || LooksLikeAddress(s, url)) {
    out.text = Encode(s.empty() ? Decode(title) : s);
    out.changed = out.text != title;
    return out;
  }
  const std::u32string original = s;

  // Rule 1.
  StripCounters(s);
  StripDecoration(s);
  StripCounters(s);
  if (s.empty()) s = original;

  // Rule 3.
  std::vector<Segment> segs = Split(s);
  for (Segment& seg : segs) StripCounters(seg.text);
  std::erase_if(segs, [](const Segment& seg) { return seg.text.empty(); });
  if (segs.empty()) segs.push_back(Segment{s, {}});
  std::optional<std::u32string> site;
  for (bool again = true; again && segs.size() > 1;) {
    again = false;
    if (NamesSite(segs.back().text, parts) || IsBrand(segs.back().text)) {
      if (!site) site = segs.back().text;
      segs.pop_back();
      again = true;
    } else if (NamesSite(segs.front().text, parts)) {
      if (!site) site = segs.front().text;
      segs.erase(segs.begin());
      if (!segs.empty()) segs.front().sep_before.clear();
      again = true;
    }
  }
  if (segs.size() == 1 && !site && NamesSite(segs.front().text, parts)) site = segs.front().text;
  // Clutter that only now stands at an end ("radio 📚 - YouTube").
  if (site) {
    StripDecoration(segs.front().text);
    StripDecoration(segs.back().text);
    std::erase_if(segs, [](const Segment& seg) { return seg.text.empty(); });
    if (segs.empty()) segs.push_back(Segment{s, {}});
    segs.front().sep_before.clear();
  }
  if (segs.size() > 1) {
    std::vector<Segment> rest;
    for (Segment& seg : segs) {
      if (!IsEmail(seg.text) && !(IsByline(seg.text) && &seg != &segs.front())) rest.push_back(std::move(seg));
    }
    if (!rest.empty()) {
      rest.front().sep_before.clear();
      segs = std::move(rest);
    }
  }
  // A site's home page: its name.
  const bool home = parts.path.empty() || parts.path == "/";
  std::u32string result;
  if (home && site && parts.query.empty()) {
    result = *site;
  } else {
    // Rule 4.
    result = Shorten(segs, kSmartTitleMax);
  }
  Trim(result);
  if (result.size() < 2) result = original.size() <= kSmartTitleMax ? original : CutAtWord(original, kSmartTitleMax);
  out.text = Encode(result);
  out.changed = out.text != title;
  return out;
}

}  // namespace veyra::tabs
