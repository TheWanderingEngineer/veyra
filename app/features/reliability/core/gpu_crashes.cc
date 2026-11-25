#include "app/features/reliability/core/gpu_crashes.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <system_error>

#include "app/services/util/utf8_path.h"

namespace veyra::reliability {

namespace fs = std::filesystem;

namespace {

constexpr char kKey[] = "hardware_acceleration";

std::string_view Trim(std::string_view s) {
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
  return s;
}

}  // namespace

ChildLaunch ClassifyChildLaunch(std::string_view process_type, bool has_recent_crash_count) {
  if (process_type != "gpu-process") return ChildLaunch::kOther;
  return has_recent_crash_count ? ChildLaunch::kGpuMain : ChildLaunch::kGpuOther;
}

bool GpuCrashTracker::OnCrash(int64_t now_ms, bool hardware_acceleration_on) {
  ++total_;
  ++recent_;
  if (total_ > 1 && now_ms > last_crash_ms_) {
    // Chromium's rule: one crash forgiven per full hour since the last one.
    const int64_t hours = (now_ms - last_crash_ms_) / kGpuCrashForgiveMs;
    recent_ = static_cast<int>(std::max<int64_t>(1, recent_ - hours));
  }
  last_crash_ms_ = now_ms;
  if (offered_ || !hardware_acceleration_on || recent_ < kGpuCrashOfferThreshold) return false;
  offered_ = true;
  return true;
}

std::string GpuSettingsPath(const std::string& user_data_root) {
  return user_data_root + "/Veyra/gpu.txt";
}

bool ParseHardwareAccelerationEnabled(std::string_view text) {
  bool enabled = true;
  while (!text.empty()) {
    const size_t end = text.find('\n');
    std::string_view line = Trim(text.substr(0, end));
    text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1);
    const size_t eq = line.find('=');
    if (eq == std::string_view::npos) continue;
    if (Trim(line.substr(0, eq)) == kKey) enabled = Trim(line.substr(eq + 1)) != "off";
  }
  return enabled;
}

std::string SerializeHardwareAcceleration(bool enabled) {
  return std::string(kKey) + "=" + (enabled ? "on" : "off") + "\n";
}

bool ReadHardwareAccelerationEnabled(const std::string& user_data_root) {
  if (user_data_root.empty()) return true;
  std::ifstream in(veyra::PathFromUtf8(GpuSettingsPath(user_data_root)), std::ios::binary);
  if (!in) return true;
  std::stringstream text;
  text << in.rdbuf();
  return ParseHardwareAccelerationEnabled(text.str());
}

bool WriteHardwareAccelerationEnabled(const std::string& user_data_root, bool enabled) {
  if (user_data_root.empty()) return false;
  const fs::path path = veyra::PathFromUtf8(GpuSettingsPath(user_data_root));
  std::error_code ec;
  if (enabled) {
    fs::remove(path, ec);  // The default needs no file.
    return !ec && !fs::exists(path, ec);
  }
  fs::create_directories(path.parent_path(), ec);
  const fs::path temp = veyra::PathFromUtf8(GpuSettingsPath(user_data_root) + ".tmp");
  {
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    out << SerializeHardwareAcceleration(enabled);
    out.flush();
    if (!out) {
      out.close();
      fs::remove(temp, ec);
      return false;
    }
  }
  fs::rename(temp, path, ec);
  if (ec) {
    fs::remove(temp, ec);
    return false;
  }
  return true;
}

}  // namespace veyra::reliability
