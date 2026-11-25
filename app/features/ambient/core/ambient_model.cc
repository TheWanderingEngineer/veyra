#include "app/features/ambient/core/ambient_model.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <utility>

#include "app/features/ambient/core/sounds.h"

namespace veyra::ambient {

namespace {

float Clamp01(float v) {
  if (!(v >= 0)) return 0;  // NaN too.
  return v > 1 ? 1 : v;
}

std::string_view Trim(std::string_view s) {
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
  return s;
}

std::optional<float> ParseNumber(std::string_view s) {
  s = Trim(s);
  if (s.empty() || s.size() > 16) return std::nullopt;
  for (char c : s) {
    if (!((c >= '0' && c <= '9') || c == '.')) return std::nullopt;
  }
  const std::string copy(s);
  char* end = nullptr;
  const double v = std::strtod(copy.c_str(), &end);
  if (end != copy.c_str() + copy.size() || !std::isfinite(v)) return std::nullopt;
  return static_cast<float>(v);
}

std::string Fixed2(float v) {
  char buf[16];
  std::snprintf(buf, sizeof(buf), "%.2f", static_cast<double>(Clamp01(v)));
  return buf;
}

Mix MakeMix(std::initializer_list<MixLayer> layers, float master) {
  Mix mix;
  mix.layers = layers;
  mix.master = master;
  return mix;
}

}  // namespace

bool Mix::solo() const {
  return std::any_of(yt.begin(), yt.end(), [](const YtLayer& l) { return l.solo; });
}

Mix Mix::Native() const {
  Mix out;
  out.master = master;
  if (!solo()) out.layers = layers;
  return out;
}

float Mix::YtGain(const YtLayer& layer) const {
  // Solo wins over mute, as on a mixing desk.
  const bool heard = solo() ? layer.solo : !layer.muted;
  const float v = Clamp01(layer.volume);
  return heard ? v * v : 0.0f;
}

std::string SerializeMix(const Mix& mix) {
  std::string out = "master=" + Fixed2(mix.master);
  for (const MixLayer& layer : mix.layers) out += ";" + layer.sound + "=" + Fixed2(layer.volume);
  for (const YtLayer& layer : mix.yt) {
    const std::string key = ";yt:" + std::to_string(layer.source);
    out += key + "=" + Fixed2(layer.volume);
    if (layer.muted) out += key + ":m=1";
    if (layer.solo) out += key + ":s=1";
  }
  return out;
}

Mix NormalizeMix(Mix mix) {
  Mix out;
  out.master = Clamp01(mix.master);
  for (const YtLayer& layer : mix.yt) {
    if (out.yt.size() >= kMaxYtLayers) break;
    const float v = Clamp01(layer.volume);
    if (layer.source <= 0 || v <= 0) continue;
    const bool dup = std::any_of(out.yt.begin(), out.yt.end(),
                                 [&](const YtLayer& l) { return l.source == layer.source; });
    if (dup) continue;
    out.yt.push_back({layer.source, std::round(v * 100.0f) / 100.0f, layer.muted, layer.solo});
  }
  for (MixLayer& layer : mix.layers) {
    if (out.layers.size() >= kMaxLayers) break;
    if (!IsKnownSound(layer.sound)) continue;
    const float v = Clamp01(layer.volume);
    if (v <= 0) continue;
    const bool dup = std::any_of(out.layers.begin(), out.layers.end(),
                                 [&](const MixLayer& l) { return l.sound == layer.sound; });
    if (dup) continue;
    // Stored with two decimals: the same mix reads back equal.
    out.layers.push_back({std::move(layer.sound), std::round(v * 100.0f) / 100.0f});
  }
  out.master = std::round(out.master * 100.0f) / 100.0f;
  return out;
}

namespace {

// "yt:12" / "yt:12:m" / "yt:12:s" -> the source id and the flag ('v' for
// the volume). False if |key| is not a well-formed YouTube key.
bool ParseYtKey(std::string_view key, int64_t* source, char* what) {
  if (key.substr(0, 3) != "yt:") return false;
  key.remove_prefix(3);
  *what = 'v';
  if (const size_t colon = key.find(':'); colon != std::string_view::npos) {
    const std::string_view flag = key.substr(colon + 1);
    if (flag != "m" && flag != "s") return false;
    *what = flag[0];
    key = key.substr(0, colon);
  }
  if (key.empty() || key.size() > 12 || key[0] == '0') return false;
  int64_t id = 0;
  for (char c : key) {
    if (c < '0' || c > '9') return false;
    id = id * 10 + (c - '0');
  }
  *source = id;
  return true;
}

}  // namespace

std::optional<Mix> ParseMix(std::string_view text) {
  if (text.size() > 1024) return std::nullopt;
  Mix mix;
  bool have_master = false;
  // Flags may come before or after their layer.
  std::vector<std::pair<int64_t, char>> flags;
  while (!text.empty()) {
    const size_t semi = text.find(';');
    const std::string_view part = Trim(text.substr(0, semi));
    text = semi == std::string_view::npos ? std::string_view() : text.substr(semi + 1);
    if (part.empty()) continue;
    const size_t eq = part.find('=');
    if (eq == std::string_view::npos) return std::nullopt;
    const std::string_view key = Trim(part.substr(0, eq));
    const std::optional<float> value = ParseNumber(part.substr(eq + 1));
    if (!value || key.empty()) return std::nullopt;
    int64_t source = 0;
    char what = 0;
    if (key == "master") {
      mix.master = *value;
      have_master = true;
    } else if (key.substr(0, 3) == "yt:") {
      if (!ParseYtKey(key, &source, &what)) return std::nullopt;
      if (what == 'v') {
        mix.yt.push_back({source, *value, false, false});
      } else if (*value != 0) {
        flags.emplace_back(source, what);
      }
    } else {
      mix.layers.push_back({std::string(key), *value});
    }
  }
  if (!have_master) return std::nullopt;
  for (const auto& [source, what] : flags) {
    for (YtLayer& layer : mix.yt) {
      if (layer.source != source) continue;
      (what == 'm' ? layer.muted : layer.solo) = true;
      break;  // The first one is the one NormalizeMix keeps.
    }
  }
  return NormalizeMix(std::move(mix));
}

const std::vector<Preset>& Presets() {
  static const std::vector<Preset> kPresets = {
      {"focus", "Focus", MakeMix({{"pink", 0.50f}, {"stream", 0.70f}}, 0.9f)},
      {"rainy-night", "Rainy night", MakeMix({{"rain", 0.85f}, {"wind", 0.45f}}, 0.9f)},
      {"deep-sleep", "Deep sleep", MakeMix({{"brown", 0.75f}, {"waves", 0.55f}}, 0.85f)},
      {"cozy-fireplace", "Cozy fireplace", MakeMix({{"fire", 0.85f}, {"rain", 0.50f}, {"wind", 0.30f}}, 0.9f)},
      {"thunderstorm", "Thunderstorm", MakeMix({{"storm", 0.90f}, {"wind", 0.45f}}, 0.9f)},
      {"summer-night", "Summer night", MakeMix({{"crickets", 0.75f}, {"stream", 0.40f}, {"wind", 0.30f}}, 0.9f)},
      {"seaside", "Seaside", MakeMix({{"waves", 0.90f}, {"wind", 0.40f}}, 0.9f)},
  };
  return kPresets;
}

const Preset* FindPreset(std::string_view id) {
  for (const Preset& p : Presets()) {
    if (p.id == id) return &p;
  }
  return nullptr;
}

std::string CleanLabel(std::string_view name, size_t max_bytes) {
  std::string out;
  for (char c : name) {
    const unsigned char u = static_cast<unsigned char>(c);
    if (u < 0x20 || u == 0x7f) {
      out += ' ';
    } else {
      out += c;
    }
  }
  // Collapse runs of spaces, trim.
  std::string collapsed;
  for (char c : out) {
    if (c == ' ' && (collapsed.empty() || collapsed.back() == ' ')) continue;
    collapsed += c;
  }
  while (!collapsed.empty() && collapsed.back() == ' ') collapsed.pop_back();
  if (collapsed.size() > max_bytes) {
    size_t cut = max_bytes;
    // Never split a UTF-8 sequence.
    while (cut > 0 && (static_cast<unsigned char>(collapsed[cut]) & 0xC0) == 0x80) --cut;
    collapsed.resize(cut);
    while (!collapsed.empty() && collapsed.back() == ' ') collapsed.pop_back();
  }
  return collapsed;
}

std::string CleanMixName(std::string_view name) { return CleanLabel(name, kMaxMixNameBytes); }

const char* DuckModeName(DuckMode mode) {
  switch (mode) {
    case DuckMode::kDuck:
      return "duck";
    case DuckMode::kPause:
      return "pause";
    case DuckMode::kIgnore:
      return "ignore";
  }
  return "duck";
}

std::optional<DuckMode> ParseDuckMode(std::string_view name) {
  if (name == "duck") return DuckMode::kDuck;
  if (name == "pause") return DuckMode::kPause;
  if (name == "ignore") return DuckMode::kIgnore;
  return std::nullopt;
}

bool IsValidDefaultMix(std::string_view value) {
  if (FindPreset(value)) return true;
  if (value.rfind("mix:", 0) != 0) return false;
  const std::string_view digits = value.substr(4);
  if (digits.empty() || digits.size() > 12 || digits[0] == '0') return false;
  return std::all_of(digits.begin(), digits.end(), [](char c) { return c >= '0' && c <= '9'; });
}

// ---------------------------------------------------------------------------
// Ducker.

Ducker::Action Ducker::Configure(DuckMode mode, int level_percent, bool playing) {
  mode_ = mode;
  level_ = static_cast<float>(std::clamp(level_percent, 0, kMaxDuckLevel)) / 100.0f;
  return Update(playing);
}

Ducker::Action Ducker::SetOtherAudio(bool audible, bool playing) {
  if (audible == audible_) return Action::kNone;
  audible_ = audible;
  return Update(playing);
}

void Ducker::OnUserAction() { paused_ = false; }

Ducker::Action Ducker::Update(bool playing) {
  const float gain = mode_ == DuckMode::kDuck && audible_ ? level_ : 1.0f;
  const bool gain_changed = gain != gain_;
  gain_ = gain;
  if (mode_ == DuckMode::kPause) {
    if (audible_ && playing && !paused_) {
      paused_ = true;
      return Action::kPause;
    }
    if (!audible_ && paused_) {
      paused_ = false;
      return Action::kResume;
    }
  } else if (paused_) {
    // The mode changed while paused by ducking: give the sound back.
    paused_ = false;
    return Action::kResume;
  }
  return gain_changed ? Action::kGain : Action::kNone;
}

TimerPlan PlanTimer(int64_t now_ms, int64_t duration_ms, int fade_ms) {
  TimerPlan plan;
  const int64_t duration = std::max<int64_t>(0, duration_ms);
  plan.fade_ms = static_cast<int>(std::clamp<int64_t>(fade_ms, 0, duration));
  plan.end_ms = now_ms + duration;
  plan.fade_start_ms = plan.end_ms - plan.fade_ms;
  return plan;
}

}  // namespace veyra::ambient
