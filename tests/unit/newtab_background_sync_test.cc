// Covers: NTP-003 (the new tab background is the same on every device, with a per-device opt-out), SYNC-041 (the
// mirror pref through the settings collection: last writer wins, device-local keys stay)
//
// The first tests check the pure rules of app/features/newtab/core/background_sync.h. The last one runs two
// devices through the real settings adapters and the in-memory server of sync_sim_harness.h, with the newtab
// feature's glue (pref observer -> IncomingBackground, setConfig -> OutgoingBackground) reproduced on an in-memory
// config, as newtab_feature.cc does it on newtab.db.

#include "app/features/newtab/core/background_sync.h"

#include <string>

#include "app/features/sync/collections/core/settings_sync.h"
#include "tests/gtest/include/gtest/gtest.h"
#include "tests/unit/sync_sim_harness.h"

using namespace veyra::newtab;

namespace {

ConfigValue S(const char* s) { return ConfigValue(std::string(s)); }

Config With(std::initializer_list<std::pair<const char*, ConfigValue>> values) {
  Config c = DefaultConfig();
  for (const auto& [k, v] : values) c[k] = v;
  return c;
}

}  // namespace

TEST(NewtabBackgroundSync, KeysAndPolicy) {
  EXPECT_TRUE(IsSyncedBackgroundKey("search.background"));
  EXPECT_TRUE(IsSyncedBackgroundKey("backdrop.dim"));
  EXPECT_TRUE(IsSyncedBackgroundKey("backdrop.text"));
  // Every layout's background (NTP-008), none of its other options.
  for (const char* k : {"minimal.background", "clock.background", "pomodoro.background", "dashboard.background",
                        "zen.background", "split.background", "agenda.background", "cinema.background"}) {
    EXPECT_TRUE(IsSyncedBackgroundKey(k)) << k;
  }
  EXPECT_FALSE(IsSyncedBackgroundKey("pomodoro.until"));
  EXPECT_FALSE(IsSyncedBackgroundKey("agenda.note"));
  EXPECT_FALSE(IsSyncedBackgroundKey("clockFace"));
  EXPECT_FALSE(IsSyncedBackgroundKey("backdrop.motion"));     // device power choice
  EXPECT_FALSE(IsSyncedBackgroundKey("backdrop.imageTone"));  // goes with the local picture
  EXPECT_FALSE(IsSyncedBackgroundKey("style"));
  EXPECT_FALSE(IsSyncedBackgroundKey("syncBackground"));
  // The settings collection carries the mirror, never the device-local "seen" copy.
  EXPECT_TRUE(veyra::sync::IsSyncedSettingKey(kBackgroundPref));
  EXPECT_FALSE(veyra::sync::IsSyncedSettingKey(kBackgroundSeenPref));
}

TEST(NewtabBackgroundSync, EncodesCanonicallyAndDecodesDefensively) {
  const ConfigPatch fields = SyncedFieldsOf(With({{"search.background", S("rain")}, {"backdrop.dim", int64_t{20}}}));
  const std::string json = EncodeSyncedBackground(fields);
  EXPECT_EQ(json,
            "{\"agenda.background\":\"linen\",\"backdrop.blur\":0,\"backdrop.brightness\":100,\"backdrop.dim\":20,"
            "\"backdrop.text\":\"auto\",\"cinema.background\":\"aurora\",\"clock.background\":\"dusk\","
            "\"dashboard.background\":\"graphite\",\"minimal.background\":\"none\",\"pomodoro.background\":\"midnight\","
            "\"search.background\":\"rain\",\"split.background\":\"plum\",\"zen.background\":\"clouds\",\"v\":1}");
  EXPECT_EQ(DecodeSyncedBackground(json), fields);
  // Image choices are never part of it.
  EXPECT_EQ(SyncedFieldsOf(With({{"clock.background", S("image")}})).count("clock.background"), 0u);
  // Garbage, unknown keys, wrong types, out-of-range values and "image" are dropped; the rest is kept.
  EXPECT_TRUE(DecodeSyncedBackground("").empty());
  EXPECT_TRUE(DecodeSyncedBackground("not json").empty());
  EXPECT_TRUE(DecodeSyncedBackground("[1,2]").empty());
  const ConfigPatch mixed = DecodeSyncedBackground(
      R"({"search.background":"image","clock.background":"fireflies","backdrop.dim":500,"backdrop.blur":"3",)"
      R"("style":"clock","backdrop.motion":"off","future.key":1,"backdrop.text":"dark","v":2})");
  EXPECT_EQ(mixed, (ConfigPatch{{"clock.background", S("fireflies")}, {"backdrop.text", S("dark")}}));
  // Live backgrounds this build does not know (a newer device's catalog) are skipped.
  const LiveKnown known = [](std::string_view id) { return id == "rainy-window"; };
  EXPECT_EQ(DecodeSyncedBackground(R"({"search.background":"live:rainy-window"})", known).size(), 1u);
  EXPECT_TRUE(DecodeSyncedBackground(R"({"search.background":"live:neon-city"})", known).empty());
}

