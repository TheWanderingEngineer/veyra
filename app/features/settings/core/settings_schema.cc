#include "app/features/settings/core/settings_schema.h"

#include "app/features/settings/core/palette_spec.h"
#include "app/features/spaces/core/tab_tidy.h"

#include <algorithm>
#include <cctype>
#include <iterator>

namespace veyra::settings {
namespace {

bool IsValidUtf8(std::string_view s) {
  size_t i = 0;
  while (i < s.size()) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    size_t extra = 0;
    uint32_t cp = 0;
    if (c < 0x80) {
      ++i;
      continue;
    } else if ((c & 0xE0) == 0xC0) {
      extra = 1;
      cp = c & 0x1F;
    } else if ((c & 0xF0) == 0xE0) {
      extra = 2;
      cp = c & 0x0F;
    } else if ((c & 0xF8) == 0xF0) {
      extra = 3;
      cp = c & 0x07;
    } else {
      return false;
    }
    if (i + extra >= s.size()) return false;  // Truncated sequence.
    for (size_t k = 1; k <= extra; ++k) {
      const unsigned char cc = static_cast<unsigned char>(s[i + k]);
      if ((cc & 0xC0) != 0x80) return false;
      cp = (cp << 6) | (cc & 0x3F);
    }
    // Overlong forms, surrogates and values past U+10FFFF.
    if ((extra == 1 && cp < 0x80) || (extra == 2 && cp < 0x800) ||
        (extra == 3 && cp < 0x10000) || cp > 0x10FFFF ||
        (cp >= 0xD800 && cp <= 0xDFFF)) {
      return false;
    }
    i += extra + 1;
  }
  return true;
}

bool IsSeparator(char c) { return c == '/' || c == '\\'; }

}  // namespace

// ---------------------------------------------------------------- theme

Theme ParseTheme(std::string_view name) {
  if (name == "light") return Theme::kLight;
  if (name == "dark") return Theme::kDark;
  return Theme::kSystem;
}

std::string_view ThemeName(Theme theme) {
  switch (theme) {
    case Theme::kLight:
      return "light";
    case Theme::kDark:
      return "dark";
    default:
      return "system";
  }
}

// ---------------------------------------------------------------- finish

Finish ParseFinish(std::string_view name) {
  for (Finish f : kFinishes) {
    if (FinishName(f) == name) return f;
  }
  return Finish::kMatte;
}

std::string_view FinishName(Finish finish) {
  switch (finish) {
    case Finish::kGlossy:
      return "glossy";
    case Finish::kFrosted:
      return "frosted";
    case Finish::kSatin:
      return "satin";
    case Finish::kPaper:
      return "paper";
    case Finish::kAurora:
      return "aurora";
    default:
      return "matte";
  }
}

const std::vector<FinishParam>& FinishParams(Finish finish) {
  static const std::vector<FinishParam> kMatte = {
      {"grain", 30}, {"tint", 15}, {"edges", 50}, {"corners", 50}};
  static const std::vector<FinishParam> kGlossy = {
      {"sheen", 70}, {"depth", 60}, {"glass", 50}, {"blur", 50}, {"corners", 60}};
  static const std::vector<FinishParam> kFrosted = {
      {"frost", 60}, {"clarity", 50}, {"tint", 50}, {"grain", 40}, {"corners", 60}};
  static const std::vector<FinishParam> kSatin = {
      {"luster", 55}, {"depth", 45}, {"pearl", 35}, {"corners", 70}};
  static const std::vector<FinishParam> kPaper = {
      {"grain", 55}, {"warmth", 60}, {"lift", 40}, {"corners", 30}};
  static const std::vector<FinishParam> kAurora = {
      {"glow", 60}, {"hue", 50}, {"glass", 55}, {"corners", 60}};
  switch (finish) {
    case Finish::kGlossy:
      return kGlossy;
    case Finish::kFrosted:
      return kFrosted;
    case Finish::kSatin:
      return kSatin;
    case Finish::kPaper:
      return kPaper;
    case Finish::kAurora:
      return kAurora;
    default:
      return kMatte;
  }
}

