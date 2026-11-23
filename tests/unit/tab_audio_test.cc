// Covers: TAB-005 (audible reports of a tab's frames, the speaker's hold
// after the sound stops, which frames are watched, the captured originals)

#include "app/core/tabs/tab_audio.h"

#include <string>

#include "tests/gtest/include/gtest/gtest.h"

namespace {

using veyra::tabs::AudibleIndicator;
using veyra::tabs::AudioWatchOriginalsScript;
using veyra::tabs::TabAudioReports;
using veyra::tabs::WatchesAudio;
using Action = AudibleIndicator::Action;

TEST(TabAudioReports, OneFrameStartsAndStops) {
  TabAudioReports r;
  EXPECT_FALSE(r.playing());
  EXPECT_TRUE(r.Set("3-1", true));
  EXPECT_TRUE(r.playing());
  EXPECT_TRUE(r.Set("3-1", true));  // Repeated: still one frame.
  EXPECT_TRUE(r.Set("3-1", false));
  EXPECT_FALSE(r.playing());
  EXPECT_TRUE(r.Set("3-1", false));  // Stop without start: no-op.
  EXPECT_FALSE(r.playing());
}

TEST(TabAudioReports, AnyFrameKeepsTheTabPlaying) {
  TabAudioReports r;
  ASSERT_TRUE(r.Set("main", true));
  ASSERT_TRUE(r.Set("frame", true));
  ASSERT_TRUE(r.Set("main", false));
  EXPECT_TRUE(r.playing());  // The frame still plays.
  r.Remove("frame");         // ... until it goes away.
  EXPECT_FALSE(r.playing());
}

TEST(TabAudioReports, ClearForgetsEveryFrame) {
  TabAudioReports r;
  ASSERT_TRUE(r.Set("a", true));
  ASSERT_TRUE(r.Set("b", true));
  r.Clear();
  EXPECT_FALSE(r.playing());
  r.Remove("a");  // Unknown frames: no-op.
  EXPECT_FALSE(r.playing());
}

TEST(TabAudioReports, RefusesBadFrameIds) {
  TabAudioReports r;
  EXPECT_FALSE(r.Set("", true));
  EXPECT_FALSE(r.Set(std::string(TabAudioReports::kMaxFrameIdLength + 1, 'x'), true));
  EXPECT_FALSE(r.playing());
  EXPECT_TRUE(r.Set(std::string(TabAudioReports::kMaxFrameIdLength, 'x'), true));
  EXPECT_TRUE(r.playing());
}

TEST(TabAudioReports, FrameCountIsBounded) {
  TabAudioReports r;
  for (size_t i = 0; i < TabAudioReports::kMaxFrames; ++i) {
    ASSERT_TRUE(r.Set("f" + std::to_string(i), true));
  }
  EXPECT_FALSE(r.Set("one-too-many", true));
  EXPECT_TRUE(r.Set("f0", true));  // Known frames still report.
  for (size_t i = 0; i < TabAudioReports::kMaxFrames; ++i) {
    ASSERT_TRUE(r.Set("f" + std::to_string(i), false));
  }
  EXPECT_FALSE(r.playing());
}

TEST(AudibleIndicator, OnRightAwayOffAfterTheHold) {
  AudibleIndicator a;
  EXPECT_EQ(a.SetPlaying(true), Action::kChanged);
  EXPECT_TRUE(a.shown());
  EXPECT_EQ(a.SetPlaying(true), Action::kNone);
  EXPECT_EQ(a.SetPlaying(false), Action::kScheduleOff);
  EXPECT_TRUE(a.shown());  // Still shown during the hold.
  EXPECT_TRUE(a.OffTimerFired(a.seq()));
  EXPECT_FALSE(a.shown());
}

TEST(AudibleIndicator, PlayingAgainDuringTheHoldCancelsIt) {
  AudibleIndicator a;
  a.SetPlaying(true);
  ASSERT_EQ(a.SetPlaying(false), Action::kScheduleOff);
  const int stale = a.seq();
  EXPECT_EQ(a.SetPlaying(true), Action::kNone);  // Still shown: no flicker.
  EXPECT_FALSE(a.OffTimerFired(stale));
  EXPECT_TRUE(a.shown());
  // Stopping again needs a new timer; the old one stays stale.
  ASSERT_EQ(a.SetPlaying(false), Action::kScheduleOff);
  EXPECT_NE(a.seq(), stale);
  EXPECT_FALSE(a.OffTimerFired(stale));
  EXPECT_TRUE(a.OffTimerFired(a.seq()));
  EXPECT_FALSE(a.shown());
}

TEST(AudibleIndicator, OneTimerPerHold) {
  AudibleIndicator a;
  EXPECT_EQ(a.SetPlaying(false), Action::kNone);  // Never shown: nothing.
  a.SetPlaying(true);
  ASSERT_EQ(a.SetPlaying(false), Action::kScheduleOff);
  EXPECT_EQ(a.SetPlaying(false), Action::kNone);
  const int seq = a.seq();
  EXPECT_TRUE(a.OffTimerFired(seq));
  EXPECT_FALSE(a.OffTimerFired(seq));  // A second firing changes nothing.
}

TEST(AudibleIndicator, ResetTurnsOffAtOnce) {
  AudibleIndicator a;
  EXPECT_FALSE(a.Reset());
  a.SetPlaying(true);
  EXPECT_TRUE(a.Reset());
  EXPECT_FALSE(a.shown());
  // During a hold: the pending timer becomes stale.
  a.SetPlaying(true);
  a.SetPlaying(false);
  const int pending = a.seq();
  EXPECT_TRUE(a.Reset());
  EXPECT_FALSE(a.OffTimerFired(pending));
  // After a reset it starts over.
  EXPECT_EQ(a.SetPlaying(true), Action::kChanged);
}

TEST(TabAudio, WatchesWebFramesOnly) {
  for (const char* url : {"https://www.youtube.com/watch?v=x", "http://127.0.0.1:8080/a",
                          "file:///C:/a.html", "data:text/html,<audio>", "blob:https://a.example/1",
                          "about:blank", "about:srcdoc"}) {
    EXPECT_TRUE(WatchesAudio(url)) << url;
  }
  for (const char* url : {"veyra://settings/", "veyra://ui/", "chrome-extension://abc/popup.html",
                          "devtools://devtools/bundled/inspector.html", "chrome://media-internals",
                          "about:version", ""}) {
    EXPECT_FALSE(WatchesAudio(url)) << url;
  }
}

TEST(TabAudio, OriginalsScriptCapturesTheBrowsersFunctions) {
  const std::string s = AudioWatchOriginalsScript();
  // Read once, before page script runs; nothing is defined in the page.
  EXPECT_NE(s.find("EventTarget.prototype.addEventListener"), std::string::npos);
  EXPECT_NE(s.find("g(Event.prototype, 'target')"), std::string::npos);
  EXPECT_NE(s.find("Object.prototype.isPrototypeOf"), std::string::npos);
  for (const char* getter : {"'paused'", "'ended'", "'muted'", "'volume'", "'readyState'"}) {
    EXPECT_NE(s.find(getter), std::string::npos) << getter;
  }
  EXPECT_EQ(s.find("window."), std::string::npos);
  EXPECT_EQ(s.find("globalThis"), std::string::npos);
  EXPECT_EQ(s.find("setInterval"), std::string::npos);
  EXPECT_EQ(s.find("setTimeout"), std::string::npos);
  // The array order is AudioOriginal's: addEventListener first, readyState last.
  EXPECT_LT(s.find("addEventListener"), s.find("'target'"));
  EXPECT_LT(s.find("'muted'"), s.find("'volume'"));
  EXPECT_LT(s.find("'volume'"), s.find("'readyState'"));
}

}  // namespace