TEST(NewtabBackgroundSync, OutgoingSendsWhatTheUserChanged) {
  const Config before = With({{"search.background", S("dusk")}});
  // First synced change: the whole look goes out.
  Config after = With({{"search.background", S("rain")}});
  auto json = OutgoingBackground("", {{"search.background", S("rain")}}, before, after);
  ASSERT_TRUE(json);
  EXPECT_EQ(DecodeSyncedBackground(*json), SyncedFieldsOf(after));
  // Next: only the changed field, on top of what was seen (another device's clock choice stays as seen).
  const std::string seen = EncodeSyncedBackground(
      SyncedFieldsOf(With({{"search.background", S("rain")}, {"clock.background", S("snow")}})));
  Config dimmed = after;
  dimmed["backdrop.dim"] = int64_t{30};
  json = OutgoingBackground(seen, {{"backdrop.dim", int64_t{30}}}, after, dimmed);
  ASSERT_TRUE(json);
  ConfigPatch got = DecodeSyncedBackground(*json);
  EXPECT_EQ(std::get<int64_t>(got.at("backdrop.dim")), 30);
  EXPECT_EQ(std::get<std::string>(got.at("clock.background")), "snow");
  // Not a synced key, or no change: nothing.
  EXPECT_FALSE(OutgoingBackground(seen, {{"backdrop.motion", S("off")}}, after, after));
  EXPECT_FALSE(OutgoingBackground(seen, {{"search.background", S("rain")}}, after, after));
  // The user's own picture is not sent; removing it (image -> none) is not sent either.
  Config pic = after;
  pic["search.background"] = S("image");
  EXPECT_FALSE(OutgoingBackground(seen, {{"search.background", S("image")}}, after, pic));
  EXPECT_FALSE(OutgoingBackground(seen, {{"search.background", S("none")}}, pic, With({{"search.background", S("none")}})));
  // But choosing "none" deliberately is.
  EXPECT_TRUE(OutgoingBackground(seen, {{"search.background", S("none")}}, after, With({{"search.background", S("none")}})));
}

TEST(NewtabBackgroundSync, IncomingAppliesOnlyWhatAnotherDeviceChanged) {
  const std::string seen = EncodeSyncedBackground(SyncedFieldsOf(With({{"search.background", S("rain")}})));
  // Another device changed the dim only.
  const std::string pref = EncodeSyncedBackground(
      SyncedFieldsOf(With({{"search.background", S("rain")}, {"backdrop.dim", int64_t{40}}})));
  // This device shows its own picture for "search": kept (the other device did not change that field).
  const Config local = With({{"search.background", S("image")}});
  EXPECT_EQ(IncomingBackground(seen, pref, local), (ConfigPatch{{"backdrop.dim", int64_t{40}}}));
  // A new choice replaces the picture (the latest choice wins).
  const std::string chose = EncodeSyncedBackground(SyncedFieldsOf(With({{"search.background", S("snow")}})));
  EXPECT_EQ(IncomingBackground(seen, chose, local), (ConfigPatch{{"search.background", S("snow")}}));
  // Nothing seen yet (a new device): every field that differs.
  EXPECT_EQ(IncomingBackground("", pref, DefaultConfig()),
            (ConfigPatch{{"search.background", S("rain")}, {"backdrop.dim", int64_t{40}}}));
  // Adopt (the switch turned on): every field that differs, whatever was seen.
  EXPECT_EQ(AdoptBackground(pref, local), (ConfigPatch{{"search.background", S("rain")}, {"backdrop.dim", int64_t{40}}}));
  // A malformed pref changes nothing.
  EXPECT_TRUE(IncomingBackground(seen, "{oops", local).empty());
}

namespace veyra::sync::sim {
namespace {

// One device's new tab page as newtab_feature.cc runs it: config in memory, the two prefs, the observer.
class Page {
 public:
  explicit Page(Device& d) : d_(d) {
    d_.prefs().Register(kBackgroundPref, std::string());
    d_.prefs().Register(kBackgroundSeenPref, std::string());
    observer_ = d_.prefs().AddObserver([this](const std::string& key) {
      if (!writing_ && key == kBackgroundPref) Apply(false);
    });
  }
  ~Page() { d_.prefs().RemoveObserver(observer_); }
  // newtab.setConfig from the user.
  void Set(ConfigPatch patch) {
    ASSERT_TRUE(ValidatePatch(patch, nullptr));
    const Config before = config;
    for (const auto& [k, v] : patch) config[k] = v;
    const bool was_on = std::get<bool>(before.at(kSyncBackgroundKey));
    const bool on = std::get<bool>(config.at(kSyncBackgroundKey));
    if (!on) return;
    if (!was_on) {
      if (!d_.prefs().GetString(kBackgroundPref).empty()) {
        Apply(true);
      } else if (auto json = OutgoingBackground("", SyncedFieldsOf(config), config, config)) {
        Write(*json);
      }
      return;
    }
    ConfigPatch changed;
    for (const auto& [k, v] : patch) {
      if (IsSyncedBackgroundKey(k)) changed.emplace(k, v);
    }
    if (auto json = OutgoingBackground(d_.prefs().GetString(kBackgroundSeenPref), changed, before, config)) {
      Write(*json);
    }
  }
  std::string Get(const char* key) const { return std::get<std::string>(config.at(key)); }
  int64_t GetInt(const char* key) const { return std::get<int64_t>(config.at(key)); }

