// Startup and UI latency markers for performance measurements.
// Covers: PERF-001, PERF-002, PERF-003, PERF-004, PERF-005 (measurement only)
//
// Off unless --veyra-perf-markers or --veyra-perf-test is on the command line.
// Each marker is logged once, as
//   PERFMARK <name> <unix epoch ms with fraction>
// in <user data dir>\veyra_debug.log. Scripts (tests/perf/measure_startup.ps1)
// subtract the OS process creation time, so the interval starts before any
// Veyra code runs (docs/PERF_REFERENCE.md section 3).
//
// Markers: main_entered, cef_initialized, window_shown (first top-level window
// shown), ui_ready (sidebar app mounted, "ui.ready"), ui_first_paint (sidebar
// first contentful paint), ntp_first_paint (first new tab page's first
// contentful paint), omnibox_focusable (first animation frame with the address
// field focused: "window visible and interactive"). Startup breakdown marks:
// global_prefs_set, profiles_listed (profiles.db), prefs_loaded (first
// profile's prefs.db), startup_windows_created; and one "PERFSTEP feature
// <name> <ms>" line per feature Start() (app/features/feature.cc).
//
// The paint and focus times come from the pages themselves
// (performance.timeOrigin + paint timing / requestAnimationFrame), reported
// through the console as "VEYRAPERF mark <name> <epoch ms>".

#pragma once

#include <string>

#include "include/cef_browser.h"
#include "include/cef_command_line.h"

namespace veyra::perf {

// Reads the switches (call once, browser process, before the first Mark).
void Init(CefRefPtr<CefCommandLine> command_line);
bool Enabled();

// Wall clock, Unix epoch, milliseconds (sub-millisecond fraction).
double NowEpochMs();

// Records |name| once (later calls are ignored). |epoch_ms| <= 0: now. Marks
// made before CEF's log file is ready are kept and written by LoggingReady().
void Mark(const std::string& name, double epoch_ms = 0);
void LoggingReady();

// Hooks from VeyraWindow; no-ops unless Enabled().
void OnSidebarReady(CefRefPtr<CefBrowser> sidebar);
void OnTabLoaded(CefRefPtr<CefBrowser> tab, const std::string& url);

// Console lines from Veyra's own pages. Returns true for a "VEYRAPERF" line
// (consumed: a mark, or a sample for --veyra-perf-test via TakeSamples()).
bool OnConsoleMessage(const std::string& message);

// "VEYRAPERF <kind> ..." lines other than marks, for the perf test.
std::string TakeSamples();

}  // namespace veyra::perf
