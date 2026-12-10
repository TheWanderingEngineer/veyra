// Sleeping tabs (MEM-001..MEM-004): the CEF-free rules shared by the window
// code, which puts one tab to sleep and wakes it again
// (app/core/veyra_window_memory.cc), and the memory feature, which decides
// when (app/features/memory/). Unit tested in tests/unit/tab_sleep_test.cc.
//
// A sleeping tab keeps its place, title, favicon and URL but has no browser
// (and so no renderer memory): the same placeholder as a lazily restored tab
// (MEM-006). Activating it creates a new browser for the URL; for http(s)
// pages the scroll position read just before sleeping is restored.
//
// Covers: MEM-001, MEM-002, MEM-003, MEM-004, PERF-044

#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace veyra::tabs {

// ------------------------------------------------------------------ prefs
// Registered (per profile) by the memory feature; the window code reads the
// site list for "Sleep other tabs".

inline constexpr char kSleepAfterPref[] = "memory.sleepAfter";
inline constexpr char kSleepPinnedPref[] = "memory.sleepPinned";
inline constexpr char kNeverSleepSitesPref[] = "memory.neverSleepSites";

// memory.sleepAfter values: "auto" (by installed RAM), "off", or minutes.
inline constexpr std::array<std::string_view, 7> kSleepAfterChoices = {
    "auto", "off", "5", "15", "30", "60", "120"};
inline constexpr std::string_view kDefaultSleepAfter = "auto";

bool IsValidSleepAfter(std::string_view choice);

// MEM-001 default by installed RAM: <= 8 GB -> 15 min, 16 GB -> 30 min,
// >= 32 GB -> 60 min. Sizes in between take the nearer lower class
// (12 GB and less -> 15, less than 28 GB -> 30); 0 (unknown) -> 15.
int AutoSleepMinutes(uint64_t installed_ram_bytes);
// Minutes for a memory.sleepAfter value; 0 = off. Unknown values -> auto.
int SleepAfterMinutes(std::string_view choice, uint64_t installed_ram_bytes);

// ------------------------------------------------------------------ sites

inline constexpr size_t kMaxNeverSleepSites = 200;
inline constexpr size_t kMaxSiteBytes = 253;

// Lowercase host of an http(s)/file URL without userinfo and port ("" if
// none or another scheme).
std::string SleepHostOf(std::string_view url);
// A site typed by the user or sent over the bridge: "example.com",
// "Example.COM.", "https://www.example.com/x", "localhost:3000" ->
// normalized host ("example.com", "www.example.com", "localhost"). "" if
// it is not a plausible host (letters, digits, '.', '-', '_'; IPv6 in
// brackets; at most kMaxSiteBytes).
std::string NormalizeSite(std::string_view input);
// The stored list (one site per line) -> normalized, without duplicates or
// invalid lines, at most kMaxNeverSleepSites, in stored order.
std::vector<std::string> ParseSiteList(std::string_view stored);
std::string JoinSiteList(const std::vector<std::string>& sites);
// |url|'s host is a listed site or a subdomain of one ("a.example.com"
// matches "example.com"; "badexample.com" does not).
bool SiteListMatches(std::string_view url, const std::vector<std::string>& sites);

// --------------------------------------------------------------- URL rules

// Pages that may sleep: http(s), file, data and internal veyra:// pages
// (which reload from local resources). Not chrome://, devtools://,
// chrome-extension://, about:, blob:, view-source: and the like.
bool IsSleepableUrl(std::string_view url);
// Web pages get a page check (media, unsaved input, beforeunload, scroll)
// before they sleep; internal pages do not (no script runs in them).
bool NeedsPageProbe(std::string_view url);
// Scroll positions are kept for http(s) pages only.
bool CanRestoreScroll(std::string_view url);

// ----------------------------------------------------------------- outcome

enum class SleepOutcome {
  kSlept,
  kUnknownTab,
  kActive,           // The active tab of its window (MEM-002).
  kNotLoaded,        // Already sleeping, never loaded or being created.
  kUnsupportedPage,  // Scheme that cannot sleep (see IsSleepableUrl).
  kPinned,           // Pinned and pinned tabs stay awake (MEM-002).
  kNeverSleepSite,   // On the never-sleep list (MEM-002).
  kCapturing,        // Camera, microphone or screen capture (MEM-002).
  kPlayingMedia,     // Audible media or picture-in-picture (MEM-002).
  kUnsavedInput,     // Edited form field or beforeunload handler (MEM-002).
  kDevTools,         // DevTools are open for it.
  kProbeFailed,      // The page check did not answer in time.
  kBusyPage,         // An internal page asked to stay awake (Feature::KeepTabAwake).
  kKeptAwake,        // The user chose "Never sleep this tab" (MEM-009).
};

