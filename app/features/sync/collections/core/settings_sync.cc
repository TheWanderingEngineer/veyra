#include "app/features/sync/collections/core/settings_sync.h"

#include <algorithm>
#include <map>
#include <utility>
#include <vector>

#include "app/features/settings/core/settings_schema.h"
#include "app/features/sync/collections/core/merge.h"
#include "app/features/sync/collections/core/sync_meta_store.h"
#include "app/features/sync/collections/core/sync_util.h"
#include "app/features/wheel/core/wheel_model.h"
#include "app/services/prefs/prefs.h"

namespace veyra::sync {
namespace {

constexpr char kNamespace[] = "settings";
constexpr char kInitialKey[] = "#initial";

bool StartsWith(std::string_view s, std::string_view prefix) { return s.substr(0, prefix.size()) == prefix; }

}  // namespace

bool IsSyncedSettingKey(std::string_view key) {
  static constexpr std::string_view kDeviceLocal[] = {
      "sounds.volume",   "ambient.lastMix", "ambient.lastSource", "ambient.defaultMix",
      "downloads.directory", "window.sidebarWidth", "window.sidebarCollapsed", "window.lastPlacement",
      "palette.recentCommands", "sounds.defaultOffApplied",  // a one-time local switch-off (sounds_feature.cc)
  };
  for (std::string_view k : kDeviceLocal) {
    if (key == k) return false;
  }
  if (StartsWith(key, "sounds.level.")) return false;  // per-event volumes
  static constexpr std::string_view kPrefixes[] = {"appearance.", "search.", "shields.", "privacy.",
                                                   "memory.",     "sounds.", "ambient."};
  for (std::string_view p : kPrefixes) {
    if (StartsWith(key, p)) return true;
  }
  if (wheel::IsSyncedWheelKey(key)) return true;  // UI-060 Quick Wheel (unless wheel.sync is off: the adapter)
  return key == "bookmarks.showBar" || key == "downloads.askWhere" || key == "window.sidebarExpandOnHover" ||
         key == "tabs.linkClick" ||  // TAB-015
         key == "shortcuts.win" || key == "shortcuts.mac" ||  // KEY-002: custom shortcuts, one key per platform
         key == "tabs.linkPreview" ||  // WS-001
         key == "newtab.background" ||   // NTP-003: the new tab background (newtab/core/background_sync.h)
         key == "newtab.liveFavorites";  // NTP-010: favorite live backgrounds (newtab/core/live_favorites.h)
}

namespace {

struct Shadow {
  pb::PlainRecord record;
  std::string local_json;
  bool pending = false;  // Not applied locally yet (key unregistered or value refused).
};

std::string EncodeShadow(const Shadow& s) {
  return HexEncode(pb::EncodeToString(s.record)) + ":" + (s.pending ? "p" : "a") + HexEncode(s.local_json);
}

bool DecodeShadow(const std::string& text, Shadow* out) {
  const size_t colon = text.find(':');
  if (colon == std::string::npos || colon + 1 >= text.size()) return false;
  std::string bytes;
  if (!HexDecode(text.substr(0, colon), &bytes) || !pb::Decode(bytes, &out->record) || !out->record.setting) {
    return false;
  }
  out->pending = text[colon + 1] == 'p';
  return HexDecode(text.substr(colon + 2), &out->local_json);
}

class SettingsAdapter final : public CollectionAdapter {
 public:
  SettingsAdapter(prefs::Prefs* prefs, std::shared_ptr<SyncMetaStore> meta, AdapterEnv env)
      : prefs_(prefs), meta_(std::move(meta)), env_(std::move(env)) {}
  ~SettingsAdapter() override {
    *alive_ = false;
    Stop();
  }

  std::string type() const override { return "settings"; }

  void Start(SyncClock* clock, std::function<void(OutgoingRecord)> sink) override {
    clock_ = clock;
    sink_ = std::move(sink);
    started_ = true;
    if (prefs_ && observer_id_ == 0) {
      auto alive = alive_;
      observer_id_ = prefs_->AddObserver([this, alive](const std::string& key) {
        // UI-060: turning "Sync Quick Wheel settings" back on uploads this device's wheel settings.
        if (!*alive || applying_ || (!IsSyncedSettingKey(key) && key != wheel::kPrefSync)) return;
        ScheduleFlush();
      });
    }
    WhenLoaded([this] { Flush(true); });
  }

