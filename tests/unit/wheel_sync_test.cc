// Covers: UI-060 (Quick Wheel settings sync through the settings collection, with the per-device "Sync Quick Wheel
// settings" switch: off, nothing crosses either way; on again, the account's newer values win and the keys nobody
// else changed upload this device's value)
//
// Two devices through the real settings adapters and the in-memory server of sync_sim_harness.h.

#include <string>

#include "app/features/sync/collections/core/settings_sync.h"
#include "app/features/wheel/core/wheel_model.h"
#include "tests/gtest/include/gtest/gtest.h"
#include "tests/unit/sync_sim_harness.h"

namespace veyra::sync::sim {
namespace {

void RegisterWheel(Device& d) {
  d.prefs().Register(wheel::kPrefHoldMs, int64_t{250});
  d.prefs().Register(wheel::kPrefSize, std::string("comfortable"));
  d.prefs().Register(wheel::kPrefSync, true);
}

TEST(WheelSync, SwitchOffKeepsBothSidesApartAndOnAgainTakesTheAccount) {
  SeedIdsForTesting(4242);
  int64_t now = 1'800'000'000'000;
  FakeServer server;
  server.set_clock(&now);
  std::vector<std::unique_ptr<Device>> devices;
  for (int i = 0; i < 2; ++i) devices.push_back(std::make_unique<Device>(i, &server, &now, 0));
  for (auto& d : devices) RegisterWheel(*d);
  Device& pc = *devices[0];
  Device& mac = *devices[1];
  for (auto& d : devices) d->StartAll();
  ASSERT_TRUE(Settle(devices));

  // A change on the PC reaches the Mac; the switch itself never syncs.
  pc.prefs().Set(wheel::kPrefHoldMs, int64_t{700});
  ASSERT_TRUE(Settle(devices));
  EXPECT_EQ(mac.prefs().GetInt(wheel::kPrefHoldMs), 700);
  EXPECT_FALSE(server.Records("settings").count(wheel::kPrefSync));

  // The Mac turns its switch off: the PC's change does not arrive, the Mac's own does not go out.
  now += 1000;
  mac.prefs().Set(wheel::kPrefSync, false);
  ASSERT_TRUE(Settle(devices));
  EXPECT_TRUE(pc.prefs().GetBool(wheel::kPrefSync));
  now += 1000;
  pc.prefs().Set(wheel::kPrefHoldMs, int64_t{1000});
  now += 1000;
  mac.prefs().Set(wheel::kPrefSize, std::string("compact"));
  ASSERT_TRUE(Settle(devices));
  EXPECT_EQ(mac.prefs().GetInt(wheel::kPrefHoldMs), 700);
  EXPECT_EQ(pc.prefs().GetString(wheel::kPrefSize), "comfortable");

  // On again: the account's newer hold time arrives; the size nobody else changed goes out from the Mac.
  now += 1000;
  mac.prefs().Set(wheel::kPrefSync, true);
  ASSERT_TRUE(Settle(devices));
  EXPECT_EQ(mac.prefs().GetInt(wheel::kPrefHoldMs), 1000);
  EXPECT_EQ(pc.prefs().GetInt(wheel::kPrefHoldMs), 1000);
  EXPECT_EQ(pc.prefs().GetString(wheel::kPrefSize), "compact");
  EXPECT_EQ(mac.prefs().GetString(wheel::kPrefSize), "compact");

  // And it keeps syncing.
  now += 1000;
  mac.prefs().Set(wheel::kPrefHoldMs, int64_t{500});
  ASSERT_TRUE(Settle(devices));
  EXPECT_EQ(pc.prefs().GetInt(wheel::kPrefHoldMs), 500);
}

}  // namespace
}  // namespace veyra::sync::sim