std::string_view SleepOutcomeName(SleepOutcome outcome);

// ------------------------------------------------------------- page check

// What the page check found (veyra_window_memory.cc runs ProbeScript() in an
// isolated world over the DevTools protocol, so the page cannot observe or
// tamper with it, and asks DOMDebugger for beforeunload listeners).
struct PageProbe {
  bool ok = false;  // The check answered.
  bool audible = false;
  bool picture_in_picture = false;
  // A media element shows a live MediaStream: camera, microphone, screen
  // capture or a call (MEM-002; see SleepOutcome::kCapturing).
  bool live_stream = false;
  bool dirty_form = false;
  bool beforeunload = false;
  // Not from the page: the user typed into it since it loaded (the window
  // sees the key events). Many sites keep a beforeunload listener at all
  // times (measured: github.com, learn.microsoft.com), so the listener
  // alone does not mean unsaved changes; together with typing it does.
  bool typed = false;
  double scroll_x = 0;
  double scroll_y = 0;
};

// kSlept if the page may sleep. |manual_single|: the user asked to sleep
// exactly this tab, which overrides media playback (like closing it would)
// but never a live capture or call, nor unsaved input: an edited form field,
// or a beforeunload listener after the user typed into the page.
SleepOutcome DecideAfterProbe(const PageProbe& probe, bool manual_single);

// Expression for Runtime.evaluate (returnByValue) in the page's isolated
// world: {a: audible media playing, p: picture-in-picture, c: a media
// element showing a live MediaStream, f: an edited form field, x/y: scroll
// position}. Same-origin frames included.
std::string ProbeScript();
// Expression that scrolls to (x, y) after a wake-up, retrying for a few
// seconds while the page grows, and stops as soon as the user scrolls,
// types or clicks. Coordinates are clamped to [0, 1e7] and rounded.
std::string ScrollRestoreScript(double x, double y);

// ------------------------------------------------------------- scheduling

// One tab as the memory feature sees it.
struct SleepCandidate {
  int id = 0;
  bool active = false;     // Active tab of its window.
  bool pinned = false;
  bool sleeping = false;   // No browser (asleep or not loaded yet).
  bool capturing = false;  // Camera / microphone / screen capture.
  bool keep_awake = false;  // "Never sleep this tab" (MEM-009).
  std::string url;
  int64_t inactive_since_ms = 0;  // When it last stopped being active.
  int64_t retry_after_ms = 0;     // After a refusal (page check): not before.
};

struct SleepPolicy {
  int64_t timeout_ms = 0;  // 0: automatic sleeping is off.
  bool sleep_pinned = false;
  std::vector<std::string> never_sleep_sites;  // Normalized.
};

// After a page check refused a tab, it is not checked again for this long.
inline constexpr int64_t kRefusalBackoffMs = 5 * 60 * 1000;
// Memory pressure (MEM-003) only takes tabs inactive at least this long, so
// the tab the user just left is not the first to go.
inline constexpr int64_t kPressureMinInactiveMs = 60 * 1000;

// Why |tab| may not sleep automatically right now (timeout aside), or
// nullopt if it may. Refusal back-off counts (kProbeFailed).
std::optional<SleepOutcome> AutomaticExemption(const SleepCandidate& tab,
                                               const SleepPolicy& policy,
                                               int64_t now_ms);
// Eligible tabs whose timeout ran out, least recently used first.
std::vector<int> DueForSleep(const std::vector<SleepCandidate>& tabs,
                             const SleepPolicy& policy, int64_t now_ms);
// When the next tab becomes due (absolute ms), or nullopt if none will
// (sleeping off, or nothing eligible).
std::optional<int64_t> NextSleepDue(const std::vector<SleepCandidate>& tabs,
                                    const SleepPolicy& policy, int64_t now_ms);
// Memory pressure: how many tabs one signal puts to sleep — a third of the
// eligible ones, at least 1 and at most 4 (signals repeat while it lasts).
size_t PressureBatchSize(size_t eligible);
// Memory pressure: eligible tabs inactive for at least |min_inactive_ms|
// (timeout ignored), least recently used first, at most PressureBatchSize.
// Empty when automatic sleeping is off (the user's choice wins).
std::vector<int> PressureVictims(const std::vector<SleepCandidate>& tabs,
                                 const SleepPolicy& policy, int64_t now_ms,
                                 int64_t min_inactive_ms);

}  // namespace veyra::tabs
