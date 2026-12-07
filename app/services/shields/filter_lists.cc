#include "app/services/shields/filter_lists.h"

#include <cctype>

namespace veyra::shields {
namespace {

std::string_view Trim(std::string_view s) {
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) {
    s.remove_prefix(1);
  }
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) {
    s.remove_suffix(1);
  }
  return s;
}

bool StartsWith(std::string_view s, std::string_view prefix) {
  return s.substr(0, prefix.size()) == prefix;
}

// Recursive-descent evaluator: expr := and ('||' and)*; and := unary ('&&'
// unary)*; unary := '!' unary | '(' expr ')' | token.
class ExprParser {
 public:
  explicit ExprParser(std::string_view s) : s_(s) {}
  bool Parse() {
    const bool v = Or();
    return v;
  }

 private:
  void Skip() {
    while (pos_ < s_.size() && (s_[pos_] == ' ' || s_[pos_] == '\t')) ++pos_;
  }
  bool Or() {
    bool v = And();
    for (;;) {
      Skip();
      if (s_.substr(pos_, 2) != "||") return v;
      pos_ += 2;
      const bool rhs = And();
      v = v || rhs;
    }
  }
  bool And() {
    bool v = Unary();
    for (;;) {
      Skip();
      if (s_.substr(pos_, 2) != "&&") return v;
      pos_ += 2;
      const bool rhs = Unary();
      v = v && rhs;
    }
  }
  bool Unary() {
    Skip();
    if (pos_ >= s_.size()) return false;
    if (s_[pos_] == '!') {
      ++pos_;
      return !Unary();
    }
    if (s_[pos_] == '(') {
      ++pos_;
      const bool v = Or();
      Skip();
      if (pos_ < s_.size() && s_[pos_] == ')') ++pos_;
      return v;
    }
    const size_t start = pos_;
    while (pos_ < s_.size() &&
           (std::isalnum(static_cast<unsigned char>(s_[pos_])) || s_[pos_] == '_')) {
      ++pos_;
    }
    if (pos_ == start) {
      ++pos_;  // Unknown character: skip it, evaluate as false.
      return false;
    }
    const std::string_view token = s_.substr(start, pos_ - start);
    // What uBlock Origin reports on Chromium (MV2) for the features Veyra's
    // engine supports. cap_html_filtering (##^) and env_mv3 are not.
    return token == "env_chromium" || token == "ext_ublock" ||
           token == "cap_user_stylesheet" || token == "true";
  }

  std::string_view s_;
  size_t pos_ = 0;
};

}  // namespace

std::optional<Level> ParseLevel(std::string_view name) {
  if (name == "off") return Level::kOff;
  if (name == "standard") return Level::kStandard;
  if (name == "aggressive") return Level::kAggressive;
  return std::nullopt;
}

std::string_view LevelName(Level level) {
  switch (level) {
    case Level::kOff:
      return "off";
    case Level::kAggressive:
      return "aggressive";
    case Level::kStandard:
    default:
      return "standard";
  }
}

