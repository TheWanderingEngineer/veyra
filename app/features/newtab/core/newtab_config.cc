#include "app/features/newtab/core/newtab_config.h"

#include <algorithm>
#include <charconv>

#include "app/features/newtab/core/live_catalog.h"

namespace veyra::newtab {
namespace {

// none, static gradients and patterns, animated scenes (drawn by the page), the user's own image; plus
// "live:<id>" (Background()).
const std::vector<std::string_view> kBackgrounds = {
    "none",
    "dusk", "ocean", "forest", "ember", "graphite", "plum", "midnight", "mist",
    "dune", "sage", "linen",
    "aurora", "night", "rain", "snow", "fireflies", "embers", "clouds", "waves",
    "lagoon", "bokeh", "lava", "flow",
    "image"};
const std::vector<std::string_view> kDensities = {"comfortable", "compact"};

ConfigKeySpec Bool(std::string_view key, bool def) {
  return {key, ConfigType::kBool, def};
}
ConfigKeySpec Int(std::string_view key, int64_t def, int64_t min, int64_t max) {
  return {key, ConfigType::kInt, def, min, max};
}
ConfigKeySpec Choice(std::string_view key, std::string_view def,
                     std::vector<std::string_view> choices) {
  ConfigKeySpec s{key, ConfigType::kChoice, std::string(def)};
  s.choices = std::move(choices);
  return s;
}
ConfigKeySpec Background(std::string_view key, std::string_view def) {
  ConfigKeySpec s = Choice(key, def, kBackgrounds);
  s.allow_live = true;
  return s;
}
ConfigKeySpec Text(std::string_view key, size_t max_chars) {
  ConfigKeySpec s{key, ConfigType::kText, std::string()};
  s.max_chars = max_chars;
  return s;
}
ConfigKeySpec Note(std::string_view key, size_t max_chars) {
  ConfigKeySpec s = Text(key, max_chars);
  s.multiline = true;
  return s;
}

const std::vector<std::string_view> kLayouts = {"search", "minimal", "clock",  "pomodoro", "dashboard",
                                                "zen",    "split",   "agenda", "cinema"};
// Digital faces first ("default" is the original clock), then the analog ones (clock/Face.svelte).
const std::vector<std::string_view> kClockFaces = {"default", "stack",   "bold",    "flip", "terminal", "soft",
                                                   "minimal", "classic", "railway", "ring", "glass"};

// Decodes one UTF-8 code point at |i|; returns false (and advances by one
// byte) for invalid or overlong sequences and surrogates.
bool NextCodePoint(std::string_view s, size_t& i, char32_t& cp) {
  const auto b0 = static_cast<unsigned char>(s[i]);
  if (b0 < 0x80) {
    cp = b0;
    ++i;
    return true;
  }
  int len = 0;
  char32_t min = 0;
  if ((b0 & 0xE0) == 0xC0) {
    len = 2;
    cp = b0 & 0x1F;
    min = 0x80;
  } else if ((b0 & 0xF0) == 0xE0) {
    len = 3;
    cp = b0 & 0x0F;
    min = 0x800;
  } else if ((b0 & 0xF8) == 0xF0) {
    len = 4;
    cp = b0 & 0x07;
    min = 0x10000;
  } else {
    ++i;
    return false;
  }
  if (i + len > s.size()) {
    ++i;
    return false;
  }
  for (int k = 1; k < len; ++k) {
    const auto b = static_cast<unsigned char>(s[i + k]);
    if ((b & 0xC0) != 0x80) {
      ++i;
      return false;
    }
    cp = (cp << 6) | (b & 0x3F);
  }
  if (cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
    ++i;
    return false;
  }
  i += len;
  return true;
}

bool IsSpace(char32_t cp) {
  return cp == ' ' || cp == '\t' || cp == '\n' || cp == '\r' || cp == '\f' ||
         cp == '\v' || cp == 0xA0 || cp == 0x2028 || cp == 0x2029;
}

// Control characters and bidi overrides/isolates (spoofing) are dropped.
bool IsDropped(char32_t cp) {
  return cp < 0x20 || (cp >= 0x7F && cp <= 0x9F) ||
         (cp >= 0x202A && cp <= 0x202E) || (cp >= 0x2066 && cp <= 0x2069) ||
         cp == 0x200E || cp == 0x200F || cp == 0xFEFF;
}

void AppendUtf8(std::string& out, char32_t cp) {
  if (cp < 0x80) {
    out.push_back(static_cast<char>(cp));
  } else if (cp < 0x800) {
    out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else if (cp < 0x10000) {
    out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else {
    out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  }
}

}  // namespace

const std::vector<ConfigKeySpec>& ConfigSpec() {
  static const std::vector<ConfigKeySpec> spec = {
      Choice("style", "search", kLayouts),
      Bool("clock24h", true),
      Choice("clockFace", "default", kClockFaces),  // NTP-009: every layout that shows a clock
      Bool("clockDate", true),                      // the date under the clock
      Text("greetingName", 40),
      Bool("recentlyClosed", false),
      Bool("syncBackground", true),
      Int("search.rows", 2, 1, 4),
      Choice("search.density", "comfortable", kDensities),
      Bool("search.shortcuts", true),
      Bool("search.topSites", true),
      Background("search.background", "none"),
      Background("minimal.background", "none"),
      Int("clock.rows", 1, 1, 4),
      Choice("clock.density", "comfortable", kDensities),
      Bool("clock.shortcuts", true),
      Bool("clock.topSites", true),
      Background("clock.background", "dusk"),
      Bool("clock.seconds", false),
      Bool("clock.greeting", true),
      Choice("clock.weight", "light", {"thin", "light", "regular", "bold"}),
      Choice("clock.size", "large", {"small", "medium", "large"}),
      Choice("layout.align", "top", {"top", "center"}),
      Choice("layout.searchBox", "solid", {"solid", "glass", "outline"}),
      Int("backdrop.dim", 0, 0, 80),
      Int("backdrop.blur", 0, 0, 30),
      Int("backdrop.brightness", 100, 50, 150),
      Choice("backdrop.motion", "normal", {"normal", "slow", "off"}),
      Choice("backdrop.text", "auto", {"auto", "light", "dark"}),
      Choice("backdrop.imageTone", "dark", {"dark", "light"}),
      Choice("tiles.shape", "rounded", {"rounded", "square", "circle"}),
      Bool("tiles.labels", true),
      Bool("widgets.focus", false),
      Bool("widgets.quote", false),
      Bool("widgets.readingList", true),  // NTP-004: newest unread reading list items
      Bool("widgets.meters", false),       // MEM-008: live usage meters
      Text("focus.text", 80),
      Bool("focus.done", false),
      Int("focus.day", 0, 0, 99991231),
      // NTP-008: the layouts of round 37. "pomodoro" is the Focus layout (the "focus" group is today's focus note).
      Background("pomodoro.background", "midnight"),
      Int("pomodoro.minutes", 25, 5, 120),
      Int("pomodoro.breakMinutes", 5, 1, 60),
      Int("pomodoro.until", 0, 0, 2147483647),  // the running phase ends (seconds from kTimerEpochSeconds); 0 idle
      Choice("pomodoro.phase", "focus", {"focus", "break"}),
      Background("dashboard.background", "graphite"),
      Bool("dashboard.shortcuts", true),
      Bool("dashboard.topSites", true),
      Bool("dashboard.greeting", true),
      Background("zen.background", "clouds"),
      Bool("zen.time", true),
      Bool("zen.search", true),
      Bool("zen.shortcuts", false),
      Int("split.rows", 3, 1, 4),
      Choice("split.density", "comfortable", kDensities),
      Bool("split.shortcuts", true),
      Bool("split.topSites", true),
      Background("split.background", "plum"),
      Bool("split.greeting", true),
      Background("agenda.background", "linen"),
      Bool("agenda.week", true),
      Bool("agenda.sites", true),
      Note("agenda.note", 400),
      Background("cinema.background", "aurora"),
      Choice("cinema.bar", "bottom", {"bottom", "top"}),
      Bool("cinema.time", true),
      Bool("cinema.search", true),
  };
  return spec;
}

const std::vector<std::string_view>& LayoutIds() { return kLayouts; }

bool IsBackgroundKey(std::string_view key) {
  const ConfigKeySpec* spec = FindConfigKey(key);
  return spec && spec->allow_live;
}

const ConfigKeySpec* FindConfigKey(std::string_view key) {
  for (const auto& s : ConfigSpec()) {
    if (s.key == key) return &s;
  }
  return nullptr;
}

Config DefaultConfig() {
  Config config;
  for (const auto& s : ConfigSpec()) config.emplace(s.key, s.default_value);
  return config;
}

std::optional<ConfigValue> ValidateConfigValue(std::string_view key,
                                               const ConfigValue& value,
                                               std::string* error) {
  auto fail = [&](std::string_view why) -> std::optional<ConfigValue> {
    if (error) *error = std::string(key) + ": " + std::string(why);
    return std::nullopt;
  };
  const ConfigKeySpec* spec = FindConfigKey(key);
  if (!spec) return fail("unknown key");
  switch (spec->type) {
    case ConfigType::kBool:
      if (!std::holds_alternative<bool>(value)) return fail("expected a boolean");
      return value;
    case ConfigType::kInt: {
      if (!std::holds_alternative<int64_t>(value)) return fail("expected an integer");
      const int64_t v = std::get<int64_t>(value);
      if (v < spec->min || v > spec->max) return fail("out of range");
      return value;
    }
    case ConfigType::kChoice: {
      if (!std::holds_alternative<std::string>(value)) return fail("expected a string");
      const auto& v = std::get<std::string>(value);
      if (std::find(spec->choices.begin(), spec->choices.end(), v) ==
              spec->choices.end() &&
          !(spec->allow_live && IsLiveBackgroundValue(v))) {
        return fail("unknown value");
      }
      return value;
    }
    case ConfigType::kText: {
      if (!std::holds_alternative<std::string>(value)) return fail("expected a string");
      const auto& v = std::get<std::string>(value);
      // Reject absurd input outright; clean and cap the rest.
      if (v.size() > spec->max_chars * 4 + 64) return fail("too long");
      return ConfigValue(spec->multiline ? CleanNote(v, spec->max_chars) : CleanText(v, spec->max_chars));
    }
  }
  return fail("unsupported");
}

bool ValidatePatch(ConfigPatch& patch, std::string* error) {
  ConfigPatch cleaned;
  for (const auto& [key, value] : patch) {
    auto v = ValidateConfigValue(key, value, error);
    if (!v) return false;
    cleaned.emplace(key, std::move(*v));
  }
  patch = std::move(cleaned);
  return true;
}

Config MergeStored(const std::map<std::string, ConfigValue>& stored) {
  Config config = DefaultConfig();
  for (const auto& [key, value] : stored) {
    auto v = ValidateConfigValue(key, value, nullptr);
    if (v) config[key] = std::move(*v);
  }
  return config;
}

std::string EncodeConfigValue(const ConfigValue& value) {
  if (const bool* b = std::get_if<bool>(&value)) return *b ? "1" : "0";
  if (const int64_t* i = std::get_if<int64_t>(&value)) return std::to_string(*i);
  return std::get<std::string>(value);
}

std::optional<ConfigValue> DecodeConfigValue(std::string_view key,
                                             std::string_view text) {
  const ConfigKeySpec* spec = FindConfigKey(key);
  if (!spec) return std::nullopt;
  switch (spec->type) {
    case ConfigType::kBool:
      if (text == "1") return ConfigValue(true);
      if (text == "0") return ConfigValue(false);
      return std::nullopt;
    case ConfigType::kInt: {
      int64_t v = 0;
      const char* end = text.data() + text.size();
      auto [ptr, ec] = std::from_chars(text.data(), end, v);
      if (ec != std::errc() || ptr != end || text.empty()) return std::nullopt;
      return ConfigValue(v);
    }
    case ConfigType::kChoice:
    case ConfigType::kText:
      return ConfigValue(std::string(text));
  }
  return std::nullopt;
}

std::string CleanText(std::string_view text, size_t max_chars) {
  std::string out;
  out.reserve(std::min(text.size(), max_chars * 4));
  size_t count = 0;
  bool pending_space = false;
  size_t i = 0;
  while (i < text.size() && count < max_chars) {
    char32_t cp = 0;
    if (!NextCodePoint(text, i, cp)) continue;
    if (IsSpace(cp)) {
      pending_space = !out.empty();
      continue;
    }
    if (IsDropped(cp)) continue;
    if (pending_space) {
      out.push_back(' ');
      ++count;
      pending_space = false;
      if (count >= max_chars) break;
    }
    AppendUtf8(out, cp);
    ++count;
  }
  // A trailing space can only come from truncation right after a space.
  while (!out.empty() && out.back() == ' ') out.pop_back();
  return out;
}

std::string CleanNote(std::string_view text, size_t max_chars) {
  // Line by line: each line cleaned of controls (tabs become spaces) and trailing spaces; blank lines collapse to one.
  std::vector<std::string> lines;
  std::string line;
  auto end_line = [&] {
    while (!line.empty() && line.back() == ' ') line.pop_back();
    lines.push_back(std::move(line));
    line.clear();
  };
  size_t i = 0;
  while (i < text.size()) {
    char32_t cp = 0;
    if (!NextCodePoint(text, i, cp)) continue;
    if (cp == '\n' || cp == 0x2028 || cp == 0x2029) {
      end_line();
    } else if (cp == '\r') {
      if (i < text.size() && text[i] == '\n') continue;  // "\r\n": the "\n" ends the line
      end_line();
    } else if (IsSpace(cp)) {
      line.push_back(' ');
    } else if (!IsDropped(cp)) {
      AppendUtf8(line, cp);
    }
  }
  end_line();
  std::string out;
  size_t count = 0;
  bool blank = false;  // an empty line is pending
  for (const std::string& l : lines) {
    if (l.empty()) {
      blank = !out.empty();
      continue;
    }
    if (!out.empty()) {
      const size_t breaks = blank ? 2 : 1;
      if (count + breaks >= max_chars) break;
      out.append(breaks, '\n');
      count += breaks;
    }
    blank = false;
    size_t j = 0;
    while (j < l.size() && count < max_chars) {
      const size_t from = j;
      char32_t cp = 0;
      NextCodePoint(l, j, cp);
      out.append(l, from, j - from);
      ++count;
    }
    if (count >= max_chars) break;
  }
  while (!out.empty() && (out.back() == ' ' || out.back() == '\n')) out.pop_back();
  return out;
}

size_t CodePointCount(std::string_view text) {
  size_t n = 0;
  size_t i = 0;
  while (i < text.size()) {
    char32_t cp = 0;
    if (NextCodePoint(text, i, cp)) ++n;
  }
  return n;
}

}  // namespace veyra::newtab
