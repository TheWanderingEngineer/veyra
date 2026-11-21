// What veyra://settings may edit, and how each value is validated (UI-020).
// Pure C++ (no CEF): unit tested in tests/unit/settings_schema_test.cc.
//
// The prefs store (app/services/prefs/prefs.h) holds every registered key;
// this allow-list decides which of them the settings bridge may change and
// which values are acceptable. A registered key that is not listed here is
// shown read-only; a listed key nobody registered is unknown.
//
// Covers: THM-001 (appearance.theme), OMN-005 (search.engine), UI-020.

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "app/services/prefs/prefs.h"

namespace veyra::settings {

// ----------------------------------------------------------------- keys

inline constexpr char kThemeKey[] = "appearance.theme";
inline constexpr char kSearchEngineKey[] = "search.engine";
// Registered by the downloads feature; editable here once it exists.
inline constexpr char kDownloadsDirectoryKey[] = "downloads.directory";
inline constexpr char kDownloadsAskWhereKey[] = "downloads.askWhere";

// ---------------------------------------------------------------- theme

enum class Theme { kSystem, kLight, kDark };

inline constexpr char kDefaultTheme[] = "system";

// "system" | "light" | "dark"; anything else is kSystem.
Theme ParseTheme(std::string_view name);
std::string_view ThemeName(Theme theme);

// -------------------------------------------------------- search engines

struct SearchEngine {
  std::string_view id;    // Stored in search.engine, e.g. "brave".
  std::string_view name;  // Shown on the settings page.
  // "{q}" is replaced by the URL-encoded query (see app/core/url_input.h).
  std::string_view url_template;
};

// OMN-005 / decision Q-06: Brave Search is the default.
inline constexpr char kDefaultSearchEngine[] = "brave";

// Built-in engines, in the order the settings page lists them.
const std::vector<SearchEngine>& SearchEngines();
// The engine with |id|, or nullptr.
const SearchEngine* FindSearchEngine(std::string_view id);
// Template for |id|; the default engine's template for an unknown id.
std::string_view SearchTemplateFor(std::string_view id);

// ----------------------------------------------------------- validation

enum class Kind { kBool, kInt, kEnum, kPath };

struct KeySpec {
  std::string_view key;
  Kind kind = Kind::kBool;
  std::vector<std::string_view> choices;  // kEnum
  int64_t min = 0;                        // kInt
  int64_t max = 0;                        // kInt
  size_t max_length = 0;                  // kPath (bytes)
};

// Every key the settings bridge may change, sorted by key.
const std::vector<KeySpec>& EditableKeys();
const KeySpec* FindKeySpec(std::string_view key);

struct Validation {
  bool ok = false;
  std::string error;  // Short message for the 400 reply when !ok.
  prefs::Value value;  // The value to store when ok (possibly normalized).
};

// Checks |value| for |key| against the allow-list. Does not look at the
// prefs store (the caller checks that the key is registered).
Validation ValidateSetting(std::string_view key, const prefs::Value& value);

// "" (the OS default) or an absolute path (Windows "C:\..." / "\\server\..."
// or POSIX "/..."): no control characters, no "..", at most |max_length|
// bytes of valid UTF-8. Trailing separators are removed (except a root).
std::optional<std::string> NormalizeDirectory(std::string_view path,
                                              size_t max_length);

// "bool" | "int" | "string": the JSON type name of a stored value.
std::string_view TypeName(const prefs::Value& value);

}  // namespace veyra::settings
