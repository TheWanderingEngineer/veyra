#include "app/features/sounds/sounds_feature.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <optional>

#include "app/services/prefs/prefs.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_command_line.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"
#include "veyra_build_config.h"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#pragma comment(lib, "shell32.lib")
#endif

namespace veyra {

namespace {

using sounds::Event;
using sounds::Pack;

#if VEYRA_TEST_HOOKS  // Test builds only (audit F7).
constexpr char kNullSinkSwitch[] = "veyra-sounds-null-sink";
constexpr char kAmbientNullSinkSwitch[] = "veyra-ambient-null-sink";
constexpr char kSilentDeviceSwitch[] = "veyra-sounds-silent-device";
#endif

constexpr int kWarmDelayMs = 3000;      // After startup, open the output early.
constexpr int kBusyCacheMs = 2000;

int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

std::optional<double> NumberArg(CefRefPtr<CefDictionaryValue> d, const char* key) {
  if (!d->HasKey(key)) return std::nullopt;
  if (d->GetType(key) == VTYPE_INT) return static_cast<double>(d->GetInt(key));
  if (d->GetType(key) == VTYPE_DOUBLE && std::isfinite(d->GetDouble(key))) return d->GetDouble(key);
  return std::nullopt;
}

// An integer in [lo, hi], or nullopt (wrong type, fraction, range).
std::optional<int> IntArg(CefRefPtr<CefDictionaryValue> d, const char* key, int lo, int hi) {
  const std::optional<double> v = NumberArg(d, key);
  if (!v || std::floor(*v) != *v || *v < lo || *v > hi) return std::nullopt;
  return static_cast<int>(*v);
}

std::optional<std::string> StringArg(CefRefPtr<CefDictionaryValue> d, const char* key, size_t max_bytes) {
  if (!d->HasKey(key) || d->GetType(key) != VTYPE_STRING) return std::nullopt;
  std::string s = d->GetString(key).ToString();
  if (s.size() > max_bytes) return std::nullopt;
  return s;
}

const char* DropName(int i) {
  static constexpr const char* kNames[] = {"none", "disabled", "eventOff", "silent", "private", "busy", "rate", "player"};
  return kNames[i >= 0 && i < 8 ? i : 0];
}

}  // namespace

SoundsFeature::SoundsFeature() = default;
SoundsFeature::~SoundsFeature() = default;

// ---------------------------------------------------------------------------
// Lifetime and settings.

void SoundsFeature::Start(FeatureHost& host) {
  host_ = &host;
#if VEYRA_TEST_HOOKS
  CefRefPtr<CefCommandLine> cl = CefCommandLine::GetGlobalCommandLine();
  null_sink_ = cl && (cl->HasSwitch(kNullSinkSwitch) || cl->HasSwitch(kAmbientNullSinkSwitch));
  silent_device_ = cl && cl->HasSwitch(kSilentDeviceSwitch);
#endif

  prefs::Prefs& prefs = host.Prefs();
  const sounds::Settings d = sounds::DefaultSettings();
  prefs.Register(sounds::kEnabledPref, d.enabled);
  prefs.Register(sounds::kPackPref, std::string(sounds::PackId(d.pack)));
  prefs.Register(sounds::kVolumePref, int64_t{d.volume});
  prefs.Register(sounds::kPrivatePref, d.in_private);
  prefs.Register(sounds::kQuietWhenBusyPref, d.quiet_when_busy);
  for (int i = 0; i < sounds::kEventCount; ++i) {
    const sounds::EventInfo& info = sounds::Info(static_cast<Event>(i));
    if (!info.listed) continue;
    prefs.Register(sounds::EventOnPref(info.event), info.default_on);
    prefs.Register(sounds::EventVolumePref(info.event), int64_t{info.default_volume});
  }
  // Values another build wrote that are not valid here.
  if (!sounds::ParsePack(prefs.GetString(sounds::kPackPref))) prefs.Reset(sounds::kPackPref);
  // 0.3.7: the owner wants sound effects off by default everywhere. New profiles already start off; profiles that
  // had them on are switched off once (a later "on" by the person stays on).
  constexpr char kDefaultOffApplied[] = "sounds.defaultOffApplied";
  prefs.Register(kDefaultOffApplied, false);
  if (!prefs.GetBool(kDefaultOffApplied)) {
    if (prefs.GetBool(sounds::kEnabledPref)) prefs.Set(sounds::kEnabledPref, false);
    prefs.Set(kDefaultOffApplied, true);
  }

  settings_ = ReadSettings();
  prefs_observer_ = prefs.AddObserver([this](const std::string& key) {
    if (key.rfind(sounds::kPrefPrefix, 0) != 0) return;
    const bool was_enabled = settings_.enabled;
    settings_ = ReadSettings();
    if (was_enabled != settings_.enabled) ApplyEnabled();
    ScheduleBroadcast();
  });

  if (settings_.enabled) {
    // Open the output a little after startup, so the first sound is on time
    // and startup itself is not slowed down.
    std::weak_ptr<int> alive = alive_;
    CefPostDelayedTask(TID_UI, base::BindOnce([](SoundsFeature* self, std::weak_ptr<int> alive) {
                         if (alive.lock() && self->settings_.enabled) {
                           self->EnsurePlayer();
                           self->player_->Warm();
                         }
                       }, this, alive),
                       kWarmDelayMs);
  }
}

void SoundsFeature::Shutdown() {
  alive_.reset();
  if (player_) player_->Close();  // Releases the device at once.
  player_.reset();
  if (host_ && prefs_observer_) host_->Prefs().RemoveObserver(prefs_observer_);
  prefs_observer_ = 0;
  host_ = nullptr;
}

sounds::Settings SoundsFeature::ReadSettings() const {
  sounds::Settings s = sounds::DefaultSettings();
  if (!host_) return s;
  prefs::Prefs& prefs = host_->Prefs();
  auto volume = [](int64_t v) { return static_cast<int>(std::clamp<int64_t>(v, 0, sounds::kMaxVolume)); };
  s.enabled = prefs.GetBool(sounds::kEnabledPref);
  s.pack = sounds::ParsePack(prefs.GetString(sounds::kPackPref)).value_or(sounds::kDefaultPack);
  s.volume = volume(prefs.GetInt(sounds::kVolumePref));
  s.in_private = prefs.GetBool(sounds::kPrivatePref);
  s.quiet_when_busy = prefs.GetBool(sounds::kQuietWhenBusyPref);
  for (int i = 0; i < sounds::kEventCount; ++i) {
    const sounds::EventInfo& info = sounds::Info(static_cast<Event>(i));
    if (!info.listed) continue;
    s.events[i] = {prefs.GetBool(sounds::EventOnPref(info.event)),
                   volume(prefs.GetInt(sounds::EventVolumePref(info.event)))};
  }
  return s;
}

void SoundsFeature::EnsurePlayer() {
  if (player_) return;
  const bool null_sink = null_sink_;
  const bool silent = silent_device_;
  player_ = std::make_unique<sounds::Player>([null_sink, silent]() -> std::unique_ptr<sounds::Output> {
    if (null_sink) return sounds::CreateNullOutput();
    return sounds::CreateDeviceOutput(silent);
  });
}

void SoundsFeature::ApplyEnabled() {
  if (settings_.enabled) {
    EnsurePlayer();
    player_->Warm();
  } else if (player_) {
    player_->Close();  // Nothing left open while sound effects are off.
  }
}

void SoundsFeature::ScheduleBroadcast() {
  // setSettings and reset change several keys: one event for all of them.
  if (broadcast_pending_) return;
  broadcast_pending_ = true;
  std::weak_ptr<int> alive = alive_;
  PostToUi([this, alive] {
    if (!alive.lock()) return;
    broadcast_pending_ = false;
    if (host_) host_->Broadcast("sounds.changed", SettingsDict());
  });
}

// ---------------------------------------------------------------------------
// Cues.

bool SoundsFeature::SystemBusy() {
  if (busy_override_ >= 0) return busy_override_ == 1;
  const int64_t now = NowMs();
  if (now - busy_checked_ms_ < kBusyCacheMs) return busy_;
  busy_checked_ms_ = now;
  busy_ = false;
#if defined(_WIN32)
  // Presentation mode, a full-screen game or app, quiet hours (Windows'
  // notification state). Veyra's own full screen (a video, F11) is not
  // another app being busy: its windows are the foreground.
  QUERY_USER_NOTIFICATION_STATE state = QUNS_ACCEPTS_NOTIFICATIONS;
  if (SUCCEEDED(SHQueryUserNotificationState(&state))) {
    switch (state) {
      case QUNS_PRESENTATION_MODE:
      case QUNS_QUIET_TIME:
      case QUNS_NOT_PRESENT:
        busy_ = true;
        break;
      case QUNS_BUSY:
      case QUNS_RUNNING_D3D_FULL_SCREEN:
      case QUNS_APP: {
        DWORD pid = 0;
        if (HWND fg = GetForegroundWindow()) GetWindowThreadProcessId(fg, &pid);
        busy_ = pid != GetCurrentProcessId();
        break;
      }
      default:
        break;
    }
  }
#endif
  return busy_;
}

SoundsFeature::Drop SoundsFeature::Cue(Event e, bool is_private) {
  Drop drop = Drop::kNone;
  // The cheap checks first: with sound effects off nothing else runs.
  switch (sounds::Decide(settings_, e, is_private, /*system_busy=*/false)) {
    case sounds::Verdict::kPlay:
      if (settings_.quiet_when_busy && SystemBusy()) drop = Drop::kBusy;
      break;
    case sounds::Verdict::kDisabled:
      drop = Drop::kDisabled;
      break;
    case sounds::Verdict::kEventOff:
      drop = Drop::kEventOff;
      break;
    case sounds::Verdict::kSilent:
      drop = Drop::kSilent;
      break;
    case sounds::Verdict::kPrivate:
      drop = Drop::kPrivate;
      break;
    case sounds::Verdict::kBusy:
      drop = Drop::kBusy;
      break;
  }
  if (drop == Drop::kNone) {
    const sounds::Gate::Result admit = gate_.Admit(e, NowMs());
    if (!admit.play) {
      drop = Drop::kRate;
    } else {
      EnsurePlayer();
      if (!player_->Play(e, settings_.pack, sounds::EventGain(settings_, e) * admit.gain)) drop = Drop::kPlayer;
    }
  }
  if (drop == Drop::kNone) {
    ++played_[static_cast<int>(e)];
    last_event_ = sounds::EventId(e);
  } else {
    ++dropped_[static_cast<int>(drop)];
  }
  return drop;
}

SoundsFeature::Drop SoundsFeature::Preview(Event e, Pack pack) {
  if (sounds::Decide(settings_, e, false, false, /*preview=*/true) != sounds::Verdict::kPlay) {
    ++dropped_[static_cast<int>(Drop::kSilent)];
    return Drop::kSilent;
  }
  const float gain = sounds::EventGain(settings_, e);
  if (!(gain > 0)) {
    ++dropped_[static_cast<int>(Drop::kEventOff)];
    return Drop::kEventOff;
  }
  if (!gate_.AdmitPreview(e, NowMs()).play) {
    ++dropped_[static_cast<int>(Drop::kRate)];
    return Drop::kRate;
  }
  EnsurePlayer();
  if (!player_->Play(e, pack, gain)) {
    ++dropped_[static_cast<int>(Drop::kPlayer)];
    return Drop::kPlayer;
  }
  ++previews_;
  last_event_ = sounds::EventId(e);
  return Drop::kNone;
}

void SoundsFeature::OnTabCreated(const TabInfo& info) {
  if (std::optional<Event> e = tabs_.Created(info.window_id, info.tab_id, info.pinned, NowMs())) {
    Cue(*e, info.is_private);
  }
}

void SoundsFeature::OnTabClosed(const TabInfo& info, bool window_closing) {
  if (std::optional<Event> e = tabs_.Closed(info.window_id, info.tab_id, window_closing, NowMs())) {
    Cue(*e, info.is_private);
  }
}

void SoundsFeature::OnTabClosing(const TabInfo& info) {
  if (std::optional<Event> e = tabs_.Closing(info.window_id, info.tab_id, NowMs())) Cue(*e, info.is_private);
}

void SoundsFeature::OnTabActivated(const TabInfo& info) {
  if (std::optional<Event> e = tabs_.Activated(info.window_id, NowMs())) Cue(*e, info.is_private);
}

void SoundsFeature::OnTabStripChanged(int window_id, const std::vector<TabInfo>& tabs,
                                      const std::vector<TabGroupInfo>&) {
  std::vector<std::pair<int, bool>> pinned;
  pinned.reserve(tabs.size());
  bool is_private = false;
  for (const TabInfo& t : tabs) {
    pinned.emplace_back(t.tab_id, t.pinned);
    is_private = is_private || t.is_private;
  }
  for (Event e : tabs_.StripChanged(window_id, pinned, NowMs())) Cue(e, is_private);
}

void SoundsFeature::OnWindowClosed(int window_id, bool) { tabs_.WindowClosed(window_id); }

void SoundsFeature::OnCue(std::string_view cue, bool is_private) {
  const std::optional<Event> e = sounds::ParseEvent(cue);
  if (e) Cue(*e, is_private);
}

// ---------------------------------------------------------------------------
// Commands (palette).

std::vector<commands::CommandSpec> SoundsFeature::Commands() const {
  return {{.id = "sounds.toggle",
           .title = "Turn sound effects on or off",
           .category = "Media",
           .keywords = "sound effects ui sounds clicks audio feedback chime beep mute quiet"}};
}

bool SoundsFeature::RunCommand(std::string_view id, const TabInfo&) {
  if (id != "sounds.toggle" || !host_) return false;
  const bool on = !settings_.enabled;
  host_->Prefs().Set(sounds::kEnabledPref, on);  // The observer applies it.
  // A small confirmation that they are on (the palette has closed).
  if (on) Preview(Event::kMenuOpen, settings_.pack);
  return true;
}

// ---------------------------------------------------------------------------
// Bridge.

bool SoundsFeature::test_hooks() const {
#if VEYRA_TEST_HOOKS
  return null_sink_ || silent_device_;
#else
  return false;
#endif
}

bool SoundsFeature::AllowCommandFromPage(std::string_view page_host, std::string_view cmd) const {
  if (page_host != "settings") return false;
  if (cmd == "sounds.getSettings" || cmd == "sounds.setSettings" || cmd == "sounds.reset" ||
      cmd == "sounds.preview") {
    return true;
  }
  return test_hooks() && cmd.rfind("sounds.test", 0) == 0;
}

CefRefPtr<CefDictionaryValue> SoundsFeature::SettingsDict() const {
  const sounds::Settings& s = settings_;
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  d->SetBool("enabled", s.enabled);
  d->SetString("pack", sounds::PackId(s.pack));
  d->SetInt("volume", s.volume);
  d->SetBool("private", s.in_private);
  d->SetBool("quietWhenBusy", s.quiet_when_busy);
  CefRefPtr<CefListValue> events = CefListValue::Create();
  CefRefPtr<CefListValue> ui = CefListValue::Create();
  const std::array<bool, sounds::kEventCount> ui_events = sounds::UiEvents(s);
  for (int i = 0; i < sounds::kEventCount; ++i) {
    const sounds::EventInfo& info = sounds::Info(static_cast<Event>(i));
    if (ui_events[i]) ui->SetString(ui->GetSize(), info.id);
    if (!info.listed) continue;
    CefRefPtr<CefDictionaryValue> e = CefDictionaryValue::Create();
    e->SetString("id", info.id);
    e->SetString("name", info.name);
    e->SetString("hint", info.hint);
    e->SetBool("on", s.events[i].on);
    e->SetInt("volume", s.events[i].volume);
    e->SetInt("defaultVolume", info.default_volume);
    events->SetDictionary(events->GetSize(), e);
  }
  d->SetList("events", events);
  d->SetList("ui", ui);
  CefRefPtr<CefListValue> packs = CefListValue::Create();
  for (int i = 0; i < sounds::kPackCount; ++i) {
    const sounds::PackInfo& info =
        sounds::Info(sounds::ListedPack(i));  // Veyra, the default, first.
    CefRefPtr<CefDictionaryValue> p = CefDictionaryValue::Create();
    p->SetString("id", info.id);
    p->SetString("name", info.name);
    p->SetString("description", info.description);
    packs->SetDictionary(packs->GetSize(), p);
  }
  d->SetList("packs", packs);
#if defined(_WIN32) || defined(__APPLE__)
  d->SetBool("available", true);
#else
  d->SetBool("available", null_sink_);
#endif
  d->SetString("error", player_ ? player_->error() : std::string());
  return d;
}

void SoundsFeature::HandleCommand(const BridgeRequest& request, BridgeCallback callback) {
  const std::string& cmd = request.cmd;
  CefRefPtr<CefDictionaryValue> args = request.args;
  auto played = [&](Drop drop) {
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetBool("played", drop == Drop::kNone);
    if (drop != Drop::kNone) d->SetString("reason", DropName(static_cast<int>(drop)));
    ReplyDictionary(callback, d);
  };

  if (cmd == "sounds.getSettings" || cmd == "sounds.getState") {
    ReplyDictionary(callback, SettingsDict());
    return;
  }
  if (cmd == "sounds.setSettings" || cmd == "sounds.reset") {
    // Settings belong to the profile; a private window changes nothing.
    if (request.is_private) return ReplyError(callback, 403, "not available in private windows");
    if (cmd == "sounds.setSettings") return HandleSetSettings(request, callback);
    prefs::Prefs& prefs = host_->Prefs();
    // Everything but the main switch.
    prefs.Reset(sounds::kPackPref);
    prefs.Reset(sounds::kVolumePref);
    prefs.Reset(sounds::kPrivatePref);
    prefs.Reset(sounds::kQuietWhenBusyPref);
    for (int i = 0; i < sounds::kEventCount; ++i) {
      const Event e = static_cast<Event>(i);
      if (!sounds::Info(e).listed) continue;
      prefs.Reset(sounds::EventOnPref(e));
      prefs.Reset(sounds::EventVolumePref(e));
    }
    ReplyDictionary(callback, SettingsDict());
    return;
  }
  if (cmd == "sounds.preview") {
    const std::optional<std::string> id = StringArg(args, "event", 32);
    const std::optional<Event> e = id ? sounds::ParseEvent(*id) : std::nullopt;
    std::optional<Pack> pack = settings_.pack;
    if (args->HasKey("pack")) {
      const std::optional<std::string> p = StringArg(args, "pack", 16);
      pack = p ? sounds::ParsePack(*p) : std::nullopt;
    }
    if (!e || !pack) return ReplyError(callback, 400, "expected {event, pack?}");
    played(Preview(*e, *pack));
    return;
  }
  if (cmd == "sounds.play") {
    // The sidebar's own moments only; the rest is native.
    const std::optional<std::string> id = StringArg(args, "event", 32);
    const std::optional<Event> e = id ? sounds::ParseEvent(*id) : std::nullopt;
    if (!e || !sounds::Info(*e).from_ui) {
      return ReplyError(callback, 400,
                        "expected {event: click | menuOpen | menuClose | error | drop | toggle}");
    }
    played(Cue(*e, request.is_private));
    return;
  }
  if (test_hooks()) {
    if (cmd == "sounds.testCue") {
      // Exactly what another feature's FeatureHost::Cue does.
      const std::optional<std::string> id = StringArg(args, "cue", 32);
      const std::optional<Event> e = id ? sounds::ParseEvent(*id) : std::nullopt;
      if (!e) return ReplyError(callback, 400, "expected {cue, private?}");
      const bool is_private = args->HasKey("private") && args->GetType("private") == VTYPE_BOOL &&
                              args->GetBool("private");
      played(Cue(*e, is_private));
      return;
    }
    if (cmd == "sounds.testConfig") {
      if (const std::optional<int> ms = IntArg(args, "idleCloseMs", 50, 3600000)) {
        EnsurePlayer();
        player_->SetIdleCloseMs(*ms);
      }
      if (const std::optional<std::string> busy = StringArg(args, "busy", 8)) {
        busy_override_ = *busy == "busy" ? 1 : *busy == "free" ? 0 : -1;
      }
      ReplyOk(callback);
      return;
    }
    if (cmd == "sounds.testStats") {
      CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
      const sounds::Player::Stats s = player_ ? player_->stats() : sounds::Player::Stats{};
      d->SetBool("playerMade", player_ != nullptr);
      d->SetBool("threadAlive", s.thread_alive);
      d->SetBool("outputOpen", s.output_open);
      d->SetBool("device", s.device);
      d->SetBool("running", s.running);
      d->SetInt("sampleRate", s.sample_rate);
      d->SetInt("periodFrames", s.period_frames);
      d->SetDouble("triggers", static_cast<double>(s.triggers));
      d->SetDouble("frames", static_cast<double>(s.frames));
      d->SetDouble("starts", static_cast<double>(s.starts));
      d->SetDouble("opens", static_cast<double>(s.opens));
      d->SetDouble("openFailures", static_cast<double>(s.open_failures));
      d->SetDouble("peak", s.peak);
      d->SetDouble("nonFinite", static_cast<double>(s.non_finite));
      d->SetInt("maxVoices", s.max_voices);
      d->SetDouble("stolen", static_cast<double>(s.stolen));
      d->SetDouble("choked", static_cast<double>(s.choked));
      d->SetDouble("lastLatencyMs", s.last_latency_ms);
      d->SetDouble("maxLatencyMs", s.max_latency_ms);
      d->SetDouble("cpuSeconds", s.cpu_seconds);
      d->SetDouble("previews", static_cast<double>(previews_));
      d->SetString("lastEvent", last_event_);
      d->SetString("error", player_ ? player_->error() : std::string());
      CefRefPtr<CefDictionaryValue> by_event = CefDictionaryValue::Create();
      for (int i = 0; i < sounds::kEventCount; ++i) {
        by_event->SetDouble(sounds::EventId(static_cast<Event>(i)), static_cast<double>(played_[i]));
      }
      d->SetDictionary("played", by_event);
      CefRefPtr<CefDictionaryValue> drops = CefDictionaryValue::Create();
      for (int i = 1; i < 8; ++i) drops->SetDouble(DropName(i), static_cast<double>(dropped_[i]));
      d->SetDictionary("dropped", drops);
      ReplyDictionary(callback, d);
      return;
    }
    if (cmd == "sounds.testReset") {
      played_.fill(0);
      dropped_.fill(0);
      previews_ = 0;
      last_event_.clear();
      gate_ = sounds::Gate{};
      ReplyOk(callback);
      return;
    }
  }
  ReplyError(callback, 404, "unknown command");
}

void SoundsFeature::HandleSetSettings(const BridgeRequest& request, BridgeCallback callback) {
  CefRefPtr<CefDictionaryValue> args = request.args;
  // Validate everything first, then write (all or nothing).
  std::optional<bool> enabled, in_private, quiet;
  std::optional<int> volume;
  std::optional<Pack> pack;
  struct EventChange {
    Event event;
    std::optional<bool> on;
    std::optional<int> volume;
  };
  std::vector<EventChange> changes;
  auto bool_arg = [](CefRefPtr<CefDictionaryValue> d, const char* key, std::optional<bool>* out) {
    if (!d->HasKey(key)) return true;
    if (d->GetType(key) != VTYPE_BOOL) return false;
    *out = d->GetBool(key);
    return true;
  };
  auto volume_arg = [](CefRefPtr<CefDictionaryValue> d, const char* key, std::optional<int>* out) {
    if (!d->HasKey(key)) return true;
    *out = IntArg(d, key, 0, sounds::kMaxVolume);
    return out->has_value();
  };
  bool ok = bool_arg(args, "enabled", &enabled) && bool_arg(args, "private", &in_private) &&
            bool_arg(args, "quietWhenBusy", &quiet) && volume_arg(args, "volume", &volume);
  if (ok && args->HasKey("pack")) {
    const std::optional<std::string> p = StringArg(args, "pack", 16);
    pack = p ? sounds::ParsePack(*p) : std::nullopt;
    ok = pack.has_value();
  }
  if (ok && args->HasKey("events")) {
    CefRefPtr<CefDictionaryValue> events =
        args->GetType("events") == VTYPE_DICTIONARY ? args->GetDictionary("events") : nullptr;
    CefDictionaryValue::KeyList keys;
    ok = events && events->GetKeys(keys) && keys.size() <= static_cast<size_t>(sounds::kEventCount);
    for (size_t i = 0; ok && i < keys.size(); ++i) {
      const std::string key = keys[i].ToString();
      const std::optional<Event> e = sounds::ParseEvent(key);
      CefRefPtr<CefDictionaryValue> change =
          events->GetType(keys[i]) == VTYPE_DICTIONARY ? events->GetDictionary(keys[i]) : nullptr;
      if (!e || !sounds::Info(*e).listed || !change) {
        ok = false;
        break;
      }
      EventChange c{*e, {}, {}};
      ok = bool_arg(change, "on", &c.on) && volume_arg(change, "volume", &c.volume);
      changes.push_back(c);
    }
  }
  if (!ok) {
    ReplyError(callback, 400,
               "expected {enabled?, pack?: veyra|soft|glass|wood|tones, volume?: 0..100, private?, "
               "quietWhenBusy?, "
               "events?: {<event>: {on?, volume?: 0..100}}}");
    return;
  }
  prefs::Prefs& prefs = host_->Prefs();
  if (pack) prefs.Set(sounds::kPackPref, std::string(sounds::PackId(*pack)));
  if (volume) prefs.Set(sounds::kVolumePref, int64_t{*volume});
  if (in_private) prefs.Set(sounds::kPrivatePref, *in_private);
  if (quiet) prefs.Set(sounds::kQuietWhenBusyPref, *quiet);
  for (const EventChange& c : changes) {
    if (c.on) prefs.Set(sounds::EventOnPref(c.event), *c.on);
    if (c.volume) prefs.Set(sounds::EventVolumePref(c.event), int64_t{*c.volume});
  }
  if (enabled) prefs.Set(sounds::kEnabledPref, *enabled);
  ReplyDictionary(callback, SettingsDict());
}

VEYRA_REGISTER_FEATURE(SoundsFeature);

}  // namespace veyra