const std::vector<ListSpec>& BuiltinLists() {
  static const std::vector<ListSpec> lists = {
      {"easylist", "EasyList", "https://easylist.to/easylist/easylist.txt",
       "https://easylist.to/", "GPL-3.0-or-later / CC BY-SA 3.0", Level::kStandard,
       true},
      {"easyprivacy", "EasyPrivacy", "https://easylist.to/easylist/easyprivacy.txt",
       "https://easylist.to/", "GPL-3.0-or-later / CC BY-SA 3.0", Level::kStandard,
       true},
      {"ubo-filters", "uBlock Origin filters",
       "https://ublockorigin.github.io/uAssets/filters/filters.min.txt",
       "https://github.com/uBlockOrigin/uAssets", "GPL-3.0", Level::kStandard, true},
      {"ubo-privacy", "uBlock Origin filters - Privacy",
       "https://ublockorigin.github.io/uAssets/filters/privacy.min.txt",
       "https://github.com/uBlockOrigin/uAssets", "GPL-3.0", Level::kStandard, true},
      {"ubo-unbreak", "uBlock Origin filters - Unbreak",
       "https://ublockorigin.github.io/uAssets/filters/unbreak.min.txt",
       "https://github.com/uBlockOrigin/uAssets", "GPL-3.0", Level::kStandard, true},
      {"ubo-quick-fixes", "uBlock Origin filters - Quick fixes",
       "https://ublockorigin.github.io/uAssets/filters/quick-fixes.min.txt",
       "https://github.com/uBlockOrigin/uAssets", "GPL-3.0", Level::kStandard, true},
      {"peter-lowe", "Peter Lowe's Ad and tracking server list",
       "https://pgl.yoyo.org/adservers/serverlist.php?hostformat=adblockplus&showintro=1&mimetype=plaintext",
       "https://pgl.yoyo.org/adservers/",
       "Free for non-commercial use (https://pgl.yoyo.org/adservers/policy.php)",
       Level::kStandard, true},
      {"easylist-cookie", "EasyList Cookie List",
       "https://secure.fanboy.co.nz/fanboy-cookiemonster.txt", "https://easylist.to/",
       "CC BY 3.0", Level::kStandard, true},
      {"fanboy-annoyance", "Fanboy's Annoyance List",
       "https://secure.fanboy.co.nz/fanboy-annoyance.txt", "https://easylist.to/",
       "CC BY 3.0", Level::kAggressive, true},
  };
  return lists;
}

const ListSpec* FindList(std::string_view id) {
  for (const ListSpec& spec : BuiltinLists()) {
    if (spec.id == id) return &spec;
  }
  return nullptr;
}

bool EvaluatePreprocessorExpression(std::string_view expr) {
  return ExprParser(expr).Parse();
}

std::string PreprocessFilterList(std::string_view text) {
  std::string out;
  out.reserve(text.size());
  // Each open !#if: {this branch active, parent active, else seen}.
  struct Frame {
    bool active;
    bool parent;
  };
  std::vector<Frame> stack;
  bool active = true;
  size_t pos = 0;
  while (pos < text.size()) {
    size_t end = text.find('\n', pos);
    if (end == std::string_view::npos) end = text.size();
    const std::string_view raw = text.substr(pos, end - pos);
    pos = end + 1;
    if (raw.size() >= 2 && raw[0] == '!' && raw[1] == '#') {
      const std::string_view line = Trim(raw);
      if (StartsWith(line, "!#if ") || line == "!#if") {
        const bool cond = EvaluatePreprocessorExpression(line.substr(4));
        stack.push_back({cond, active});
        active = active && cond;
        continue;
      }
      if (StartsWith(line, "!#else")) {
        if (!stack.empty()) {
          stack.back().active = !stack.back().active;
          active = stack.back().parent && stack.back().active;
        }
        continue;
      }
      if (StartsWith(line, "!#endif")) {
        if (!stack.empty()) {
          active = stack.back().parent;
          stack.pop_back();
        }
        continue;
      }
      if (StartsWith(line, "!#include")) continue;
    }
    if (!active) continue;
    out.append(raw);
    out.push_back('\n');
  }
  return out;
}

size_t CountRules(std::string_view text) {
  size_t rules = 0;
  size_t pos = 0;
  while (pos < text.size()) {
    size_t end = text.find('\n', pos);
    if (end == std::string_view::npos) end = text.size();
    const std::string_view line = Trim(text.substr(pos, end - pos));
    pos = end + 1;
    if (line.empty() || line[0] == '!' || line[0] == '[') continue;
    if (line[0] == '#' && (line.size() < 2 || line[1] != '#')) continue;  // hosts comment
    ++rules;
  }
  return rules;
}

bool LooksLikeFilterList(std::string_view text, size_t min_rules) {
  if (text.empty() || text.size() > kMaxListBytes) return false;
  if (StartsWith(text, "\xEF\xBB\xBF")) text.remove_prefix(3);
  // HTML error pages, captive portals.
  std::string_view head = Trim(text.substr(0, 512));
  while (!head.empty() && (head.front() == '\n' || head.front() == ' ')) head.remove_prefix(1);
  if (!head.empty() && head.front() == '<') return false;
  // Binary data (NUL bytes) in the first 64 KB.
  if (text.substr(0, 65536).find('\0') != std::string_view::npos) return false;
  return CountRules(text) >= min_rules;
}