std::string FinishParamKey(Finish finish, std::string_view param) {
  return "appearance." + std::string(FinishName(finish)) + "." + std::string(param);
}

bool IsFinishParamKey(std::string_view key) {
  for (Finish f : kFinishes) {
    for (const FinishParam& p : FinishParams(f)) {
      if (key == FinishParamKey(f, p.name)) return true;
    }
  }
  return false;
}

// ----------------------------------------------------------- validation

const std::vector<KeySpec>& EditableKeys() {
  static const std::vector<KeySpec> keys = [] {
    std::vector<KeySpec> out;
    out.push_back({kThemeKey, Kind::kEnum, {"system", "light", "dark"}});
    std::vector<std::string_view> finishes;
    for (Finish f : kFinishes) finishes.push_back(FinishName(f));
    out.push_back({kFinishKey, Kind::kEnum, finishes});
    // THM-013: every finish parameter, 0..100. KeySpec holds string_views:
    // the keys live as long as the table.
    static const std::vector<std::string>* const param_keys = [] {
      auto* names = new std::vector<std::string>();
      for (Finish f : kFinishes) {
        for (const FinishParam& p : FinishParams(f)) names->push_back(FinishParamKey(f, p.name));
      }
      return names;
    }();
    for (const std::string& key : *param_keys) {
      out.push_back({key, Kind::kInt, {}, kFinishParamMin, kFinishParamMax});
    }
    out.push_back({kGroupTitleSizeKey, Kind::kEnum,
                   {std::begin(kGroupTitleSizes), std::end(kGroupTitleSizes)}});
    out.push_back({kGroupTitleWeightKey, Kind::kEnum,
                   {std::begin(kGroupTitleWeights), std::end(kGroupTitleWeights)}});
    out.push_back({kStickyNewTabKey, Kind::kBool});
    out.push_back({kLinkClickKey, Kind::kEnum, {std::begin(kLinkClickModes), std::end(kLinkClickModes)}});
    out.push_back({kLinkPreviewKey, Kind::kEnum, {std::begin(kLinkPreviewModes), std::end(kLinkPreviewModes)}});  // WS-001
    out.push_back({kHoverCardsKey, Kind::kBool});
    out.push_back({kHoverThumbnailsKey, Kind::kBool});
    out.push_back({kDuplicateNoticeKey, Kind::kBool});
    out.push_back({kGhostDurationKey, Kind::kEnum, {std::begin(kGhostDurationIds), std::end(kGhostDurationIds)}});
    out.push_back({kShortTitlesKey, Kind::kBool});
    out.push_back({kAfterCloseKey, Kind::kEnum, {std::begin(kAfterCloseModes), std::end(kAfterCloseModes)}});
    out.push_back({kAutoHideSidebarKey, Kind::kBool});
    out.push_back({kAutoHideRevealKey, Kind::kEnum, {std::begin(kAutoHideReveals), std::end(kAutoHideReveals)}});
    out.push_back({kAutoHideEdgeKey, Kind::kInt, {}, kMinAutoHideEdge, kMaxAutoHideEdge});
    out.push_back({kAutoHideLingerKey, Kind::kEnum, {std::begin(kAutoHideLingers), std::end(kAutoHideLingers)}});
    out.push_back({kDownloadsDirectoryKey, Kind::kPath, {}, 0, 0, 1024});
    out.push_back({kPaletteKey, Kind::kPalette, {}, 0, 0, kPaletteMaxBytes});  // THM-014
    out.push_back({kDensityKey, Kind::kEnum, {std::begin(kDensities), std::end(kDensities)}});  // UI-008
    out.push_back({kDownloadsAskWhereKey, Kind::kBool});
    out.push_back({kDownloadsWarnRiskyKey, Kind::kBool});  // DL-010
    out.push_back({kBookmarksBarKey, Kind::kBool});
    out.push_back({kHttpsOnlyKey, Kind::kBool});  // SEC-020
    // TAB-013: "Close tabs not used for X days" (app/features/spaces/core/tab_tidy.h).
    out.push_back({spaces::kAutoClosePref, Kind::kEnum,
                   {std::begin(spaces::kAutoCloseChoices), std::end(spaces::kAutoCloseChoices)}});
    std::sort(out.begin(), out.end(),
              [](const KeySpec& a, const KeySpec& b) { return a.key < b.key; });
    return out;
  }();
  return keys;
}

