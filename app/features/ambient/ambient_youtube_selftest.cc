// --veyra-ambient-yt-test[=<youtube url>|manual]: end-to-end check of the
// ambient player's YouTube sources in the real browser, driven through the
// feature's own bridge commands and the test hook ambient.testYoutube. It
// needs the network and plays a real video in the hidden browser for about
// a minute, at a whisper (master volume 15 %: player volume 1, the quietest
// it has); the generated sounds render to the null sink as in the other
// ambient test. Without a connection to YouTube it logs "AMBYTTEST SKIP"
// and ends with exit code 0.
//
//   0  idle: no hidden browser exists; links that are not YouTube videos and
//      a private window's "add" are refused
//   1  add from a link with play: the player itself reports title and
//      length, the poster image is stored, the source is saved
//   2  it plays: one hidden browser that is no tab (not in the tab list, no
//      speaker state, no ducking by its own sound), window never visible,
//      asleep once playing
//   3  paused and resumed with the footer button (with the fades off, then
//      on), then with pause / play: heard again each time (Heard: the player's own report of its volume
//      and mute, not only what was sent)
//   4  the position advances; ducking lowers the player's volume and
//      restores it (heard again)
//   5  section loop A-B: the position wraps from B back to A
//   6  mute silences it; solo also silences the generated sounds; both back
//   7  a saved mix restores the source after another mix played (heard)
//   8  the sleep timer fades it out and pauses the player (browser muted);
//      played again, it is heard
//   9  the idle browser is closed; playing again makes a new one and
//      continues where it stopped (heard)
//  10  deleting the source removes it from the mix, the library and the
//      saved mix; a video that does not exist is refused with a message
//
// "manual" runs no steps (the test hooks stay on for scripted experiments).
// "AMBYTTEST <check> PASS|FAIL" and "AMBYTTEST RESULT PASS|FAIL|SKIP" lines in
// the debug log; exit code 0 on pass or skip. tests/ambient/
// ambient_youtube_e2e.ps1 runs it.
//
// Covers: AMB-006, AMB-007, AMB-008, AMB-012

#include "app/features/ambient/ambient_youtube_selftest.h"

#include <cmath>
#include <cstdio>
#include <functional>
#include <string>

#include "app/core/ui_scheme.h"
#include "app/core/veyra_app.h"
#include "app/features/ambient/ambient_feature.h"
#include "app/services/prefs/prefs.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_command_line.h"
#include "include/cef_parser.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"

namespace veyra {

namespace {

// "Me at the zoo": the first video on YouTube, 19 s, embeddable.
constexpr char kDefaultUrl[] = "https://www.youtube.com/watch?v=jNQXAC9IVRw";
// A well-formed id that names no video.
constexpr char kMissingUrl[] = "https://youtu.be/zzzzzzzzzz0";

class TestCallback : public CefMessageRouterBrowserSide::Callback {
 public:
  void Success(const CefString& response) override {
    ok = true;
    reply = response.ToString();
  }
  void Success(const void*, size_t) override { ok = true; }
  void Failure(int error_code, const CefString& error_message) override {
    failed = true;
    code = error_code;
    reply = error_message.ToString();
  }
  bool done() const { return ok || failed; }
  CefRefPtr<CefDictionaryValue> dict() const {
    CefRefPtr<CefValue> v = ok ? CefParseJSON(reply, JSON_PARSER_RFC) : nullptr;
    return v && v->GetType() == VTYPE_DICTIONARY ? v->GetDictionary() : CefDictionaryValue::Create();
  }
  bool ok = false;
  bool failed = false;
  int code = 0;
  std::string reply;

