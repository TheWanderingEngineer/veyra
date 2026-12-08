// Covers: AMB-004 (mix text form, presets, names, saved mixes in SQLite),
// AMB-007 (sleep timer plan), AMB-008 (ducking state machine), AMB-012
// (only named mixes are stored), ARC-020 (migrations)

#include "app/features/ambient/core/ambient_model.h"

#include <string>

#include "app/features/ambient/core/ambient_store.h"
#include "app/features/ambient/core/sounds.h"
#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::ambient {
namespace {

using Action = Ducker::Action;

TEST(AmbientModel, MixRoundTrip) {
  Mix mix;
  mix.master = 0.75f;
  mix.layers = {{"rain", 0.6f}, {"wind", 0.3f}};
  const std::string text = SerializeMix(mix);
  EXPECT_EQ(text, "master=0.75;rain=0.60;wind=0.30");
  const std::optional<Mix> back = ParseMix(text);
  ASSERT_TRUE(back);
  EXPECT_EQ(*back, mix);
}

TEST(AmbientModel, ParseMixCleansInput) {
  const std::optional<Mix> m =
      ParseMix(" master = 2 ; rain=0.5;rain=0.9; birds=0.4; wind=0; fire=1.5 ;; ");
  ASSERT_TRUE(m);
  EXPECT_EQ(m->master, 1.0f);
  ASSERT_EQ(m->layers.size(), 2u);
  EXPECT_EQ(m->layers[0], (MixLayer{"rain", 0.5f}));
  EXPECT_EQ(m->layers[1], (MixLayer{"fire", 1.0f}));
  EXPECT_FALSE(ParseMix(""));                    // No master.
  EXPECT_FALSE(ParseMix("rain=0.5"));            // No master.
  EXPECT_FALSE(ParseMix("master=x;rain=0.5"));   // Not a number.
  EXPECT_FALSE(ParseMix("master=-1"));           // Signs are not allowed.
  EXPECT_FALSE(ParseMix("master=0.5;rain"));     // No value.
  EXPECT_FALSE(ParseMix(std::string(2000, 'a')));
  // At most kMaxLayers.
  std::string many = "master=1";
  for (const SoundInfo& s : Catalog()) many += std::string(";") + s.id + "=0.5";
  EXPECT_EQ(ParseMix(many)->layers.size(), kMaxLayers);
}

TEST(AmbientModel, PresetsAreValid) {
  ASSERT_GE(Presets().size(), 4u);
  for (const char* id : {"focus", "rainy-night", "deep-sleep", "cozy-fireplace"}) {
    const Preset* p = FindPreset(id);
    ASSERT_NE(p, nullptr) << id;
    EXPECT_FALSE(p->mix.empty());
    EXPECT_EQ(NormalizeMix(p->mix), p->mix) << id;  // Stored form is canonical.
    EXPECT_TRUE(IsValidDefaultMix(id));
  }
  EXPECT_EQ(FindPreset("nope"), nullptr);
}

TEST(AmbientModel, DefaultMixValues) {
  EXPECT_TRUE(IsValidDefaultMix("focus"));
  EXPECT_TRUE(IsValidDefaultMix("mix:12"));
  EXPECT_FALSE(IsValidDefaultMix("mix:0"));
  EXPECT_FALSE(IsValidDefaultMix("mix:012"));
  EXPECT_FALSE(IsValidDefaultMix("mix:"));
  EXPECT_FALSE(IsValidDefaultMix("mix:1a"));
  EXPECT_FALSE(IsValidDefaultMix("Focus"));
  EXPECT_FALSE(IsValidDefaultMix(""));
}

TEST(AmbientModel, MixNames) {
  EXPECT_EQ(CleanMixName("  Rainy\tnight  "), "Rainy night");
  EXPECT_EQ(CleanMixName("a\nb"), "a b");
  EXPECT_EQ(CleanMixName("   "), "");
  const std::string long_name(100, 'x');
  EXPECT_EQ(CleanMixName(long_name).size(), kMaxMixNameBytes);
  // UTF-8 is never cut in the middle of a character.
  std::string umlauts;
  for (int i = 0; i < 40; ++i) umlauts += "\xC3\xA4";  // "ä" x 40 = 80 bytes.
  const std::string cut = CleanMixName(umlauts);
  EXPECT_LE(cut.size(), kMaxMixNameBytes);
  EXPECT_EQ(cut.size() % 2, 0u);
}

TEST(AmbientModel, DuckModeNames) {
  for (DuckMode m : {DuckMode::kDuck, DuckMode::kPause, DuckMode::kIgnore}) {
    EXPECT_EQ(ParseDuckMode(DuckModeName(m)), m);
  }
  EXPECT_FALSE(ParseDuckMode("Duck"));
  EXPECT_FALSE(ParseDuckMode(""));
}

TEST(AmbientDucker, DuckModeLowersAndRestores) {
  Ducker d;
  EXPECT_EQ(d.Configure(DuckMode::kDuck, 20, true), Action::kNone);
  EXPECT_EQ(d.gain(), 1.0f);
  EXPECT_EQ(d.SetOtherAudio(true, true), Action::kGain);
  EXPECT_FLOAT_EQ(d.gain(), 0.2f);
  EXPECT_TRUE(d.ducked());
  EXPECT_EQ(d.SetOtherAudio(true, true), Action::kNone);  // No change.
  EXPECT_EQ(d.SetOtherAudio(false, true), Action::kGain);
  EXPECT_EQ(d.gain(), 1.0f);
  EXPECT_FALSE(d.ducked());
  // The level is configurable and clamped.
  d.SetOtherAudio(true, true);
  EXPECT_EQ(d.Configure(DuckMode::kDuck, 500, true), Action::kGain);
  EXPECT_FLOAT_EQ(d.gain(), 0.8f);
  EXPECT_EQ(d.Configure(DuckMode::kDuck, 0, true), Action::kGain);
  EXPECT_EQ(d.gain(), 0.0f);
}

TEST(AmbientDucker, PauseModePausesAndResumes) {
  Ducker d;
  d.Configure(DuckMode::kPause, 20, true);
  EXPECT_EQ(d.SetOtherAudio(true, true), Action::kPause);
  EXPECT_TRUE(d.paused_by_ducking());
  EXPECT_EQ(d.gain(), 1.0f);  // Pausing, not lowering.
  EXPECT_EQ(d.SetOtherAudio(false, false), Action::kResume);
  EXPECT_FALSE(d.paused_by_ducking());
  // Not playing: nothing to pause, nothing to resume.
  EXPECT_EQ(d.SetOtherAudio(true, false), Action::kNone);
  EXPECT_EQ(d.SetOtherAudio(false, false), Action::kNone);
}

TEST(AmbientDucker, UserActionWins) {
  Ducker d;
  d.Configure(DuckMode::kPause, 20, true);
  EXPECT_EQ(d.SetOtherAudio(true, true), Action::kPause);
  // The user presses play while the tab still plays: no automatic pause or
  // resume until the tab's sound stops and starts again.
  d.OnUserAction();
  EXPECT_FALSE(d.paused_by_ducking());
  EXPECT_EQ(d.SetOtherAudio(false, true), Action::kNone);
  EXPECT_EQ(d.SetOtherAudio(true, true), Action::kPause);
}

TEST(AmbientDucker, ModeChangeGivesTheSoundBack) {
  Ducker d;
  d.Configure(DuckMode::kPause, 20, true);
  d.SetOtherAudio(true, true);
  ASSERT_TRUE(d.paused_by_ducking());
  EXPECT_EQ(d.Configure(DuckMode::kIgnore, 20, false), Action::kResume);
  EXPECT_EQ(d.gain(), 1.0f);
  // Back to pause mode while the tab still plays: paused again.
  EXPECT_EQ(d.Configure(DuckMode::kPause, 20, true), Action::kPause);
  // Duck mode: playing again, lowered.
  EXPECT_EQ(d.Configure(DuckMode::kDuck, 30, false), Action::kResume);
  EXPECT_FLOAT_EQ(d.gain(), 0.3f);
  EXPECT_EQ(d.Configure(DuckMode::kIgnore, 30, true), Action::kGain);
  EXPECT_EQ(d.gain(), 1.0f);
}

TEST(AmbientTimer, PlanFadesOutBeforeTheEnd) {
  TimerPlan p = PlanTimer(1000, 30 * 60000, 30000);
  EXPECT_EQ(p.end_ms, 1000 + 30 * 60000);
  EXPECT_EQ(p.fade_ms, 30000);
  EXPECT_EQ(p.fade_start_ms, p.end_ms - 30000);
  // A timer shorter than the fade fades over all of it.
  p = PlanTimer(0, 3000, 5000);
  EXPECT_EQ(p.fade_ms, 3000);
  EXPECT_EQ(p.fade_start_ms, 0);
  p = PlanTimer(0, -5, 1000);
  EXPECT_EQ(p.end_ms, 0);
  EXPECT_EQ(p.fade_ms, 0);
}

// --------------------------------------------------------------------------
// Saved mixes (ambient.db).

std::unique_ptr<db::Database> OpenMigrated() {
  auto db = db::Database::Open(":memory:");
  EXPECT_TRUE(db);
  std::string error;
  EXPECT_TRUE(db->Migrate(Migrations(), &error)) << error;
  return db;
}

Mix RainMix() {
  Mix m;
  m.layers = {{"rain", 0.7f}, {"wind", 0.2f}};
  m.master = 0.8f;
  return m;
}

TEST(AmbientStore, SaveListRenameDelete) {
  auto db = OpenMigrated();
  EXPECT_TRUE(ListMixes(*db).empty());
  SaveResult a = SaveMix(*db, "  Rainy  evening ", RainMix());
  ASSERT_EQ(a.error, StoreError::kNone);
  EXPECT_EQ(a.saved.name, "Rainy evening");
  EXPECT_GT(a.saved.id, 0);
  Mix fire;
  fire.layers = {{"fire", 0.6f}};
  SaveResult b = SaveMix(*db, "Cabin", fire);
  ASSERT_EQ(b.error, StoreError::kNone);
  auto list = ListMixes(*db);
  ASSERT_EQ(list.size(), 2u);
  EXPECT_EQ(list[0].name, "Cabin");  // By name.
  EXPECT_EQ(list[1].mix, RainMix());

  // Same name (any case): replaced, same id.
  SaveResult again = SaveMix(*db, "rainy EVENING", fire);
  ASSERT_EQ(again.error, StoreError::kNone);
  EXPECT_EQ(again.saved.id, a.saved.id);
  EXPECT_EQ(ListMixes(*db).size(), 2u);

  SaveResult renamed = RenameMix(*db, b.saved.id, "Log cabin");
  ASSERT_EQ(renamed.error, StoreError::kNone);
  EXPECT_EQ(renamed.saved.name, "Log cabin");
  EXPECT_EQ(RenameMix(*db, 999, "x").error, StoreError::kNotFound);
  EXPECT_EQ(RenameMix(*db, b.saved.id, "   ").error, StoreError::kInvalid);
  // Renaming onto another mix's name replaces that one.
  ASSERT_EQ(RenameMix(*db, b.saved.id, "Rainy evening").error, StoreError::kNone);
  list = ListMixes(*db);
  ASSERT_EQ(list.size(), 1u);
  EXPECT_EQ(list[0].id, b.saved.id);

  EXPECT_EQ(DeleteMix(*db, b.saved.id), StoreError::kNone);
  EXPECT_EQ(DeleteMix(*db, b.saved.id), StoreError::kNotFound);
  EXPECT_TRUE(ListMixes(*db).empty());
}

TEST(AmbientStore, RefusesEmptyAndTooMany) {
  auto db = OpenMigrated();
  EXPECT_EQ(SaveMix(*db, "", RainMix()).error, StoreError::kInvalid);
  EXPECT_EQ(SaveMix(*db, "Empty", Mix{}).error, StoreError::kInvalid);
  for (size_t i = 0; i < kMaxSavedMixes; ++i) {
    ASSERT_EQ(SaveMix(*db, "Mix " + std::to_string(i), RainMix()).error, StoreError::kNone);
  }
  EXPECT_EQ(SaveMix(*db, "One more", RainMix()).error, StoreError::kFull);
  // Replacing an existing one still works when full.
  EXPECT_EQ(SaveMix(*db, "Mix 3", RainMix()).error, StoreError::kNone);
}

TEST(AmbientStore, SkipsRowsThatNoLongerParse) {
  auto db = OpenMigrated();
  ASSERT_TRUE(db->Execute(
      "INSERT INTO mixes (name, spec, created_at, updated_at) VALUES "
      "('Broken', 'nonsense', 0, 0), ('Gone sounds', 'master=1;birds=0.5', 0, 0), "
      "('Fine', 'master=1;rain=0.5', 0, 0);"));
  auto list = ListMixes(*db);
  ASSERT_EQ(list.size(), 1u);
  EXPECT_EQ(list[0].name, "Fine");
}

TEST(AmbientStore, SchemaStoresNoListeningHistory) {
  // AMB-012: the database holds named mixes (no play times, counts or
  // durations) and the user's YouTube sources (ambient_youtube_test.cc).
  auto db = OpenMigrated();
  auto stmt = db->Prepare("SELECT name FROM pragma_table_info('mixes') ORDER BY cid;");
  ASSERT_TRUE(stmt);
  std::string columns;
  while (stmt->Step()) columns += stmt->ColumnText(0) + ",";
  EXPECT_EQ(columns, "id,name,spec,created_at,updated_at,");
  // mixes, yt_sources, and the sync of mixes (AMB-011): sync_items holds each mix's / source's synced record (the
  // same values as the rows) and sync_meta the account's profile id. Nothing about playback.
  auto tables = db->Prepare(
      "SELECT group_concat(name, ',') FROM (SELECT name FROM sqlite_master WHERE type = 'table' AND "
      "name NOT LIKE 'sqlite_%' ORDER BY name);");
  ASSERT_TRUE(tables && tables->Step());
  EXPECT_EQ(tables->ColumnText(0), "mixes,sync_items,sync_meta,yt_sources");
  auto sync_columns = db->Prepare("SELECT name FROM pragma_table_info('sync_items') ORDER BY cid;");
  ASSERT_TRUE(sync_columns);
  columns.clear();
  while (sync_columns->Step()) columns += sync_columns->ColumnText(0) + ",";
  EXPECT_EQ(columns, "item_id,record,local_id,base,");
}

}  // namespace
}  // namespace veyra::ambient
