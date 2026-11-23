// GPU process crash handling (SES-005), app-wide (one GPU process serves
// every profile).
//
// Chromium restarts a crashed GPU process by itself, and after repeated
// crashes falls back to software rendering for the rest of the run. CEF 158
// has no "GPU process crashed" callback, but it calls
// CefBrowserProcessHandler::OnBeforeChildProcessLaunch for every GPU process
// it starts. The main GPU process carries --gpu-recent-crash-count (Chromium's
// own count, 0 at the first start); its first launch is the normal start and
// every later one means the previous GPU process died (crashed, killed, or
// reset after a lost device), so each one is counted as a crash. The
// unsandboxed DirectX/Vulkan info collection process Chromium starts once a
// few minutes after startup has no such switch and is ignored
// (reliability::ClassifyChildLaunch). No polling, no process handles,
// nothing on the UI thread until a crash happens (PERF-040). If a Chromium
// update stops passing the switch, nothing is counted any more (the
// reliability e2e check "gpu-crash-counted" then fails).
//
// After kGpuCrashOfferThreshold crashes (core/gpu_crashes.h; Chromium's own
// fallback threshold) the most recently active window shows a notice
// offering "Turn off hardware acceleration". That choice, and the switch in
// Settings > System, is stored in <user data root>/Veyra/gpu.txt and takes
// effect at the next start: VeyraApp::OnBeforeCommandLineProcessing appends
// --disable-gpu (not a sandbox switch; the GPU process stays sandboxed and
// renders in software).
//
// Covers: SES-005, PERF-040

#pragma once

#include <functional>

#include "include/cef_command_line.h"

namespace veyra::gpu {

// Browser process, from VeyraApp::OnBeforeCommandLineProcessing (before CEF
// starts; after ConfigureCefSettings chose the user data root).
void ApplyStartupSwitches(CefRefPtr<CefCommandLine> command_line);

// From VeyraApp::OnBeforeChildProcessLaunch (UI or IO thread).
void OnChildProcessLaunch(CefRefPtr<CefCommandLine> command_line);

// UI thread from here on.
// False when this run started with --disable-gpu (the setting, or typed).
bool HardwareAccelerationActive();
// The saved choice (applies at the next start).
bool HardwareAccelerationSetting();
// Saves the choice on a file thread; |done| runs on the UI thread with
// false if the file could not be written. Observers are told on success.
void SetHardwareAccelerationSetting(bool enabled, std::function<void(bool ok)> done);
// GPU process crashes (restarts) seen in this run.
int CrashesThisRun();

// Called (UI thread) after a crash was counted or the setting changed (the
// settings page re-reads its status). Returns an id for RemoveObserver.
int AddObserver(std::function<void()> observer);
void RemoveObserver(int id);

// The notice's id (tests).
inline constexpr char kOfferNoticeId[] = "gpu.offer";
inline constexpr char kSavedNoticeId[] = "gpu.saved";

}  // namespace veyra::gpu
