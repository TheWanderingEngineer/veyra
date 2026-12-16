// Color palettes (THM-014): the pref appearance.palette, checked before it is stored (settings page, sync) and turned
// into the attributes every veyra:// page is served with. CEF-free, unit tested (tests/unit/palette_spec_test.cc).
//
// The value is "" (Veyra's own Indigo: nothing changes) or "key=value;key=value..." written by the settings page
// (ui/src/lib/palette.ts derives every color; it is the only place with color math). The browser trusts none of
// it: every key must be known, every value of its kind (#rrggbb, an integer in range, an id), each key at most once,
// 1 KB at most. The derived entries (keys starting with "p") go onto <html> as data-fx-<key>="<value>" next to the
// finish's parameters (MarkHtmlFinish, settings.getTheme), where ui/public/palette.css reads them.
//
// Covers: THM-014, THM-007 (a built-in theme in the same string), THM-004 (id "system": the OS accent, accent_derive.h)

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace veyra::settings {

inline constexpr char kPaletteKey[] = "appearance.palette";
// 1.5 KB: a built-in theme (THM-007) with a three-stop custom gradient is about 600 bytes.
inline constexpr size_t kPaletteMaxBytes = 1536;

// The entries of a valid palette string, in order. nullopt if anything is off; an empty vector for "".
std::optional<std::vector<std::pair<std::string, std::string>>> ParsePalette(std::string_view spec);

// The attributes (name without "data-fx-", value) a valid palette puts on <html>: its "p*" entries. Empty for ""
// or an invalid string.
std::vector<std::pair<std::string, std::string>> PaletteAttributes(std::string_view spec);

// The window background of the palette for the light / dark theme (0xAARRGGBB), if it has one: the native title
// strip starts in it before the sidebar reports its own colors.
std::optional<uint32_t> PaletteBackground(std::string_view spec, bool dark);

}  // namespace veyra::settings
