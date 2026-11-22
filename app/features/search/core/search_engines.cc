#include "app/features/search/core/search_engines.h"

#include <algorithm>
#include <cctype>
#include <set>

namespace veyra::search {
namespace {

bool IsSpace(char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

std::string_view Trim(std::string_view s) {
  while (!s.empty() && IsSpace(s.front())) s.remove_prefix(1);
  while (!s.empty() && IsSpace(s.back())) s.remove_suffix(1);
  return s;
}

bool HasControl(std::string_view s) {
  return std::any_of(s.begin(), s.end(), [](char c) {
    const unsigned char uc = static_cast<unsigned char>(c);
    return uc < 0x20 || uc == 0x7F;
  });
}

bool IsValidUtf8(std::string_view s) {
  size_t i = 0;
  while (i < s.size()) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    size_t extra = 0;
    uint32_t cp = 0;
    if (c < 0x80) {
      ++i;
      continue;
    } else if ((c & 0xE0) == 0xC0) {
      extra = 1;
      cp = c & 0x1F;
    } else if ((c & 0xF0) == 0xE0) {
      extra = 2;
      cp = c & 0x0F;
    } else if ((c & 0xF8) == 0xF0) {
      extra = 3;
      cp = c & 0x07;
    } else {
      return false;
    }
    if (i + extra >= s.size()) return false;
    for (size_t k = 1; k <= extra; ++k) {
      const unsigned char cc = static_cast<unsigned char>(s[i + k]);
      if ((cc & 0xC0) != 0x80) return false;
      cp = (cp << 6) | (cc & 0x3F);
    }
    if ((extra == 1 && cp < 0x80) || (extra == 2 && cp < 0x800) ||
        (extra == 3 && cp < 0x10000) || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
      return false;
    }
    i += extra + 1;
  }
  return true;
}

std::vector<std::string_view> Split(std::string_view s, char sep) {
  std::vector<std::string_view> out;
  size_t start = 0;
  while (true) {
    const size_t end = s.find(sep, start);
    out.push_back(s.substr(start, end == std::string_view::npos ? std::string_view::npos
                                                                : end - start));
    if (end == std::string_view::npos) break;
    start = end + 1;
  }
  return out;
}

bool IsValidName(std::string_view name) {
  return !name.empty() && name.size() <= kMaxNameBytes && !HasControl(name) &&
         IsValidUtf8(name);
}

bool IsCustomId(std::string_view id) {
  const std::string_view prefix = kCustomIdPrefix;
  if (id.size() <= prefix.size() || id.size() > prefix.size() + 9 ||
      id.substr(0, prefix.size()) != prefix) {
    return false;
  }
  const std::string_view digits = id.substr(prefix.size());
  return digits.front() != '0' &&
         std::all_of(digits.begin(), digits.end(),
                     [](char c) { return std::isdigit(static_cast<unsigned char>(c)); });
}

bool KeywordTaken(const std::vector<Engine>& engines, std::string_view keyword,
                  std::string_view except_id) {
  if (keyword.empty()) return false;
  return std::any_of(engines.begin(), engines.end(), [&](const Engine& e) {
    return e.id != except_id && e.keyword == keyword;
  });
}

}  // namespace

const std::vector<Engine>& BuiltinEngines() {
  // Suggestion endpoints are listed in docs/NETWORK_ENDPOINTS.md (R4). Only
  // engines with a public, cookie-free OpenSearch suggestion endpoint have
  // one; the others simply show no remote suggestions.
  static const std::vector<Engine> engines = {
      {"brave", "Brave Search", "b", "https://search.brave.com/search?q={q}",
       "https://search.brave.com/api/suggest?q={q}", true, false},
      {"duckduckgo", "DuckDuckGo", "d", "https://duckduckgo.com/?q={q}",
       "https://duckduckgo.com/ac/?q={q}&type=list", true, false},
      {"startpage", "Startpage", "sp", "https://www.startpage.com/sp/search?query={q}", "",
       true, false},
      {"ecosia", "Ecosia", "eco", "https://www.ecosia.org/search?q={q}", "", true, false},
      {"kagi", "Kagi", "kagi", "https://kagi.com/search?q={q}", "", true, false},
      {"google", "Google", "g", "https://www.google.com/search?q={q}",
       "https://www.google.com/complete/search?client=firefox&q={q}", true, false},
      {"bing", "Bing", "bing", "https://www.bing.com/search?q={q}",
       "https://www.bing.com/osjson.aspx?query={q}", true, false},
      {"youtube", "YouTube", "yt", "https://www.youtube.com/results?search_query={q}", "",
       true, true},
      {"wikipedia", "Wikipedia", "w", "https://en.wikipedia.org/wiki/Special:Search?search={q}",
       "https://en.wikipedia.org/w/api.php?action=opensearch&format=json&search={q}", true,
       true},
      {"github", "GitHub", "gh", "https://github.com/search?q={q}", "", true, true},
  };
  return engines;
}

const Engine* FindEngine(const std::vector<Engine>& engines, std::string_view id) {
  for (const Engine& e : engines) {
    if (e.id == id) return &e;
  }
  return nullptr;
}

const Engine* FindEngineByKeyword(const std::vector<Engine>& engines,
                                  std::string_view keyword) {
  if (keyword.empty()) return nullptr;
  for (const Engine& e : engines) {
    if (e.keyword == keyword) return &e;
  }
  return nullptr;
}

bool IsValidSearchTemplate(std::string_view t) {
  if (t.empty() || t.size() > kMaxTemplateBytes || HasControl(t) || !IsValidUtf8(t)) {
    return false;
  }
  if (std::any_of(t.begin(), t.end(), IsSpace)) return false;
  std::string lower(t.substr(0, 8));
  std::transform(lower.begin(), lower.end(), lower.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  size_t host_start = 0;
  if (lower.rfind("https://", 0) == 0) {
    host_start = 8;
  } else if (lower.rfind("http://", 0) == 0) {
    host_start = 7;
  } else {
    return false;
  }
  // A host before the path, and the placeholder not inside it (the query
  // must never pick the server).
  const size_t host_end = t.find_first_of("/?#", host_start);
  const std::string_view host = t.substr(host_start, host_end == std::string_view::npos
                                                         ? std::string_view::npos
                                                         : host_end - host_start);
  if (host.empty() || host.find('%') != std::string_view::npos ||
      host.find('{') != std::string_view::npos || host.find('@') != std::string_view::npos) {
    return false;
  }
  return HasQueryPlaceholder(t);
}

std::vector<Engine> ParseCustomEngines(std::string_view stored) {
  std::vector<Engine> out;
  for (std::string_view line : Split(stored, '\n')) {
    if (out.size() >= kMaxCustomEngines) break;
    if (line.empty()) continue;
    const std::vector<std::string_view> f = Split(line, '\t');
    if (f.size() != 5 || !IsCustomId(f[0]) || FindEngine(out, f[0])) continue;
    EngineInput input{std::string(f[1]), std::string(f[2]), std::string(f[3]),
                      std::string(f[4])};
    // Keywords of earlier custom engines only; clashes with built-ins are
    // resolved in AllEngines (the built-in keeps it).
    EngineCheck check = ValidateEngine(input, out, f[0]);
    if (!check.ok) continue;
    out.push_back(std::move(check.engine));
  }
  return out;
}

std::string SerializeCustomEngines(const std::vector<Engine>& engines) {
  std::string out;
  for (const Engine& e : engines) {
    if (e.builtin) continue;
    if (!out.empty()) out += '\n';
    out += e.id + '\t' + e.name + '\t' + e.keyword + '\t' + e.url_template + '\t' +
           e.suggest_template;
  }
  return out;
}

std::map<std::string, std::string> ParseKeywordOverrides(std::string_view stored) {
  std::map<std::string, std::string> out;
  for (std::string_view line : Split(stored, '\n')) {
    const std::vector<std::string_view> f = Split(line, '\t');
    if (f.size() != 2 || !FindEngine(BuiltinEngines(), f[0])) continue;
    if (!f[1].empty() && !IsValidKeyword(f[1])) continue;
    out[std::string(f[0])] = std::string(f[1]);
  }
  return out;
}

std::string SerializeKeywordOverrides(const std::map<std::string, std::string>& overrides) {
  std::string out;
  for (const auto& [id, keyword] : overrides) {
    if (!out.empty()) out += '\n';
    out += id + '\t' + keyword;
  }
  return out;
}

std::vector<Engine> AllEngines(std::string_view custom_engines,
                               std::string_view keyword_overrides) {
  std::vector<Engine> all = BuiltinEngines();
  const std::map<std::string, std::string> overrides = ParseKeywordOverrides(keyword_overrides);
  for (Engine& e : all) {
    if (auto it = overrides.find(e.id); it != overrides.end()) e.keyword = it->second;
  }
  for (Engine& e : ParseCustomEngines(custom_engines)) all.push_back(std::move(e));
  // One engine per keyword: the first keeps it.
  std::set<std::string> seen;
  for (Engine& e : all) {
    if (e.keyword.empty()) continue;
    if (!seen.insert(e.keyword).second) e.keyword.clear();
  }
  return all;
}

std::string DefaultTemplate(const std::vector<Engine>& engines, std::string_view id) {
  if (const Engine* e = FindEngine(engines, id)) return e->url_template;
  return FindEngine(BuiltinEngines(), kDefaultEngine)->url_template;
}

std::vector<SearchKeyword> KeywordsFor(const std::vector<Engine>& engines) {
  std::vector<SearchKeyword> out;
  for (const Engine& e : engines) {
    if (e.keyword.empty()) continue;
    out.push_back({e.keyword, e.name, e.url_template, "engine:" + e.id});
  }
  return out;
}

EngineCheck ValidateEngine(const EngineInput& input, const std::vector<Engine>& engines,
                           std::string_view self_id) {
  EngineCheck check;
  const std::string_view name = Trim(input.name);
  if (!IsValidName(name)) {
    check.error = "name: 1-64 characters";
    return check;
  }
  std::string keyword;
  if (!ValidateKeywordChange(input.keyword, engines, self_id, &keyword, &check.error)) {
    return check;
  }
  const std::string_view url = Trim(input.url_template);
  if (!IsValidSearchTemplate(url)) {
    check.error = "url: an http(s) address with %s where the search terms go";
    return check;
  }
  const std::string_view suggest = Trim(input.suggest_template);
  if (!suggest.empty() && !IsValidSearchTemplate(suggest)) {
    check.error = "suggestUrl: empty or an http(s) address with %s";
    return check;
  }
  check.ok = true;
  check.engine.id = std::string(self_id);
  check.engine.name = std::string(name);
  check.engine.keyword = keyword;
  check.engine.url_template = std::string(url);
  check.engine.suggest_template = std::string(suggest);
  return check;
}

bool ValidateKeywordChange(std::string_view keyword, const std::vector<Engine>& engines,
                           std::string_view engine_id, std::string* normalized,
                           std::string* error) {
  const std::string_view trimmed = Trim(keyword);
  normalized->clear();
  if (trimmed.empty()) return true;
  *normalized = NormalizeKeyword(trimmed);
  if (normalized->empty()) {
    *error = "keyword: 1-32 letters, digits, '.', '-' or '_'; not a local host name or a number";
    return false;
  }
  if (KeywordTaken(engines, *normalized, engine_id)) {
    *error = "keyword: already used by another search engine";
    normalized->clear();
    return false;
  }
  return true;
}

std::string NextCustomId(const std::vector<Engine>& custom) {
  long long max = 0;
  for (const Engine& e : custom) {
    if (!IsCustomId(e.id)) continue;
    max = std::max(max, std::stoll(e.id.substr(sizeof(kCustomIdPrefix) - 1)));
  }
  return kCustomIdPrefix + std::to_string(max + 1);
}

}  // namespace veyra::search
