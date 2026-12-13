#include "app/features/newtab/core/background_sync.h"

#include <algorithm>

#include "app/features/newtab/core/live_catalog.h"
#include "app/services/update/json.h"

namespace veyra::newtab {
namespace {

constexpr std::string_view kSyncedKeys[] = {
    "backdrop.blur",     "backdrop.brightness", "backdrop.dim",         "backdrop.text",
    "clock.background",  "minimal.background",  "search.background",
    // The layouts of round 37 (NTP-008). Older builds drop these keys from the pref (not theirs to apply).
    "agenda.background", "cinema.background",   "dashboard.background", "pomodoro.background",
    "split.background",  "zen.background",
};

bool IsBackgroundChoice(std::string_view key) { return IsBackgroundKey(key); }

bool IsImage(const ConfigValue& v) {
  const std::string* s = std::get_if<std::string>(&v);
  return s && *s == "image";
}

// A field this device can take: valid for its key, never "image", a live background only if known.
std::optional<ConfigValue> Acceptable(std::string_view key, const ConfigValue& value, const LiveKnown& known) {
  if (!IsSyncedBackgroundKey(key) || IsImage(value)) return std::nullopt;
  std::optional<ConfigValue> v = ValidateConfigValue(key, value, nullptr);
  if (!v) return std::nullopt;
  if (const std::string* s = std::get_if<std::string>(&*v); s && IsLiveBackgroundValue(*s) && known &&
                                                             !known(std::string_view(*s).substr(kLivePrefix.size()))) {
    return std::nullopt;
  }
  return v;
}

ConfigPatch Differences(const ConfigPatch& fields, const ConfigPatch* seen, const Config& local) {
  ConfigPatch out;
  for (const auto& [key, value] : fields) {
    if (seen) {
      auto s = seen->find(key);
      if (s != seen->end() && s->second == value) continue;  // not changed by the other device
    }
    auto l = local.find(key);
    if (l != local.end() && l->second == value) continue;  // already so here
    out.emplace(key, value);
  }
  return out;
}

}  // namespace

bool IsSyncedBackgroundKey(std::string_view key) {
  return std::find(std::begin(kSyncedKeys), std::end(kSyncedKeys), key) != std::end(kSyncedKeys);
}

ConfigPatch SyncedFieldsOf(const Config& config) {
  ConfigPatch out;
  for (std::string_view key : kSyncedKeys) {
    auto it = config.find(key);
    if (it != config.end() && !IsImage(it->second)) out.emplace(std::string(key), it->second);
  }
  return out;
}

std::string EncodeSyncedBackground(const ConfigPatch& fields) {
  std::string out = "{";
  for (const auto& [key, value] : fields) {  // std::map: sorted keys
    if (!IsSyncedBackgroundKey(key)) continue;
    out += update::json::Quote(key) + ":";
    if (const int64_t* i = std::get_if<int64_t>(&value)) {
      out += std::to_string(*i);
    } else if (const bool* b = std::get_if<bool>(&value)) {
      out += *b ? "true" : "false";
    } else {
      out += update::json::Quote(std::get<std::string>(value));
    }
    out += ",";
  }
  out += "\"v\":1}";
  return out;
}

ConfigPatch DecodeSyncedBackground(std::string_view json, const LiveKnown& known) {
  ConfigPatch out;
  if (json.empty() || json.size() > 4096) return out;
  const std::optional<update::json::Value> doc = update::json::Parse(json);
  if (!doc || !doc->is_object()) return out;
  for (const auto& [key, v] : doc->object) {
    std::optional<ConfigValue> value;
    if (v.is_string()) {
      value = ConfigValue(v.string);
    } else if (v.integer) {
      value = ConfigValue(*v.integer);
    } else if (v.is_bool()) {
      value = ConfigValue(v.boolean);
    }
    if (!value) continue;
    if (std::optional<ConfigValue> ok = Acceptable(key, *value, known)) out[key] = std::move(*ok);
  }
  return out;
}

std::optional<std::string> OutgoingBackground(std::string_view seen_json, const ConfigPatch& changed,
                                              const Config& before, const Config& after) {
  const ConfigPatch seen = DecodeSyncedBackground(seen_json);
  ConfigPatch next = seen.empty() ? SyncedFieldsOf(before) : seen;
  bool any = false;
  for (const auto& [key, value] : changed) {
    if (!IsSyncedBackgroundKey(key)) continue;
    auto now = after.find(key);
    if (now == after.end() || IsImage(now->second)) continue;  // the user's own picture stays here
    if (IsBackgroundChoice(key)) {
      auto was = before.find(key);
      const std::string* s = std::get_if<std::string>(&now->second);
      if (was != before.end() && IsImage(was->second) && s && *s == "none") continue;  // the picture was removed
    }
    next[key] = now->second;
    any = true;
  }
  if (!any) return std::nullopt;
  const std::string json = EncodeSyncedBackground(next);
  if (!seen.empty() && json == EncodeSyncedBackground(seen)) return std::nullopt;
  return json;
}

ConfigPatch IncomingBackground(std::string_view seen_json, std::string_view pref_json, const Config& local,
                               const LiveKnown& known) {
  const ConfigPatch fields = DecodeSyncedBackground(pref_json, known);
  const ConfigPatch seen = DecodeSyncedBackground(seen_json);
  return Differences(fields, seen.empty() ? nullptr : &seen, local);
}

ConfigPatch AdoptBackground(std::string_view pref_json, const Config& local, const LiveKnown& known) {
  return Differences(DecodeSyncedBackground(pref_json, known), nullptr, local);
}

}  // namespace veyra::newtab
