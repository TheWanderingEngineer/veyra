// Covers: AMB-006 (custom YouTube sources: link parsing, options, the
// per-source playback state machine with looping and fades, mixes that hold
// such sources, their storage), AMB-007 (fades), AMB-012 (nothing about
// playback is stored)

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "app/features/ambient/core/ambient_model.h"
#include "app/features/ambient/core/ambient_store.h"
#include "app/features/ambient/core/youtube_channel.h"
#include "app/features/ambient/core/youtube_source.h"
#include "app/features/ambient/core/youtube_url.h"
#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::ambient {
namespace {

using Type = YtCommand::Type;
using Phase = YtChannel::Phase;

// ---------------------------------------------------------------------------
// Links.

TEST(AmbientYoutubeUrl, AcceptsEveryVideoLinkForm) {
  const char* id = "dQw4w9WgXcQ";
  for (const char* url : {
           "https://www.youtube.com/watch?v=dQw4w9WgXcQ",
           "http://www.youtube.com/watch?v=dQw4w9WgXcQ",
           "https://youtube.com/watch?v=dQw4w9WgXcQ",
           "youtube.com/watch?v=dQw4w9WgXcQ",
           "www.youtube.com/watch?v=dQw4w9WgXcQ",
           "  https://www.youtube.com/watch?v=dQw4w9WgXcQ  \n",
           "HTTPS://WWW.YOUTUBE.COM/watch?v=dQw4w9WgXcQ",
           "https://www.youtube.com/watch?feature=share&v=dQw4w9WgXcQ&list=PL123&index=2",
           "https://www.youtube.com/watch/?v=dQw4w9WgXcQ",
           "https://m.youtube.com/watch?v=dQw4w9WgXcQ",
           "https://music.youtube.com/watch?v=dQw4w9WgXcQ&si=abc",
           "https://youtu.be/dQw4w9WgXcQ",
           "https://youtu.be/dQw4w9WgXcQ?si=XyZ",
           "youtu.be/dQw4w9WgXcQ",
           "https://www.youtube.com/shorts/dQw4w9WgXcQ",
           "https://www.youtube.com/shorts/dQw4w9WgXcQ?feature=share",
           "https://www.youtube.com/embed/dQw4w9WgXcQ",
           "https://www.youtube-nocookie.com/embed/dQw4w9WgXcQ?rel=0",
           "https://www.youtube.com/live/dQw4w9WgXcQ",
           "https://www.youtube.com/v/dQw4w9WgXcQ",
           "https://www.youtube.com./watch?v=dQw4w9WgXcQ",
       }) {
    const std::optional<YoutubeLink> link = ParseYoutubeUrl(url);
    ASSERT_TRUE(link) << url;
    EXPECT_EQ(link->video_id, id) << url;
    EXPECT_EQ(link->start_s, 0) << url;
  }
  // Ids use letters, digits, '-' and '_'.
  EXPECT_EQ(ParseYoutubeUrl("https://youtu.be/a-b_C1d2E3f")->video_id, "a-b_C1d2E3f");
}

TEST(AmbientYoutubeUrl, ReadsTheStartTime) {
  EXPECT_EQ(ParseYoutubeUrl("https://www.youtube.com/watch?v=dQw4w9WgXcQ&t=90")->start_s, 90);
  EXPECT_EQ(ParseYoutubeUrl("https://www.youtube.com/watch?v=dQw4w9WgXcQ&t=90s")->start_s, 90);
  EXPECT_EQ(ParseYoutubeUrl("https://www.youtube.com/watch?t=1m30s&v=dQw4w9WgXcQ")->start_s, 90);
  EXPECT_EQ(ParseYoutubeUrl("https://youtu.be/dQw4w9WgXcQ?t=1h2m3s")->start_s, 3723);
  EXPECT_EQ(ParseYoutubeUrl("https://youtu.be/dQw4w9WgXcQ?si=abc&t=42")->start_s, 42);
  EXPECT_EQ(ParseYoutubeUrl("https://www.youtube.com/embed/dQw4w9WgXcQ?start=75")->start_s, 75);
  EXPECT_EQ(ParseYoutubeUrl("https://www.youtube.com/watch?v=dQw4w9WgXcQ#t=30")->start_s, 30);
  // t= wins over start=; a malformed time is ignored, the link still counts.
  EXPECT_EQ(ParseYoutubeUrl("https://www.youtube.com/watch?v=dQw4w9WgXcQ&start=5&t=9")->start_s, 9);
  const std::optional<YoutubeLink> bad = ParseYoutubeUrl("https://youtu.be/dQw4w9WgXcQ?t=soon");
  ASSERT_TRUE(bad);
  EXPECT_EQ(bad->start_s, 0);
}

TEST(AmbientYoutubeUrl, ParsesTimes) {
  EXPECT_EQ(ParseYoutubeTime("0"), 0);
  EXPECT_EQ(ParseYoutubeTime("75"), 75);
  EXPECT_EQ(ParseYoutubeTime("75s"), 75);
  EXPECT_EQ(ParseYoutubeTime("2m"), 120);
  EXPECT_EQ(ParseYoutubeTime("2m5"), 125);
  EXPECT_EQ(ParseYoutubeTime("1h"), 3600);
  EXPECT_EQ(ParseYoutubeTime("1H2M3S"), 3723);
  for (const char* bad : {"", "s", "1s2m", "1m2m", "1.5", "-3", "1h2h", "5s5", "abc", "99999999999",
                          "100h"}) {
    EXPECT_FALSE(ParseYoutubeTime(bad)) << bad;
  }
}

TEST(AmbientYoutubeUrl, RefusesEverythingElse) {
  for (const char* url : {
           "",
           "   ",
           "dQw4w9WgXcQ",                                           // A bare id is not a link.
           "https://example.com/watch?v=dQw4w9WgXcQ",
           "https://youtube.com.evil.example/watch?v=dQw4w9WgXcQ",  // Look-alike hosts.
           "https://notyoutube.com/watch?v=dQw4w9WgXcQ",
           "https://evil.example/youtube.com/watch?v=dQw4w9WgXcQ",
           "https://youtube.com@evil.example/watch?v=dQw4w9WgXcQ",  // User name trick.
           "https://www.youtube.com:8443/watch?v=dQw4w9WgXcQ",      // Ports.
           "ftp://www.youtube.com/watch?v=dQw4w9WgXcQ",
           "javascript://www.youtube.com/watch?v=dQw4w9WgXcQ",
           "file:///C:/youtube.com/watch?v=dQw4w9WgXcQ",
           "//www.youtube.com/watch?v=dQw4w9WgXcQ",
           "https://www.youtube.com/",
           "https://www.youtube.com/watch",
           "https://www.youtube.com/watch?v=",
           "https://www.youtube.com/watch?v=short",
           "https://www.youtube.com/watch?v=dQw4w9WgXcQtoolong",
           "https://www.youtube.com/watch?v=dQw4w9WgXc!",
           "https://www.youtube.com/watch?vv=dQw4w9WgXcQ",
           "https://www.youtube.com/playlist?list=PL1234567890",    // No video.
           "https://www.youtube.com/@somechannel",
           "https://www.youtube.com/channel/UC1234567890",
           "https://www.youtube.com/results?search_query=rain",
           "https://youtu.be/",
           "https://youtu.be/dQw4w9WgXcQ extra",
           "https://www.youtube.com/watch?v=dQw4w9WgXcQ\"><script>",
           "https://www.youtube.com\\watch?v=dQw4w9WgXcQ",
       }) {
    EXPECT_FALSE(ParseYoutubeUrl(url)) << url;
  }
  EXPECT_FALSE(ParseYoutubeUrl(std::string(5000, 'a')));
  EXPECT_TRUE(IsValidYoutubeId("dQw4w9WgXcQ"));
  EXPECT_FALSE(IsValidYoutubeId("dQw4w9WgXc"));
  EXPECT_FALSE(IsValidYoutubeId("dQw4w9WgXcQ1"));
  EXPECT_FALSE(IsValidYoutubeId("dQw4w9WgXc/"));
}

TEST(AmbientYoutubeUrl, BuildsThePlayerUrls) {
  const std::string url = YoutubeEmbedUrl("dQw4w9WgXcQ", "https://app.veyra.browser", 7, 90.7);
  EXPECT_EQ(url,
            "https://www.youtube-nocookie.com/embed/dQw4w9WgXcQ?enablejsapi=1&playsinline=1&controls=0"
            "&disablekb=1&fs=0&iv_load_policy=3&rel=0&widgetid=7&start=90"
            "&origin=https%3A%2F%2Fapp.veyra.browser");
  // No cookies before playback, no autoplay parameter (Veyra says when).
  EXPECT_EQ(url.find("autoplay"), std::string::npos);
  EXPECT_EQ(YoutubeWidgetIdOfEmbedUrl(url), 7);
  EXPECT_EQ(YoutubeEmbedUrl("dQw4w9WgXcQ", "https://app.veyra.browser", 1, 0).find("start="),
            std::string::npos);
  EXPECT_TRUE(YoutubeEmbedUrl("nope", "https://app.veyra.browser", 1, 0).empty());
  EXPECT_EQ(YoutubeWidgetIdOfEmbedUrl("https://www.youtube-nocookie.com/embed/dQw4w9WgXcQ"), 0);
  EXPECT_EQ(YoutubeWidgetIdOfEmbedUrl("https://evil.example/embed/x?widgetid=3"), 0);
  EXPECT_EQ(YoutubeWidgetIdOfEmbedUrl("https://www.youtube-nocookie.com/embed/x?widgetid=3x"), 0);
  EXPECT_EQ(YoutubeThumbnailUrl("dQw4w9WgXcQ"), "https://i.ytimg.com/vi/dQw4w9WgXcQ/default.jpg");
  EXPECT_EQ(YoutubeWatchUrl("dQw4w9WgXcQ"), "https://www.youtube.com/watch?v=dQw4w9WgXcQ");
  EXPECT_TRUE(YoutubeThumbnailUrl("../../etc").empty());
}

// ---------------------------------------------------------------------------
// Options.

TEST(AmbientYoutubeOptions, RoundTripAndDefaults) {
  YtOptions o;
  o.loop = YtLoop::kSection;
  o.start_s = 12.5;
  o.a_s = 30;
  o.b_s = 95.25;
  o.speed = 1.25;
  o.fade_in_ms = 800;
  o.fade_out_ms = 0;
  o.fade_loop = false;
  const std::string text = SerializeYtOptions(o);
  EXPECT_EQ(text, "loop=section;start=12.5;a=30;b=95.25;speed=1.25;fi=800;fo=0;fl=0");
  const std::optional<YtOptions> back = ParseYtOptions(text);
  ASSERT_TRUE(back);
  EXPECT_EQ(*back, o);
  // Missing keys are the defaults; unknown keys of a newer build are ignored.
  EXPECT_EQ(*ParseYtOptions(""), YtOptions{});
  EXPECT_EQ(ParseYtOptions("loop=off;future=3")->loop, YtLoop::kOff);
  EXPECT_FALSE(ParseYtOptions("loop=sideways"));
  EXPECT_FALSE(ParseYtOptions("speed=fast"));
  EXPECT_FALSE(ParseYtOptions("loop"));
  EXPECT_EQ(YtOptions{}.loop, YtLoop::kAll);
  EXPECT_STREQ(YtLoopName(YtLoop::kSection), "section");
  EXPECT_FALSE(ParseYtLoop("ALL"));
}

TEST(AmbientYoutubeOptions, NormalizeClampsToTheVideo) {
  YtOptions o;
  o.speed = 9;
  o.fade_in_ms = -5;
  o.fade_out_ms = 99999;
  o.start_s = -3;
  o.a_s = 500;
  o.b_s = 400;
  YtOptions n = NormalizeYtOptions(o, 0);
  EXPECT_EQ(n.speed, 2.0);
  EXPECT_EQ(n.fade_in_ms, 0);
  EXPECT_EQ(n.fade_out_ms, kMaxYtFadeMs);
  EXPECT_EQ(n.start_s, 0);
  EXPECT_EQ(n.b_s, 501);  // B comes at least a second after A.

  // With a known length: nothing starts in the last second, B at the end
  // means "the end".
  o = YtOptions{};
  o.loop = YtLoop::kSection;
  o.start_s = 700;
  o.a_s = 650;
  o.b_s = 600;
  n = NormalizeYtOptions(o, 600);
  EXPECT_EQ(n.a_s, 599);
  EXPECT_EQ(n.b_s, 0);  // The last second, to the end of the video.
  EXPECT_EQ(n.start_s, 599);

  o = YtOptions{};
  o.loop = YtLoop::kSection;
  o.a_s = 10;
  o.b_s = 20;
  o.start_s = 50;  // Behind the section: it would never reach B.
  EXPECT_EQ(NormalizeYtOptions(o, 600).start_s, 10);
  o.start_s = 5;   // Before the section: an intro, then the loop.
  EXPECT_EQ(NormalizeYtOptions(o, 600).start_s, 5);
  o.b_s = 600;
  EXPECT_EQ(NormalizeYtOptions(o, 600).b_s, 0);

  o = YtOptions{};
  o.speed = 1.2345;
  EXPECT_DOUBLE_EQ(NormalizeYtOptions(o, 0).speed, 1.25);
  o.speed = std::nan("");
  EXPECT_EQ(NormalizeYtOptions(o, 0).speed, 1.0);
}

TEST(AmbientYoutubeOptions, PlayerErrorsHaveMessages) {
  EXPECT_EQ(YtErrorFromPlayerCode(2), YtError::kInvalid);
  EXPECT_EQ(YtErrorFromPlayerCode(5), YtError::kPlayback);
  EXPECT_EQ(YtErrorFromPlayerCode(100), YtError::kUnavailable);
  EXPECT_EQ(YtErrorFromPlayerCode(101), YtError::kEmbedDisabled);
  EXPECT_EQ(YtErrorFromPlayerCode(150), YtError::kEmbedDisabled);
  EXPECT_EQ(YtErrorFromPlayerCode(153), YtError::kConfig);
  EXPECT_EQ(YtErrorFromPlayerCode(42), YtError::kUnknown);
  for (YtError e : {YtError::kInvalid, YtError::kPlayback, YtError::kUnavailable, YtError::kEmbedDisabled,
                    YtError::kConfig, YtError::kOffline, YtError::kTimeout, YtError::kUnknown}) {
    EXPECT_STRNE(YtErrorName(e), "");
    EXPECT_GT(std::string(YtErrorMessage(e)).size(), 10u);
  }
  EXPECT_STREQ(YtErrorName(YtError::kNone), "");
  EXPECT_STREQ(YtErrorName(YtError::kEmbedDisabled), "embed-disabled");
}

// ---------------------------------------------------------------------------
// Mixes with YouTube layers.

TEST(AmbientYoutubeMix, RoundTripWithFlags) {
  Mix mix;
  mix.master = 0.8f;
  mix.layers = {{"rain", 0.6f}};
  mix.yt = {{12, 0.5f, true, false}, {7, 0.25f, false, true}};
  const std::string text = SerializeMix(mix);
  EXPECT_EQ(text, "master=0.80;rain=0.60;yt:12=0.50;yt:12:m=1;yt:7=0.25;yt:7:s=1");
  const std::optional<Mix> back = ParseMix(text);
  ASSERT_TRUE(back);
  EXPECT_EQ(*back, mix);
  // Flags may come first; a flag of 0 is off.
  const std::optional<Mix> other = ParseMix("yt:3:s=1;master=1;yt:3=0.4;yt:3:m=0");
  ASSERT_TRUE(other);
  ASSERT_EQ(other->yt.size(), 1u);
  EXPECT_EQ(other->yt[0], (YtLayer{3, 0.4f, false, true}));
  // A mix of YouTube sources only is not empty.
  EXPECT_FALSE(other->empty());
  EXPECT_TRUE(ParseMix("master=1")->empty());
}

TEST(AmbientYoutubeMix, ParseCleansInput) {
  const std::optional<Mix> m = ParseMix("master=1;yt:1=0.5;yt:1=0.9;yt:2=0;yt:3=2;yt:4=0.1;yt:5=0.1");
  ASSERT_TRUE(m);
  // Duplicates and silent layers go, volumes are clamped, at most kMaxYtLayers.
  ASSERT_EQ(m->yt.size(), kMaxYtLayers);
  EXPECT_EQ(m->yt[0], (YtLayer{1, 0.5f, false, false}));
  EXPECT_EQ(m->yt[1], (YtLayer{3, 1.0f, false, false}));
  EXPECT_EQ(m->yt[2].source, 4);
  for (const char* bad : {"master=1;yt:=0.5", "master=1;yt:abc=0.5", "master=1;yt:0=0.5", "master=1;yt:01=0.5",
                          "master=1;yt:5:x=1", "master=1;yt:-2=0.5", "master=1;yt:99999999999999=0.5"}) {
    EXPECT_FALSE(ParseMix(bad)) << bad;
  }
  // A flag without its layer is harmless.
  EXPECT_TRUE(ParseMix("master=1;rain=0.5;yt:9:m=1")->yt.empty());
}

TEST(AmbientYoutubeMix, SoloAndMuteDecideWhatIsHeard) {
  Mix mix;
  mix.layers = {{"rain", 0.6f}, {"wind", 0.3f}};
  mix.yt = {{1, 0.5f, false, false}, {2, 1.0f, true, false}};
  EXPECT_FALSE(mix.solo());
  EXPECT_EQ(mix.Native().layers.size(), 2u);
  EXPECT_FLOAT_EQ(mix.YtGain(mix.yt[0]), 0.25f);  // The slider's square.
  EXPECT_EQ(mix.YtGain(mix.yt[1]), 0.0f);         // Muted.

  // Solo: only solo sources, and no generated sound.
  mix.yt[1].solo = true;
  EXPECT_TRUE(mix.solo());
  EXPECT_TRUE(mix.Native().layers.empty());
  EXPECT_EQ(mix.Native().master, mix.master);
  EXPECT_EQ(mix.YtGain(mix.yt[0]), 0.0f);
  EXPECT_FLOAT_EQ(mix.YtGain(mix.yt[1]), 1.0f);  // Solo wins over its own mute.

  // Deleted sources leave a mix.
  const Mix known = KeepKnownYtLayers(mix, [](int64_t id) { return id == 1; });
  ASSERT_EQ(known.yt.size(), 1u);
  EXPECT_EQ(known.yt[0].source, 1);
  EXPECT_EQ(known.layers.size(), 2u);
}

// ---------------------------------------------------------------------------
// The channel.

// Drives a channel like the glue does and plays the part of the player.
class Deck {
 public:
  explicit Deck(const YtOptions& options = {}, double duration = 600) : ch("dQw4w9WgXcQ", options, duration) {
    ch.SetLevel(0.5f, now);
  }

