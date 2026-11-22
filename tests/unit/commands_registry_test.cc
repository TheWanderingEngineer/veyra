// Covers: ARC-006 (one command registry), KEY-001 (default bindings, conflicts),
// KEY-003 (recent commands first)

#include "app/services/commands/command_registry.h"
#include "app/services/commands/recent_commands.h"

#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::commands {
namespace {

CommandSpec Spec(std::string id, std::vector<std::string> keys) {
  CommandSpec s;
  s.id = std::move(id);
  s.title = s.id;
  s.category = "Test";
  s.keys = std::move(keys);
  return s;
}

TEST(CommandsRegistry, AddFindAndMatch) {
  Registry r(Platform::kWindows);
  EXPECT_EQ(r.Add(Spec("tab.new", {"Mod+T"}), "window"), AddResult::kOk);
  EXPECT_EQ(r.Add(Spec("tab.reopenClosed", {"Mod+Shift+T"}), "session"), AddResult::kOk);
  ASSERT_NE(r.Find("tab.new"), nullptr);
  EXPECT_EQ(r.Find("tab.new")->owner, "window");
  EXPECT_EQ(r.Find("nope"), nullptr);
  const Command* m = r.Match(ChordFromEvent('T', true, false, false, false));
  ASSERT_NE(m, nullptr);
  EXPECT_EQ(m->spec.id, "tab.new");
  m = r.Match(ChordFromEvent('T', true, true, false, false));
  ASSERT_NE(m, nullptr);
  EXPECT_EQ(m->spec.id, "tab.reopenClosed");
  EXPECT_EQ(m->owner, "session");
  EXPECT_EQ(r.Match(ChordFromEvent('T', false, false, true, false)), nullptr);
  EXPECT_EQ(r.Match(Chord()), nullptr);
}

TEST(CommandsRegistry, SeveralBindingsPerCommand) {
  Registry r(Platform::kWindows);
  r.Add(Spec("location.focus", {"Mod+L", "Alt+D", "F6"}), "window");
  for (const Chord c : {ChordFromEvent('L', true, false, false, false),
                        ChordFromEvent('D', false, false, true, false),
                        ChordFromEvent(0x75, false, false, false, false)}) {
    const Command* m = r.Match(c);
    ASSERT_NE(m, nullptr);
    EXPECT_EQ(m->spec.id, "location.focus");
  }
  EXPECT_EQ(r.ShortcutText(*r.Find("location.focus")), "Ctrl+L");  // First wins.
}

TEST(CommandsRegistry, PlatformSpecificBindings) {
  CommandSpec history = Spec("history.open", {});
  history.win_keys = {"Ctrl+H"};
  history.mac_keys = {"Cmd+Y"};
  CommandSpec settings = Spec("settings.open", {});
  settings.mac_keys = {"Cmd+,"};  // Palette / menu only on Windows.

  Registry win(Platform::kWindows);
  win.Add(history, "history");
  win.Add(settings, "settings");
  EXPECT_EQ(win.ShortcutText(*win.Find("history.open")), "Ctrl+H");
  EXPECT_TRUE(win.Find("settings.open")->chords.empty());
  EXPECT_EQ(win.ShortcutText(*win.Find("settings.open")), "");

  Registry mac(Platform::kMac);
  mac.Add(history, "history");
  mac.Add(settings, "settings");
  EXPECT_EQ(mac.ShortcutText(*mac.Find("history.open")), "⌘Y");
  EXPECT_EQ(mac.ShortcutText(*mac.Find("settings.open")), "⌘,");
  // Ctrl+H means nothing on macOS (Cmd+H hides the app there).
  EXPECT_EQ(mac.Match(ChordFromEvent('H', true, false, false, false)), nullptr);
  EXPECT_NE(mac.Match(ChordFromEvent('Y', false, false, false, true)), nullptr);
}

TEST(CommandsRegistry, ConflictsKeepTheFirstBinding) {
  Registry r(Platform::kWindows);
  EXPECT_EQ(r.Add(Spec("a.first", {"Mod+K"}), "window"), AddResult::kOk);
  EXPECT_EQ(r.Add(Spec("b.second", {"Ctrl+K", "Ctrl+Shift+K"}), "feature"),
            AddResult::kConflict);
  ASSERT_EQ(r.conflicts().size(), 1u);
  EXPECT_EQ(r.conflicts()[0].first, "a.first");
  EXPECT_EQ(r.conflicts()[0].second, "b.second");
  EXPECT_EQ(r.Match(ChordFromEvent('K', true, false, false, false))->spec.id, "a.first");
  // The rest of the second command's bindings still work.
  EXPECT_EQ(r.Match(ChordFromEvent('K', true, true, false, false))->spec.id, "b.second");
  // "Mod+K" and "Cmd+K" collide on macOS only.
  Registry mac(Platform::kMac);
  mac.Add(Spec("a.first", {"Mod+K"}), "window");
  CommandSpec other = Spec("b.second", {"Ctrl+K"});
  other.mac_keys = {"Cmd+K"};
  EXPECT_EQ(mac.Add(other, "feature"), AddResult::kConflict);
  Registry win(Platform::kWindows);
  win.Add(Spec("a.first", {"Mod+K"}), "window");
  EXPECT_EQ(win.Add(Spec("b.second", {"Alt+K"}), "feature"), AddResult::kOk);
  EXPECT_TRUE(win.conflicts().empty());
}

TEST(CommandsRegistry, RejectsBadIdsDuplicatesAndShortcuts) {
  Registry r(Platform::kWindows);
  EXPECT_EQ(r.Add(Spec("", {}), "x"), AddResult::kInvalidId);
  EXPECT_EQ(r.Add(Spec("Tab.new", {}), "x"), AddResult::kInvalidId);
  EXPECT_EQ(r.Add(Spec("tab new", {}), "x"), AddResult::kInvalidId);
  EXPECT_EQ(r.Add(Spec("tab.", {}), "x"), AddResult::kInvalidId);
  EXPECT_EQ(r.Add(Spec(std::string(65, 'a'), {}), "x"), AddResult::kInvalidId);
  EXPECT_EQ(r.Add(Spec("tab.new", {"Mod+T"}), "x"), AddResult::kOk);
  EXPECT_EQ(r.Add(Spec("tab.new", {"Mod+Y"}), "y"), AddResult::kDuplicateId);
  EXPECT_EQ(r.Find("tab.new")->owner, "x");
  EXPECT_EQ(r.Add(Spec("tab.bad", {"Ctrl+Nope", "Ctrl+B"}), "x"), AddResult::kBadShortcut);
  ASSERT_NE(r.Find("tab.bad"), nullptr);
  EXPECT_EQ(r.Find("tab.bad")->chords.size(), 1u);
  ASSERT_EQ(r.bad_shortcuts().size(), 1u);
  EXPECT_EQ(r.bad_shortcuts()[0], "tab.bad: Ctrl+Nope");
  EXPECT_EQ(r.commands().size(), 2u);
}

TEST(CommandsRegistry, KeepsRegistrationOrder) {
  Registry r(Platform::kWindows);
  r.Add(Spec("b.two", {}), "w");
  r.Add(Spec("a.one", {}), "w");
  ASSERT_EQ(r.commands().size(), 2u);
  EXPECT_EQ(r.commands()[0].spec.id, "b.two");
  EXPECT_EQ(r.commands()[1].spec.id, "a.one");
}

TEST(CommandsRecent, MostRecentFirstWithoutDuplicates) {
  RecentCommands recent;
  EXPECT_TRUE(recent.Push("tab.new"));
  EXPECT_TRUE(recent.Push("window.new"));
  EXPECT_TRUE(recent.Push("tab.new"));
  ASSERT_EQ(recent.ids().size(), 2u);
  EXPECT_EQ(recent.ids()[0], "tab.new");
  EXPECT_EQ(recent.ids()[1], "window.new");
  EXPECT_EQ(recent.Serialize(), "tab.new,window.new");
  EXPECT_FALSE(recent.Push("not valid"));
  EXPECT_FALSE(recent.Push(""));
  recent.Remove("tab.new");
  EXPECT_EQ(recent.Serialize(), "window.new");
}

TEST(CommandsRecent, LimitDropsTheOldest) {
  RecentCommands recent;
  for (size_t i = 0; i < kMaxRecentCommands + 5; ++i) {
    recent.Push("cmd.n" + std::to_string(i));
  }
  ASSERT_EQ(recent.ids().size(), kMaxRecentCommands);
  EXPECT_EQ(recent.ids().front(), "cmd.n" + std::to_string(kMaxRecentCommands + 4));
  EXPECT_EQ(recent.ids().back(), "cmd.n5");
}

TEST(CommandsRecent, ParseIsDefensive) {
  EXPECT_TRUE(RecentCommands::Parse("").ids().empty());
  const RecentCommands r = RecentCommands::Parse("tab.new,,bad id,tab.new,window.new,");
  EXPECT_EQ(r.Serialize(), "tab.new,window.new");
  std::string many;
  for (int i = 0; i < 40; ++i) many += "c.x" + std::to_string(i) + ",";
  EXPECT_EQ(RecentCommands::Parse(many).ids().size(), kMaxRecentCommands);
  EXPECT_EQ(RecentCommands::Parse(RecentCommands::Parse("a.b,c.d").Serialize()).Serialize(),
            "a.b,c.d");
}

}  // namespace
}  // namespace veyra::commands
