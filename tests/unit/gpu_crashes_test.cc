// Covers: SES-005 (GPU crash counting, the hardware acceleration setting)

#include "app/features/reliability/core/gpu_crashes.h"
#include "app/services/util/utf8_path.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <random>
#include <system_error>

#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::reliability {
namespace {

namespace fs = std::filesystem;

constexpr int64_t kNow = 1795361400000;  // 2026-11-22 15:30 UTC.
constexpr int64_t kMinute = 60 * 1000;

TEST(GpuCrashes, ClassifiesChildLaunches) {
  EXPECT_EQ(ClassifyChildLaunch("gpu-process", true), ChildLaunch::kGpuMain);
  // The DirectX/Vulkan info collection process (no crash count switch).
  EXPECT_EQ(ClassifyChildLaunch("gpu-process", false), ChildLaunch::kGpuOther);
  EXPECT_EQ(ClassifyChildLaunch("renderer", true), ChildLaunch::kOther);
  EXPECT_EQ(ClassifyChildLaunch("utility", false), ChildLaunch::kOther);
  EXPECT_EQ(ClassifyChildLaunch("", false), ChildLaunch::kOther);
}

TEST(GpuCrashes, OfferAfterThreeCrashesOnce) {
  GpuCrashTracker t;
  EXPECT_FALSE(t.OnCrash(kNow, true));
  EXPECT_FALSE(t.OnCrash(kNow + kMinute, true));
  EXPECT_TRUE(t.OnCrash(kNow + 2 * kMinute, true));
  EXPECT_EQ(t.total(), 3);
  EXPECT_TRUE(t.offered());
  // Never asked twice in one run.
  EXPECT_FALSE(t.OnCrash(kNow + 3 * kMinute, true));
  EXPECT_FALSE(t.OnCrash(kNow + 4 * kMinute, true));
  EXPECT_EQ(t.total(), 5);
}

TEST(GpuCrashes, OneCrashForgivenPerHour) {
  GpuCrashTracker t;
  EXPECT_FALSE(t.OnCrash(kNow, true));
  EXPECT_FALSE(t.OnCrash(kNow + 10 * kMinute, true));
  EXPECT_EQ(t.recent(), 2);
  // 90 minutes later: one of the earlier two is forgiven.
  EXPECT_FALSE(t.OnCrash(kNow + 100 * kMinute, true));
  EXPECT_EQ(t.recent(), 2);
  // Hours later: only this crash counts.
  EXPECT_FALSE(t.OnCrash(kNow + 10 * 60 * kMinute, true));
  EXPECT_EQ(t.recent(), 1);
  EXPECT_EQ(t.total(), 4);
  // Then two quick ones reach the threshold.
  EXPECT_FALSE(t.OnCrash(kNow + 10 * 60 * kMinute + 1, true));
  EXPECT_TRUE(t.OnCrash(kNow + 10 * 60 * kMinute + 2, true));
}

TEST(GpuCrashes, NoOfferWhenAlreadyOff) {
  GpuCrashTracker t;
  for (int i = 0; i < 5; ++i) EXPECT_FALSE(t.OnCrash(kNow + i, false));
  EXPECT_FALSE(t.offered());
  EXPECT_EQ(t.recent(), 5);
}

TEST(GpuCrashes, ClockGoingBackDoesNotForgive) {
  GpuCrashTracker t;
  EXPECT_FALSE(t.OnCrash(kNow, true));
  EXPECT_FALSE(t.OnCrash(kNow - 5 * 60 * kMinute, true));
  EXPECT_TRUE(t.OnCrash(kNow - 5 * 60 * kMinute, true));
}

TEST(GpuCrashes, ParseSetting) {
  EXPECT_TRUE(ParseHardwareAccelerationEnabled(""));
  EXPECT_TRUE(ParseHardwareAccelerationEnabled("garbage\n\x01\x02"));
  EXPECT_TRUE(ParseHardwareAccelerationEnabled("hardware_acceleration=on\n"));
  EXPECT_FALSE(ParseHardwareAccelerationEnabled("hardware_acceleration=off\n"));
  EXPECT_FALSE(ParseHardwareAccelerationEnabled("other=1\r\n hardware_acceleration = off \r\n"));
  EXPECT_TRUE(ParseHardwareAccelerationEnabled("hardware_acceleration=off\nhardware_acceleration=on"));
  EXPECT_TRUE(ParseHardwareAccelerationEnabled("hardware_acceleration_x=off"));
  EXPECT_FALSE(ParseHardwareAccelerationEnabled(SerializeHardwareAcceleration(false)));
  EXPECT_TRUE(ParseHardwareAccelerationEnabled(SerializeHardwareAcceleration(true)));
}

TEST(GpuCrashes, ReadWriteSettingFile) {
  std::error_code ec;
  std::mt19937_64 rng(static_cast<uint64_t>(
      std::chrono::steady_clock::now().time_since_epoch().count()));
  const fs::path root = fs::temp_directory_path(ec) / ("veyra-gpu-test-" + std::to_string(rng()));
  const auto u8 = root.u8string();
  const std::string r(u8.begin(), u8.end());
  EXPECT_TRUE(ReadHardwareAccelerationEnabled(r));   // No folder at all.
  EXPECT_TRUE(ReadHardwareAccelerationEnabled(""));  // No root.
  EXPECT_FALSE(WriteHardwareAccelerationEnabled("", false));
  ASSERT_TRUE(WriteHardwareAccelerationEnabled(r, false));
  EXPECT_TRUE(fs::exists(veyra::PathFromUtf8(GpuSettingsPath(r))));
  EXPECT_FALSE(fs::exists(veyra::PathFromUtf8(GpuSettingsPath(r) + ".tmp")));
  EXPECT_FALSE(ReadHardwareAccelerationEnabled(r));
  ASSERT_TRUE(WriteHardwareAccelerationEnabled(r, true));
  EXPECT_FALSE(fs::exists(veyra::PathFromUtf8(GpuSettingsPath(r))));
  EXPECT_TRUE(ReadHardwareAccelerationEnabled(r));
  EXPECT_TRUE(WriteHardwareAccelerationEnabled(r, true));  // Already on.
  fs::remove_all(root, ec);
}

}  // namespace
}  // namespace veyra::reliability
