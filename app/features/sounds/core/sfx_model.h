// UI sound effects (SFX-001..SFX-006): the events that can make a sound,
// the sound packs (styles), the user's settings and the decision whether a
// cue is heard at all. CEF-free, unit tested (tests/unit/sounds_model_test.cc).
//
// An *event* is something the user did or that finished (a tab opened, a
// download completed). Every event has its own on/off switch and volume;
// pin and unpin share the "pin" setting (unpin plays the pin gesture
// mirrored). A *pack* is the timbre every event is played with
// (app/features/sounds/core/sfx_synth.h); the gesture (notes, rhythm) is the
// event's, so the packs stay recognizable and consistent.
//
// Covers: SFX-001, SFX-002, SFX-005

#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace veyra::sounds {

enum class Event : int {
  kClick = 0,  // A button in the sidebar.
  kTabOpen,
  kTabClose,
  kTabSwitch,
  kMenuOpen,  // A sidebar menu, popover or dropdown.
  kMenuClose,
  kPin,
  kUnpin,     // Shares the kPin setting.
  kBookmark,  // A bookmark was added.
  kDownload,  // A download finished.
  kError,     // A download failed, an error notice in the sidebar.
  kDrop,      // A dragged tab or group lands (sidebar).
  kToggle,    // A switch or checkbox flips (sidebar).
};
constexpr int kEventCount = 13;

// Values are never stored (the pref keeps the id), so new packs append. The
// order Settings lists them in is ListedPack(): Veyra, the default, first.
enum class Pack : int { kSoft = 0, kGlass, kWood, kTones, kVeyra };
constexpr int kPackCount = 5;
constexpr Pack kDefaultPack = Pack::kVeyra;

// Lower: dropped first when many cues arrive at once (sfx_gate.h).
enum class Priority : int { kLow = 0, kNormal, kHigh };

struct EventInfo {
  Event event;
  const char* id;        // Bridge / pref name ("tabOpen").
  const char* name;      // Settings label ("Open a tab").
  const char* hint;      // When it plays.
  Event setting;         // Whose on/off and volume apply (kUnpin -> kPin).
  bool listed;           // Shown in Settings (false: kUnpin).
  bool default_on;
  int default_volume;    // 0..100.
  Priority priority;
  int min_interval_ms;   // The same event again sooner is dropped.
  // Reported by the sidebar (sounds.play); the others are native only.
  bool from_ui;
};

struct PackInfo {
  Pack pack;
  const char* id;
  const char* name;
  const char* description;
};

const EventInfo& Info(Event e);
const PackInfo& Info(Pack p);
std::optional<Event> ParseEvent(std::string_view id);
std::optional<Pack> ParsePack(std::string_view id);
const char* EventId(Event e);
const char* PackId(Pack p);
// The packs in the order Settings lists them (0 <= i < kPackCount).
Pack ListedPack(int i);

struct EventSetting {
  bool on = true;
  int volume = 70;  // 0..100.
  bool operator==(const EventSetting&) const = default;
};

constexpr int kMaxVolume = 100;

struct Settings {
  bool enabled = false;          // Off by default (SFX-001).
  Pack pack = kDefaultPack;      // A stored choice (sounds.pack) is kept.
  int volume = 70;               // Master, 0..100.
  bool in_private = false;       // Also in private windows (SFX-005).
  bool quiet_when_busy = true;   // Presentation / full screen / quiet hours.
  // Indexed by Event; only listed events' entries are used.
  std::array<EventSetting, kEventCount> events{};

  const EventSetting& For(Event e) const { return events[static_cast<int>(Info(e).setting)]; }
  EventSetting& For(Event e) { return events[static_cast<int>(Info(e).setting)]; }
  bool operator==(const Settings&) const = default;
};

// The defaults: everything off (enabled = false), every event on at its
// default volume.
Settings DefaultSettings();

// Pref keys ("sounds.enabled", "sounds.on.tabOpen", "sounds.level.tabOpen").
inline constexpr char kPrefPrefix[] = "sounds.";
inline constexpr char kEnabledPref[] = "sounds.enabled";
inline constexpr char kPackPref[] = "sounds.pack";
inline constexpr char kVolumePref[] = "sounds.volume";
inline constexpr char kPrivatePref[] = "sounds.private";
inline constexpr char kQuietWhenBusyPref[] = "sounds.quietWhenBusy";
std::string EventOnPref(Event e);
std::string EventVolumePref(Event e);

// Why a cue is or is not heard.
enum class Verdict {
  kPlay,
  kDisabled,     // Sound effects are off.
  kEventOff,     // This event is off, or its volume is 0.
  kSilent,       // The master volume is 0.
  kPrivate,      // A private window, and in_private is off.
  kBusy,         // quiet_when_busy, and the system is busy (presentation, ...).
};
// |preview|: a person pressed a preview button: plays even when sound
// effects or the event are off (only the volumes apply).
Verdict Decide(const Settings& s, Event e, bool is_private, bool system_busy, bool preview = false);

// Linear gain of |e| at the user's volumes: master and event volumes each on
// a perceptual (squared) taper. 0 when either is 0.
float EventGain(const Settings& s, Event e);

// The events the sidebar should report (enabled, from_ui, on, volume > 0).
// Empty while sound effects are off.
std::array<bool, kEventCount> UiEvents(const Settings& s);

}  // namespace veyra::sounds