  void Stop() override {
    started_ = false;
    sink_ = nullptr;
    if (prefs_ && observer_id_) prefs_->RemoveObserver(observer_id_);
    observer_id_ = 0;
  }

  void ApplyRemote(std::vector<IncomingRecord> records,
                   std::function<void(std::vector<OutgoingRecord>)> done) override {
    auto decoded = std::make_shared<std::vector<pb::PlainRecord>>(DecodeIncoming(records, clock_));
    WhenLoaded([this, decoded, done = std::move(done)] {
      std::map<std::string, pb::PlainRecord> upload;
      for (pb::PlainRecord& r : Flush(false)) upload[r.setting->key] = std::move(r);
      for (const pb::PlainRecord& in : *decoded) {
        if (!in.setting || in.deleted || !IsSyncedSettingKey(in.setting->key)) continue;
        const std::string key = in.setting->key;
        if (!Allowed(key)) {
          // UI-060: a Quick Wheel key while this device's wheel sync is off. Kept, not applied (pending): when the
          // switch is turned on again, Flush applies it, so the account's newer values win over this device's
          // older ones; keys nobody else changed meanwhile upload this device's value.
          Shadow& held = shadow_[key];
          held.record = held.record.setting ? MergeWholeRecord(held.record, in) : in;
          held.record.schema = std::max<uint32_t>(held.record.schema, kRecordSchema);
          held.pending = true;
          Save(key, held);
          upload.erase(key);
          continue;
        }
        pb::PlainRecord remote = in;
        remote.schema = std::max<uint32_t>(remote.schema, kRecordSchema);
        auto it = shadow_.find(key);
        const pb::PlainRecord merged = it == shadow_.end() ? remote : MergeWholeRecord(it->second.record, remote);
        Shadow& s = shadow_[key];
        s.record = merged;
        TryApply(key, &s);
        Save(key, s);
        if (pb::EncodeToString(merged) != pb::EncodeToString(remote)) {
          upload[key] = merged;
        } else {
          upload.erase(key);
        }
      }
      std::vector<OutgoingRecord> out;
      for (auto& [key, r] : upload) out.push_back(MakeOutgoing(key, r));
      done(std::move(out));
    });
  }

  OutgoingRecord MergeConflict(const OutgoingRecord& local, const IncomingRecord& server) override {
    pb::PlainRecord l, s;
    if (!pb::Decode(local.plain_record, &l) || !pb::Decode(server.plain_record, &s)) return local;
    return MakeOutgoing(local.natural_id, MergeWholeRecord(l, s));
  }

  void CollectAll(std::function<void(std::vector<OutgoingRecord>)> done) override {
    WhenLoaded([this, done = std::move(done)] {
      if (!initial_) {
        initial_ = true;
        meta_->Put(kNamespace, kInitialKey, "1");
      }
      Flush(false);
      std::vector<OutgoingRecord> out;
      for (const auto& [key, s] : shadow_) out.push_back(MakeOutgoing(key, s.record));
      done(std::move(out));
    });
  }

 private:
  // IsSyncedSettingKey, minus the Quick Wheel's keys while this device's wheel.sync switch is off (UI-060).
  bool Allowed(const std::string& key) const {
    if (!IsSyncedSettingKey(key)) return false;
    if (prefs_ && wheel::IsSyncedWheelKey(key)) {
      const prefs::Value* on = prefs_->Find(wheel::kPrefSync);
      if (on && std::holds_alternative<bool>(*on) && !std::get<bool>(*on)) return false;
    }
    return true;
  }

  void WhenLoaded(std::function<void()> task) {
    if (loaded_) {
      task();
      return;
    }
    waiting_.push_back(std::move(task));
    if (loading_) return;
    loading_ = true;
    auto alive = alive_;
    meta_->Load(kNamespace, [this, alive](std::map<std::string, std::string> values) {
      if (!*alive) return;
      for (const auto& [key, text] : values) {
        if (key == kInitialKey) {
          initial_ = text == "1";
          continue;
        }
        Shadow s;
        if (DecodeShadow(text, &s)) shadow_[key] = std::move(s);
      }
      loaded_ = true;
      loading_ = false;
      std::vector<std::function<void()>> tasks = std::move(waiting_);
      waiting_.clear();
      for (auto& t : tasks) t();
    });
  }