 private:
  IMPLEMENT_REFCOUNTING(TestCallback);
};

struct TestState {
  bool ok = true;
  bool done = false;
  int polls = 0;
  std::string url = kDefaultUrl;
  CefRefPtr<TestCallback> pending;
  double source = 0;
  int tabs_before = 0;
  double volume_before = 0;
  double position_max = 0;
  bool wrapped = false;
  double paused_at = 0;
  std::string last_mix_before;
};

TestState& T() {
  static TestState state;
  return state;
}

void Check(const std::string& what, bool ok, const std::string& detail = {}) {
  LOG(WARNING) << "AMBYTTEST " << what << (ok ? " PASS" : " FAIL") << (detail.empty() ? "" : " ") << detail;
  if (!ok) T().ok = false;
}

std::string Fmt(double v) {
  char buf[32];
  snprintf(buf, sizeof(buf), "%.2f", v);
  return buf;
}

double Num(CefRefPtr<CefDictionaryValue> d, const char* key) {
  if (!d) return 0;
  switch (d->GetType(key)) {
    case VTYPE_INT:
      return d->GetInt(key);
    case VTYPE_DOUBLE:
      return d->GetDouble(key);
    default:
      return 0;
  }
}

}  // namespace

// One bridge command, as the sidebar of a (private) window would send it.
static CefRefPtr<TestCallback> Call(AmbientFeature* f, const std::string& cmd, const std::string& json = "{}",
                                    bool is_private = false) {
  BridgeRequest request;
  request.cmd = cmd;
  CefRefPtr<CefValue> value = CefParseJSON(json, JSON_PARSER_RFC);
  request.args = value && value->GetType() == VTYPE_DICTIONARY ? value->GetDictionary()
                                                                : CefDictionaryValue::Create();
  request.page_host = "ui";
  request.is_private = is_private;
  CefRefPtr<TestCallback> callback = new TestCallback();
  f->HandleCommand(request, callback);
  return callback;
}

// The first channel of the test hook's reply (an empty dictionary if none).
// A copy: a value taken out of a dictionary dies with that dictionary.
static CefRefPtr<CefDictionaryValue> Channel(CefRefPtr<CefDictionaryValue> test) {
  CefRefPtr<CefListValue> list = test->GetList("channels");
  return list && list->GetSize() ? list->GetDictionary(0)->Copy(false) : CefDictionaryValue::Create();
}

static size_t ListSize(CefRefPtr<CefDictionaryValue> d, const char* key) {
  CefRefPtr<CefListValue> list = d->GetList(key);
  return list ? list->GetSize() : 0;
}

static std::string Describe(CefRefPtr<CefDictionaryValue> t) {
  CefRefPtr<CefDictionaryValue> c = Channel(t);
  return "host=" + std::to_string(t->GetBool("host")) + " created=" + std::to_string(t->GetInt("hostsCreated")) +
         " awake=" + std::to_string(t->GetBool("awake")) + " muted=" + std::to_string(t->GetBool("muted")) +
         " hidden=" + std::to_string(t->GetBool("windowHidden")) + " fade=" + Fmt(Num(t, "fade")) +
         " duck=" + Fmt(Num(t, "duck")) + " phase=" + c->GetString("phase").ToString() +
         " want=" + std::to_string(c->GetBool("wantsPlay")) + " vol=" + Fmt(Num(c, "volume")) +
         " gain=" + std::to_string(Num(c, "gain")).substr(0, 7) +
         " playerVol=" + Fmt(Num(c, "playerVolume")) + (c->GetBool("playerMuted") ? " playerMuted" : "") +
         " pos=" + Fmt(Num(c, "position")) + "/" + Fmt(Num(c, "duration")) + " err=" + c->GetString("error").ToString();
}

// The source is heard: it plays, the hidden browser is not muted, and the
// player itself (what it reports, not only what was sent to it) has the
// volume that was sent (whole numbers), with its own mute off.
static bool Heard(CefRefPtr<CefDictionaryValue> t) {
  CefRefPtr<CefDictionaryValue> c = Channel(t);
  const double sent = Num(c, "volume");
  const double player = Num(c, "playerVolume");
  return c->GetString("phase") == "playing" && !t->GetBool("muted") && sent > 0 && !c->GetBool("playerMuted") &&
         player > 0 && std::abs(player - sent) < 0.5;
}

void AmbientYoutubeSelfTest::Begin(AmbientFeature* f) {
  const std::string value =
      CefCommandLine::GetGlobalCommandLine()->GetSwitchValue("veyra-ambient-yt-test").ToString();
  LOG(WARNING) << "AMBYTTEST start" << (value == "manual" ? " (manual: hooks only)" : "");
  if (value == "manual") return;
  if (!value.empty()) T().url = value;
  Later(f, 0, 2500);
}

void AmbientYoutubeSelfTest::Later(AmbientFeature* f, int step, int delay_ms) {
  std::weak_ptr<int> alive = f->alive_;
  CefPostDelayedTask(TID_UI, base::BindOnce(
                                 [](std::weak_ptr<int> alive, AmbientFeature* f, int step) {
                                   if (alive.lock()) AmbientYoutubeSelfTest::Step(f, step);
                                 },
                                 alive, f, step),
                     delay_ms);
}

void AmbientYoutubeSelfTest::Finish(AmbientFeature* f, bool skipped) {
  TestState& t = T();
  if (t.done) return;
  t.done = true;
  // Which hosts the players talked to (docs/NETWORK_ENDPOINTS.md).
  if (f->youtube_) {
    CefRefPtr<CefDictionaryValue> test = f->youtube_->TestDict();
    CefRefPtr<CefListValue> hosts = test->GetList("hosts");
    std::string line;
    for (size_t i = 0; hosts && i < hosts->GetSize(); ++i) line += " " + hosts->GetString(i).ToString();
    LOG(WARNING) << "AMBYTTEST hosts" << line;
  }
  LOG(WARNING) << "AMBYTTEST RESULT " << (skipped && t.ok ? "SKIP" : t.ok ? "PASS" : "FAIL");
  SetBrowserExitCode(t.ok ? 0 : 1);
  Call(f, "ambient.pause");
  if (f->player_) f->player_->StopNow();
  // Closing every tab closes the windows; the last one quits (after the
  // hidden browser has closed).
  for (const TabInfo& tab : f->host_->AllTabs()) f->host_->CloseTab(tab.tab_id);
}

void AmbientYoutubeSelfTest::Step(AmbientFeature* f, int step) {
  TestState& t = T();
  auto test = [f]() { return f->youtube_->TestDict(); };
  auto state_youtube = [f]() -> CefRefPtr<CefDictionaryValue> {
    CefRefPtr<CefDictionaryValue> state = f->StateDict();
    CefRefPtr<CefListValue> list = state->GetList("youtube");
    return list && list->GetSize() ? list->GetDictionary(0)->Copy(false) : CefDictionaryValue::Create();
  };
  const std::string id = std::to_string(static_cast<long long>(t.source));
  // Runs |step| again after |ms| until |ready| (at most |max| times); true
  // when the caller should go on.
  auto wait = [&](bool ready, int max, int ms) {
    if (ready || ++t.polls >= max) {
      t.polls = 0;
      return true;
    }
    Later(f, step, ms);
    return false;
  };

  switch (step) {
    case 0: {
      Check("idle-no-browser", !test()->GetBool("host") && test()->GetInt("hostsCreated") == 0, Describe(test()));
      Call(f, "ambient.setSettings", R"({"fadeInMs":300,"fadeOutMs":300,"timerFadeSec":5,"duckMode":"duck","duckLevel":20})");
      Call(f, "ambient.pause");
      Call(f, "ambient.setMix", R"({"master":0.15,"layers":[]})");
      for (const char* bad : {R"({"url":"https://example.com/watch?v=jNQXAC9IVRw"})",
                              R"({"url":"https://www.youtube.com/playlist?list=PL123"})", R"({"url":"jNQXAC9IVRw"})",
                              R"({"url":42})", R"({})"}) {
        auto r = Call(f, "ambient.addYoutube", bad);
        Check("refuses-non-video-link", r->failed && r->code == 400, bad);
      }
      auto priv = Call(f, "ambient.addYoutube", "{\"url\":\"" + t.url + "\"}", /*is_private=*/true);
      Check("private-add-refused", priv->failed && priv->code == 403);
      Check("nothing-contacted-yet", !test()->GetBool("host"));
      // The player's page and frames never get Veyra's bridge.
      Check("no-bridge-for-player-pages",
            !IsBridgeUrl(std::string(YoutubeHost::kOrigin) + "/ambient/player") &&
                !IsBridgeUrl("https://www.youtube-nocookie.com/embed/jNQXAC9IVRw"));
      // Not at launch: "play when Veyra starts" with a mix that holds a
      // YouTube source starts no player (and, with nothing else in the mix,
      // nothing at all) until the user presses play.
      {
        const ambient::Mix before = f->current_mix_;  // The whisper-quiet master volume.
        ambient::Mix only;
        only.master = before.master;
        only.yt = {{1, 0.6f, false, false}};
        f->Play(only, "custom", "", /*user=*/false, /*persist=*/false);
        Check("no-player-without-user-action", !f->playing_ && !f->youtube_armed_ && !test()->GetBool("host"));
        f->SetCurrentMix(before, "custom", "", /*persist=*/false);
      }
      t.tabs_before = static_cast<int>(f->host_->AllTabs().size());
      t.last_mix_before = f->host_->Prefs().GetString("ambient.lastMix");
      t.pending = Call(f, "ambient.addYoutube", "{\"url\":\"" + t.url + "\",\"play\":true}");
      Check("add-is-asynchronous", !t.pending->done());
      Later(f, 1, 500);
      return;
    }
    case 1: {
      if (!wait(t.pending->done(), 60, 500)) return;
      if (t.pending->failed && t.pending->code == 504) {
        LOG(WARNING) << "AMBYTTEST SKIP YouTube not reachable: " << t.pending->reply;
        return Finish(f, /*skipped=*/true);
      }
      Check("add-reply", t.pending->ok, t.pending->reply.substr(0, 200));
      if (!t.pending->ok) return Finish(f, false);
      CefRefPtr<CefDictionaryValue> s = t.pending->dict();
      t.source = Num(s, "id");
      Check("source-saved", t.source >= 1 && !s->GetString("videoId").empty() &&
                                f->youtube_->Find(static_cast<int64_t>(t.source)) != nullptr);
      Check("title-from-player", !s->GetString("title").empty() && s->GetString("name") == s->GetString("title"),
            s->GetString("title").ToString());
      Check("length-from-player", Num(s, "duration") > 1, Fmt(Num(s, "duration")));
      const std::string thumb = s->GetString("thumb").ToString();
      Check("poster-image-stored", thumb.rfind("data:image/jpeg;base64,", 0) == 0 && thumb.size() > 500,
            std::to_string(thumb.size()) + " bytes");
      Check("library-lists-source", ListSize(f->LibraryDict(), "youtube") == 1);
      Check("added-to-mix", f->current_mix_.yt.size() == 1 && f->playing_,
            ambient::SerializeMix(f->current_mix_));
      Later(f, 2, 300);
      return;
    }
    case 2: {
      CefRefPtr<CefDictionaryValue> d = test();
      const bool playing = Channel(d)->GetString("phase") == "playing" && !d->GetBool("awake");
      if (!wait(playing, 100, 300)) return;
      Check("playing", playing, Describe(d));
      Check("one-hidden-browser", d->GetBool("host") && d->GetInt("hostsCreated") == 1 && d->GetBool("windowHidden"),
            Describe(d));
      Check("asleep-while-playing", !d->GetBool("awake") && !d->GetBool("muted"), Describe(d));
      // Not a tab: not in the tab list, unknown to the tab lookup, and its
      // sound is no tab's sound (no speaker, no ducking of itself).
      TabInfo info;
      Check("not-a-tab", static_cast<int>(f->host_->AllTabs().size()) == t.tabs_before &&
                             !f->host_->FindTabByBrowserId(d->GetInt("browserId"), &info),
            std::to_string(f->host_->AllTabs().size()) + " tabs");
      Check("state-reports-player", f->StateDict()->GetBool("playing") &&
                                        state_youtube()->GetString("status") == "playing" &&
                                        Num(state_youtube(), "source") == t.source);
      Check("native-player-not-needed", !f->player_ || !f->player_->stats().thread_alive);
      Check("last-mix-stored", f->host_->Prefs().GetString("ambient.lastMix").find("yt:" + id + "=0.60") !=
                                   std::string::npos,
            f->host_->Prefs().GetString("ambient.lastMix"));
      Later(f, 50, 1500);
      return;
    }
    // Off and on with the footer button while the fades are off ("Fade in:
    // Off"): nothing fades, so nothing but the resume itself may send the
    // volume (before round 11 nothing did, and the source played at volume
    // 0 until its slider moved).
    case 50: {
      CefRefPtr<CefDictionaryValue> d = test();
      if (!wait(Heard(d), 20, 300)) return;
      Call(f, "ambient.setSettings", R"({"fadeInMs":0,"fadeOutMs":0})");
      Call(f, "ambient.toggle");
      Later(f, 51, 800);
      return;
    }
    case 51: {
      CefRefPtr<CefDictionaryValue> d = test();
      Check("toggle-pauses-without-fade", !f->playing_ && !Channel(d)->GetBool("wantsPlay") && d->GetBool("muted") &&
                                              Num(Channel(d), "volume") == 0,
            Describe(d));
      Call(f, "ambient.toggle");
      Later(f, 52, 300);
      return;
    }
    case 52: {
      CefRefPtr<CefDictionaryValue> d = test();
      if (!wait(Heard(d), 30, 300)) return;
      Check("resume-without-fades-heard", Heard(d), Describe(d));
      Call(f, "ambient.setSettings", R"({"fadeInMs":300,"fadeOutMs":300})");
      Later(f, 30, 300);
      return;
    }
    // Paused and resumed (the footer button, then the mini-player's play
    // button): the source must be heard again, not only "playing" (a player
    // that plays at volume 0 or with its own mute on looks just the same).
    case 30: {
      CefRefPtr<CefDictionaryValue> d = test();
      if (!wait(Heard(d), 20, 300)) return;
      Check("heard-before-pause", Heard(d), Describe(d));
      Call(f, "ambient.toggle");
      Later(f, 31, 1500);
      return;
    }
    case 31: {
      CefRefPtr<CefDictionaryValue> d = test();
      Check("toggle-pauses-player", !f->playing_ && !Channel(d)->GetBool("wantsPlay") && d->GetBool("muted"),
            Describe(d));
      Call(f, "ambient.toggle");
      Later(f, 32, 300);
      return;
    }
    case 32: {
      CefRefPtr<CefDictionaryValue> d = test();
      if (!wait(Heard(d), 30, 300)) return;
      Check("toggle-resume-heard", Heard(d), Describe(d));
      Call(f, "ambient.pause");
      Later(f, 33, 1500);
      return;
    }
    case 33: {
      CefRefPtr<CefDictionaryValue> d = test();
      Check("pause-pauses-player", !f->playing_ && !Channel(d)->GetBool("wantsPlay"), Describe(d));
      Call(f, "ambient.play");
      Later(f, 34, 300);
      return;
    }
    case 34: {
      CefRefPtr<CefDictionaryValue> d = test();
      if (!wait(Heard(d), 30, 300)) return;
      Check("play-resume-heard", Heard(d), Describe(d));
      Later(f, 3, 1500);
      return;
    }
    case 3: {
      CefRefPtr<CefDictionaryValue> d = test();
      Check("position-advances", Num(Channel(d), "position") > 1.0, Describe(d));
      // Slider 0.6 squared x master 0.15 squared x 0.5 trim = a gain of
      // 0.4 %, sent as volume 1: the quietest the player can be (it keeps
      // whole numbers only; 0 would be silence).
      t.volume_before = Num(Channel(d), "gain");
      Check("whisper-volume", Num(Channel(d), "volume") == 1 && t.volume_before > 0.002 && t.volume_before < 0.007,
            Describe(d));
      Check("own-sound-does-not-duck", f->audible_tabs_.empty() && !f->ducker_.ducked());
      TabInfo fake;
      fake.tab_id = 987654;
      fake.audible = true;
      f->OnTabAudioChanged(fake);
      Later(f, 4, 1200);
      return;
    }
    case 4: {
      CefRefPtr<CefDictionaryValue> d = test();
      const double v = Num(Channel(d), "gain");
      Check("ducked-volume", f->ducker_.ducked() && v > 0 && v < t.volume_before * 0.4, Describe(d));
      TabInfo fake;
      fake.tab_id = 987654;
      fake.audible = false;
      f->OnTabAudioChanged(fake);
      // Section loop: 2 s to 5 s, no fades (the seek is what is checked).
      auto r = Call(f, "ambient.updateYoutube",
                    "{\"id\":" + id + R"(,"options":{"loop":"section","a":2,"b":5,"fadeLoop":false}})");
      Check("options-saved", r->ok || !r->done(), r->reply);
      t.position_max = 0;
      t.wrapped = false;
      Later(f, 5, 300);
      return;
    }
    case 5: {
      CefRefPtr<CefDictionaryValue> d = test();
      const double pos = Num(Channel(d), "position");
      // Seen near B, then back near A.
      if (pos > 4.0) t.position_max = pos;
      if (t.position_max > 4.0 && pos < 3.5) t.wrapped = true;
      if (!wait(t.wrapped, 40, 250)) return;
      Check("section-loop-wraps", t.wrapped && pos >= 1.5 && pos < 5.6,
            "max " + Fmt(t.position_max) + " " + Describe(d));
      Check("unducked-volume", Num(Channel(d), "gain") > t.volume_before * 0.8, Describe(d));
      const ambient::YtSource* source = f->youtube_->Find(static_cast<int64_t>(t.source));
      Check("options-stored", source && source->options.loop == ambient::YtLoop::kSection &&
                                  source->options.a_s == 2 && source->options.b_s == 5);
      auto bad = Call(f, "ambient.updateYoutube", "{\"id\":" + id + R"(,"options":{"speed":9}})");
      Check("options-validated", bad->failed && bad->code == 400);
      Later(f, 43, 300);
      return;
    }
    case 43: {
      // After ducking (and the seeks of the loop) it is heard as before.
      CefRefPtr<CefDictionaryValue> d = test();
      if (!wait(Heard(d), 20, 300)) return;
      Check("unducked-heard", Heard(d), Describe(d));
      // Mute, then a generated sound and solo.
      Call(f, "ambient.setYoutube", "{\"source\":" + id + R"(,"muted":true})");
      Later(f, 6, 700);
      return;
    }
    case 6: {
      CefRefPtr<CefDictionaryValue> d = test();
      Check("mute-silences", Num(Channel(d), "volume") == 0 && Channel(d)->GetString("phase") == "playing",
            Describe(d));
      Call(f, "ambient.setYoutube", "{\"source\":" + id + R"(,"muted":false})");
      Call(f, "ambient.setSound", R"({"sound":"rain","volume":0.5})");
      Later(f, 7, 900);
      return;
    }
    case 7: {
      Check("generated-sound-alongside", f->player_ && f->player_->stats().thread_alive &&
                                             Num(Channel(test()), "volume") > 0,
            Describe(test()));
      Call(f, "ambient.setYoutube", "{\"source\":" + id + R"(,"solo":true})");
      Later(f, 8, 1200);
      return;
    }
    case 8: {
      Check("solo-silences-generated-sounds", !f->player_->stats().thread_alive &&
                                                  Num(Channel(test()), "volume") > 0 && f->playing_,
            Describe(test()));
      Call(f, "ambient.setYoutube", "{\"source\":" + id + R"(,"solo":false})");
      t.pending = Call(f, "ambient.saveMix", R"({"name":"YouTube test"})");
      Later(f, 9, 900);
      return;
    }
    case 9: {
      Check("unsolo-restores-generated-sounds", f->player_->stats().thread_alive);
      Check("mix-saved-with-source", t.pending->ok && f->mixes_.size() == 1 && f->mixes_[0].mix.yt.size() == 1 &&
                                         f->mixes_[0].mix.layers.size() == 1,
            t.pending->reply.substr(0, 160));
      // Another mix: the source fades out and its player goes.
      Call(f, "ambient.play", R"({"preset":"focus"})");
      Later(f, 10, 2500);
      return;
    }
    case 10: {
      CefRefPtr<CefDictionaryValue> d = test();
      Check("other-mix-drops-source", ListSize(d, "channels") == 0 && f->current_mix_.yt.empty(),
            Describe(d));
      Check("browser-kept-for-a-while", d->GetBool("host") && d->GetBool("muted"), Describe(d));
      Call(f, "ambient.play", "{\"mixId\":" + std::to_string(f->mixes_.empty() ? 0 : f->mixes_[0].id) + "}");
      Later(f, 11, 300);
      return;
    }
    case 11: {
      CefRefPtr<CefDictionaryValue> d = test();
      const bool playing = Channel(d)->GetString("phase") == "playing";
      if (!wait(Heard(d), 80, 300)) return;
      Check("saved-mix-restores-source", playing && f->current_source_.rfind("mix:", 0) == 0 &&
                                             d->GetInt("hostsCreated") == 1,
            Describe(d));
      Check("mix-switch-heard", Heard(d), Describe(d));
      // Sleep timer: 3 s, fading over the last 3 s.
      Call(f, "ambient.setMaster", R"({"volume":0.15})");
      auto timer = Call(f, "ambient.setTimer", R"({"seconds":3})");
      Check("timer-set", timer->ok);
      Later(f, 12, 1700);
      return;
    }
    case 12: {
      CefRefPtr<CefDictionaryValue> d = test();
      Check("timer-fading", Num(d, "fade") > 0.03 && Num(d, "fade") < 0.97 && f->playing_ == false, Describe(d));
      Later(f, 13, 2600);
      return;
    }
    case 13: {
      CefRefPtr<CefDictionaryValue> d = test();
      Check("timer-paused-player", !f->playing_ && f->paused_by_ == AmbientFeature::PausedBy::kTimer &&
                                       !Channel(d)->GetBool("wantsPlay") && d->GetBool("muted") &&
                                       Num(d, "fade") == 0,
            Describe(d));
      // Played again after the timer ended.
      Call(f, "ambient.toggle");
      Later(f, 40, 300);
      return;
    }
    case 40: {
      CefRefPtr<CefDictionaryValue> d = test();
      if (!wait(Heard(d), 30, 300)) return;
      Check("timer-replay-heard", Heard(d), Describe(d));
      Call(f, "ambient.pause");
      Later(f, 41, 800);
      return;
    }
    case 41: {
      CefRefPtr<CefDictionaryValue> d = test();
      t.paused_at = Num(Channel(d), "position");
      // An automatic start, as "play when Veyra starts" does it in a new
      // session: the generated sounds play, the YouTube player stays paused
      // and muted until the user presses play.
      f->youtube_armed_ = false;
      f->Play(f->current_mix_, f->current_source_, f->current_name_, /*user=*/false, /*persist=*/false);
      d = test();
      Check("auto-start-plays-no-youtube", f->playing_ && !f->youtube_armed_ && !Channel(d)->GetBool("wantsPlay") &&
                                               d->GetBool("muted") && f->player_ && f->player_->stats().thread_alive,
            Describe(d));
      Call(f, "ambient.pause");
      // The idle browser goes after a while (here: at once).
      Call(f, "ambient.testYoutube", R"({"idleMs":400})");
      Later(f, 14, 300);
      return;
    }
    case 14: {
      CefRefPtr<CefDictionaryValue> d = test();
      // Gone means closed: the app no longer waits for it.
      if (!wait(!d->GetBool("host") && BackgroundBrowserCount() == 0, 30, 300)) return;
      Check("idle-browser-closed", !d->GetBool("host") && BackgroundBrowserCount() == 0, Describe(d));
      Check("source-remembered", ListSize(d, "channels") == 1 && !Channel(d)->GetBool("loaded"),
            Describe(d));
      Call(f, "ambient.testYoutube", R"({"idleMs":120000})");
      auto toggle = Call(f, "ambient.toggle");
      Check("toggle-resumes", toggle->ok && f->playing_);
      Later(f, 15, 300);
      return;
    }
    case 15: {
      CefRefPtr<CefDictionaryValue> d = test();
      const bool playing = Channel(d)->GetString("phase") == "playing";
      if (!wait(playing, 100, 300)) return;
      Check("new-browser-plays", playing && d->GetInt("hostsCreated") == 2 && d->GetBool("windowHidden"),
            Describe(d));
      // It continues inside the section it was in, not from the start offset.
      Check("continues-where-it-stopped", Num(Channel(d), "position") >= 1.5, Fmt(t.paused_at) + " -> " + Describe(d));
      Later(f, 42, 300);
      return;
    }
    case 42: {
      CefRefPtr<CefDictionaryValue> d = test();
      if (!wait(Heard(d), 30, 300)) return;
      Check("idle-replay-heard", Heard(d), Describe(d));
      // Deleting the source: out of the mix, the library and the saved mix.
      t.pending = Call(f, "ambient.deleteYoutube", "{\"id\":" + id + "}");
      Later(f, 16, 1500);
      return;
    }
    case 16: {
      CefRefPtr<CefDictionaryValue> d = test();
      Check("delete-reply", t.pending->ok, t.pending->reply);
      Check("deleted-everywhere", f->youtube_->sources().empty() && f->current_mix_.yt.empty() &&
                                      ListSize(d, "channels") == 0 &&
                                      ListSize(f->LibraryDict(), "youtube") == 0,
            Describe(d));
      Check("saved-mix-cleaned", f->mixes_.size() == 1 && f->mixes_[0].mix.yt.empty() &&
                                     f->mixes_[0].mix.layers.size() == 1);
      Check("generated-sound-keeps-playing", f->playing_ && f->player_->stats().thread_alive);
      auto gone = Call(f, "ambient.setYoutube", "{\"source\":" + id + R"(,"volume":0.5})");
      Check("deleted-source-unknown", gone->failed && gone->code == 404);
      // A video that does not exist: refused with a sentence for the user.
      t.pending = Call(f, "ambient.addYoutube", std::string("{\"url\":\"") + kMissingUrl + "\"}");
      Later(f, 17, 500);
      return;
    }
    default: {
      if (!wait(t.pending->done(), 50, 500)) return;
      Check("missing-video-refused", t.pending->failed && (t.pending->code == 404 || t.pending->code == 422) &&
                                         t.pending->reply.size() > 10,
            std::to_string(t.pending->code) + " " + t.pending->reply);
      Check("nothing-saved-for-it", f->youtube_->sources().empty());
      Finish(f, false);
      return;
    }
  }
}

}  // namespace veyra
