// Search engines and their keywords (OMN-005, OMN-006): the built-in catalog,
// custom engines, per-engine keyword overrides, and how they are stored in
// the profile's prefs. Pure C++ (no CEF): unit tested in
// tests/unit/search_engines_test.cc.
//
// Prefs (registered by the search feature, one set per profile):
//   search.engine         id of the default engine         default "brave"
//   search.suggest        remote suggestions, normal windows   default true
//   search.suggestPrivate remote suggestions, private windows  default false
//   search.customEngines  custom engines (SerializeCustomEngines)
//   search.keywords       built-in keyword overrides (SerializeKeywordOverrides)
//
// Covers: OMN-005, OMN-006, OMN-007 (suggestion endpoints per engine)

#pragma once

#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "app/core/url_input.h"

namespace veyra::search {

inline constexpr char kEngineKey[] = "search.engine";
inline constexpr char kSuggestKey[] = "search.suggest";
inline constexpr char kSuggestPrivateKey[] = "search.suggestPrivate";
inline constexpr char kCustomEnginesKey[] = "search.customEngines";
inline constexpr char kKeywordOverridesKey[] = "search.keywords";

// OMN-005 / decision Q-06: Brave Search is the default.
inline constexpr char kDefaultEngine[] = "brave";
// OMN-007 / requirements 16.1 (PRIV-004 table): on in normal windows, off in
// private windows.
inline constexpr bool kDefaultSuggest = true;
inline constexpr bool kDefaultSuggestPrivate = false;

inline constexpr size_t kMaxCustomEngines = 50;
inline constexpr size_t kMaxNameBytes = 64;
inline constexpr size_t kMaxTemplateBytes = 2048;
inline constexpr char kCustomIdPrefix[] = "custom-";

struct Engine {
  std::string id;           // "brave", "youtube", "custom-3".
  std::string name;         // "Brave Search".
  std::string keyword;      // Normalized keyword, "" = none.
  // "{q}" (built-in) or "%s" (custom) is replaced by the encoded query.
  std::string url_template;
  // Suggestion endpoint returning OpenSearch suggestions JSON
  // (["query", ["s1", "s2", ...]]); "" = none.
  std::string suggest_template;
  bool builtin = false;
  // A single-site search (YouTube, Wikipedia, GitHub): listed separately in
  // settings; still usable as the default engine.
  bool site_search = false;
};

// Built-in engines in settings order: general engines first, then site
// searches. Keywords here are the defaults (search.keywords overrides them).
const std::vector<Engine>& BuiltinEngines();

// The engine with |id| in |engines|, or nullptr.
const Engine* FindEngine(const std::vector<Engine>& engines, std::string_view id);
// The engine whose keyword is |keyword| (normalized), or nullptr.
const Engine* FindEngineByKeyword(const std::vector<Engine>& engines,
                                  std::string_view keyword);

// Custom engines: one per line, "id\tname\tkeyword\ttemplate\tsuggest".
// Values never contain control characters (ValidateEngine), so no escaping is
// needed. Parsing drops malformed or invalid lines and duplicate ids or
// keywords, and keeps at most kMaxCustomEngines.
std::vector<Engine> ParseCustomEngines(std::string_view stored);
std::string SerializeCustomEngines(const std::vector<Engine>& engines);

// Built-in keyword overrides: one "id\tkeyword" per line; an empty keyword
// removes the built-in default. Unknown ids and invalid keywords are dropped.
std::map<std::string, std::string> ParseKeywordOverrides(std::string_view stored);
std::string SerializeKeywordOverrides(const std::map<std::string, std::string>& overrides);

// Every engine of a profile: the built-ins (keywords overridden) followed by
// the custom engines. A keyword used twice is kept on the first engine only.
std::vector<Engine> AllEngines(std::string_view custom_engines,
                               std::string_view keyword_overrides);

// The default engine's search template ("{q}"/"%s"); the built-in default's
// for an unknown id.
std::string DefaultTemplate(const std::vector<Engine>& engines, std::string_view id);

// Keywords for the address bar (FeatureHost::SetSearchKeywords), in engine
// order, engines without a keyword left out.
std::vector<SearchKeyword> KeywordsFor(const std::vector<Engine>& engines);

// What the settings page sends for a new or edited custom engine.
struct EngineInput {
  std::string name;
  std::string keyword;
  std::string url_template;
  std::string suggest_template;
};

struct EngineCheck {
  bool ok = false;
  std::string error;  // Short message for the 400 reply.
  Engine engine;      // Normalized (trimmed name, lowercase keyword).
};

// Validates a custom engine: name 1..64 bytes of UTF-8 without control
// characters; keyword "" or valid (url_input.h) and not used by another
// engine of |engines| (|self_id|'s own entry excluded); template an http(s)
// URL (IsValidSearchTemplate) with a "%s" placeholder; suggestion template
// "" or the same rules. The result's id is |self_id|.
EngineCheck ValidateEngine(const EngineInput& input, const std::vector<Engine>& engines,
                           std::string_view self_id);
// Validates a keyword change for |engine_id|: "" or a valid keyword that no
// other engine uses. On success |*normalized| is the keyword to store.
bool ValidateKeywordChange(std::string_view keyword, const std::vector<Engine>& engines,
                           std::string_view engine_id, std::string* normalized,
                           std::string* error);

// An http:// or https:// URL of at most kMaxTemplateBytes, with a host, no
// whitespace or control characters, containing "%s" (or "{q}").
bool IsValidSearchTemplate(std::string_view url_template);

// The next free custom id ("custom-1", "custom-2", ...).
std::string NextCustomId(const std::vector<Engine>& custom);

}  // namespace veyra::search