  // Advances the clock in tick steps, ticking the channel.
  void Run(int ms, float global = 1.0f) {
    const int64_t end = now + ms;
    while (now < end) {
      now = std::min<int64_t>(end, now + 20);
      ch.Tick(now, global);
      Collect();
    }
  }
  void Event(YtEvent::Type type, int code = 0, double time = 0, double duration = 0) {
    YtEvent e;
    e.type = type;
    e.code = code;
    e.time = time;
    e.duration = duration;
    ch.OnEvent(e, now);
    Collect();
  }
  void State(int state) { Event(YtEvent::Type::kState, state); }
  void Time(double t, double duration = 0) { Event(YtEvent::Type::kTime, 0, t, duration); }
  // Loads and reaches "playing".
  void StartPlaying() {
    ch.Start(now, true);
    Collect();
    Event(YtEvent::Type::kReady);
    State(kYtBuffering);
    State(kYtPlaying);
  }
  void Collect() {
    for (YtCommand& c : ch.TakeCommands()) {
      if (c.type == Type::kVolume) volumes.push_back(c.value);
      log.push_back(std::move(c));
    }
  }
  int Count(Type type) const {
    return static_cast<int>(std::count_if(log.begin(), log.end(), [type](const YtCommand& c) { return c.type == type; }));
  }
  const YtCommand* Last(Type type) const {
    for (size_t i = log.size(); i-- > 0;) {
      if (log[i].type == type) return &log[i];
    }
    return nullptr;
  }
  double volume() const { return volumes.empty() ? -1 : volumes.back(); }
  void Clear() {
    log.clear();
    volumes.clear();
  }

