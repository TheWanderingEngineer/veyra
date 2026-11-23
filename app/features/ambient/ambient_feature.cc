#include "app/features/ambient/ambient_feature.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <optional>

#include "app/features/ambient/ambient_selftest.h"
#include "app/features/ambient/core/sounds.h"
#include "app/services/prefs/prefs.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_command_line.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"

namespace veyra {

namespace {

constexpr char kNullSinkSwitch[] = "veyra-ambient-null-sink";
constexpr char kSilentDeviceSwitch[] = "veyra-ambient-silent-device";
constexpr char kTestSwitch[] = "veyra-ambient-test";

constexpr char kShowButtonPref[] = "ambient.showButton";
constexpr char kDefaultMixPref[] = "ambient.defaultMix";
constexpr char kStartOnLaunchPref[] = "ambient.startOnLaunch";
constexpr char kDuckModePref[] = "ambient.duckMode";
constexpr char kDuckLevelPref[] = "ambient.duckLevel";
constexpr char kFadeInPref[] = "ambient.fadeInMs";
constexpr char kFadeOutPref[] = "ambient.fadeOutMs";
constexpr char kTimerFadePref[] = "ambient.timerFadeSec";
constexpr char kLastMixPref[] = "ambient.lastMix";
constexpr char kLastSourcePref[] = "ambient.lastSource";

constexpr int kMaxNameArgBytes = 1024;

int64_t MonotonicMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

int64_t WallMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

// A finite number argument (int or double), or nullopt.
std::optional<double> NumberArg(CefRefPtr<CefDictionaryValue> args, const char* key) {
  if (!args->HasKey(key)) return std::nullopt;
  switch (args->GetType(key)) {
    case VTYPE_INT:
      return static_cast<double>(args->GetInt(key));
    case VTYPE_DOUBLE: {
      const double v = args->GetDouble(key);
      if (!std::isfinite(v)) return std::nullopt;
      return v;
    }
    default:
      return std::nullopt;
  }
}

// An integer argument within [lo, hi], or nullopt (wrong type, fraction, range).
std::optional<int> IntArg(CefRefPtr<CefDictionaryValue> args, const char* key, int lo, int hi) {
  const std::optional<double> v = NumberArg(args, key);
  if (!v || std::floor(*v) != *v || *v < lo || *v > hi) return std::nullopt;
  return static_cast<int>(*v);
}

std::optional<std::string> StringArg(CefRefPtr<CefDictionaryValue> args, const char* key,
                                     size_t max_bytes) {
  if (!args->HasKey(key) || args->GetType(key) != VTYPE_STRING) return std::nullopt;
  std::string s = args->GetString(key).ToString();
  if (s.size() > max_bytes) return std::nullopt;
  return s;
}

CefRefPtr<CefDictionaryValue> MixDict(const ambient::Mix& mix) {
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  // Two decimals, as stored (no float noise like 0.4000000059604645).
  auto round2 = [](float v) { return std::round(static_cast<double>(v) * 100.0) / 100.0; };
  d->SetDouble("master", round2(mix.master));
  CefRefPtr<CefListValue> layers = CefListValue::Create();
  for (const ambient::MixLayer& l : mix.layers) {
    CefRefPtr<CefDictionaryValue> layer = CefDictionaryValue::Create();
    layer->SetString("sound", l.sound);
    layer->SetDouble("volume", round2(l.volume));
    layers->SetDictionary(layers->GetSize(), layer);
  }
  d->SetList("layers", layers);
  return d;
}

// {master?: number, layers?: [{sound, volume}]} -> Mix (normalized), or
// nullopt if malformed. |base| supplies what is missing.
std::optional<ambient::Mix> MixArg(CefRefPtr<CefDictionaryValue> d, const ambient::Mix& base) {
  if (!d) return std::nullopt;
  ambient::Mix mix = base;
  if (d->HasKey("master")) {
    const std::optional<double> master = NumberArg(d, "master");
    if (!master || *master < 0 || *master > 1) return std::nullopt;
    mix.master = static_cast<float>(*master);
  }
  if (d->HasKey("layers")) {
    if (d->GetType("layers") != VTYPE_LIST) return std::nullopt;
    CefRefPtr<CefListValue> list = d->GetList("layers");
    if (list->GetSize() > 32) return std::nullopt;
    mix.layers.clear();
    for (size_t i = 0; i < list->GetSize(); ++i) {
      if (list->GetType(i) != VTYPE_DICTIONARY) return std::nullopt;
      CefRefPtr<CefDictionaryValue> l = list->GetDictionary(i);
      const std::optional<std::string> sound = StringArg(l, "sound", 32);
      const std::optional<double> volume = NumberArg(l, "volume");
      if (!sound || !ambient::IsKnownSound(*sound) || !volume || *volume < 0 || *volume > 1) {
        return std::nullopt;
      }
      mix.layers.push_back({*sound, static_cast<float>(*volume)});
    }
  }
  return ambient::NormalizeMix(std::move(mix));
}

const char* PausedByName(int why) {
  switch (why) {
    case 1:
      return "user";
    case 2:
      return "ducking";
    case 3:
      return "timer";
    case 4:
      return "error";
    default:
      return "";
  }
}

void ReplyStoreError(BridgeCallback callback, ambient::StoreError error) {
  switch (error) {
    case ambient::StoreError::kInvalid:
      ReplyError(callback, 400, "expected a name and a mix with at least one sound");
      return;
    case ambient::StoreError::kNotFound:
      ReplyError(callback, 404, "no such mix");
      return;
    case ambient::StoreError::kFull:
      ReplyError(callback, 409, "too many saved mixes (50)");
      return;
    default:
      ReplyError(callback, 500, "could not save");
      return;
  }
}

}  // namespace

AmbientFeature::AmbientFeature() = default;
AmbientFeature::~AmbientFeature() = default;

void AmbientFeature::Start(FeatureHost& host) {
  host_ = &host;
  CefRefPtr<CefCommandLine> cl = CefCommandLine::GetGlobalCommandLine();
  test_mode_ = cl->HasSwitch(kTestSwitch);
  const bool measuring = test_mode_ && cl->GetSwitchValue(kTestSwitch).ToString() == "measure";
  silent_device_ = cl->HasSwitch(kSilentDeviceSwitch) || measuring;
  // Tests never make a sound: the self-test renders to the null sink unless
  // it measures the device path, which then gets silence only.
  null_sink_ = cl->HasSwitch(kNullSinkSwitch) || (test_mode_ && !measuring);

  prefs::Prefs& prefs = host.Prefs();
  prefs.Register(kShowButtonPref, true);
  prefs.Register(kDefaultMixPref, std::string("focus"));
  prefs.Register(kStartOnLaunchPref, false);
  prefs.Register(kDuckModePref, std::string("duck"));
  prefs.Register(kDuckLevelPref, int64_t{20});
  prefs.Register(kFadeInPref, int64_t{2000});
  prefs.Register(kFadeOutPref, int64_t{1500});
  prefs.Register(kTimerFadePref, int64_t{30});
  prefs.Register(kLastMixPref, std::string());
  prefs.Register(kLastSourcePref, std::string());
  // Values another build wrote that are not valid here.
  if (!ambient::ParseDuckMode(prefs.GetString(kDuckModePref))) prefs.Reset(kDuckModePref);
  if (!ambient::IsValidDefaultMix(prefs.GetString(kDefaultMixPref))) prefs.Reset(kDefaultMixPref);

  const ambient::Settings s = ReadSettings();
  ducker_.Configure(s.duck_mode, s.duck_level, false);

  prefs_observer_ = prefs.AddObserver([this](const std::string& key) {
    if (key.rfind("ambient.", 0) != 0 || key == kLastMixPref || key == kLastSourcePref) return;
    const ambient::Settings settings = ReadSettings();
    ApplyDuckAction(ducker_.Configure(settings.duck_mode, settings.duck_level, playing_));
    host_->Broadcast("ambient.settingsChanged", SettingsDict());
    BroadcastState();  // showButton is part of the state.
  });

  const std::string dir = host.DataDir();
  worker_ = std::make_unique<db::DbWorker>(
      dir.empty() ? std::string(":memory:") : dir + "/ambient.db", ambient::Migrations(),
      [](const std::string& error) { LOG(ERROR) << "ambient: " << error; });
  LoadMixes();

  // The mix the button resumes (shown in the popover before anything plays).
  ResolveResumeMix(&current_mix_, &current_source_, &current_name_);

  if (test_mode_) {
    AmbientSelfTest::Begin(this);
  } else if (s.start_on_launch) {
    ambient::Mix mix;
    std::string source, name;
    if (ResolveDefaultMix(s.default_mix, &mix, &source, &name)) {
      Play(mix, std::move(source), std::move(name), /*user=*/false);
    }
  }
}

void AmbientFeature::Shutdown() {
  alive_.reset();
  ++timer_generation_;
  if (player_) player_->StopNow();  // Releases the device at once.
  player_.reset();
  if (worker_) worker_->Shutdown();
  worker_.reset();
  if (host_ && prefs_observer_) host_->Prefs().RemoveObserver(prefs_observer_);
  prefs_observer_ = 0;
  host_ = nullptr;
}

// ---------------------------------------------------------------------------
// Settings.

ambient::Settings AmbientFeature::ReadSettings() const {
  ambient::Settings s;
  if (!host_) return s;
  prefs::Prefs& prefs = host_->Prefs();
  s.show_button = prefs.GetBool(kShowButtonPref);
  s.default_mix = prefs.GetString(kDefaultMixPref);
  s.start_on_launch = prefs.GetBool(kStartOnLaunchPref);
  s.duck_mode = ambient::ParseDuckMode(prefs.GetString(kDuckModePref)).value_or(ambient::DuckMode::kDuck);
  s.duck_level = static_cast<int>(std::clamp<int64_t>(prefs.GetInt(kDuckLevelPref), 0, ambient::kMaxDuckLevel));
  s.fade_in_ms = static_cast<int>(std::clamp<int64_t>(prefs.GetInt(kFadeInPref), 0, ambient::kMaxFadeMs));
  s.fade_out_ms = static_cast<int>(std::clamp<int64_t>(prefs.GetInt(kFadeOutPref), 0, ambient::kMaxFadeMs));
  s.timer_fade_sec = static_cast<int>(std::clamp<int64_t>(
      prefs.GetInt(kTimerFadePref), ambient::kMinTimerFadeSec, ambient::kMaxTimerFadeSec));
  return s;
}

// ---------------------------------------------------------------------------
// Ducking (AMB-008).

void AmbientFeature::OnTabClosed(const TabInfo& info, bool) {
  if (audible_tabs_.erase(info.tab_id)) RecomputeOtherAudio();
}

void AmbientFeature::OnTabAudioChanged(const TabInfo& info) {
  const bool counts = info.audible && !info.muted;
  const bool changed = counts ? audible_tabs_.insert(info.tab_id).second
                              : audible_tabs_.erase(info.tab_id) > 0;
  if (changed) RecomputeOtherAudio();
}

void AmbientFeature::RecomputeOtherAudio() {
  ApplyDuckAction(ducker_.SetOtherAudio(!audible_tabs_.empty(), playing_));
}

void AmbientFeature::ApplyDuckAction(ambient::Ducker::Action action) {
  using Action = ambient::Ducker::Action;
  if (player_) {
    player_->SetDuck(ducker_.gain(), ducker_.gain() < 1 ? ambient::kDuckDownMs : ambient::kDuckUpMs);
  }
  switch (action) {
    case Action::kNone:
      return;
    case Action::kGain:
      VLOG(1) << "ambient: ducking gain " << ducker_.gain();
      BroadcastState();
      return;
    case Action::kPause:
      Pause(PausedBy::kDucking, ReadSettings().fade_out_ms);
      return;
    case Action::kResume:
      if (paused_by_ == PausedBy::kDucking && !current_mix_.empty()) {
        Play(current_mix_, current_source_, current_name_, /*user=*/false);
      }
      return;
  }
}

// ---------------------------------------------------------------------------
// Player control.

void AmbientFeature::EnsurePlayer() {
  if (player_) return;
  const bool null_sink = null_sink_;
  const bool silent = silent_device_;
  player_ = std::make_unique<ambient::Player>([null_sink, silent]() {
    return null_sink ? ambient::CreateNullSink() : ambient::CreateDeviceSink(silent);
  });
  std::weak_ptr<int> alive = alive_;
  player_->SetEndedCallback([this, alive](ambient::Player::EndReason reason) {
    // Audio thread: hand over to the UI thread.
    PostToUi([this, alive, reason] {
      if (alive.lock()) OnPlayerEnded(reason);
    });
  });
}

void AmbientFeature::OnPlayerEnded(ambient::Player::EndReason reason) {
  if (!player_) return;
  player_->Reap();
  if (player_->running()) return;  // Play() started it again meanwhile.
  if (reason == ambient::Player::EndReason::kDeviceError) {
    error_ = player_->error();
    LOG(WARNING) << "ambient: playback stopped: " << error_;
    playing_ = false;
    paused_by_ = PausedBy::kError;
    timer_end_ms_ = 0;
    ++timer_generation_;
  }
  BroadcastState();
}

void AmbientFeature::Play(const ambient::Mix& mix, std::string source, std::string name,
                          bool user, bool persist) {
  if (mix.empty()) return;
  if (user) ducker_.OnUserAction();
  SetCurrentMix(mix, std::move(source), std::move(name), persist);
  EnsurePlayer();
  error_.clear();
  playing_ = true;
  paused_by_ = PausedBy::kNone;
  // A user who presses play while a tab plays sound in pause mode wants to
  // hear it: the duck gain still applies in duck mode.
  player_->SetDuck(ducker_.gain(), 0);
  player_->Play(current_mix_, ReadSettings().fade_in_ms);
  BroadcastState();
}

void AmbientFeature::Pause(PausedBy why, int fade_ms) {
  if (!playing_) return;
  playing_ = false;
  paused_by_ = why;
  if (why == PausedBy::kUser) {
    ducker_.OnUserAction();
    // The sleep timer belongs to this playback.
    timer_end_ms_ = 0;
    ++timer_generation_;
  }
  if (player_) player_->Stop(fade_ms);
  BroadcastState();
}

void AmbientFeature::Toggle() {
  if (playing_) {
    Pause(PausedBy::kUser, ReadSettings().fade_out_ms);
    return;
  }
  ambient::Mix mix;
  std::string source, name;
  ResolveResumeMix(&mix, &source, &name);
  Play(mix, std::move(source), std::move(name), /*user=*/true);
}

void AmbientFeature::SetCurrentMix(const ambient::Mix& mix, std::string source, std::string name,
                                   bool persist) {
  current_mix_ = mix;
  current_source_ = std::move(source);
  current_name_ = std::move(name);
  if (playing_ && player_) player_->SetMix(current_mix_);
  // The last mix is a setting (what the button resumes), not a listening
  // log. Never written for private windows (INC-001).
  if (persist && host_ && !current_mix_.empty()) {
    host_->Prefs().Set(kLastMixPref, ambient::SerializeMix(current_mix_));
    host_->Prefs().Set(kLastSourcePref, current_source_);
  }
}

bool AmbientFeature::ResolveDefaultMix(const std::string& value, ambient::Mix* mix,
                                       std::string* source, std::string* name) const {
  if (const ambient::Preset* p = ambient::FindPreset(value)) {
    *mix = p->mix;
    *source = "preset:" + p->id;
    *name = p->name;
    return true;
  }
  if (value.rfind("mix:", 0) == 0) {
    const int64_t id = std::atoll(value.c_str() + 4);
    for (const ambient::SavedMix& m : mixes_) {
      if (m.id != id) continue;
      *mix = m.mix;
      *source = value;
      *name = m.name;
      return true;
    }
  }
  const ambient::Preset* focus = ambient::FindPreset("focus");
  *mix = focus->mix;
  *source = "preset:focus";
  *name = focus->name;
  return true;
}

void AmbientFeature::ResolveResumeMix(ambient::Mix* mix, std::string* source,
                                      std::string* name) const {
  if (!current_mix_.empty()) {
    *mix = current_mix_;
    *source = current_source_;
    *name = current_name_;
    return;
  }
  if (host_) {
    prefs::Prefs& prefs = host_->Prefs();
    if (std::optional<ambient::Mix> last = ambient::ParseMix(prefs.GetString(kLastMixPref));
        last && !last->empty()) {
      *mix = *last;
      *source = prefs.GetString(kLastSourcePref);
      *name = "";
      // Name it after its preset or saved mix when it is still that one.
      if (source->rfind("preset:", 0) == 0) {
        const ambient::Preset* p = ambient::FindPreset(source->substr(7));
        if (p && p->mix == *last) *name = p->name;
      } else if (source->rfind("mix:", 0) == 0) {
        const int64_t id = std::atoll(source->c_str() + 4);
        for (const ambient::SavedMix& m : mixes_) {
          if (m.id == id && m.mix == *last) *name = m.name;
        }
      }
      if (name->empty()) *source = "custom";
      return;
    }
  }
  ResolveDefaultMix(ReadSettings().default_mix, mix, source, name);
}

// ---------------------------------------------------------------------------
// Sleep timer (AMB-007).

void AmbientFeature::SetTimer(int64_t duration_ms) {
  const int generation = ++timer_generation_;
  if (duration_ms <= 0) {
    timer_end_ms_ = 0;
    timer_minutes_ = 0;
    BroadcastState();
    return;
  }
  const int64_t now = MonotonicMs();
  const ambient::TimerPlan plan =
      ambient::PlanTimer(now, duration_ms, ReadSettings().timer_fade_sec * 1000);
  timer_end_ms_ = plan.end_ms;
  timer_end_wall_ms_ = WallMs() + duration_ms;
  timer_minutes_ = static_cast<int>((duration_ms + 59999) / 60000);
  std::weak_ptr<int> alive = alive_;
  CefPostDelayedTask(TID_UI, base::BindOnce(
                                 [](std::weak_ptr<int> alive, AmbientFeature* self, int gen) {
                                   if (alive.lock()) self->OnTimerFade(gen);
                                 },
                                 alive, this, generation),
                     std::max<int64_t>(0, plan.fade_start_ms - now));
  BroadcastState();
}

void AmbientFeature::OnTimerFade(int generation) {
  if (generation != timer_generation_ || !timer_end_ms_) return;
  const int fade_ms = static_cast<int>(std::max<int64_t>(0, timer_end_ms_ - MonotonicMs()));
  timer_end_ms_ = 0;
  timer_minutes_ = 0;
  ducker_.OnUserAction();
  if (playing_) {
    Pause(PausedBy::kTimer, fade_ms);
  } else {
    BroadcastState();
  }
}

// ---------------------------------------------------------------------------
// Commands (palette, shortcuts).

std::vector<commands::CommandSpec> AmbientFeature::Commands() const {
  return {{.id = "ambient.toggle",
           .title = "Play or pause ambient sounds",
           .category = "Media",
           .keywords = "ambient sound noise rain focus sleep music mixer"}};
}

bool AmbientFeature::RunCommand(std::string_view id, const TabInfo&) {
  if (id != "ambient.toggle") return false;
  Toggle();
  return true;
}

// ---------------------------------------------------------------------------
// Bridge.

bool AmbientFeature::AllowCommandFromPage(std::string_view page_host, std::string_view cmd) const {
  if (page_host != "settings") return false;
  return cmd == "ambient.getSettings" || cmd == "ambient.setSettings" || cmd == "ambient.getLibrary" ||
         cmd == "ambient.renameMix" || cmd == "ambient.deleteMix";
}

void AmbientFeature::HandleCommand(const BridgeRequest& request, BridgeCallback callback) {
  const std::string& cmd = request.cmd;
  CefRefPtr<CefDictionaryValue> args = request.args;
  const bool persist = !request.is_private;

  if (cmd == "ambient.getState") {
    ReplyDictionary(callback, StateDict());
    return;
  }
  if (cmd == "ambient.toggle") {
    Toggle();
    ReplyDictionary(callback, StateDict());
    return;
  }
  if (cmd == "ambient.play") {
    ambient::Mix mix;
    std::string source, name;
    if (args->HasKey("preset")) {
      const std::optional<std::string> id = StringArg(args, "preset", 64);
      const ambient::Preset* p = id ? ambient::FindPreset(*id) : nullptr;
      if (!p) return ReplyError(callback, 400, "unknown preset");
      mix = p->mix;
      source = "preset:" + p->id;
      name = p->name;
    } else if (args->HasKey("mixId")) {
      const std::optional<double> id = NumberArg(args, "mixId");
      const ambient::SavedMix* found = nullptr;
      for (const ambient::SavedMix& m : mixes_) {
        if (id && static_cast<double>(m.id) == *id) found = &m;
      }
      if (!found) return ReplyError(callback, 404, "no such mix");
      mix = found->mix;
      source = "mix:" + std::to_string(found->id);
      name = found->name;
    } else if (args->HasKey("mix")) {
      std::optional<ambient::Mix> m =
          args->GetType("mix") == VTYPE_DICTIONARY ? MixArg(args->GetDictionary("mix"), current_mix_)
                                                   : std::nullopt;
      if (!m) return ReplyError(callback, 400, "mix: {master?, layers?: [{sound, volume}]}");
      mix = *m;
      source = "custom";
    } else {
      ResolveResumeMix(&mix, &source, &name);
    }
    if (mix.empty()) return ReplyError(callback, 400, "the mix has no sounds");
    // A private window plays it but writes nothing.
    Play(mix, std::move(source), std::move(name), /*user=*/true, persist);
    ReplyDictionary(callback, StateDict());
    return;
  }
  if (cmd == "ambient.pause") {
    Pause(PausedBy::kUser, ReadSettings().fade_out_ms);
    ReplyDictionary(callback, StateDict());
    return;
  }
  if (cmd == "ambient.setMix" || cmd == "ambient.setSound" || cmd == "ambient.setMaster") {
    ambient::Mix mix = current_mix_;
    if (cmd == "ambient.setMix") {
      std::optional<ambient::Mix> m = MixArg(args, current_mix_);
      if (!m) return ReplyError(callback, 400, "expected {master?, layers?: [{sound, volume}]}");
      mix = *m;
    } else if (cmd == "ambient.setSound") {
      const std::optional<std::string> sound = StringArg(args, "sound", 32);
      const std::optional<double> volume = NumberArg(args, "volume");
      if (!sound || !ambient::IsKnownSound(*sound) || !volume || *volume < 0 || *volume > 1) {
        return ReplyError(callback, 400, "expected {sound: known id, volume: 0..1}");
      }
      auto it = std::find_if(mix.layers.begin(), mix.layers.end(),
                             [&](const ambient::MixLayer& l) { return l.sound == *sound; });
      if (it != mix.layers.end()) {
        it->volume = static_cast<float>(*volume);
      } else if (*volume > 0) {
        if (mix.layers.size() >= ambient::kMaxLayers) {
          return ReplyError(callback, 409, "at most 8 sounds at once");
        }
        mix.layers.push_back({*sound, static_cast<float>(*volume)});
      }
      mix = ambient::NormalizeMix(std::move(mix));
    } else {
      const std::optional<double> master = NumberArg(args, "volume");
      if (!master || *master < 0 || *master > 1) {
        return ReplyError(callback, 400, "expected {volume: 0..1}");
      }
      mix.master = static_cast<float>(*master);
      mix = ambient::NormalizeMix(std::move(mix));
    }
    // Changing only the volume keeps the mix's name; other changes make it a
    // custom mix.
    std::string source = current_source_, name = current_name_;
    ambient::Mix a = mix, b = current_mix_;
    a.master = b.master = 0;
    if (!(a == b)) {
      source = "custom";
      name.clear();
    }
    const bool start = cmd == "ambient.setSound" && !playing_ && !mix.empty();
    if (mix.empty() && playing_) {
      // The last sound was turned off: pause, keep the empty mix out of prefs.
      current_mix_ = mix;
      current_source_ = "custom";
      current_name_.clear();
      Pause(PausedBy::kUser, ReadSettings().fade_out_ms);
    } else if (start) {
      // Turning a sound on while paused starts playing.
      Play(mix, std::move(source), std::move(name), /*user=*/true, persist);
    } else {
      SetCurrentMix(mix, std::move(source), std::move(name), persist);
      BroadcastState();
    }
    ReplyDictionary(callback, StateDict());
    return;
  }
  if (cmd == "ambient.setTimer") {
    std::optional<int> minutes = IntArg(args, "minutes", 0, ambient::kMaxTimerMinutes);
    int64_t duration_ms = minutes ? int64_t{*minutes} * 60000 : -1;
    if (test_mode_ && args->HasKey("seconds")) {
      const std::optional<int> seconds = IntArg(args, "seconds", 0, 3600);
      duration_ms = seconds ? int64_t{*seconds} * 1000 : -1;
    }
    if (duration_ms < 0) return ReplyError(callback, 400, "expected {minutes: 0..720}");
    SetTimer(duration_ms);
    ReplyDictionary(callback, StateDict());
    return;
  }
  if (cmd == "ambient.getLibrary") {
    ReplyDictionary(callback, LibraryDict());
    return;
  }
  if (cmd == "ambient.getSettings") {
    ReplyDictionary(callback, SettingsDict());
    return;
  }
  // Below: writes to the profile. A private window changes nothing on disk.
  if (cmd == "ambient.setSettings" || cmd == "ambient.saveMix" || cmd == "ambient.renameMix" ||
      cmd == "ambient.deleteMix") {
    if (!persist) return ReplyError(callback, 403, "not available in private windows");
    if (cmd == "ambient.setSettings") return HandleSetSettings(request, callback);
    if (!worker_ || worker_->failed()) return ReplyError(callback, 503, "not available");
    if (cmd == "ambient.saveMix") return HandleSaveMix(request, callback);
    if (cmd == "ambient.renameMix") return HandleRenameMix(request, callback);
    return HandleDeleteMix(request, callback);
  }
  if (cmd == "ambient.testStats" && test_mode_) {
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    const ambient::Player::Stats s = player_ ? player_->stats() : ambient::Player::Stats{};
    d->SetBool("threadAlive", s.thread_alive);
    d->SetBool("deviceOpen", s.device_open);
    d->SetBool("sinkOpen", s.sink_open);
    d->SetDouble("frames", static_cast<double>(s.frames));
    d->SetDouble("peak", s.peak);
    d->SetDouble("fadeGain", s.fade_gain);
    d->SetDouble("duckGain", s.duck_gain);
    ReplyDictionary(callback, d);
    return;
  }
  ReplyError(callback, 404, "unknown command");
}

void AmbientFeature::HandleSetSettings(const BridgeRequest& request, BridgeCallback callback) {
  CefRefPtr<CefDictionaryValue> args = request.args;
  prefs::Prefs& prefs = host_->Prefs();
  // Validate everything first, then write (all or nothing).
  std::optional<bool> show_button, start_on_launch;
  std::optional<std::string> default_mix, duck_mode;
  std::optional<int> duck_level, fade_in, fade_out, timer_fade;
  auto bool_arg = [&](const char* key, std::optional<bool>* out) {
    if (!args->HasKey(key)) return true;
    if (args->GetType(key) != VTYPE_BOOL) return false;
    *out = args->GetBool(key);
    return true;
  };
  auto int_arg = [&](const char* key, int lo, int hi, std::optional<int>* out) {
    if (!args->HasKey(key)) return true;
    *out = IntArg(args, key, lo, hi);
    return out->has_value();
  };
  bool ok = bool_arg("showButton", &show_button) && bool_arg("startOnLaunch", &start_on_launch) &&
            int_arg("duckLevel", 0, ambient::kMaxDuckLevel, &duck_level) &&
            int_arg("fadeInMs", 0, ambient::kMaxFadeMs, &fade_in) &&
            int_arg("fadeOutMs", 0, ambient::kMaxFadeMs, &fade_out) &&
            int_arg("timerFadeSec", ambient::kMinTimerFadeSec, ambient::kMaxTimerFadeSec, &timer_fade);
  if (ok && args->HasKey("defaultMix")) {
    default_mix = StringArg(args, "defaultMix", 32);
    ok = default_mix && ambient::IsValidDefaultMix(*default_mix);
  }
  if (ok && args->HasKey("duckMode")) {
    duck_mode = StringArg(args, "duckMode", 16);
    ok = duck_mode && ambient::ParseDuckMode(*duck_mode).has_value();
  }
  if (!ok) {
    ReplyError(callback, 400,
               "expected {showButton?, defaultMix?, startOnLaunch?, duckMode?: duck|pause|ignore, "
               "duckLevel?: 0..80, fadeInMs?: 0..10000, fadeOutMs?: 0..10000, timerFadeSec?: 5..300}");
    return;
  }
  if (show_button) prefs.Set(kShowButtonPref, *show_button);
  if (start_on_launch) prefs.Set(kStartOnLaunchPref, *start_on_launch);
  if (default_mix) prefs.Set(kDefaultMixPref, *default_mix);
  if (duck_mode) prefs.Set(kDuckModePref, *duck_mode);
  if (duck_level) prefs.Set(kDuckLevelPref, int64_t{*duck_level});
  if (fade_in) prefs.Set(kFadeInPref, int64_t{*fade_in});
  if (fade_out) prefs.Set(kFadeOutPref, int64_t{*fade_out});
  if (timer_fade) prefs.Set(kTimerFadePref, int64_t{*timer_fade});
  ReplyDictionary(callback, SettingsDict());
}

void AmbientFeature::HandleSaveMix(const BridgeRequest& request, BridgeCallback callback) {
  const std::optional<std::string> name = StringArg(request.args, "name", kMaxNameArgBytes);
  if (!name || ambient::CleanMixName(*name).empty() || current_mix_.empty()) {
    ReplyError(callback, 400, "expected {name} and a current mix with at least one sound");
    return;
  }
  std::weak_ptr<int> alive = alive_;
  worker_->Post([this, alive, callback, name = *name, mix = current_mix_](db::Database& db) {
    ambient::SaveResult result = ambient::SaveMix(db, name, mix);
    std::vector<ambient::SavedMix> list = ambient::ListMixes(db);
    PostToUi([this, alive, callback, result = std::move(result), list = std::move(list)] {
      if (result.error != ambient::StoreError::kNone) return ReplyStoreError(callback, result.error);
      if (alive.lock()) {
        mixes_ = list;
        // The current mix is now that saved mix.
        if (result.saved.mix == current_mix_) {
          current_source_ = "mix:" + std::to_string(result.saved.id);
          current_name_ = result.saved.name;
          host_->Prefs().Set(kLastSourcePref, current_source_);
        }
        host_->Broadcast("ambient.mixesChanged", LibraryDict());
        BroadcastState();
      }
      CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
      d->SetDouble("id", static_cast<double>(result.saved.id));
      d->SetString("name", result.saved.name);
      d->SetDictionary("mix", MixDict(result.saved.mix));
      ReplyDictionary(callback, d);
    });
  });
}

void AmbientFeature::HandleRenameMix(const BridgeRequest& request, BridgeCallback callback) {
  const std::optional<double> id = NumberArg(request.args, "id");
  const std::optional<std::string> name = StringArg(request.args, "name", kMaxNameArgBytes);
  if (!id || *id < 1 || std::floor(*id) != *id || !name || ambient::CleanMixName(*name).empty()) {
    ReplyError(callback, 400, "expected {id, name}");
    return;
  }
  std::weak_ptr<int> alive = alive_;
  worker_->Post([this, alive, callback, id = static_cast<int64_t>(*id), name = *name](db::Database& db) {
    ambient::SaveResult result = ambient::RenameMix(db, id, name);
    std::vector<ambient::SavedMix> list = ambient::ListMixes(db);
    PostToUi([this, alive, callback, result = std::move(result), list = std::move(list)] {
      if (result.error != ambient::StoreError::kNone) return ReplyStoreError(callback, result.error);
      if (alive.lock()) {
        mixes_ = list;
        if (current_source_ == "mix:" + std::to_string(result.saved.id)) {
          current_name_ = result.saved.name;
        }
        host_->Broadcast("ambient.mixesChanged", LibraryDict());
        BroadcastState();
      }
      ReplyOk(callback);
    });
  });
}

void AmbientFeature::HandleDeleteMix(const BridgeRequest& request, BridgeCallback callback) {
  const std::optional<double> id = NumberArg(request.args, "id");
  if (!id || *id < 1 || std::floor(*id) != *id) {
    ReplyError(callback, 400, "expected {id}");
    return;
  }
  std::weak_ptr<int> alive = alive_;
  worker_->Post([this, alive, callback, id = static_cast<int64_t>(*id)](db::Database& db) {
    const ambient::StoreError error = ambient::DeleteMix(db, id);
    std::vector<ambient::SavedMix> list = ambient::ListMixes(db);
    PostToUi([this, alive, callback, error, id, list = std::move(list)] {
      if (error != ambient::StoreError::kNone) return ReplyStoreError(callback, error);
      if (alive.lock()) {
        mixes_ = list;
        const std::string source = "mix:" + std::to_string(id);
        if (current_source_ == source) {
          current_source_ = "custom";
          current_name_.clear();
        }
        // A deleted default mix falls back to the built-in default.
        if (host_->Prefs().GetString(kDefaultMixPref) == source) host_->Prefs().Reset(kDefaultMixPref);
        host_->Broadcast("ambient.mixesChanged", LibraryDict());
        BroadcastState();
      }
      ReplyOk(callback);
    });
  });
}

void AmbientFeature::LoadMixes() {
  std::weak_ptr<int> alive = alive_;
  worker_->Post([this, alive](db::Database& db) {
    std::vector<ambient::SavedMix> list = ambient::ListMixes(db);
    PostToUi([this, alive, list = std::move(list)] {
      if (!alive.lock()) return;
      mixes_ = list;
      mixes_loaded_ = true;
      // A "mix:<id>" source restored from prefs gets its name now.
      if (current_source_.rfind("mix:", 0) == 0 && current_name_.empty()) {
        const int64_t id = std::atoll(current_source_.c_str() + 4);
        for (const ambient::SavedMix& m : mixes_) {
          if (m.id == id && m.mix == current_mix_) current_name_ = m.name;
        }
        if (current_name_.empty()) current_source_ = "custom";
      }
      BroadcastState();
    });
  });
}

// ---------------------------------------------------------------------------
// Replies and events.

CefRefPtr<CefDictionaryValue> AmbientFeature::StateDict() const {
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  d->SetBool("playing", playing_);
  d->SetString("pausedBy", PausedByName(static_cast<int>(paused_by_)));
  d->SetDictionary("mix", MixDict(current_mix_));
  d->SetString("source", current_source_);
  d->SetString("name", current_name_);
  d->SetBool("otherAudio", ducker_.other_audio());
  d->SetBool("ducked", playing_ && ducker_.ducked());
  if (timer_end_ms_) {
    CefRefPtr<CefDictionaryValue> timer = CefDictionaryValue::Create();
    timer->SetDouble("endsAt", static_cast<double>(timer_end_wall_ms_));
    timer->SetInt("minutes", timer_minutes_);
    d->SetDictionary("timer", timer);
  } else {
    d->SetNull("timer");
  }
  d->SetString("error", error_);
  d->SetBool("showButton", host_ ? host_->Prefs().GetBool(kShowButtonPref) : true);
  return d;
}

CefRefPtr<CefDictionaryValue> AmbientFeature::SettingsDict() const {
  const ambient::Settings s = ReadSettings();
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  d->SetBool("showButton", s.show_button);
  d->SetString("defaultMix", s.default_mix);
  d->SetBool("startOnLaunch", s.start_on_launch);
  d->SetString("duckMode", ambient::DuckModeName(s.duck_mode));
  d->SetInt("duckLevel", s.duck_level);
  d->SetInt("fadeInMs", s.fade_in_ms);
  d->SetInt("fadeOutMs", s.fade_out_ms);
  d->SetInt("timerFadeSec", s.timer_fade_sec);
  return d;
}

CefRefPtr<CefListValue> AmbientFeature::MixesList() const {
  CefRefPtr<CefListValue> list = CefListValue::Create();
  for (const ambient::SavedMix& m : mixes_) {
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetDouble("id", static_cast<double>(m.id));
    d->SetString("name", m.name);
    d->SetDictionary("mix", MixDict(m.mix));
    list->SetDictionary(list->GetSize(), d);
  }
  return list;
}

CefRefPtr<CefDictionaryValue> AmbientFeature::LibraryDict() const {
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  CefRefPtr<CefListValue> sounds = CefListValue::Create();
  for (const ambient::SoundInfo& s : ambient::Catalog()) {
    CefRefPtr<CefDictionaryValue> sound = CefDictionaryValue::Create();
    sound->SetString("id", s.id);
    sound->SetString("name", s.name);
    sound->SetString("group", s.group);
    sounds->SetDictionary(sounds->GetSize(), sound);
  }
  d->SetList("sounds", sounds);
  CefRefPtr<CefListValue> presets = CefListValue::Create();
  for (const ambient::Preset& p : ambient::Presets()) {
    CefRefPtr<CefDictionaryValue> preset = CefDictionaryValue::Create();
    preset->SetString("id", p.id);
    preset->SetString("name", p.name);
    preset->SetDictionary("mix", MixDict(p.mix));
    presets->SetDictionary(presets->GetSize(), preset);
  }
  d->SetList("presets", presets);
  d->SetList("mixes", MixesList());
  return d;
}

void AmbientFeature::BroadcastState() {
  if (host_) host_->Broadcast("ambient.changed", StateDict());
}

VEYRA_REGISTER_FEATURE(AmbientFeature);

}  // namespace veyra