bool IsScriptletRule(std::string_view line) {
  size_t pos = 0;
  while ((pos = line.find("#+js(", pos)) != std::string_view::npos) {
    if (pos >= 1 && (line[pos - 1] == '#' ||
                     (pos >= 2 && line[pos - 1] == '@' && line[pos - 2] == '#'))) {
      return true;
    }
    pos += 5;
  }
  return false;
}

void SplitScriptletRules(std::string_view text, std::string* rest, std::string* scriptlets) {
  rest->reserve(rest->size() + text.size());
  size_t pos = 0;
  while (pos < text.size()) {
    size_t end = text.find('\n', pos);
    if (end == std::string_view::npos) end = text.size();
    const std::string_view line = text.substr(pos, end - pos);
    pos = end + 1;
    std::string* out = IsScriptletRule(line) ? scriptlets : rest;
    out->append(line);
    out->push_back('\n');
  }
}

bool IsTrustedList(std::string_view id) {
  return StartsWith(id, "ubo-");
}

void CollectScriptletHosts(std::string_view text, std::set<std::string, std::less<>>* out) {
  size_t pos = 0;
  while (pos < text.size()) {
    size_t end = text.find('\n', pos);
    if (end == std::string_view::npos) end = text.size();
    const std::string_view line = text.substr(pos, end - pos);
    pos = end + 1;
    const size_t at = line.find("##+js(");
    if (at == std::string_view::npos || at == 0) continue;  // Exceptions use #@#.
    std::string_view domains = line.substr(0, at);
    while (!domains.empty()) {
      const size_t comma = domains.find(',');
      std::string_view d = domains.substr(0, comma);
      domains = comma == std::string_view::npos ? std::string_view() : domains.substr(comma + 1);
      while (!d.empty() && d.front() == ' ') d.remove_prefix(1);
      while (!d.empty() && d.back() == ' ') d.remove_suffix(1);
      if (d.empty() || d.front() == '~' || d.size() > 253) continue;
      std::string lower(d);
      for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
      out->insert(std::move(lower));
    }
  }
}

bool ScriptletHostMatch(const std::set<std::string, std::less<>>& hosts, std::string_view host) {
  if (hosts.empty() || host.empty()) return false;
  // Every parent domain: a.b.example.com, b.example.com, example.com, com.
  for (std::string_view h = host;;) {
    if (hosts.find(h) != hosts.end()) return true;
    // Entities: every prefix of h's labels followed by ".*".
    for (size_t dot = h.find('.'); dot != std::string_view::npos; dot = h.find('.', dot + 1)) {
      std::string entity(h.substr(0, dot));
      entity += ".*";
      if (hosts.find(entity) != hosts.end()) return true;
    }
    const size_t dot = h.find('.');
    if (dot == std::string_view::npos) return false;
    h.remove_prefix(dot + 1);
  }
}

// ------------------------------------------------------------- $popup

namespace {

bool IsCosmeticLine(std::string_view line) {
  for (std::string_view sep : {"##", "#@#", "#?#", "#$#", "#%#", "#@?#", "#@$#", "#@%#"}) {
    if (line.find(sep) != std::string_view::npos) return true;
  }
  return false;
}

// Resource-type options (uBO / ABP names), dropped from the document copy.
bool IsTypeOption(std::string_view o) {
  if (!o.empty() && o.front() == '~') o.remove_prefix(1);
  static constexpr std::string_view kTypes[] = {
      "script", "image", "stylesheet", "css", "object", "xmlhttprequest", "xhr", "subdocument",
      "frame", "ping", "beacon", "websocket", "other", "media", "font", "document", "doc", "all",
      "inline-script", "inline-font", "popunder", "object-subrequest", "webrtc", "elemhide", "ehide",
      "generichide", "ghide", "specifichide", "shide"};
  for (std::string_view t : kTypes) {
    if (o == t) return true;
  }
  return false;
}

// Splits a network line at its option '$' (the last one). False if none.
bool SplitOptions(std::string_view line, std::string_view* pattern, std::string_view* options) {
  const size_t dollar = line.rfind('$');
  if (dollar == std::string_view::npos || dollar + 1 >= line.size()) return false;
  const std::string_view opts = line.substr(dollar + 1);
  // A regex pattern ending in "$/" is not an option list.
  if (opts.find('/') != std::string_view::npos && opts.find('=') == std::string_view::npos) return false;
  *pattern = line.substr(0, dollar);
  *options = opts;
  return true;
}

std::vector<std::string_view> SplitComma(std::string_view s) {
  std::vector<std::string_view> out;
  while (!s.empty()) {
    const size_t comma = s.find(',');
    out.push_back(Trim(s.substr(0, comma)));
    if (comma == std::string_view::npos) break;
    s.remove_prefix(comma + 1);
  }
  return out;
}

}  // namespace

