#include "app/features/settings/core/palette_spec.h"

#include <algorithm>
#include <cstdlib>

namespace veyra::settings {
namespace {

enum class Kind { kColor, kInt, kId };

struct KeyRule {
  std::string_view key;
  Kind kind;
  int max = 0;  // kInt: 0..max
};

// Source (what the user chose, for the settings page) and derived (the "p*" attributes; ui/src/lib/palette.ts).
constexpr KeyRule kRules[] = {
    {"id", Kind::kId},          {"la", Kind::kColor},       {"da", Kind::kColor},       {"ga", Kind::kColor},
    {"gb", Kind::kColor},       {"gc", Kind::kColor},       {"ang", Kind::kInt, 360},   {"gx", Kind::kInt, 1},
    {"gs", Kind::kInt, 1},      {"i", Kind::kInt, 100},     {"pal", Kind::kColor},      {"pad", Kind::kColor},
    {"pol", Kind::kColor},      {"pod", Kind::kColor},      {"pbl", Kind::kColor},      {"pbd", Kind::kColor},
    {"psl", Kind::kColor},      {"psd", Kind::kColor},      {"prl", Kind::kColor},      {"prd", Kind::kColor},
    {"ptl", Kind::kColor},      {"ptd", Kind::kColor},      {"pfl", Kind::kColor},      {"pfd", Kind::kColor},
    {"pgla", Kind::kColor},     {"pglb", Kind::kColor},     {"pglc", Kind::kColor},     {"pgda", Kind::kColor},
    {"pgdb", Kind::kColor},     {"pgdc", Kind::kColor},     {"pwa", Kind::kColor},      {"pwb", Kind::kColor},
    {"pwc", Kind::kColor},      {"pang", Kind::kInt, 100},  {"pgx", Kind::kInt, 1},     {"pgs", Kind::kInt, 1},
    {"pint", Kind::kInt, 100},
    // THM-007 built-in themes (ui/src/lib/themes.ts): the theme's id, its text colors (primary x, secondary y,
    // tertiary z), Veyra's states fitted to it (danger e, success u, warning v) and its hairline strength.
    {"th", Kind::kId},          {"pxl", Kind::kColor},      {"pxd", Kind::kColor},      {"pyl", Kind::kColor},
    {"pyd", Kind::kColor},      {"pzl", Kind::kColor},      {"pzd", Kind::kColor},      {"pel", Kind::kColor},
    {"ped", Kind::kColor},      {"pul", Kind::kColor},      {"pud", Kind::kColor},      {"pvl", Kind::kColor},
    {"pvd", Kind::kColor},      {"pbw", Kind::kInt, 300},
};
// A palette without these is not one.
constexpr std::string_view kRequired[] = {"la", "da", "pal", "pad"};

const KeyRule* RuleFor(std::string_view key) {
  for (const KeyRule& r : kRules) {
    if (r.key == key) return &r;
  }
  return nullptr;
}

bool IsHexColor(std::string_view v) {
  return v.size() == 7 && v[0] == '#' &&
         std::all_of(v.begin() + 1, v.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

bool IsSmallInt(std::string_view v, int max) {
  if (v.empty() || v.size() > 3 || (v.size() > 1 && v[0] == '0')) return false;
  if (!std::all_of(v.begin(), v.end(), [](char c) { return c >= '0' && c <= '9'; })) return false;
  return std::atoi(std::string(v).c_str()) <= max;
}

bool IsId(std::string_view v) {
  return !v.empty() && v.size() <= 24 &&
         std::all_of(v.begin(), v.end(), [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-'; });
}

}  // namespace

std::optional<std::vector<std::pair<std::string, std::string>>> ParsePalette(std::string_view spec) {
  std::vector<std::pair<std::string, std::string>> out;
  if (spec.empty()) return out;
  if (spec.size() > kPaletteMaxBytes) return std::nullopt;
  size_t start = 0;
  while (start <= spec.size()) {
    size_t end = spec.find(';', start);
    if (end == std::string_view::npos) end = spec.size();
    const std::string_view part = spec.substr(start, end - start);
    const size_t eq = part.find('=');
    if (eq == std::string_view::npos || eq == 0) return std::nullopt;
    const std::string_view key = part.substr(0, eq);
    const std::string_view value = part.substr(eq + 1);
    const KeyRule* rule = RuleFor(key);
    if (!rule) return std::nullopt;
    const bool ok = rule->kind == Kind::kColor ? IsHexColor(value)
                    : rule->kind == Kind::kInt ? IsSmallInt(value, rule->max)
                                               : IsId(value);
    if (!ok) return std::nullopt;
    for (const auto& [k, v] : out) {
      if (k == key) return std::nullopt;
    }
    out.emplace_back(std::string(key), std::string(value));
    start = end + 1;
  }
  for (std::string_view need : kRequired) {
    if (std::none_of(out.begin(), out.end(), [&](const auto& kv) { return kv.first == need; })) return std::nullopt;
  }
  return out;
}

std::vector<std::pair<std::string, std::string>> PaletteAttributes(std::string_view spec) {
  std::vector<std::pair<std::string, std::string>> out;
  auto entries = ParsePalette(spec);
  if (!entries) return out;
  for (auto& [k, v] : *entries) {
    if (k[0] == 'p') out.emplace_back(std::move(k), std::move(v));
  }
  return out;
}

std::optional<uint32_t> PaletteBackground(std::string_view spec, bool dark) {
  for (const auto& [k, v] : PaletteAttributes(spec)) {
    if (k == (dark ? "pbd" : "pbl")) return 0xFF000000u | static_cast<uint32_t>(std::strtoul(v.c_str() + 1, nullptr, 16));
  }
  return std::nullopt;
}

}  // namespace veyra::settings
