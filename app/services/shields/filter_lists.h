// Shields levels, the built-in filter-list catalog (SHLD-002) and the list
// text helpers (preprocessor, sanity check). No CEF dependency (unit tested:
// tests/unit/shields_filter_lists_test.cc).
//
// Levels (SHLD-005), what each one enables:
//   kOff        nothing (no network blocking, no cosmetic filtering, no
//               tracking-parameter stripping).
//   kStandard   the lists marked kStandard below (ads: EasyList, uBO filters;
//               trackers: EasyPrivacy, uBO privacy, Peter Lowe; cookie
//               banners: EasyList Cookie; fixes: uBO unbreak + quick fixes).
//               Network rules block THIRD-PARTY requests only (first-party
//               requests only for $important rules and the custom
//               blocklist), which avoids the breakage-prone generic rules on
//               a site's own resources. Cosmetic filtering on.
//   kAggressive kStandard plus the kAggressive lists (Fanboy's Annoyance
//               List: social widgets, newsletters/pop-ups, notifications) and
//               blocking of FIRST-PARTY requests too.

#pragma once

#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace veyra::shields {

enum class Level { kOff = 0, kStandard = 1, kAggressive = 2 };

// "off" | "standard" | "aggressive"; nullopt for anything else.
std::optional<Level> ParseLevel(std::string_view name);
std::string_view LevelName(Level level);

struct ListSpec {
  std::string_view id;        // File name stem and stable key, e.g. "easylist".
  std::string_view name;      // Shown in settings.
  std::string_view url;       // Update source (docs/NETWORK_ENDPOINTS.md R3).
  std::string_view homepage;
  std::string_view license;   // For THIRD_PARTY_NOTICES.md / settings.
  Level level;                // Lowest level that uses the list.
  bool default_enabled;
};

// Every built-in list, in display order.
const std::vector<ListSpec>& BuiltinLists();
const ListSpec* FindList(std::string_view id);

// Applies uBlock Origin's preprocessor directives for a Chromium browser:
// "!#if <expr>" / "!#else" / "!#endif" blocks (expressions with !, &&, ||,
// parentheses over env_chromium, ext_ublock, cap_user_stylesheet = true and
// every other token = false), and drops "!#include" lines (the bundled and
// downloaded lists are already assembled). Unbalanced directives are
// tolerated (a stray !#endif is ignored, an unclosed !#if ends at EOF).
std::string PreprocessFilterList(std::string_view text);
// Evaluates one "!#if" expression (exposed for tests).
bool EvaluatePreprocessorExpression(std::string_view expr);

// Sanity check for a downloaded list (SHLD-003: a bad download never replaces
// the last good copy): not HTML, not binary, at least |min_rules| rule lines.
bool LooksLikeFilterList(std::string_view text, size_t min_rules = 20);

// Number of non-empty, non-comment lines.
size_t CountRules(std::string_view text);

// SHLD-006: scriptlet rules ("example.com##+js(...)", "#@#+js(...)") run in
// the renderer (they must be in place before any page script), so they are
// compiled into a separate small engine there; the network/cosmetic engines
// in the browser process get the rest.
bool IsScriptletRule(std::string_view line);
// Appends the lines of |text| to |rest| or |scriptlets| (each '\n'-ended).
void SplitScriptletRules(std::string_view text, std::string* rest, std::string* scriptlets);
// Lists whose scriptlet rules may use "trusted" scriptlets (uBlock Origin's own
// lists, which uBO itself trusts). Never user rules or user-added lists.
bool IsTrustedList(std::string_view id);
// The hostnames and entities ("example.*") scriptlet rules of |text| name
// (not exceptions, not negated ones), added to |out|.
void CollectScriptletHosts(std::string_view text, std::set<std::string, std::less<>>* out);
// Whether |host| or one of its parent domains, or an entity of it
// ("www.google.co.uk" -> "google.*", "google.co.*"...), is in |hosts|. May
// over-match; used only to decide whether a page missed its scriptlets.
bool ScriptletHostMatch(const std::set<std::string, std::less<>>& hosts, std::string_view host);

// $popup (pop-up guard): adblock-rust 0.13.6 drops every rule with the popup
// option. Veyra keeps them as document rules in a small engine of their own,
// checked with request type "document" when a page opens a new tab:
// "||ads.example^$popup,3p" -> "||ads.example^$document,3p". Network lines
// only (not comments, cosmetic or scriptlet rules); "~popup" does not count.
// Other resource-type options of the line are dropped from that copy.
bool IsPopupRule(std::string_view line);
// The document-rule form of a popup rule ("" if |line| is none).
std::string PopupRuleAsDocument(std::string_view line);
// Appends each line of |text| to |rest| or, as PopupRuleAsDocument, to
// |popups| (each '\n'-ended). A popup rule that also names other resource
// types ("$document,popup", "$popup,subdocument") also stays in |rest|
// without the popup option.
void SplitPopupRules(std::string_view text, std::string* rest, std::string* popups);

// User-added filter lists (SHLD-002): "! Title: ..." of a list text (the
// first 64 lines are searched; "" if none), cleaned to one line of at most
// 120 bytes.
std::string ListTitle(std::string_view text);

// Maximum accepted size of one downloaded list.
inline constexpr size_t kMaxListBytes = 16 * 1024 * 1024;

}  // namespace veyra::shields
