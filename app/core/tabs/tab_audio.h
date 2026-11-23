// Tab audio indicator (TAB-005): the CEF-free part. A renderer-side watch
// (app/core/tab_audio_renderer.cc) reports for each frame whether its
// document plays audible media; the window code
// (app/core/veyra_window_audio.cc) keeps those reports per tab and shows the
// speaker, with the short hold after the sound stops that keeps the icon
// from flickering (as in Chrome). Unit tested in tests/unit/tab_audio_test.cc.
//
// Audible = a media element plays (not paused, not ended, enough data to
// play: not waiting for its first frames or buffering), is not muted and
// has a volume above 0. What the watch cannot see is listed in
// docs/KNOWN_GAPS.md (#9): Web Audio, media elements that never were in a
// document, media inside shadow roots and sites whose JavaScript is blocked.
//
// Covers: TAB-005

#pragma once

#include <cstddef>
#include <set>
#include <string>
#include <string_view>

namespace veyra::tabs {

// Process message renderer -> browser: args[0] (bool) = the frame's document
// plays audible media now. Sent only when that changes.
inline constexpr char kAudioMessage[] = "veyra.audio";

// How long the indicator stays after the last audible media stopped.
inline constexpr int kAudibleHoldMs = 2000;

// Frames whose document the renderer-side watch runs in: web content
// (http, https, file, data, blob, about:blank / about:srcdoc), not Veyra's
// internal pages, extensions or DevTools.
bool WatchesAudio(std::string_view frame_url);

// Run in a frame's main world when its script context is created, before
// any page script: returns the browser's own functions the watch calls
// later ([addEventListener, Event target getter, isPrototypeOf,
// HTMLMediaElement.prototype, getters paused, ended, muted, volume,
// readyState]), so that page code that replaces them later neither changes
// nor sees what the watch does. Leaves nothing behind in the page.
std::string AudioWatchOriginalsScript();
// Indexes into that array.
enum AudioOriginal {
  kAddEventListener = 0,
  kEventTarget,
  kIsPrototypeOf,
  kMediaPrototype,
  kPaused,
  kEnded,
  kMuted,
  kVolume,
  kReadyState,
  kAudioOriginalCount,
};

// Which frames of a tab play audible media.
class TabAudioReports {
 public:
  // At most this many frames are tracked (a misbehaving renderer cannot grow
  // the set without bound); longer frame ids are refused.
  static constexpr size_t kMaxFrames = 64;
  static constexpr size_t kMaxFrameIdLength = 128;

  // A frame's report. False (nothing changed) for a refused one.
  bool Set(std::string_view frame_id, bool audible);
  // The frame went away or loads a new document.
  void Remove(std::string_view frame_id);
  // A new main-frame document, the renderer is gone, the tab sleeps.
  void Clear() { audible_frames_.clear(); }
  bool playing() const { return !audible_frames_.empty(); }

 private:
  std::set<std::string, std::less<>> audible_frames_;
};

// The speaker shown for a tab: on as soon as audible media plays, off
// kAudibleHoldMs after it stopped (one-shot timer, only while an "off" is
// pending). |seq| tells a current timer from a stale one.
class AudibleIndicator {
 public:
  enum class Action {
    kNone,         // Nothing changed.
    kChanged,      // shown() changed: push the state.
    kScheduleOff,  // Post OffTimerFired(seq()) after kAudibleHoldMs.
  };
  // The tab's frames play audible media (true) or none does (false).
  Action SetPlaying(bool playing);
  // The one-shot timer posted for |seq|. True if the indicator turned off.
  bool OffTimerFired(int seq);
  // Off right away (navigation, sleep, crash). True if it was shown.
  bool Reset();

  bool shown() const { return shown_; }
  int seq() const { return seq_; }

 private:
  bool shown_ = false;
  bool playing_ = false;
  bool off_pending_ = false;
  int seq_ = 0;
};

}  // namespace veyra::tabs
