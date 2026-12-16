#include "app/features/settings/core/accent_derive.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

#include "app/features/settings/core/palette_spec.h"

namespace veyra::settings {
namespace {

constexpr double kPi = 3.14159265358979323846;

double Clamp01(double v) { return std::min(1.0, std::max(0.0, v)); }
double ToLinear(double v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); }
double ToGamma(double v) { return v <= 0.0031308 ? 12.92 * v : 1.055 * std::pow(v, 1 / 2.4) - 0.055; }

bool ParseHex(std::string_view hex, double out[3]) {
  if (hex.size() != 7 || hex[0] != '#') return false;
  for (int i = 0; i < 3; ++i) {
    int v = 0;
    for (int j = 0; j < 2; ++j) {
      const char c = hex[1 + i * 2 + j];
      int d;
      if (c >= '0' && c <= '9') d = c - '0';
      else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
      else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
      else return false;
      v = v * 16 + d;
    }
    out[i] = v / 255.0;
  }
  return true;
}

void OklchToLinear(const Oklch& o, double out[3]) {
  const double a = o.c * std::cos(o.h * kPi / 180);
  const double b = o.c * std::sin(o.h * kPi / 180);
  const double l = std::pow(o.l + 0.3963377774 * a + 0.2158037573 * b, 3);
  const double m = std::pow(o.l - 0.1055613458 * a - 0.0638541728 * b, 3);
  const double s = std::pow(o.l - 0.0894841775 * a - 1.291485548 * b, 3);
  out[0] = 4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s;
  out[1] = -1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s;
  out[2] = -0.0041960863 * l - 0.7034186147 * m + 1.707614701 * s;
}

bool InGamut(const double lin[3]) {
  return std::all_of(lin, lin + 3, [](double v) { return v >= -1e-4 && v <= 1 + 1e-4; });
}

double Luminance(std::string_view hex) {
  double rgb[3];
  if (!ParseHex(hex, rgb)) return 0;
  return 0.2126 * ToLinear(rgb[0]) + 0.7152 * ToLinear(rgb[1]) + 0.0722 * ToLinear(rgb[2]);
}

std::string Value(const std::vector<std::pair<std::string, std::string>>& attrs, std::string_view key,
                  std::string_view fallback) {
  for (const auto& [k, v] : attrs) {
    if (k == key) return v;
  }
  return std::string(fallback);
}

void Set(std::vector<std::pair<std::string, std::string>>& attrs, std::string_view key, std::string value) {
  for (auto& [k, v] : attrs) {
    if (k == key) {
      v = std::move(value);
      return;
    }
  }
  attrs.emplace_back(std::string(key), std::move(value));
}

}  // namespace

std::optional<Oklch> HexToOklch(std::string_view hex) {
  double rgb[3];
  if (!ParseHex(hex, rgb)) return std::nullopt;
  const double r = ToLinear(rgb[0]), g = ToLinear(rgb[1]), b = ToLinear(rgb[2]);
  const double l = std::cbrt(0.4122214708 * r + 0.5363325363 * g + 0.0514459929 * b);
  const double m = std::cbrt(0.2119034982 * r + 0.6806995451 * g + 0.1073969566 * b);
  const double s = std::cbrt(0.0883024619 * r + 0.2817188376 * g + 0.6299787005 * b);
  const double L = 0.2104542553 * l + 0.793617785 * m - 0.0040720468 * s;
  const double A = 1.9779984951 * l - 2.428592205 * m + 0.4505937099 * s;
  const double B = 0.0259040371 * l + 0.7827717662 * m - 0.808675766 * s;
  const double c = std::hypot(A, B);
  const double h = c < 1e-4 ? 0 : std::fmod(std::atan2(B, A) * 180 / kPi + 360, 360);
  return Oklch{L, c, h};
}

std::string OklchToHex(const Oklch& color) {
  const double l = Clamp01(color.l);
  double lin[3];
  OklchToLinear({l, color.c, color.h}, lin);
  if (!InGamut(lin)) {
    double lo = 0, hi = color.c;
    for (int i = 0; i < 24; ++i) {
      const double mid = (lo + hi) / 2;
      double probe[3];
      OklchToLinear({l, mid, color.h}, probe);
      if (InGamut(probe)) lo = mid;
      else hi = mid;
    }
    OklchToLinear({l, lo, color.h}, lin);
  }
  char buf[8];
  std::snprintf(buf, sizeof(buf), "#%02x%02x%02x", static_cast<int>(std::floor(Clamp01(ToGamma(Clamp01(lin[0]))) * 255 + 0.5)),
                static_cast<int>(std::floor(Clamp01(ToGamma(Clamp01(lin[1]))) * 255 + 0.5)),
                static_cast<int>(std::floor(Clamp01(ToGamma(Clamp01(lin[2]))) * 255 + 0.5)));
  return buf;
}

