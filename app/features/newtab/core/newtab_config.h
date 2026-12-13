// New tab page configuration (NTP-003, NTP-004): which style the page uses
// and the tweaks of each style. CEF-free, unit tested.
//
// The configuration is a flat set of typed keys ("style", "search.rows", ...)
// described by a static spec. The bridge exposes it as nested JSON
// ({"style": "...", "search": {"rows": 2}}); the feature glue flattens and
// nests, everything else (types, ranges, choices, defaults) lives here.
// Covers: NTP-003 (styles, tweaks, backgrounds and appearance), NTP-004 (widget
// toggles: recently closed, today's focus, quote of the day), NTP-008 (the Focus, Dashboard, Zen, Split, Agenda and
// Cinema layouts), NTP-009 (clock faces). "syncBackground" is this device's switch for
// syncing the background (background_sync.h); it is never synced itself.
//
// Schema changes: keys are only ever added (with a default) or widened. A key or a value this build does not know
// (an older build reading a newer profile, a hand-edited file) falls back to its default on load (MergeStored), so
// no migration step is needed: e.g. an older build shows "style": "zen" as the default Search layout, and the
// stored value comes back when the newer build runs again.

#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace veyra::newtab {

using ConfigValue = std::variant<bool, int64_t, std::string>;

enum class ConfigType { kBool, kInt, kChoice, kText };

struct ConfigKeySpec {
  std::string_view key;          // "style", "search.rows", ...
  ConfigType type;
  ConfigValue default_value;
  int64_t min = 0;               // kInt: inclusive range.
  int64_t max = 0;
  std::vector<std::string_view> choices;  // kChoice: allowed values.
  size_t max_chars = 0;          // kText: maximum length in code points.
  // kChoice: "live:<id>" (a live background, live_catalog.h) is accepted too. Only the syntax is checked: a
  // background no longer in the catalog shows as the page's plain dark backdrop until another is chosen.
  // Every key with allow_live is a layout's background ("<layout>.background").
  bool allow_live = false;
  // kText: line breaks are kept (CleanNote) instead of folded into spaces (CleanText).
  bool multiline = false;
};

// The layouts ("style") in display order: the first three since NTP-003, the six of round 37 after them. Each has
// a "<layout>.background" key.
const std::vector<std::string_view>& LayoutIds();
// Whether |key| is a layout's background choice ("search.background", "zen.background", ...).
bool IsBackgroundKey(std::string_view key);

// pomodoro.until (the Focus layout's running timer) counts seconds from this moment (2026-01-01 00:00 UTC), so it
// fits the bridge's 32-bit integers until 2094.
inline constexpr int64_t kTimerEpochSeconds = 1767225600;

// Every known key, in a stable order.
const std::vector<ConfigKeySpec>& ConfigSpec();
const ConfigKeySpec* FindConfigKey(std::string_view key);

// Full configuration: every key of ConfigSpec() is present.
using Config = std::map<std::string, ConfigValue, std::less<>>;
// A partial update (subset of keys).
using ConfigPatch = std::map<std::string, ConfigValue, std::less<>>;

Config DefaultConfig();

// Checks |value| against the spec of |key|. On success returns the value to
// store (text is trimmed and cleaned of control characters); otherwise
// returns nullopt and sets |error| to a short message naming the key.
std::optional<ConfigValue> ValidateConfigValue(std::string_view key,
                                               const ConfigValue& value,
                                               std::string* error);

// Validates every entry of |patch| (all or nothing). On success replaces
// |patch| with the cleaned values and returns true.
bool ValidatePatch(ConfigPatch& patch, std::string* error);

// Merges stored rows into the defaults, ignoring unknown keys and values that
// no longer validate (e.g. after a downgrade or a hand-edited file).
Config MergeStored(const std::map<std::string, ConfigValue>& stored);

// Storage encoding of a value (the database keeps text): "1"/"0" for bools,
// decimal for ints, the text itself for strings. Decoding uses the spec type
// of |key|; returns nullopt for unknown keys or malformed text.
std::string EncodeConfigValue(const ConfigValue& value);
std::optional<ConfigValue> DecodeConfigValue(std::string_view key,
                                             std::string_view text);

// UTF-8 helpers shared with shortcut validation.
// Removes C0/C1 control characters and invalid UTF-8, collapses runs of
// whitespace to one space, trims, and truncates to |max_chars| code points.
std::string CleanText(std::string_view text, size_t max_chars);
// As CleanText, but for a note of several lines: "\n" (and "\r\n") stays a line break (at most one empty line in a
// row), tabs become spaces, spaces inside a line are kept, each line's trailing spaces and the note's leading and
// trailing blank lines are removed. Line breaks count as code points.
std::string CleanNote(std::string_view text, size_t max_chars);
size_t CodePointCount(std::string_view text);

}  // namespace veyra::newtab
