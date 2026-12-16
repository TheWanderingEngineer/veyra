// Covers: KEY-002 (custom shortcuts: storage per platform, rules, conflicts
// with other commands and reserved keys, applying them to the registry, the
// published table the macOS menu bar reads), KEY-001 (key strings per
// platform)

#include "app/services/commands/command_registry.h"
#include "app/services/commands/custom_shortcuts.h"
#include "app/services/commands/shortcut_table.h"
#include "app/features/sync/collections/core/settings_sync.h"
#include "app/services/prefs/prefs.h"

#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::commands {
namespace {

constexpr Platform kWin = Platform::kWindows;
constexpr Platform kMac = Platform::kMac;

Chord C(int key, uint8_t mods) { return Chord{key, mods}; }
Chord P(const char* text, Platform p) { return *ParseChord(text, p); }

CommandSpec Spec(std::string id, std::vector<std::string> keys, bool page_first = false) {
  CommandSpec s;
  s.id = std::move(id);
  s.title = s.id;
  s.category = "Test";
  s.keys = std::move(keys);
  s.page_first = page_first;
  return s;
}

TEST(CommandsKeys, SpecRoundTripsOnBothPlatforms) {
  for (const char* text : {"Ctrl+Alt+Shift+T", "Alt+D", "F6", "Shift+F5", "Ctrl+=", "Ctrl+-", "Ctrl+,",
                           "Ctrl+.", "Ctrl+/", "Ctrl+[", "Ctrl+]", "Ctrl+PageUp", "Ctrl+Shift+Tab", "Esc",
                           "Ctrl+NumpadPlus", "Ctrl+Numpad0", "Alt+Left", "Ctrl+Enter", "Ctrl+Space"}) {
    const Chord c = P(text, kWin);
    EXPECT_EQ(ChordSpec(c, kWin), text);
    EXPECT_EQ(ParseChord(ChordSpec(c, kWin), kWin), c) << text;
  }
  for (const char* text : {"Cmd+T", "Ctrl+Cmd+F", "Alt+Cmd+I", "Shift+Cmd+[", "Ctrl+Tab", "Cmd+,"}) {
    const Chord c = P(text, kMac);
    EXPECT_EQ(ParseChord(ChordSpec(c, kMac), kMac), c) << text;
  }
  EXPECT_EQ(ChordSpec(C('T', kMeta | kShift), kMac), "Shift+Cmd+T");
  // Cmd does not exist on Windows; unknown keys have no spec.
  EXPECT_EQ(ChordSpec(C('T', kMeta), kWin), "");
  EXPECT_EQ(ChordSpec(C(0x2D /* Insert */, kCtrl), kWin), "");
  EXPECT_EQ(ChordSpec(Chord(), kWin), "");
}

TEST(CommandsKeys, DisplayOrderPerPlatform) {
  // Windows: Ctrl, Alt, Shift. macOS: Apple order ⌃⌥⇧⌘.
  EXPECT_EQ(FormatChord(C('N', kCtrl | kAlt | kShift), kWin), "Ctrl+Alt+Shift+N");
  EXPECT_EQ(FormatChord(C('N', kMeta | kAlt | kShift | kCtrl), kMac), "⌃⌥⇧⌘N");
  EXPECT_EQ(FormatChord(C(vk::kOem4, kMeta | kShift), kMac), "⇧⌘[");
}

TEST(CommandsKeys, AriaForm) {
  EXPECT_EQ(AriaChord(C('T', kCtrl | kShift), kWin), "Control+Shift+T");
  EXPECT_EQ(AriaChord(C('T', kMeta | kShift), kMac), "Shift+Meta+T");
  EXPECT_EQ(AriaChord(C(vk::kLeft, kAlt), kWin), "Alt+ArrowLeft");
  EXPECT_EQ(AriaChord(C(vk::kOemComma, kCtrl | kShift), kWin), "Control+Shift+Comma");
  EXPECT_EQ(AriaChord(C(vk::kF1 + 10, 0), kWin), "F11");
  EXPECT_EQ(AriaChord(C(vk::kEscape, 0), kWin), "Escape");
}

TEST(CommandsKeys, BindableAndModifierKeys) {
  EXPECT_TRUE(IsBindableKey('K'));
  EXPECT_TRUE(IsBindableKey('7'));
  EXPECT_TRUE(IsBindableKey(vk::kF1 + 23));
  EXPECT_TRUE(IsBindableKey(vk::kOem6));
  EXPECT_FALSE(IsBindableKey(0x2D));   // Insert
  EXPECT_FALSE(IsBindableKey(0xC0));   // ` (no name)
  EXPECT_FALSE(IsBindableKey(0x11));   // Ctrl itself
  EXPECT_TRUE(IsModifierKey(0x10));
  EXPECT_TRUE(IsModifierKey(0x11));
  EXPECT_TRUE(IsModifierKey(0x12));
  EXPECT_TRUE(IsModifierKey(0x5B));
  EXPECT_TRUE(IsModifierKey(0xA2));
  EXPECT_FALSE(IsModifierKey('A'));
}

TEST(CommandsCustom, ParseAndSerialize) {
  CustomShortcuts s = CustomShortcuts::Parse("tab.new=Ctrl+K Ctrl+Alt+Shift+N\ntab.sleep=\n", kWin);
  ASSERT_NE(s.Find("tab.new"), nullptr);
  EXPECT_EQ(*s.Find("tab.new"), (std::vector<Chord>{C('K', kCtrl), C('N', kCtrl | kAlt | kShift)}));
  ASSERT_NE(s.Find("tab.sleep"), nullptr);
  EXPECT_TRUE(s.Find("tab.sleep")->empty());  // No shortcut at all.
  EXPECT_EQ(s.Find("tab.close"), nullptr);     // Its defaults.
  // Sorted by id, stable.
  EXPECT_EQ(s.Serialize(kWin), "tab.new=Ctrl+K Ctrl+Alt+Shift+N\ntab.sleep=\n");
  EXPECT_EQ(CustomShortcuts::Parse(s.Serialize(kWin), kWin).Serialize(kWin), s.Serialize(kWin));
}

TEST(CommandsCustom, ParseDropsBadInput) {
  const CustomShortcuts s = CustomShortcuts::Parse(
      "  tab.new = Ctrl+K  bogus Ctrl+K \r\n"  // spaces, a bad key, a duplicate
      "Bad Id=Ctrl+J\n"                         // invalid id
      "noequals\n"
      "tab.new=Ctrl+L\n"                        // second line for the same id: ignored
      "page.find=Cmd+F\n"                       // Cmd on Windows
      "a.b=Ctrl+1 Ctrl+2 Ctrl+3 Ctrl+4 Ctrl+5\n",  // too many keys: the first four
      kWin);
  ASSERT_NE(s.Find("tab.new"), nullptr);
  EXPECT_EQ(*s.Find("tab.new"), (std::vector<Chord>{C('K', kCtrl)}));
  EXPECT_EQ(s.entries().size(), 2u);
  EXPECT_EQ(s.Find("page.find"), nullptr);  // No key readable: its defaults.
  EXPECT_EQ(s.Find("a.b")->size(), kMaxKeysPerCommand);
  // Huge or empty values.
  EXPECT_TRUE(CustomShortcuts::Parse("", kWin).empty());
  EXPECT_TRUE(CustomShortcuts::Parse(std::string(kMaxShortcutsPrefBytes * 2, '\n'), kWin).empty());
}

TEST(CommandsCustom, PerPlatformKeys) {
  // The same stored text means different keys per platform; Cmd only parses on macOS.
  const CustomShortcuts mac = CustomShortcuts::Parse("tab.new=Cmd+K\n", kMac);
  EXPECT_EQ(*mac.Find("tab.new"), (std::vector<Chord>{C('K', kMeta)}));
  EXPECT_EQ(mac.Serialize(kMac), "tab.new=Cmd+K\n");
  EXPECT_STREQ(ShortcutsPrefFor(kMac), "shortcuts.mac");
  EXPECT_STREQ(ShortcutsPrefFor(kWin), "shortcuts.win");
}

TEST(CommandsCustom, SetAndReset) {
  CustomShortcuts s;
  EXPECT_TRUE(s.Set("tab.new", {C('K', kCtrl), C('K', kCtrl)}));
  EXPECT_EQ(s.Find("tab.new")->size(), 1u);
  EXPECT_FALSE(s.Set("Bad id", {}));
  EXPECT_FALSE(s.Set("tab.new", std::vector<Chord>(kMaxKeysPerCommand + 1, C('K', kCtrl))));
  EXPECT_FALSE(s.Set("tab.new", {Chord()}));
  EXPECT_TRUE(s.Set("tab.close", {}));
  s.Reset("tab.new");
  EXPECT_EQ(s.Find("tab.new"), nullptr);
  EXPECT_NE(s.Find("tab.close"), nullptr);
  s.Clear();
  EXPECT_TRUE(s.empty());
}

TEST(CommandsCustom, RulesOnWindows) {
  EXPECT_EQ(CheckUserChord(P("Ctrl+K", kWin), kWin), ChordCheck::kOk);
  EXPECT_EQ(CheckUserChord(P("Alt+K", kWin), kWin), ChordCheck::kOk);
  EXPECT_EQ(CheckUserChord(P("F7", kWin), kWin), ChordCheck::kOk);
  EXPECT_EQ(CheckUserChord(P("Shift+F7", kWin), kWin), ChordCheck::kOk);
  EXPECT_EQ(CheckUserChord(P("Ctrl+Alt+Shift+Left", kWin), kWin), ChordCheck::kOk);
  // Typing keys never alone (text fields keep them).
  for (const char* text : {"K", "Shift+K", "7", "Space", "Enter", "Left", "Shift+Left", "Backspace", "/", "Esc",
                           "Tab", "Shift+Tab", "Home", "Delete"}) {
    EXPECT_EQ(CheckUserChord(P(text, kWin), kWin), ChordCheck::kNeedsModifier) << text;
  }
  // The OS and text editing.
  for (const char* text : {"Alt+Tab", "Ctrl+Esc", "Ctrl+Shift+Esc", "Alt+F4", "Alt+Space", "Ctrl+C", "Ctrl+V",
                           "Ctrl+X", "Ctrl+A", "Ctrl+Z", "Ctrl+Y", "Ctrl+Shift+Z", "Ctrl+Backspace", "Ctrl+Left",
                           "Ctrl+Shift+Right", "Ctrl+Home", "Ctrl+Alt+Delete"}) {
    EXPECT_EQ(CheckUserChord(P(text, kWin), kWin), ChordCheck::kReserved) << text;
    EXPECT_FALSE(ReservedReason(P(text, kWin), kWin).empty()) << text;
  }
  EXPECT_EQ(ReservedReason(P("Ctrl+K", kWin), kWin), "");
  EXPECT_EQ(CheckUserChord(C(0x2D, kCtrl), kWin), ChordCheck::kUnsupportedKey);
  EXPECT_EQ(CheckUserChord(C('K', kMeta), kWin), ChordCheck::kUnsupportedKey);  // The Windows key.
}

TEST(CommandsCustom, RulesOnMac) {
  EXPECT_EQ(CheckUserChord(P("Cmd+K", kMac), kMac), ChordCheck::kOk);
  EXPECT_EQ(CheckUserChord(P("Ctrl+Shift+K", kMac), kMac), ChordCheck::kOk);
  EXPECT_EQ(CheckUserChord(P("Cmd+Alt+K", kMac), kMac), ChordCheck::kOk);
  EXPECT_EQ(CheckUserChord(P("F5", kMac), kMac), ChordCheck::kOk);
  // Option alone types characters on macOS (Option+E, Option+2).
  EXPECT_EQ(CheckUserChord(P("Alt+E", kMac), kMac), ChordCheck::kNeedsModifier);
  EXPECT_EQ(CheckUserChord(P("Alt+Shift+2", kMac), kMac), ChordCheck::kNeedsModifier);
  EXPECT_EQ(CheckUserChord(P("K", kMac), kMac), ChordCheck::kNeedsModifier);
  for (const char* text : {"Cmd+Tab", "Cmd+Space", "Ctrl+Space", "Cmd+Q", "Cmd+H", "Cmd+M", "Cmd+Shift+4",
                           "Cmd+Alt+Esc", "Cmd+C", "Cmd+V", "Cmd+Z", "Cmd+Shift+Z", "Cmd+Left", "Ctrl+A", "Ctrl+E",
                           "Ctrl+K", "Ctrl+Left", "Ctrl+Cmd+Q"}) {
    EXPECT_EQ(CheckUserChord(P(text, kMac), kMac), ChordCheck::kReserved) << text;
  }
}

TEST(CommandsCustom, ApplyReplacesDefaults) {
  Registry r(kWin);
  r.Add(Spec("tab.new", {"Mod+T"}), "window");
  r.Add(Spec("tab.close", {"Mod+W"}), "window");
  r.Add(Spec("page.find", {"Mod+F"}, /*page_first=*/true), "window");
  r.Add(Spec("tab.sleep", {}), "window");
  CustomShortcuts custom;
  custom.Set("tab.sleep", {P("Ctrl+Shift+S", kWin)});
  custom.Set("tab.close", {});
  custom.Set("page.find", {P("Ctrl+Shift+F", kWin), P("F3", kWin)});
  custom.Set("unknown.cmd", {P("Ctrl+J", kWin)});  // Ignored.
  r.ApplyCustom(custom);
  EXPECT_EQ(r.Match(P("Ctrl+Shift+S", kWin))->spec.id, "tab.sleep");
  EXPECT_TRUE(r.Find("tab.sleep")->custom);
  EXPECT_TRUE(r.Find("tab.sleep")->default_chords.empty());
  EXPECT_EQ(r.Match(P("Ctrl+W", kWin)), nullptr);  // Removed.
  EXPECT_EQ(r.Find("tab.close")->default_chords, (std::vector<Chord>{P("Ctrl+W", kWin)}));
  EXPECT_EQ(r.Match(P("Ctrl+F", kWin)), nullptr);  // Replaced.
  EXPECT_EQ(r.Match(P("F3", kWin))->spec.id, "page.find");
  EXPECT_EQ(r.ShortcutText(*r.Find("page.find")), "Ctrl+Shift+F");
  EXPECT_FALSE(r.Find("tab.new")->custom);
  EXPECT_EQ(r.Match(P("Ctrl+T", kWin))->spec.id, "tab.new");
  EXPECT_EQ(r.Match(P("Ctrl+J", kWin)), nullptr);
}

TEST(CommandsCustom, CustomKeyWinsOverAnotherDefault) {
  Registry r(kWin);
  r.Add(Spec("tab.new", {"Mod+T"}), "window");
  r.Add(Spec("tab.duplicate", {}), "window");
  CustomShortcuts custom;
  custom.Set("tab.duplicate", {P("Ctrl+T", kWin)});
  r.ApplyCustom(custom);
  EXPECT_EQ(r.Match(P("Ctrl+T", kWin))->spec.id, "tab.duplicate");
  EXPECT_TRUE(r.Find("tab.new")->chords.empty());
  EXPECT_TRUE(r.conflicts().empty());
}

TEST(CommandsCustom, TwoCustomCommandsWithOneKey) {
  // Two devices bound the same key to different commands at once: the first in registry order keeps it.
  Registry r(kWin);
  r.Add(Spec("a.one", {}), "window");
  r.Add(Spec("a.two", {}), "window");
  CustomShortcuts custom;
  custom.Set("a.two", {P("Ctrl+K", kWin)});
  custom.Set("a.one", {P("Ctrl+K", kWin)});
  r.ApplyCustom(custom);
  EXPECT_EQ(r.Match(P("Ctrl+K", kWin))->spec.id, "a.one");
  ASSERT_EQ(r.conflicts().size(), 1u);
  EXPECT_EQ(r.conflicts()[0].first, "a.one");
  EXPECT_EQ(r.conflicts()[0].second, "a.two");
}

TEST(CommandsCustom, EmptyCustomChangesNothing) {
  Registry r(kMac);
  r.Add(Spec("tab.new", {"Mod+T"}), "window");
  r.ApplyCustom(CustomShortcuts());
  EXPECT_FALSE(r.Find("tab.new")->custom);
  EXPECT_EQ(r.Match(P("Cmd+T", kMac))->spec.id, "tab.new");
}

TEST(CommandsCustom, StoredInPrefsAndSyncedPerPlatform) {
  // Both platforms' keys sync (each device applies its own and passes the other on); recents stay local.
  EXPECT_TRUE(sync::IsSyncedSettingKey(kShortcutsWinPref));
  EXPECT_TRUE(sync::IsSyncedSettingKey(kShortcutsMacPref));
  EXPECT_FALSE(sync::IsSyncedSettingKey("palette.recentCommands"));
  prefs::Prefs p;
  p.Load(":memory:");
  p.Register(kShortcutsWinPref, std::string());
  p.Register(kShortcutsMacPref, std::string());
  CustomShortcuts win;
  win.Set("tab.new", {P("Ctrl+K", kWin)});
  ASSERT_TRUE(p.Set(kShortcutsWinPref, win.Serialize(kWin)));
  CustomShortcuts mac;
  mac.Set("tab.new", {P("Cmd+K", kMac)});
  ASSERT_TRUE(p.Set(kShortcutsMacPref, mac.Serialize(kMac)));
  const CustomShortcuts back = CustomShortcuts::Parse(p.GetString(ShortcutsPrefFor(kWin)), kWin);
  EXPECT_EQ(*back.Find("tab.new"), (std::vector<Chord>{C('K', kCtrl)}));
  // The Mac's value read on Windows: Cmd does not parse there, so it never applies.
  EXPECT_EQ(CustomShortcuts::Parse(p.GetString(kShortcutsMacPref), kWin).Find("tab.new"), nullptr);
  p.Shutdown();
}

TEST(CommandsTable, PublishesAndNotifiesOnChangeOnly) {
  ResetShortcutTableForTest();
  EXPECT_EQ(ShortcutFor("tab.new"), "");
  int calls = 0;
  const int id = AddShortcutsObserver([&] { ++calls; });
  Registry r(kMac);
  r.Add(Spec("tab.new", {"Mod+T"}), "window");
  r.Add(Spec("tab.sleep", {}), "window");
  PublishShortcuts(r);
  EXPECT_EQ(calls, 1);
  EXPECT_EQ(ShortcutFor("tab.new"), "⌘T");
  EXPECT_EQ(ShortcutsFor("tab.new"), (std::vector<Chord>{C('T', kMeta)}));
  EXPECT_EQ(ShortcutFor("tab.sleep"), "");
  EXPECT_TRUE(ShortcutsFor("nope").empty());
  EXPECT_TRUE(IsPublishedCommand("tab.new"));
  EXPECT_TRUE(IsPublishedCommand("tab.sleep"));  // A command without keys (the menu shows none).
  EXPECT_FALSE(IsPublishedCommand("nope"));      // No command (the menu keeps its own key).
  PublishShortcuts(r);  // The same table: no notification.
  EXPECT_EQ(calls, 1);
  Registry r2(kMac);
  r2.Add(Spec("tab.new", {"Mod+T"}), "window");
  CustomShortcuts custom;
  custom.Set("tab.new", {P("Cmd+K", kMac)});
  r2.ApplyCustom(custom);
  PublishShortcuts(r2);
  EXPECT_EQ(calls, 2);
  EXPECT_EQ(ShortcutFor("tab.new"), "⌘K");
  RemoveShortcutsObserver(id);
  Registry r3(kMac);
  PublishShortcuts(r3);
  EXPECT_EQ(calls, 2);
  EXPECT_EQ(ShortcutFor("tab.new"), "");
  EXPECT_FALSE(IsPublishedCommand("tab.new"));
  EXPECT_FALSE(ShortcutRecordingActive());
  SetShortcutRecordingActive(true);
  EXPECT_TRUE(ShortcutRecordingActive());
  ResetShortcutTableForTest();
  EXPECT_FALSE(ShortcutRecordingActive());
}

}  // namespace
}  // namespace veyra::commands