double ContrastRatio(std::string_view a, std::string_view b) {
  const double x = Luminance(a), y = Luminance(b);
  return (std::max(x, y) + 0.05) / (std::min(x, y) + 0.05);
}

std::string FitContrast(std::string_view hex, const std::vector<std::string>& against, bool dark, double min) {
  const auto ok = [&](const std::string& h) {
    return std::all_of(against.begin(), against.end(), [&](const std::string& x) { return ContrastRatio(h, x) >= min; });
  };
  const std::string start = OklchToHex(HexToOklch(hex).value_or(Oklch{0.5, 0, 0}));
  if (ok(start)) return start;
  const Oklch o = *HexToOklch(start);
  for (int step = 1; step <= 100; ++step) {
    const double l = dark ? o.l + step * 0.005 : o.l - step * 0.005;
    if (l < 0 || l > 1) break;
    std::string h = OklchToHex({l, o.c, o.h});
    if (ok(h)) return h;
  }
  return dark ? "#ffffff" : "#000000";
}

std::string DarkAccentFor(std::string_view light) {
  const Oklch o = HexToOklch(light).value_or(Oklch{0.5, 0.15, 280});
  return OklchToHex({std::max(o.l, 0.76), std::min(o.c, 0.17), o.h});
}

std::string RgbHex(uint32_t rgb) {
  char buf[8];
  std::snprintf(buf, sizeof(buf), "#%06x", static_cast<unsigned>(rgb & 0xFFFFFF));
  return buf;
}

bool FollowsSystemAccent(std::string_view palette_spec) {
  const auto entries = ParsePalette(palette_spec);
  if (!entries) return false;
  return std::any_of(entries->begin(), entries->end(), [](const auto& kv) { return kv.first == "id" && kv.second == "system"; });
}

std::vector<std::pair<std::string, std::string>> WithSystemAccent(std::string_view palette_spec,
                                                                  std::vector<std::pair<std::string, std::string>> attrs,
                                                                  uint32_t rgb) {
  const auto entries = ParsePalette(palette_spec);
  if (!entries || !FollowsSystemAccent(palette_spec)) return attrs;
  const bool theme = std::any_of(entries->begin(), entries->end(), [](const auto& kv) { return kv.first == "th"; });
  const int tint = std::atoi(Value(*entries, "pint", "35").c_str());
  const double amount = std::min(100, std::max(0, tint)) / 100.0;
  // palette.ts systemSource: the OS color in the gamut, the dark face derived from it.
  const std::string light = OklchToHex(HexToOklch(RgbHex(rgb)).value_or(Oklch{0.5, 0.15, 280}));
  for (const bool dark : {false, true}) {
    const char k = dark ? 'd' : 'l';
    const auto key = [&](const char* base) { return std::string(base) + k; };
    const std::string seed = dark ? DarkAccentFor(light) : light;
    const std::string on = Value(attrs, key("po"), dark ? "#13121a" : "#ffffff");
    std::string bg, surface, raised, tab;
    if (theme) {
      bg = Value(attrs, key("pb"), "");
      surface = Value(attrs, key("ps"), "");
      raised = Value(attrs, key("pr"), "");
      tab = Value(attrs, key("pt"), "");
    } else {
      // palette.ts neutrals(): Veyra's neutrals with a breath of the accent's hue.
      const double hue = HexToOklch(seed).value_or(Oklch{0, 0, 285}).h;
      const auto t = [&](double l, double c) { return OklchToHex({l, c * amount, hue}); };
      bg = dark ? t(0.172, 0.022) : t(0.966, 0.016);
      surface = dark ? t(0.215, 0.026) : t(0.998, 0.004);
      raised = dark ? t(0.255, 0.028) : t(0.998, 0.004);
      tab = dark ? t(0.28, 0.028) : t(0.998, 0.004);
      Set(attrs, key("pb"), bg);
      Set(attrs, key("ps"), surface);
      Set(attrs, key("pr"), raised);
      Set(attrs, key("pt"), tab);
    }
    const std::string accent =
        FitContrast(seed, theme ? std::vector<std::string>{on, bg, surface, raised, tab} : std::vector<std::string>{on, bg, surface}, dark);
    Set(attrs, key("pa"), accent);
    const Oklch a = *HexToOklch(accent);
    const Oklch ring{dark ? std::min(0.85, a.l + 0.03) : std::min(0.62, a.l + 0.08), a.c < 0.02 ? a.c : std::max(a.c, 0.12), a.h};
    Set(attrs, key("pf"),
        FitContrast(OklchToHex(ring), theme ? std::vector<std::string>{bg, surface, raised} : std::vector<std::string>{bg}, dark, 3));
  }
  return attrs;
}

}  // namespace veyra::settings