bool IsPopupRule(std::string_view line) {
  line = Trim(line);
  if (line.empty() || line[0] == '!' || line[0] == '[' || IsCosmeticLine(line)) return false;
  std::string_view pattern;
  std::string_view options;
  if (!SplitOptions(line, &pattern, &options)) return false;
  for (std::string_view o : SplitComma(options)) {
    if (o == "popup") return true;
  }
  return false;
}

std::string PopupRuleAsDocument(std::string_view line) {
  line = Trim(line);
  if (!IsPopupRule(line)) return {};
  std::string_view pattern;
  std::string_view options;
  SplitOptions(line, &pattern, &options);
  std::string out(pattern);
  out += "$document";
  for (std::string_view o : SplitComma(options)) {
    if (o.empty() || o == "popup" || IsTypeOption(o)) continue;
    out.push_back(',');
    out.append(o);
  }
  return out;
}

void SplitPopupRules(std::string_view text, std::string* rest, std::string* popups) {
  rest->reserve(rest->size() + text.size());
  size_t pos = 0;
  while (pos < text.size()) {
    size_t end = text.find('\n', pos);
    if (end == std::string_view::npos) end = text.size();
    const std::string_view line = text.substr(pos, end - pos);
    pos = end + 1;
    // Cheap pre-check: almost no line mentions "popup".
    if (line.find("popup") == std::string_view::npos || !IsPopupRule(line)) {
      rest->append(line);
      rest->push_back('\n');
      continue;
    }
    popups->append(PopupRuleAsDocument(line));
    popups->push_back('\n');
    // Other resource types on the same line keep working in the main engine.
    std::string_view pattern;
    std::string_view options;
    SplitOptions(Trim(line), &pattern, &options);
    std::string without(pattern);
    bool has_type = false;
    char sep = '$';
    for (std::string_view o : SplitComma(options)) {
      if (o.empty() || o == "popup") continue;
      if (IsTypeOption(o) && o.front() != '~') has_type = true;
      without.push_back(sep);
      without.append(o);
      sep = ',';
    }
    if (has_type) {
      rest->append(without);
      rest->push_back('\n');
    }
  }
}

std::string ListTitle(std::string_view text) {
  if (StartsWith(text, "\xEF\xBB\xBF")) text.remove_prefix(3);
  size_t pos = 0;
  for (int n = 0; n < 64 && pos < text.size(); ++n) {
    size_t end = text.find('\n', pos);
    if (end == std::string_view::npos) end = text.size();
    std::string_view line = Trim(text.substr(pos, end - pos));
    pos = end + 1;
    if (line.empty() || line[0] != '!') continue;
    line.remove_prefix(1);
    line = Trim(line);
    if (line.size() < 6) continue;
    std::string head(line.substr(0, 6));
    for (char& c : head) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (head != "title:") continue;
    std::string title(Trim(line.substr(6)));
    for (char& c : title) {
      if (static_cast<unsigned char>(c) < 0x20) c = ' ';
    }
    if (title.size() > 120) {
      title.resize(120);
      // Do not cut a UTF-8 sequence in half.
      while (!title.empty() && (static_cast<unsigned char>(title.back()) & 0xC0) == 0x80) title.pop_back();
      if (!title.empty() && static_cast<unsigned char>(title.back()) >= 0xC0) title.pop_back();
    }
    return title;
  }
  return {};
}

}  // namespace veyra::shields
