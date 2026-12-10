// Covers: WRK-006 / UI-060 (Pomodoro from the browser: which timer the Quick Wheel's Focus / Skip act on, the
// address that hands an action to a timer that is not open, the Focus label)

#include <string>
#include <vector>

#include "app/features/workspace/core/pomodoro_remote.h"
#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::workspace {
namespace {

constexpr char kA[] = "0123456789abcdef";
constexpr char kB[] = "fedcba9876543210";
constexpr char kC[] = "00000000000000aa";

TEST(PomodoroRemote, IdFromUrl) {
  EXPECT_EQ(PomodoroIdFromUrl("veyra://pomodoro/?id=0123456789abcdef"), kA);
  EXPECT_EQ(PomodoroIdFromUrl("veyra://pomodoro/?id=0123456789abcdef&run=start&at=5"), kA);
  EXPECT_EQ(PomodoroIdFromUrl("veyra://pomodoro/?run=skip&id=0123456789abcdef#x"), kA);
  EXPECT_EQ(PomodoroIdFromUrl("veyra://pomodoro/?id=0123456789ABCDEF"), "");
  EXPECT_EQ(PomodoroIdFromUrl("veyra://pomodoro/?id=0123"), "");
  EXPECT_EQ(PomodoroIdFromUrl("veyra://kanban/?id=0123456789abcdef"), "");
  EXPECT_EQ(PomodoroIdFromUrl("https://pomodoro/?id=0123456789abcdef"), "");
  EXPECT_EQ(PomodoroIdFromUrl("veyra://pomodoro/"), "");
}

TEST(PomodoroRemote, NoTimerNoTarget) {
  EXPECT_TRUE(PickPomodoro({}, {}).doc_id.empty());
  EXPECT_EQ(PomodoroStateText(PickPomodoro({}, {})), "");
}

TEST(PomodoroRemote, MostRecentlyUsedWithoutTabs) {
  const std::vector<PomodoroDoc> docs = {{kA, 100, "idle", "focus"}, {kB, 300, "paused", "short"}, {kC, 200}};
  const PomodoroTarget t = PickPomodoro(docs, {});
  EXPECT_EQ(t.doc_id, kB);
  EXPECT_EQ(t.tab_id, 0);
  EXPECT_EQ(PomodoroStateText(t), "paused:short");
}

TEST(PomodoroRemote, AnOpenTabWinsOverAMoreRecentClosedTimer) {
  const std::vector<PomodoroDoc> docs = {{kA, 100, "running", "focus"}, {kB, 300, "idle", "focus"}};
  const PomodoroTarget t = PickPomodoro(docs, {{7, kA, false}});
  EXPECT_EQ(t.doc_id, kA);
  EXPECT_EQ(t.tab_id, 7);
  EXPECT_EQ(t.state, "running");
  // Several open: the most recently used of them.
  const PomodoroTarget u = PickPomodoro(docs, {{7, kA, false}, {9, kB, false}});
  EXPECT_EQ(u.doc_id, kB);
  EXPECT_EQ(u.tab_id, 9);
  // The same timer asleep in one tab and awake in another: the awake tab.
  const PomodoroTarget w = PickPomodoro(docs, {{4, kA, true}, {5, kA, false}});
  EXPECT_EQ(w.tab_id, 5);
  EXPECT_FALSE(w.sleeping);
  // Only asleep: that tab, marked.
  const PomodoroTarget s = PickPomodoro(docs, {{4, kA, true}});
  EXPECT_EQ(s.tab_id, 4);
  EXPECT_TRUE(s.sleeping);
  // A new timer whose document is not known yet: its tab still counts (idle).
  const PomodoroTarget n = PickPomodoro({}, {{3, kC, false}});
  EXPECT_EQ(n.doc_id, kC);
  EXPECT_EQ(PomodoroStateText(n), "idle:focus");
}

TEST(PomodoroRemote, AddressActionsNeverToggle) {
  EXPECT_EQ(AddressAction("toggle", "running"), "pause");
  EXPECT_EQ(AddressAction("toggle", "paused"), "start");
  EXPECT_EQ(AddressAction("toggle", "idle"), "start");
  EXPECT_EQ(AddressAction("skip", "running"), "skip");
  EXPECT_EQ(AddressAction("reset", "paused"), "reset");
  EXPECT_EQ(AddressAction("explode", "idle"), "");
  EXPECT_EQ(PomodoroRunUrl(kA, "start", 1234), "veyra://pomodoro/?id=0123456789abcdef&run=start&at=1234");
  EXPECT_EQ(PomodoroIdFromUrl(PomodoroRunUrl(kA, "skip", 1)), kA);
}

TEST(PomodoroRemote, ToggleLabelAndStateText) {
  EXPECT_EQ(PomodoroToggleLabel("idle", "focus"), "Start focus");
  EXPECT_EQ(PomodoroToggleLabel("idle", "short"), "Start break");
  EXPECT_EQ(PomodoroToggleLabel("idle", "long"), "Start break");
  EXPECT_EQ(PomodoroToggleLabel("running", "focus"), "Pause");
  EXPECT_EQ(PomodoroToggleLabel("paused", "short"), "Resume");
  std::string state, phase;
  EXPECT_TRUE(ParsePomodoroStateText("running:long", &state, &phase));
  EXPECT_EQ(state, "running");
  EXPECT_EQ(phase, "long");
  EXPECT_FALSE(ParsePomodoroStateText("", &state, &phase));
  EXPECT_FALSE(ParsePomodoroStateText("flying:focus", &state, &phase));
  EXPECT_FALSE(ParsePomodoroStateText("idle:nap", &state, &phase));
}

}  // namespace
}  // namespace veyra::workspace
