#include "app/features/settings/core/settings_schema.h"

#include <algorithm>
#include <cctype>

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

// -------------------------------------------------------- search engines

const std::vector<SearchEngine>& SearchEngines() {
  static const std::vector<SearchEngine> engines = {
      {"brave", "Brave Search", "https://search.brave.com/search?q={q}"},
      {"duckduckgo", "DuckDuckGo", "https://duckduckgo.com/?q={q}"},
      {"startpage", "Startpage", "https://www.startpage.com/sp/search?query={q}"},
      {"ecosia", "Ecosia", "https://www.ecosia.org/search?q={q}"},
      {"google", "Google", "https://www.google.com/search?q={q}"},
      {"bing", "Bing", "https://www.bing.com/search?q={q}"},
  };
  return engines;
}

const SearchEngine* FindSearchEngine(std::string_view id) {
  for (const SearchEngine& e : SearchEngines()) {
    if (e.id == id) return &e;
  }
  return nullptr;
}

std::string_view SearchTemplateFor(std::string_view id) {
  const SearchEngine* engine = FindSearchEngine(id);
  if (!engine) engine = FindSearchEngine(kDefaultSearchEngine);
  return engine->url_template;
}

// ----------------------------------------------------------- validation

const std::vector<KeySpec>& EditableKeys() {
  static const std::vector<KeySpec> keys = [] {
    std::vector<KeySpec> out;
    out.push_back({kThemeKey, Kind::kEnum, {"system", "light", "dark"}});
    std::vector<std::string_view> engines;
    for (const SearchEngine& e : SearchEngines()) engines.push_back(e.id);
    out.push_back({kSearchEngineKey, Kind::kEnum, std::move(engines)});
    out.push_back({kDownloadsDirectoryKey, Kind::kPath, {}, 0, 0, 1024});
    out.push_back({kDownloadsAskWhereKey, Kind::kBool});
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