  Config config = DefaultConfig();

 private:
  void Write(const std::string& json) {
    writing_ = true;
    d_.prefs().Set(kBackgroundPref, json);
    writing_ = false;
    d_.prefs().Set(kBackgroundSeenPref, json);
  }
  void Apply(bool adopt) {
    if (!std::get<bool>(config.at(kSyncBackgroundKey))) return;
    const std::string pref = d_.prefs().GetString(kBackgroundPref);
    const ConfigPatch patch = adopt ? AdoptBackground(pref, config)
                                    : IncomingBackground(d_.prefs().GetString(kBackgroundSeenPref), pref, config);
    for (const auto& [k, v] : patch) config[k] = v;
    d_.prefs().Set(kBackgroundSeenPref, pref);
  }
  Device& d_;
  int observer_ = 0;
  bool writing_ = false;
};

TEST(NewtabBackgroundSync, TwoDevicesThroughTheSettingsCollection) {
  SeedIdsForTesting(777);
  int64_t now = 1'800'000'000'000;
  FakeServer server;
  server.set_clock(&now);
  std::vector<std::unique_ptr<Device>> devices;
  for (int i = 0; i < 2; ++i) devices.push_back(std::make_unique<Device>(i, &server, &now, 0));
  Page pc(*devices[0]);
  Page mac(*devices[1]);
  for (auto& d : devices) d->StartAll();
  ASSERT_TRUE(Settle(devices));
  // Nothing was changed yet: nothing is uploaded (a new device never overwrites the account's choice).
  EXPECT_FALSE(server.Records("settings").count(kBackgroundPref));

  // The PC picks a scene and dims it: the Mac follows.
  pc.Set({{"search.background", S("rain")}});
  now += 1000;
  pc.Set({{"backdrop.dim", int64_t{25}}});
  ASSERT_TRUE(Settle(devices));
  EXPECT_EQ(mac.Get("search.background"), "rain");
  EXPECT_EQ(mac.GetInt("backdrop.dim"), 25);
  EXPECT_FALSE(server.Records("settings").count(kBackgroundSeenPref));

  // The Mac uses its own picture: the PC keeps the scene. A later dim change on the Mac still reaches the PC,
  // and the Mac's picture stays.
  now += 1000;
  mac.Set({{"search.background", S("image")}});
  ASSERT_TRUE(Settle(devices));
  EXPECT_EQ(pc.Get("search.background"), "rain");
  now += 1000;
  mac.Set({{"backdrop.dim", int64_t{10}}});
  ASSERT_TRUE(Settle(devices));
  EXPECT_EQ(pc.GetInt("backdrop.dim"), 10);
  EXPECT_EQ(mac.Get("search.background"), "image");

  // The Mac turns the switch off: the PC's next choice does not reach it, and its own does not go out.
  now += 1000;
  mac.Set({{kSyncBackgroundKey, ConfigValue(false)}});
  now += 1000;
  pc.Set({{"search.background", S("aurora")}});
  ASSERT_TRUE(Settle(devices));
  EXPECT_EQ(mac.Get("search.background"), "image");
  now += 1000;
  mac.Set({{"clock.background", S("ocean")}});
  ASSERT_TRUE(Settle(devices));
  EXPECT_EQ(pc.Get("clock.background"), "dusk");

  // Turning it on again takes the account's background.
  now += 1000;
  mac.Set({{kSyncBackgroundKey, ConfigValue(true)}});
  EXPECT_EQ(mac.Get("search.background"), "aurora");
  EXPECT_EQ(mac.Get("clock.background"), "dusk");

  // Concurrent choices: the later one wins on both. (Pump: each device stamps its change when it is made, as the
  // app's UI thread does, not when the simulation next syncs.)
  devices[1]->online = false;
  now += 1000;
  mac.Set({{"minimal.background", S("plum")}});
  devices[1]->Pump();
  now += 5000;
  pc.Set({{"minimal.background", S("sage")}});
  devices[0]->Pump();
  devices[1]->online = true;
  ASSERT_TRUE(Settle(devices));
  EXPECT_EQ(pc.Get("minimal.background"), "sage");
  EXPECT_EQ(mac.Get("minimal.background"), "sage");
}

}  // namespace
}  // namespace veyra::sync::sim