  void ScheduleFlush() {
    if (flush_scheduled_) return;
    flush_scheduled_ = true;
    auto alive = alive_;
    env_.post_ui([this, alive] {
      if (!*alive) return;
      flush_scheduled_ = false;
      WhenLoaded([this] { Flush(true); });
    });
  }

  // Applies the record's value to the local pref if possible.
  void TryApply(const std::string& key, Shadow* s) {
    s->pending = true;
    if (!prefs_ || !prefs_->IsRegistered(key)) return;
    const prefs::Value* current = prefs_->Find(key);
    if (!current) return;
    std::optional<prefs::Value> value = ValueFromJson(s->record.setting->value_json, *current);
    if (value && settings::FindKeySpec(key)) {
      settings::Validation v = settings::ValidateSetting(key, *value);
      value = v.ok ? std::optional<prefs::Value>(v.value) : std::nullopt;
    }
    if (value && *value != *current) {
      applying_ = true;
      prefs_->Set(key, *value);
      applying_ = false;
    }
    if (const prefs::Value* now = prefs_->Find(key)) s->local_json = ValueToJson(*now);
    s->pending = false;  // Applied, or refused: either way the local value is what we saw.
  }

  void Save(const std::string& key, const Shadow& s) { meta_->Put(kNamespace, key, EncodeShadow(s)); }

  // Local changes since the last look. |emit|: hand them to the engine (else returned only).
  std::vector<pb::PlainRecord> Flush(bool emit) {
    std::vector<pb::PlainRecord> out;
    if (!prefs_) return out;
    const SyncStamp st = MakeStamp(clock_, env_);
    for (const auto& [key, value] : prefs_->All()) {
      if (!Allowed(key)) continue;
      const std::string json = ValueToJson(value);
      auto it = shadow_.find(key);
      if (it != shadow_.end() && it->second.pending) {
        TryApply(key, &it->second);  // Registered since the value arrived.
        Save(key, it->second);
        continue;
      }
      if (it == shadow_.end()) {
        if (!initial_) continue;
        const prefs::Value* def = prefs_->Default(key);
        if (def && *def == value) continue;  // Never synced and at its default: nothing to say.
      } else if (it->second.local_json == json) {
        continue;
      }
      pb::PlainRecord r;
      r.schema = kRecordSchema;
      r.hlc = st.hlc;
      r.device_id = st.device_id;
      pb::Setting& setting = r.setting.emplace();
      setting.key = key;
      setting.value_json = json;
      if (it != shadow_.end()) setting.unknown = it->second.record.setting->unknown;
      Shadow& s = shadow_[key];
      s.record = r;
      s.local_json = json;
      s.pending = false;
      Save(key, s);
      out.push_back(std::move(r));
    }
    if (emit && started_ && sink_) {
      for (const pb::PlainRecord& r : out) sink_(MakeOutgoing(r.setting->key, r));
    }
    return out;
  }

  prefs::Prefs* prefs_;
  std::shared_ptr<SyncMetaStore> meta_;
  AdapterEnv env_;
  SyncClock* clock_ = nullptr;
  std::function<void(OutgoingRecord)> sink_;
  bool started_ = false;
  int observer_id_ = 0;
  bool applying_ = false;
  bool flush_scheduled_ = false;
  bool loaded_ = false;
  bool loading_ = false;
  bool initial_ = false;
  std::vector<std::function<void()>> waiting_;
  std::map<std::string, Shadow> shadow_;
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

}  // namespace

std::unique_ptr<CollectionAdapter> CreateSettingsAdapter(prefs::Prefs* prefs, std::shared_ptr<SyncMetaStore> meta,
                                                         AdapterEnv env) {
  return std::make_unique<SettingsAdapter>(prefs, std::move(meta), std::move(env));
}

}  // namespace veyra::sync