const KeySpec* FindKeySpec(std::string_view key) {
  for (const KeySpec& spec : EditableKeys()) {
    if (spec.key == key) return &spec;
  }
  return nullptr;
}

std::optional<std::string> NormalizeDirectory(std::string_view path,
                                              size_t max_length) {
  if (path.empty()) return std::string();
  if (path.size() > max_length || !IsValidUtf8(path)) return std::nullopt;
  for (char c : path) {
    const unsigned char uc = static_cast<unsigned char>(c);
    if (uc < 0x20 || uc == 0x7F) return std::nullopt;
  }
  // Absolute only: "C:\x" / "C:/x", "\\server\share", or "/x".
  const bool drive = path.size() >= 3 &&
                     std::isalpha(static_cast<unsigned char>(path[0])) &&
                     path[1] == ':' && IsSeparator(path[2]);
  const bool unc = path.size() >= 3 && path[0] == '\\' && path[1] == '\\' &&
                   !IsSeparator(path[2]);
  const bool posix = path[0] == '/' && (path.size() == 1 || path[1] != '/');
  if (!drive && !unc && !posix) return std::nullopt;
  // No ".." components (the folder must be stated plainly).
  size_t start = 0;
  while (start <= path.size()) {
    size_t end = start;
    while (end < path.size() && !IsSeparator(path[end])) ++end;
    if (path.substr(start, end - start) == "..") return std::nullopt;
    start = end + 1;
  }
  std::string out(path);
  const size_t root = drive ? 3 : 1;
  while (out.size() > root && IsSeparator(out.back())) out.pop_back();
  return out;
}

Validation ValidateSetting(std::string_view key, const prefs::Value& value) {
  Validation result;
  const KeySpec* spec = FindKeySpec(key);
  if (!spec) {
    result.error = "unknown setting";
    return result;
  }
  const std::string name(key);
  switch (spec->kind) {
    case Kind::kBool:
      if (!std::holds_alternative<bool>(value)) {
        result.error = name + ": expected a boolean";
        return result;
      }
      break;
    case Kind::kInt: {
      if (!std::holds_alternative<int64_t>(value)) {
        result.error = name + ": expected an integer";
        return result;
      }
      const int64_t v = std::get<int64_t>(value);
      if (v < spec->min || v > spec->max) {
        result.error = name + ": out of range";
        return result;
      }
      break;
    }
    case Kind::kEnum: {
      if (!std::holds_alternative<std::string>(value)) {
        result.error = name + ": expected a string";
        return result;
      }
      const std::string& v = std::get<std::string>(value);
      if (std::find(spec->choices.begin(), spec->choices.end(), v) ==
          spec->choices.end()) {
        result.error = name + ": not one of the choices";
        return result;
      }
      break;
    }
    case Kind::kPalette:
      break;  // Below.
    case Kind::kPath: {
      if (!std::holds_alternative<std::string>(value)) {
        result.error = name + ": expected a string";
        return result;
      }
      std::optional<std::string> dir =
          NormalizeDirectory(std::get<std::string>(value), spec->max_length);
      if (!dir) {
        result.error = name + ": not an absolute folder path";
        return result;
      }
      result.ok = true;
      result.value = std::move(*dir);
      return result;
    }
  }
  if (spec->kind == Kind::kPalette) {
    if (!std::holds_alternative<std::string>(value) || !ParsePalette(std::get<std::string>(value))) {
      result.error = name + ": not a valid palette";
      return result;
    }
  }
  result.ok = true;
  result.value = value;
  return result;
}

std::string_view TypeName(const prefs::Value& value) {
  if (std::holds_alternative<bool>(value)) return "bool";
  if (std::holds_alternative<int64_t>(value)) return "int";
  return "string";
}

}  // namespace veyra::settings
