// Covers: KEY-001 (shortcut parsing, platform modifiers, display, matching)

#include "app/services/commands/shortcut.h"

#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::commands {
namespace {

constexpr Platform kWin = Platform::kWindows;
constexpr Platform kMac = Platform::kMac;

Chord C(int key, uint8_t mods) {
  Chord c;
  c.key = key;
  c.mods = mods;
  return c;
}

TEST(CommandsShortcut, ParsesModifiersAndKeys) {
  EXPECT_EQ(ParseChord("Ctrl+T", kWin), C('T', kCtrl));
  EXPECT_EQ(ParseChord("ctrl+shift+t", kWin), C('T', kCtrl | kShift));
  EXPECT_EQ(ParseChord("Control + Shift + N", kWin), C('N', kCtrl | kShift));
  EXPECT_EQ(ParseChord("Alt+Left", kWin), C(vk::kLeft, kAlt));
  EXPECT_EQ(ParseChord("F11", kWin), C(vk::kF1 + 10, 0));
  EXPECT_EQ(ParseChord("F5", kWin), C(0x74, 0));
  EXPECT_EQ(ParseChord("Shift+F5", kWin), C(0x74, kShift));
  EXPECT_EQ(ParseChord("Ctrl+9", kWin), C('9', kCtrl));
  EXPECT_EQ(ParseChord("Ctrl+Tab", kWin), C(vk::kTab, kCtrl));
  EXPECT_EQ(ParseChord("Ctrl+PageDown", kWin), C(vk::kPageDown, kCtrl));
  EXPECT_EQ(ParseChord("Esc", kWin), C(vk::kEscape, 0));
}

TEST(CommandsShortcut, ParsesPunctuationAndNumpad) {
  EXPECT_EQ(ParseChord("Ctrl+=", kWin), C(vk::kOemPlus, kCtrl));
  EXPECT_EQ(ParseChord("Ctrl+Plus", kWin), C(vk::kOemPlus, kCtrl));
  EXPECT_EQ(ParseChord("Ctrl+-", kWin), C(vk::kOemMinus, kCtrl));
  EXPECT_EQ(ParseChord("Ctrl+Minus", kWin), C(vk::kOemMinus, kCtrl));
  EXPECT_EQ(ParseChord("Ctrl+NumpadPlus", kWin), C(vk::kAdd, kCtrl));
  EXPECT_EQ(ParseChord("Ctrl+Numpad0", kWin), C(vk::kNumpad0, kCtrl));
  EXPECT_EQ(ParseChord("Cmd+,", kMac), C(vk::kOemComma, kMeta));
  EXPECT_EQ(ParseChord("Cmd+[", kMac), C(vk::kOem4, kMeta));
  EXPECT_EQ(ParseChord("Cmd+]", kMac), C(vk::kOem6, kMeta));
}

TEST(CommandsShortcut, ModIsThePlatformPrimary) {
  EXPECT_EQ(ParseChord("Mod+L", kWin), C('L', kCtrl));
  EXPECT_EQ(ParseChord("Mod+L", kMac), C('L', kMeta));
  EXPECT_EQ(ParseChord("Mod+Shift+P", kMac), C('P', kMeta | kShift));
  // Ctrl stays Control on macOS (Ctrl+Tab switches tabs there too).
  EXPECT_EQ(ParseChord("Ctrl+Tab", kMac), C(vk::kTab, kCtrl));
  EXPECT_EQ(ParseChord("Ctrl+Cmd+F", kMac), C('F', kCtrl | kMeta));
  EXPECT_EQ(ParseChord("Cmd+Option+I", kMac), C('I', kMeta | kAlt));
}

TEST(CommandsShortcut, RejectsInvalid) {
  EXPECT_FALSE(ParseChord("", kWin));
  EXPECT_FALSE(ParseChord("Ctrl", kWin));          // No key.
  EXPECT_FALSE(ParseChord("Ctrl+", kWin));
  EXPECT_FALSE(ParseChord("Ctrl++", kWin));        // "+" key is "Plus".
  EXPECT_FALSE(ParseChord("Ctrl+T+R", kWin));      // Two keys.
  EXPECT_FALSE(ParseChord("Hyper+T", kWin));       // Unknown modifier.
  EXPECT_FALSE(ParseChord("Ctrl+Foo", kWin));      // Unknown key.
  EXPECT_FALSE(ParseChord("Ctrl+Ctrl+T", kWin));   // Duplicate modifier.
  EXPECT_FALSE(ParseChord("Ctrl+Mod+T", kWin));    // Mod is Ctrl on Windows.
  EXPECT_FALSE(ParseChord("Cmd+T", kWin));         // Windows key is OS-reserved.
  EXPECT_FALSE(ParseChord("F0", kWin));
  EXPECT_FALSE(ParseChord("F25", kWin));
  EXPECT_FALSE(ParseChord(std::string(100, 'A'), kWin));
}

TEST(CommandsShortcut, FormatsPerPlatform) {
  EXPECT_EQ(FormatChord(C('T', kCtrl | kShift), kWin), "Ctrl+Shift+T");
  EXPECT_EQ(FormatChord(C(vk::kLeft, kAlt), kWin), "Alt+Left");
  EXPECT_EQ(FormatChord(C(vk::kF1 + 10, 0), kWin), "F11");
  EXPECT_EQ(FormatChord(C(vk::kOemPlus, kCtrl), kWin), "Ctrl+=");
  EXPECT_EQ(FormatChord(C(vk::kTab, kCtrl | kShift), kWin), "Ctrl+Shift+Tab");
  // Apple order: Control, Option, Shift, Command.
  EXPECT_EQ(FormatChord(C('T', kMeta | kShift), kMac), "⇧⌘T");
  EXPECT_EQ(FormatChord(C('I', kMeta | kAlt), kMac), "⌥⌘I");
  EXPECT_EQ(FormatChord(C('F', kCtrl | kMeta), kMac), "⌃⌘F");
  EXPECT_EQ(FormatChord(C(vk::kLeft, kMeta | kAlt), kMac), "⌥⌘←");
  EXPECT_EQ(FormatChord(Chord(), kWin), "");
}

TEST(CommandsShortcut, FormatParseRoundTripOnWindows) {
  for (const char* text : {"Ctrl+Shift+N", "Alt+D", "F6", "Ctrl+1", "Ctrl+=",
                           "Ctrl+-", "Ctrl+Shift+Tab", "Shift+F5", "Esc"}) {
    const std::optional<Chord> chord = ParseChord(text, kWin);
    ASSERT_TRUE(chord) << text;
    EXPECT_EQ(FormatChord(*chord, kWin), text);
  }
}

TEST(CommandsShortcut, EventMatchesExactModifiers) {
  const Chord ctrl_t = *ParseChord("Ctrl+T", kWin);
  EXPECT_EQ(ChordFromEvent('T', true, false, false, false), ctrl_t);
  EXPECT_NE(ChordFromEvent('T', true, true, false, false), ctrl_t);   // +Shift
  EXPECT_NE(ChordFromEvent('T', true, false, true, false), ctrl_t);   // AltGr-like
  EXPECT_NE(ChordFromEvent('T', false, false, false, false), ctrl_t);
  const Chord cmd_t = *ParseChord("Mod+T", kMac);
  EXPECT_EQ(ChordFromEvent('T', false, false, false, true), cmd_t);
  EXPECT_NE(ChordFromEvent('T', true, false, false, false), cmd_t);  // Ctrl+T on mac
}

}  // namespace
}  // namespace veyra::commands
