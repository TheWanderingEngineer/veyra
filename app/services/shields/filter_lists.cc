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

}  // namespace veyra::shields
