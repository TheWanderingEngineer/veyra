// Follow the system accent (THM-004): the palette's accent colors derived in the browser from the OS accent color,
// because the OS accent changes on this device only (a palette string that syncs must not carry it, or two devices
// with different accents would rewrite it forever). The settings page stores a palette with id "system"
// (ui/src/lib/palette.ts systemSource, the accent the OS had then as a fallback); the browser replaces its accent
// attributes with the ones derived here from the current OS accent whenever it serves or refreshes a page.
//
// A port of the accent part of ui/src/lib/palette.ts derivePalette (OKLCH, sRGB gamut mapped by chroma, WCAG
// contrast moved in lightness only): the same input gives the same colors (tests/unit/accent_derive_test.cc holds
// vectors computed by palette.ts). CEF-free.
//
// Covers: THM-004, THM-003, THM-005

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace veyra::settings {

struct Oklch {
  double l = 0;
  double c = 0;
  double h = 0;
};

std::optional<Oklch> HexToOklch(std::string_view hex);
// "#rrggbb", chroma reduced (hue and lightness kept) until it fits sRGB.
std::string OklchToHex(const Oklch& color);
// WCAG 2.2 contrast ratio of two "#rrggbb" colors (1..21).
double ContrastRatio(std::string_view a, std::string_view b);
// |hex| moved in lightness until it has |min|:1 with every color of |against| (palette.ts fitContrast).
std::string FitContrast(std::string_view hex, const std::vector<std::string>& against, bool dark, double min = 4.5);
// The dark-theme accent for a light-theme accent (palette.ts darkAccentFor).
std::string DarkAccentFor(std::string_view light);

// "#rrggbb" of 0xRRGGBB.
std::string RgbHex(uint32_t rgb);

// The palette attributes (PaletteAttributes of |palette_spec|) with the accent derived from the OS accent |rgb|
// (0xRRGGBB) when the palette follows the system (id "system"); unchanged otherwise. Replaces the accent (pal /
// pad), the focus ring (pfl / pfd) and, on Veyra's own neutrals, the accent-tinted surfaces (pb / ps / pr / pt).
std::vector<std::pair<std::string, std::string>> WithSystemAccent(std::string_view palette_spec,
                                                                  std::vector<std::pair<std::string, std::string>> attrs,
                                                                  uint32_t rgb);

// True if |palette_spec| follows the system accent (a valid palette with id "system").
bool FollowsSystemAccent(std::string_view palette_spec);

}  // namespace veyra::settings
