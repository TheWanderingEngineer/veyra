// CEF-free rules for GPU process crashes (SES-005), unit tested in
// tests/unit/gpu_crashes_test.cc.
//
// Chromium restarts a crashed GPU process by itself and, after 3 crashes
// within a short time, falls back to software rendering for the rest of the
// run (gpu_process_host.cc: kGpuFallbackCrashCount = 3, one crash forgiven
// per hour since the previous one). Veyra counts the same way, so the offer
// to turn hardware acceleration off appears exactly when Chromium has given
// up on the GPU for this run: the offer makes that choice last across
// restarts. A single crash (a driver update, a GPU reset) never triggers it.
//
// The "hardware acceleration off" choice is app-wide (one GPU process serves
// every profile), stored in <user data root>/Veyra/gpu.txt and read before
// CEF starts (it becomes --disable-gpu).
//
// Covers: SES-005

#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace veyra::reliability {

inline constexpr int kGpuCrashOfferThreshold = 3;
inline constexpr int64_t kGpuCrashForgiveMs = 60LL * 60 * 1000;

// A child process Chromium is about to launch, seen from its command line
// (CefBrowserProcessHandler::OnBeforeChildProcessLaunch).
enum class ChildLaunch {
  kOther,
  // The GPU process that draws pages: Chromium passes its own recent crash
  // count (--gpu-recent-crash-count, 0 at the first start). Every launch
  // after the first one replaces a GPU process that died.
  kGpuMain,
  // A short-lived extra GPU process without that switch: on Windows,
  // Chromium's unsandboxed DirectX/Vulkan info collection, started once in
  // the background a few minutes after startup. Not a restart.
  kGpuOther,
};
ChildLaunch ClassifyChildLaunch(std::string_view process_type, bool has_recent_crash_count);

// Counts GPU process restarts during one run. Not thread-safe (UI thread).
class GpuCrashTracker {
 public:
  // One GPU process crash (the GPU process had to be started again) at
  // |now_ms|. Returns true exactly once per run: when the offer to turn
  // hardware acceleration off should be shown. Never true when hardware
  // acceleration is already off for this run (|hardware_acceleration_on|
  // false): a crash of the software renderer is not helped by it.
  bool OnCrash(int64_t now_ms, bool hardware_acceleration_on);

  int total() const { return total_; }
  int recent() const { return recent_; }
  bool offered() const { return offered_; }

 private:
  int total_ = 0;
  int recent_ = 0;
  int64_t last_crash_ms_ = 0;
  bool offered_ = false;
};

// <root>/Veyra/gpu.txt ('/' separators are fine on Windows too).
std::string GpuSettingsPath(const std::string& user_data_root);

// File contents: "key=value" lines; "hardware_acceleration=off" turns it
// off. Anything else (missing file, unknown keys, garbage) means on.
bool ParseHardwareAccelerationEnabled(std::string_view text);
std::string SerializeHardwareAcceleration(bool enabled);

// Reads the setting (true when the file is missing or unreadable).
bool ReadHardwareAccelerationEnabled(const std::string& user_data_root);
// Writes it (temp file + rename; removes the file when |enabled|). False if
// the file could not be written.
bool WriteHardwareAccelerationEnabled(const std::string& user_data_root, bool enabled);

}  // namespace veyra::reliability