  int64_t now = 1000000;
  YtChannel ch;
  std::vector<YtCommand> log;
  std::vector<double> volumes;
};

TEST(AmbientYoutubeRamp, GlidesAlongAnSCurve) {
  YtRamp r(0);
  EXPECT_EQ(r.At(5), 0);
  EXPECT_FALSE(r.Active(5));
  r.To(1, 1000, 1000);
  EXPECT_TRUE(r.Active(1500));
  EXPECT_EQ(r.At(1000), 0);
  EXPECT_FLOAT_EQ(r.At(1500), 0.5f);
  EXPECT_LT(r.At(1100), 0.1f);  // Slow start, slow end.
  EXPECT_GT(r.At(1900), 0.9f);
  EXPECT_EQ(r.At(2000), 1);
  EXPECT_FALSE(r.Active(2000));
  // A new target starts from where it is.
  r.To(1, 1000, 1000);
  r.To(0, 1500, 500);
  EXPECT_FLOAT_EQ(r.At(1500), 0.5f);
  EXPECT_EQ(r.At(2000), 0);
  r.Set(0.3f);
  EXPECT_FLOAT_EQ(r.At(99), 0.3f);
  EXPECT_FLOAT_EQ(r.target(), 0.3f);
}

TEST(AmbientYoutubeChannel, LoadsPlaysAndFadesIn) {
  YtOptions o;
  o.start_s = 30;
  o.fade_in_ms = 1000;
  Deck d(o);
  EXPECT_EQ(d.ch.phase(), Phase::kIdle);
  EXPECT_FALSE(d.ch.loaded());

  d.ch.Start(d.now, true);
  d.Collect();
  // One player, cued at the start offset; nothing else before it answers.
  ASSERT_EQ(d.log.size(), 1u);
  EXPECT_EQ(d.log[0].type, Type::kLoad);
  EXPECT_EQ(d.log[0].video_id, "dQw4w9WgXcQ");
  EXPECT_EQ(d.log[0].value, 30);
  EXPECT_EQ(d.ch.phase(), Phase::kLoading);
  EXPECT_TRUE(d.ch.starting());
  EXPECT_EQ(d.ch.NextWakeMs(d.now), -1);  // Only an event can change anything.

  d.Event(YtEvent::Type::kReady);
  // Silent first, then play.
  ASSERT_EQ(d.log.size(), 3u);
  EXPECT_EQ(d.log[1].type, Type::kVolume);
  EXPECT_EQ(d.log[1].value, 0);
  EXPECT_EQ(d.log[2].type, Type::kPlay);

  d.State(kYtBuffering);
  EXPECT_EQ(d.ch.phase(), Phase::kBuffering);
  EXPECT_TRUE(d.ch.starting());
  d.State(kYtPlaying);
  EXPECT_EQ(d.ch.phase(), Phase::kPlaying);
  EXPECT_FALSE(d.ch.starting());
  // Playing: its volume is sent again at once, then the fade.
  EXPECT_EQ(d.ch.NextWakeMs(d.now), 0);
  d.Run(20);
  EXPECT_EQ(d.Count(Type::kUnmute), 0);  // Only when it says it is muted.
  EXPECT_EQ(d.ch.NextWakeMs(d.now), YtChannel::kRampTickMs);

  // Fades in from silence to the layer's level (0.5 -> volume 50).
  d.Run(500);
  EXPECT_GT(d.volume(), 15);
  EXPECT_LT(d.volume(), 35);
  d.Run(600);
  EXPECT_DOUBLE_EQ(d.volume(), 50);
  EXPECT_TRUE(std::is_sorted(d.volumes.begin(), d.volumes.end()));
  // Nothing more is sent once it is level.
  d.Clear();
  d.Run(3000);
  EXPECT_TRUE(d.log.empty());
  // The position runs on from the last report.
  d.Time(100);
  d.Run(2000);
  EXPECT_NEAR(d.ch.Position(d.now), 102, 0.05);
}

TEST(AmbientYoutubeChannel, VolumeFollowsLevelAndSharedGain) {
  YtOptions o;
  o.fade_in_ms = 0;
  Deck d(o);
  d.StartPlaying();
  d.Run(100);
  EXPECT_DOUBLE_EQ(d.volume(), 50);
  // The layer's slider glides.
  d.ch.SetLevel(1.0f, d.now);
  d.Run(40);
  EXPECT_GT(d.volume(), 50);
  EXPECT_LT(d.volume(), 100);
  d.Run(200);
  EXPECT_DOUBLE_EQ(d.volume(), 100);
  // Ducking and the master fade arrive as the shared gain.
  d.Run(100, 0.2f);
  EXPECT_DOUBLE_EQ(d.volume(), 20);
  d.Run(100, 0.0f);
  EXPECT_DOUBLE_EQ(d.volume(), 0);
  // Mute is a level of zero.
  d.Run(100, 1.0f);
  d.ch.SetLevel(0.0f, d.now);
  d.Run(300);
  EXPECT_DOUBLE_EQ(d.volume(), 0);
  // Whole numbers (the player drops fractions), never out of range...
  d.ch.SetLevel(0.03337f, d.now, 0);
  d.Run(40, 5.0f);
  EXPECT_DOUBLE_EQ(d.volume(), 3);
  d.ch.SetLevel(0.0366f, d.now, 0);
  d.Run(40);
  EXPECT_DOUBLE_EQ(d.volume(), 4);
  // ...and at least 1 while it is to be heard at all (0.4 would be silence).
  d.ch.SetLevel(0.004f, d.now, 0);
  d.Run(40);
  EXPECT_DOUBLE_EQ(d.volume(), 1);
  d.ch.SetLevel(0.0f, d.now, 0);
  d.Run(40);
  EXPECT_DOUBLE_EQ(d.volume(), 0);
}

TEST(AmbientYoutubeChannel, SpeedIsSentAndMovesThePosition) {
  YtOptions o;
  o.speed = 1.5;
  o.fade_in_ms = 0;
  Deck d(o);
  d.StartPlaying();
  ASSERT_NE(d.Last(Type::kRate), nullptr);
  EXPECT_EQ(d.Last(Type::kRate)->value, 1.5);
  d.Time(10);
  d.Run(2000);
  EXPECT_NEAR(d.ch.Position(d.now), 13, 0.05);
  // A new speed while playing.
  o.speed = 0.5;
  d.ch.SetOptions(o, d.now);
  d.Collect();
  EXPECT_EQ(d.Last(Type::kRate)->value, 0.5);
  d.Run(2000);
  EXPECT_NEAR(d.ch.Position(d.now), 14, 0.05);
  // Normal speed needs no command.
  Deck normal;
  normal.StartPlaying();
  EXPECT_EQ(normal.Count(Type::kRate), 0);
}

TEST(AmbientYoutubeChannel, StopFadesOutThenPausesAndResumes) {
  YtOptions o;
  o.fade_in_ms = 0;
  Deck d(o);
  d.StartPlaying();
  d.Time(50);
  d.Run(1000);
  d.Clear();

  d.ch.Stop(d.now, 1000);
  EXPECT_FALSE(d.ch.wants_play());
  EXPECT_FALSE(d.ch.stopped());
  d.Run(500);
  EXPECT_EQ(d.Count(Type::kPause), 0);  // Still fading.
  EXPECT_GT(d.volume(), 5);
  EXPECT_LT(d.volume(), 45);
  d.Run(600);
  EXPECT_EQ(d.Count(Type::kPause), 1);
  EXPECT_DOUBLE_EQ(d.volume(), 0);
  EXPECT_TRUE(d.ch.stopped());
  EXPECT_EQ(d.ch.NextWakeMs(d.now), -1);
  d.State(kYtPaused);
  EXPECT_EQ(d.ch.phase(), Phase::kPaused);
  const double paused_at = d.ch.Position(d.now);
  EXPECT_NEAR(paused_at, 52.1, 0.1);
  d.Run(5000);
  EXPECT_EQ(d.ch.Position(d.now), paused_at);  // It does not run while paused.

  // Resume without a fade of its own (the caller fades everything).
  d.Clear();
  d.ch.Start(d.now, false);
  d.Collect();
  EXPECT_EQ(d.Count(Type::kPlay), 1);
  EXPECT_EQ(d.Count(Type::kLoad), 0);  // The same player.
  d.State(kYtPlaying);
  d.Run(40);
  EXPECT_DOUBLE_EQ(d.volume(), 50);
}

TEST(AmbientYoutubeChannel, PlayDuringFadeOutComesBack) {
  YtOptions o;
  o.fade_in_ms = 400;
  Deck d(o);
  d.StartPlaying();
  d.Run(1000);
  d.ch.Stop(d.now, 1000);
  d.Run(500);
  const double mid = d.volume();
  EXPECT_LT(mid, 45);
  d.Clear();
  d.ch.Start(d.now, true);
  d.Run(1000);
  EXPECT_EQ(d.Count(Type::kPause), 0);
  EXPECT_EQ(d.Count(Type::kPlay), 0);  // It never stopped.
  EXPECT_DOUBLE_EQ(d.volume(), 50);
  EXPECT_GE(d.volumes.front(), mid - 0.5);  // No jump down first.
}

TEST(AmbientYoutubeChannel, StopBeforeThePlayerIsReadyNeverPlays) {
  Deck d;
  d.ch.Start(d.now, true);
  d.ch.Stop(d.now, 1000);
  d.Collect();
  EXPECT_TRUE(d.ch.stopped());
  d.Event(YtEvent::Type::kReady);
  EXPECT_EQ(d.Count(Type::kPlay), 0);
  // Started again while it still loads: it plays and fades in.
  Deck e;
  e.ch.Start(e.now, true);
  e.ch.Stop(e.now, 0);
  e.ch.Start(e.now, false);
  e.Collect();
  EXPECT_EQ(e.Count(Type::kLoad), 1);
  e.Event(YtEvent::Type::kReady);
  EXPECT_EQ(e.Count(Type::kPlay), 1);
  e.State(kYtPlaying);
  e.Run(3000);
  EXPECT_DOUBLE_EQ(e.volume(), 50);
}

TEST(AmbientYoutubeChannel, LoopsTheWholeVideoWithFades) {
  YtOptions o;
  o.loop = YtLoop::kAll;
  o.fade_in_ms = 1000;
  o.fade_out_ms = 2000;
  Deck d(o, /*duration=*/100);
  d.StartPlaying();
  d.Run(1500);
  EXPECT_DOUBLE_EQ(d.volume(), 50);
  d.Time(90, 100);
  // Nothing until two seconds before the end.
  EXPECT_NEAR(d.ch.NextWakeMs(d.now), 8000, 30);
  d.Clear();
  d.Run(7900);
  EXPECT_TRUE(d.log.empty());
  d.Run(1100);  // One second into the fade-out.
  EXPECT_GT(d.volume(), 10);
  EXPECT_LT(d.volume(), 40);
  d.Run(1000);
  EXPECT_LE(d.volume(), 1.0);
  EXPECT_EQ(d.Count(Type::kSeek), 0);  // The player's "ended" restarts it.

  d.Clear();
  d.State(kYtEnded);
  ASSERT_EQ(d.Count(Type::kSeek), 1);
  EXPECT_EQ(d.Last(Type::kSeek)->value, 0);
  EXPECT_EQ(d.Count(Type::kPlay), 1);
  EXPECT_TRUE(d.ch.wants_play());
  d.State(kYtPlaying);
  d.Run(1100);
  EXPECT_DOUBLE_EQ(d.volume(), 50);  // Faded back in.
  EXPECT_NEAR(d.ch.Position(d.now), 1.1, 0.1);
}

TEST(AmbientYoutubeChannel, LoopsASectionByPosition) {
  YtOptions o;
  o.loop = YtLoop::kSection;
  o.start_s = 20;
  o.a_s = 20;
  o.b_s = 30;
  o.fade_loop = false;
  o.fade_in_ms = 0;
  Deck d(o, 600);
  d.StartPlaying();
  EXPECT_EQ(d.log[0].value, 20);
  d.Time(20, 600);
  d.Run(1200);  // (Past the volume sent once more after the start.)
  // The seek is planned from the extrapolated position.
  EXPECT_NEAR(d.ch.NextWakeMs(d.now), 8770, 30);
  d.Clear();
  d.Run(8700);
  EXPECT_EQ(d.Count(Type::kSeek), 0);
  d.Run(120);
  ASSERT_EQ(d.Count(Type::kSeek), 1);
  EXPECT_EQ(d.Last(Type::kSeek)->value, 20);
  EXPECT_NEAR(d.ch.Position(d.now), 20, 0.1);
  EXPECT_EQ(d.volumes.size(), 0u);  // No fades: the level never moved.
  // A late report from before the seek does not confuse the next lap...
  d.Time(29.9);
  EXPECT_NEAR(d.ch.Position(d.now), 20, 0.2);
  // ...and the first report after it is taken.
  d.Time(20.2);
  d.Run(9000);
  EXPECT_EQ(d.Count(Type::kSeek), 1);
  d.Run(1000);
  EXPECT_EQ(d.Count(Type::kSeek), 2);
}

TEST(AmbientYoutubeChannel, SectionLoopAtSpeedAndWithFades) {
  YtOptions o;
  o.loop = YtLoop::kSection;
  o.a_s = 0;
  o.b_s = 20;
  o.speed = 2.0;
  o.fade_in_ms = 1000;
  o.fade_out_ms = 1000;
  Deck d(o, 600);
  d.StartPlaying();
  d.Time(0, 600);
  d.Run(1200);
  EXPECT_DOUBLE_EQ(d.volume(), 50);
  d.Clear();
  // 20 s of video take 10 s at double speed; the fade-out starts 1 s before.
  d.Run(7700);
  EXPECT_TRUE(d.log.empty());
  d.Run(600);
  EXPECT_LT(d.volume(), 45);
  EXPECT_EQ(d.Count(Type::kSeek), 0);
  d.Run(600);
  EXPECT_EQ(d.Count(Type::kSeek), 1);
  d.Run(1100);
  EXPECT_DOUBLE_EQ(d.volume(), 50);

  // A fade never takes more than a quarter of a short loop.
  YtOptions tight;
  tight.loop = YtLoop::kSection;
  tight.a_s = 10;
  tight.b_s = 12;
  tight.fade_in_ms = 5000;
  tight.fade_out_ms = 5000;
  Deck t(tight, 600);
  t.StartPlaying();
  t.Time(10, 600);
  t.Run(6000);  // The first fade-in is the full one.
  t.Clear();
  t.Run(2000);
  ASSERT_GE(t.Count(Type::kSeek), 1);
  EXPECT_GT(*std::max_element(t.volumes.begin(), t.volumes.end()), 45);  // It still reaches its level.
}

TEST(AmbientYoutubeChannel, SectionToTheEndRestartsAtA) {
  YtOptions o;
  o.loop = YtLoop::kSection;
  o.a_s = 40;
  o.b_s = 0;  // To the end of the video.
  o.fade_loop = false;
  Deck d(o, 100);
  d.StartPlaying();
  d.Time(99, 100);
  d.Run(2000);
  EXPECT_EQ(d.Count(Type::kSeek), 0);
  d.State(kYtEnded);
  ASSERT_EQ(d.Count(Type::kSeek), 1);
  EXPECT_EQ(d.Last(Type::kSeek)->value, 40);
}

TEST(AmbientYoutubeChannel, WithoutLoopItEndsOnce) {
  YtOptions o;
  o.loop = YtLoop::kOff;
  o.start_s = 5;
  Deck d(o, 100);
  d.StartPlaying();
  d.Time(99, 100);
  d.Run(500);
  d.Clear();
  d.State(kYtEnded);
  EXPECT_EQ(d.ch.phase(), Phase::kEnded);
  EXPECT_FALSE(d.ch.wants_play());
  EXPECT_TRUE(d.ch.stopped());
  EXPECT_EQ(d.Count(Type::kSeek), 0);
  EXPECT_EQ(d.Count(Type::kPlay), 0);
  EXPECT_EQ(d.ch.Position(d.now), 5);
  // Playing it again starts over at the start offset, in the same player.
  d.ch.Start(d.now, true);
  d.Collect();
  EXPECT_EQ(d.Count(Type::kLoad), 0);
  ASSERT_EQ(d.Count(Type::kSeek), 1);
  EXPECT_EQ(d.Last(Type::kSeek)->value, 5);
  EXPECT_EQ(d.Count(Type::kPlay), 1);
}

TEST(AmbientYoutubeChannel, NewSectionIsHeardAtOnce) {
  YtOptions o;
  o.fade_in_ms = 0;
  Deck d(o, 600);
  d.StartPlaying();
  d.Time(100, 600);
  d.Clear();
  o.loop = YtLoop::kSection;
  o.a_s = 300;
  o.b_s = 320;
  d.ch.SetOptions(o, d.now);
  d.Collect();
  ASSERT_EQ(d.Count(Type::kSeek), 1);
  EXPECT_EQ(d.Last(Type::kSeek)->value, 300);
  // Moving only B keeps playing; a B behind the position loops at once.
  d.Run(2100);  // (Reports right after a seek are taken for stale ones.)
  d.Time(305);
  d.Clear();
  o.b_s = 400;
  d.ch.SetOptions(o, d.now);
  d.Run(100);
  EXPECT_EQ(d.Count(Type::kSeek), 0);
  o.b_s = 303;
  d.ch.SetOptions(o, d.now);
  d.Run(100);
  ASSERT_EQ(d.Count(Type::kSeek), 1);
  EXPECT_EQ(d.Last(Type::kSeek)->value, 300);
  // Options are clamped to the video's length once it is known.
  o.a_s = 900;
  o.b_s = 0;
  d.ch.SetOptions(o, d.now);
  EXPECT_EQ(d.ch.options().a_s, 599);
}

TEST(AmbientYoutubeChannel, ErrorsStopIt) {
  Deck d;
  d.ch.Start(d.now, true);
  d.Collect();
  d.Event(YtEvent::Type::kError, 150);
  EXPECT_EQ(d.ch.phase(), Phase::kError);
  EXPECT_EQ(d.ch.error(), YtError::kEmbedDisabled);
  EXPECT_FALSE(d.ch.wants_play());
  EXPECT_FALSE(d.ch.starting());
  EXPECT_EQ(d.Count(Type::kPlay), 0);
  // Trying again makes a new player.
  d.Clear();
  d.ch.Start(d.now, true);
  d.Collect();
  ASSERT_EQ(d.log.size(), 2u);
  EXPECT_EQ(d.log[0].type, Type::kUnload);
  EXPECT_EQ(d.log[1].type, Type::kLoad);
  EXPECT_EQ(d.ch.error(), YtError::kNone);

  Deck offline;
  offline.ch.Start(offline.now, true);
  offline.Event(YtEvent::Type::kLoadFailed);
  EXPECT_EQ(offline.ch.error(), YtError::kOffline);

  Deck slow;
  slow.ch.Start(slow.now, true);
  slow.ch.Abort(YtError::kTimeout);
  EXPECT_EQ(slow.ch.error(), YtError::kTimeout);
  EXPECT_EQ(slow.ch.phase(), Phase::kError);
}

TEST(AmbientYoutubeChannel, AnswersThePlayerPausingItself) {
  YtOptions o;
  o.fade_in_ms = 0;
  Deck d(o);
  d.StartPlaying();
  d.Clear();
  // Not our pause: play again, a few times at most.
  d.State(kYtPaused);
  EXPECT_EQ(d.Count(Type::kPlay), 1);
  d.State(kYtPlaying);
  for (int i = 0; i < 3; ++i) {
    d.State(kYtPaused);
    d.State(kYtBuffering);
  }
  EXPECT_EQ(d.Count(Type::kPlay), 4);
  EXPECT_TRUE(d.ch.wants_play());
  d.State(kYtPaused);
  EXPECT_EQ(d.Count(Type::kPlay), 4);  // Accepted.
  EXPECT_FALSE(d.ch.wants_play());
  EXPECT_EQ(d.ch.phase(), Phase::kPaused);
}

TEST(AmbientYoutubeChannel, RemembersThePositionAcrossPlayers) {
  YtOptions o;
  o.start_s = 10;
  o.fade_in_ms = 0;
  Deck d(o, 600);
  d.StartPlaying();
  d.Time(200, 600);
  d.Run(1000);
  d.ch.Stop(d.now, 0);
  d.Collect();
  EXPECT_TRUE(d.ch.stopped());
  // The browser was closed to save memory.
  d.ch.PlayerLost(d.now);
  EXPECT_FALSE(d.ch.loaded());
  EXPECT_EQ(d.ch.phase(), Phase::kIdle);
  d.Clear();
  d.ch.Start(d.now, false);
  d.Collect();
  ASSERT_EQ(d.Count(Type::kLoad), 1);
  EXPECT_NEAR(d.Last(Type::kLoad)->value, 201, 0.1);  // Where it was.
  // A new player always fades in by itself.
  d.Event(YtEvent::Type::kReady);
  EXPECT_DOUBLE_EQ(d.volume(), 0);
  // Late events of the old player are ignored once it is unloaded.
  d.ch.Unload(d.now);
  d.Collect();
  EXPECT_EQ(d.Last(Type::kUnload)->type, Type::kUnload);
  d.Clear();
  d.State(kYtPlaying);
  EXPECT_EQ(d.ch.phase(), Phase::kIdle);
  EXPECT_TRUE(d.log.empty());
  // Rewind forgets the position.
  d.ch.Rewind();
  d.ch.Start(d.now, true);
  d.Collect();
  EXPECT_EQ(d.Last(Type::kLoad)->value, 10);
}

TEST(AmbientYoutubeChannel, LearnsTitleAndLengthFromThePlayer) {
  YtOptions o;
  o.loop = YtLoop::kSection;
  o.a_s = 500;
  Deck d(o, 0);  // Length unknown when it was saved.
  d.ch.Start(d.now, true);
  YtEvent info;
  info.type = YtEvent::Type::kInfo;
  info.title = "Rain on a tent";
  info.duration = 300;
  d.ch.OnEvent(info, d.now);
  EXPECT_EQ(d.ch.title(), "Rain on a tent");
  EXPECT_EQ(d.ch.duration(), 300);
  EXPECT_EQ(d.ch.options().a_s, 299);  // Clamped into the video.
  // An unknown length (a live stream) never plans a loop point.
  Deck live({}, 0);
  live.StartPlaying();
  live.Run(5000);
  EXPECT_EQ(live.ch.NextWakeMs(live.now), -1);
}

// The owner's report: a mix with a YouTube source, ambient turned off with
// the footer button and on again: the source played, silently, until its
// volume slider was nudged. Here the shared gain fades back in while the
// player is still starting (a hidden page is slow), so every volume reaches
// the player before it plays and none after: nothing re-asserted it once it
// played. Now the player gets its volume again once it plays.
TEST(AmbientYoutubeChannel, ResumeSendsTheVolumeAgainWhenItPlays) {
  YtOptions o;
  o.fade_in_ms = 0;
  Deck d(o);
  d.StartPlaying();
  d.Run(1500);
  EXPECT_DOUBLE_EQ(d.volume(), 50);
  // Off: the shared gain fades out, then the player pauses.
  d.Run(300, 0.0f);
  d.ch.Stop(d.now, 0);
  d.Collect();
  d.State(kYtPaused);
  EXPECT_DOUBLE_EQ(d.volume(), 0);
  // On: the same player, told to play; the shared gain fades back in.
  d.Clear();
  d.ch.Start(d.now, false);
  d.Collect();
  EXPECT_EQ(d.Count(Type::kPlay), 1);
  EXPECT_EQ(d.Count(Type::kLoad), 0);
  EXPECT_EQ(d.ch.NextWakeMs(d.now), 0);  // The volume goes out at once, not with a fade step.
  for (int i = 1; i <= 10; ++i) d.Run(40, 0.1f * static_cast<float>(i));
  d.Run(200);
  EXPECT_DOUBLE_EQ(d.volume(), 50);
  // Only now does the player say it plays: the volume again.
  d.Clear();
  d.State(kYtBuffering);
  d.State(kYtPlaying);
  EXPECT_EQ(d.ch.NextWakeMs(d.now), 0);
  d.Run(20);
  ASSERT_EQ(d.log.size(), 1u);
  EXPECT_EQ(d.log[0].type, Type::kVolume);
  EXPECT_DOUBLE_EQ(d.log[0].value, 50);
  // Once more a second later (the player may still be settling), then quiet.
  d.Run(1100);
  EXPECT_EQ(d.Count(Type::kVolume), 2);
  EXPECT_DOUBLE_EQ(d.volume(), 50);
  d.Clear();
  d.Run(5000);
  EXPECT_TRUE(d.log.empty());
}

// A new player after the idle browser closed, with the source's own fade
// off: it gets the full volume as soon as it plays, without waiting for a
// fade that never runs.
TEST(AmbientYoutubeChannel, NewPlayerWithoutFadeIsHeardAtOnce) {
  YtOptions o;
  o.fade_in_ms = 0;
  Deck d(o);
  d.StartPlaying();
  d.Run(1500);
  d.ch.Stop(d.now, 0);
  d.Collect();
  d.ch.PlayerLost(d.now);
  d.Clear();
  d.ch.Start(d.now, false);
  d.Collect();
  d.Event(YtEvent::Type::kReady);
  EXPECT_DOUBLE_EQ(d.volume(), 0);  // Silent until it plays.
  d.State(kYtPlaying);
  EXPECT_EQ(d.ch.NextWakeMs(d.now), 0);
  d.Run(20);
  EXPECT_DOUBLE_EQ(d.volume(), 50);
}

TEST(AmbientYoutubeChannel, APlayerThatLostItsVolumeGetsItAgain) {
  YtOptions o;
  o.fade_in_ms = 0;
  Deck d(o);
  d.StartPlaying();
  d.Run(1500);
  d.Clear();
  auto report = [&d](double volume, bool muted) { d.Event(YtEvent::Type::kVolume, muted ? 1 : 0, volume); };
  // What it says matches (YouTube rounds some volumes): nothing to do.
  report(50.4, false);
  d.Run(100);
  EXPECT_TRUE(d.log.empty());
  EXPECT_DOUBLE_EQ(d.ch.player_volume(), 50.4);
  // It dropped its volume by itself: sent again.
  d.Run(700);
  report(0, false);
  d.Run(40);
  EXPECT_EQ(d.Count(Type::kVolume), 1);
  EXPECT_EQ(d.Count(Type::kUnmute), 0);
  EXPECT_DOUBLE_EQ(d.volume(), 50);
  // It turned its own mute on: "unMute" and the volume.
  d.Clear();
  d.Run(700);
  report(50, true);
  d.Run(40);
  EXPECT_EQ(d.Count(Type::kUnmute), 1);
  EXPECT_EQ(d.Count(Type::kVolume), 1);
  EXPECT_TRUE(d.ch.player_muted());
  // A report right after a new volume was sent is about an older one.
  d.Clear();
  d.ch.SetLevel(0.8f, d.now, 0);
  d.Run(40);
  EXPECT_DOUBLE_EQ(d.volume(), 80);
  report(50, false);
  d.Run(40);
  EXPECT_EQ(d.Count(Type::kVolume), 1);
  // A player that never takes it is not asked forever.
  d.Run(700);
  report(80, false);
  d.Clear();
  for (int i = 0; i < 20; ++i) {
    d.Run(700);
    report(10, false);
    d.Run(40);
  }
  EXPECT_EQ(d.Count(Type::kVolume), 5);
  // While it is meant to be paused nothing is sent.
  d.ch.Stop(d.now, 0);
  d.Collect();
  d.Run(700);
  d.Clear();
  report(0, true);
  d.Run(100);
  EXPECT_TRUE(d.log.empty());
}

TEST(AmbientYoutubeChannel, SeeksWithinTheVideoAndTheSection) {
  YtOptions o;
  o.fade_in_ms = 0;
  Deck d(o, 600);
  d.StartPlaying();
  d.Time(100, 600);
  d.Run(1500);
  d.Clear();
  // Playing: at once.
  EXPECT_DOUBLE_EQ(d.ch.Seek(250, d.now), 250);
  d.Collect();
  ASSERT_EQ(d.Count(Type::kSeek), 1);
  EXPECT_EQ(d.Last(Type::kSeek)->value, 250);
  EXPECT_NEAR(d.ch.Position(d.now), 250, 0.01);
  d.Time(101.6);  // A late report from before the seek.
  EXPECT_NEAR(d.ch.Position(d.now), 250, 0.1);
  // Not before the start, not to the very end (it would be over at once).
  EXPECT_DOUBLE_EQ(d.ch.ClampSeek(-5), 0);
  EXPECT_DOUBLE_EQ(d.ch.ClampSeek(9999), 600 - YtChannel::kSeekEndMarginS);
  // A section: seeks stay inside A..B and the loop stays on.
  o.loop = YtLoop::kSection;
  o.a_s = 30;
  o.b_s = 60;
  d.ch.SetOptions(o, d.now);
  EXPECT_DOUBLE_EQ(d.ch.Seek(10, d.now), 30);
  EXPECT_DOUBLE_EQ(d.ch.Seek(75, d.now), 60 - YtChannel::kSeekEndMarginS);
  EXPECT_DOUBLE_EQ(d.ch.Seek(45, d.now), 45);
  EXPECT_EQ(d.ch.options().loop, YtLoop::kSection);
  // Paused: nothing is sent; it continues there when it plays.
  d.ch.Stop(d.now, 0);
  d.Collect();
  d.State(kYtPaused);
  d.Clear();
  EXPECT_DOUBLE_EQ(d.ch.Seek(40, d.now), 40);
  d.Collect();
  EXPECT_EQ(d.Count(Type::kSeek), 0);
  EXPECT_DOUBLE_EQ(d.ch.Position(d.now), 40);
  d.Time(45.2);  // What the paused player still says does not undo it.
  EXPECT_DOUBLE_EQ(d.ch.Position(d.now), 40);
  d.ch.Start(d.now, false);
  d.Collect();
  ASSERT_EQ(d.Count(Type::kSeek), 1);
  EXPECT_EQ(d.Last(Type::kSeek)->value, 40);
  EXPECT_LT(std::find_if(d.log.begin(), d.log.end(), [](const YtCommand& c) { return c.type == Type::kSeek; }),
            std::find_if(d.log.begin(), d.log.end(), [](const YtCommand& c) { return c.type == Type::kPlay; }));
  // Without a player (the idle browser was closed): the new one is created
  // there, even for a source that would start over.
  d.ch.Stop(d.now, 0);
  d.Collect();
  d.ch.PlayerLost(d.now);
  d.Clear();
  d.ch.Seek(50, d.now);
  d.ch.Rewind();
  d.ch.Start(d.now, false);
  d.Collect();
  ASSERT_EQ(d.Count(Type::kLoad), 1);
  EXPECT_EQ(d.Last(Type::kLoad)->value, 50);
  // While the new player loads: the seek follows "ready", before "play".
  d.Event(YtEvent::Type::kReady);
  d.Clear();
  Deck e(o, 600);
  e.ch.Start(e.now, true);
  e.Collect();
  e.ch.Seek(42, e.now);
  e.Clear();
  e.Event(YtEvent::Type::kReady);
  ASSERT_EQ(e.Count(Type::kSeek), 1);
  EXPECT_EQ(e.Last(Type::kSeek)->value, 42);
  EXPECT_EQ(e.log.back().type, Type::kPlay);
}

// ---------------------------------------------------------------------------
// Storage.

std::unique_ptr<db::Database> OpenMigrated() {
  auto db = db::Database::Open(":memory:");
  EXPECT_TRUE(db && db->Migrate(Migrations()));
  return db;
}

YtSource Video(const std::string& title) {
  YtSource s;
  s.video_id = "dQw4w9WgXcQ";
  s.title = title;
  s.duration_s = 212;
  s.thumb = "data:image/jpeg;base64,AAAA";
  return s;
}

TEST(AmbientYoutubeStore, AddListUpdateDelete) {
  auto db = OpenMigrated();
  EXPECT_TRUE(ListYtSources(*db).empty());
  YtSource in = Video("  Heavy   rain \t on a tin roof ");
  in.options.start_s = 42;
  YtSourceResult a = AddYtSource(*db, in);
  ASSERT_EQ(a.error, StoreError::kNone);
  EXPECT_GT(a.source.id, 0);
  EXPECT_EQ(a.source.title, "Heavy rain on a tin roof");
  EXPECT_EQ(a.source.name, "Heavy rain on a tin roof");  // The title until renamed.
  // The same video again (another section of it) is another source.
  in.name = "Second half";
  YtSourceResult b = AddYtSource(*db, in);
  ASSERT_EQ(b.error, StoreError::kNone);
  EXPECT_NE(b.source.id, a.source.id);

  std::vector<YtSource> list = ListYtSources(*db);
  ASSERT_EQ(list.size(), 2u);
  EXPECT_EQ(list[0].id, a.source.id);  // In the order they were added.
  EXPECT_EQ(list[0].video_id, "dQw4w9WgXcQ");
  EXPECT_EQ(list[0].duration_s, 212);
  EXPECT_EQ(list[0].options.start_s, 42);
  EXPECT_EQ(list[0].thumb, "data:image/jpeg;base64,AAAA");
  EXPECT_EQ(list[1].name, "Second half");

  const std::string name = "  Tin roof ";
  YtOptions options = list[0].options;
  options.loop = YtLoop::kSection;
  options.a_s = 10;
  options.b_s = 9999;  // Past the end: clamped to the video.
  YtSourceResult updated = UpdateYtSource(*db, a.source.id, &name, &options);
  ASSERT_EQ(updated.error, StoreError::kNone);
  EXPECT_EQ(updated.source.name, "Tin roof");
  EXPECT_EQ(updated.source.options.loop, YtLoop::kSection);
  EXPECT_EQ(updated.source.options.b_s, 0);
  list = ListYtSources(*db);
  EXPECT_EQ(list[0].name, "Tin roof");
  EXPECT_EQ(list[0].options, updated.source.options);
  // Only the name; only the options.
  const std::string other = "Roof";
  EXPECT_EQ(UpdateYtSource(*db, a.source.id, &other, nullptr).source.options.loop, YtLoop::kSection);
  options.speed = 0.75;
  EXPECT_EQ(UpdateYtSource(*db, a.source.id, nullptr, &options).source.name, "Roof");
  const std::string blank = "  ";
  EXPECT_EQ(UpdateYtSource(*db, a.source.id, &blank, nullptr).error, StoreError::kInvalid);
  EXPECT_EQ(UpdateYtSource(*db, 999, &other, nullptr).error, StoreError::kNotFound);

  EXPECT_EQ(DeleteYtSource(*db, a.source.id), StoreError::kNone);
  EXPECT_EQ(DeleteYtSource(*db, a.source.id), StoreError::kNotFound);
  EXPECT_EQ(ListYtSources(*db).size(), 1u);
}

TEST(AmbientYoutubeStore, ValidatesAndLimits) {
  auto db = OpenMigrated();
  YtSource bad = Video("x");
  bad.video_id = "not-an-id";
  EXPECT_EQ(AddYtSource(*db, bad).error, StoreError::kInvalid);
  // No title (the player did not say): a plain name; a foreign thumbnail is dropped.
  YtSource bare = Video("");
  bare.thumb = "https://example.com/x.jpg";
  bare.duration_s = -4;
  YtSourceResult r = AddYtSource(*db, bare);
  ASSERT_EQ(r.error, StoreError::kNone);
  EXPECT_EQ(r.source.name, "YouTube video");
  EXPECT_TRUE(r.source.thumb.empty());
  EXPECT_EQ(r.source.duration_s, 0);
  // Long titles are cut at a character boundary.
  YtSource longer = Video(std::string(150, 'a') + "\xC3\xA9\xC3\xA9");
  r = AddYtSource(*db, longer);
  ASSERT_EQ(r.error, StoreError::kNone);
  EXPECT_LE(r.source.name.size(), kMaxMixNameBytes);
  EXPECT_LE(r.source.title.size(), kMaxYtTitleBytes);
  for (size_t i = 2; i < kMaxYtSources; ++i) {
    ASSERT_EQ(AddYtSource(*db, Video("v" + std::to_string(i))).error, StoreError::kNone);
  }
  EXPECT_EQ(AddYtSource(*db, Video("one more")).error, StoreError::kFull);
}

TEST(AmbientYoutubeStore, DeletingASourceCleansSavedMixes) {
  auto db = OpenMigrated();
  const int64_t one = AddYtSource(*db, Video("One")).source.id;
  const int64_t two = AddYtSource(*db, Video("Two")).source.id;
  Mix both;
  both.layers = {{"rain", 0.5f}};
  both.yt = {{one, 0.5f, false, false}, {two, 0.4f, true, false}};
  Mix only;
  only.yt = {{one, 0.7f, false, false}};
  Mix none;
  none.layers = {{"wind", 0.3f}};
  ASSERT_EQ(SaveMix(*db, "Both", both).error, StoreError::kNone);
  ASSERT_EQ(SaveMix(*db, "Only", only).error, StoreError::kNone);
  ASSERT_EQ(SaveMix(*db, "None", none).error, StoreError::kNone);
  // A mix of YouTube sources only is a mix.
  ASSERT_EQ(ListMixes(*db).size(), 3u);

  ASSERT_EQ(DeleteYtSource(*db, one), StoreError::kNone);
  std::vector<SavedMix> mixes = ListMixes(*db);
  ASSERT_EQ(mixes.size(), 2u);  // "Only" had nothing else.
  EXPECT_EQ(mixes[0].name, "Both");
  ASSERT_EQ(mixes[0].mix.yt.size(), 1u);
  EXPECT_EQ(mixes[0].mix.yt[0], (YtLayer{two, 0.4f, true, false}));
  EXPECT_EQ(mixes[0].mix.layers.size(), 1u);
  EXPECT_EQ(mixes[1].mix, none);
}

TEST(AmbientYoutubeStore, SkipsBrokenRowsAndStoresNoPlayback) {
  auto db = OpenMigrated();
  ASSERT_TRUE(db->Execute(
      "INSERT INTO yt_sources (video_id, name, title, duration, options, thumb, created_at, updated_at) VALUES "
      "('bad id', 'Broken', '', 0, '', '', 0, 0), "
      "('dQw4w9WgXcQ', 'Odd options', '', 60, 'loop=sideways', 'javascript:alert(1)', 0, 0);"));
  const std::vector<YtSource> list = ListYtSources(*db);
  ASSERT_EQ(list.size(), 1u);
  EXPECT_EQ(list[0].name, "Odd options");
  EXPECT_EQ(list[0].options, NormalizeYtOptions(YtOptions{}, 60));  // Defaults.
  EXPECT_TRUE(list[0].thumb.empty());
  // AMB-012: what was added and how it loops; no positions, play times or counts.
  auto stmt = db->Prepare("SELECT name FROM pragma_table_info('yt_sources') ORDER BY cid;");
  ASSERT_TRUE(stmt);
  std::string columns;
  while (stmt->Step()) columns += stmt->ColumnText(0) + ",";
  EXPECT_EQ(columns, "id,video_id,name,title,duration,options,thumb,created_at,updated_at,");
}

}  // namespace
}  // namespace veyra::ambient
