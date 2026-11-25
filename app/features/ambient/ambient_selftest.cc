// --veyra-ambient-test: end-to-end check of the ambient player in the real
// browser, driven through the feature's own bridge commands. Nothing is
// heard: the player renders to the null sink (no device opened).
//
//   1  idle: no audio thread, no sink; then ambient.play {preset: focus}
//   2  playing: thread alive, null sink open (no device), frames rendered at
//      real-time pace, non-silent and finite output, faded in, 2 layers;
//      the last mix is stored as a setting
//   3  a real tab that plays (silent) audio: the speaker state (TAB-005)
//      ducks the player to 20 %; closing the tab restores full level
//   4  duck mode "pause": a tab playing sound pauses the player and releases
//      the device; when it stops, the player resumes
//   5  sleep timer: fades out over the last seconds, then stops and releases
//      the device
//   6  a private window's changes are not written; saving from it is refused
//   7  saved mixes: save, list, delete (ambient.db)
//   8  pause releases the device; the thread ends
//
// --veyra-ambient-test=measure: plays a 3-sound mix on the real device fed
// with silence (--veyra-ambient-silent-device is implied) and logs process
// and audio-thread CPU and memory while idle, playing and after stopping
// (AMB-010 budgets).
//
// "AMBTEST <check> PASS|FAIL" and "AMBTEST RESULT PASS|FAIL" lines in the
// debug log; the exit code is 0 only on pass. tests/ambient/ambient_e2e.ps1
// runs it with --autoplay-policy=no-user-gesture-required.
//
// Covers: AMB-001, AMB-004, AMB-007, AMB-008, AMB-010, AMB-012

#include "app/features/ambient/ambient_selftest.h"

#include <chrono>
#include <cstdio>
#include <memory>
#include <string>

#include "app/core/veyra_app.h"
#include "app/features/ambient/ambient_feature.h"
#include "app/services/prefs/prefs.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_command_line.h"
#include "include/cef_parser.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#elif defined(__APPLE__)
#include <mach/mach.h>
#include <sys/resource.h>
#include <unistd.h>
#endif

namespace veyra {

namespace {

// A page with silent audio that starts playing at once (the e2e script
// allows autoplay): "audible" for the browser, nothing heard. No '#'/'%'.
constexpr char kAudioPage[] =
    "data:text/html,<title>AmbAudio</title><h1>Audio</h1><script>"
    "const n=8000,b=new Uint8Array(44+n),v=new DataView(b.buffer);"
    "const s=(o,t)=>[...t].forEach((c,i)=>b[o+i]=c.charCodeAt(0));"
    "s(0,'RIFF');v.setUint32(4,36+n,true);s(8,'WAVEfmt ');v.setUint32(16,16,true);"
    "v.setUint16(20,1,true);v.setUint16(22,1,true);v.setUint32(24,8000,true);"
    "v.setUint32(28,8000,true);v.setUint16(32,1,true);"
    "v.setUint16(34,8,true);s(36,'data');v.setUint32(40,n,true);b.fill(128,44);"
    "let x='';for(const c of b)x+=String.fromCharCode(c);"
    "const a=document.createElement('audio');a.src='data:audio/wav;base64,'+btoa(x);a.loop=true;"
    "document.body.append(a);"
    "a.play().then(()=>document.title='AmbAudio playing',e=>document.title='AmbAudio blocked '+e.name);"
    "</script>";

struct TestState {
  bool ok = true;
  bool done = false;
  int audio_tab = 0;
  int polls = 0;
  std::string last_mix_before;
  // Measure mode.
  double cpu0 = 0, thread_cpu0 = 0;
  int64_t wall0 = 0;
  uint64_t idle_private = 0, idle_ws = 0;
};

TestState& T() {
  static TestState state;
  return state;
}

void Check(const std::string& what, bool ok, const std::string& detail = {}) {
  LOG(WARNING) << "AMBTEST " << what << (ok ? " PASS" : " FAIL") << (detail.empty() ? "" : " ")
               << detail;
  if (!ok) T().ok = false;
}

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
  bool ok = false;
  bool failed = false;
  int code = 0;
  std::string reply;

 private:
  IMPLEMENT_REFCOUNTING(TestCallback);
};

std::string Fmt(double v) {
  char buf[32];
  snprintf(buf, sizeof(buf), "%.3f", v);
  return buf;
}

#if defined(_WIN32)
double ProcessCpuSeconds() {
  FILETIME created, exited, kernel, user;
  if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) return 0;
  auto v = [](const FILETIME& f) {
    return static_cast<double>((static_cast<uint64_t>(f.dwHighDateTime) << 32) | f.dwLowDateTime) / 1e7;
  };
  return v(kernel) + v(user);
}
void Memory(uint64_t* private_bytes, uint64_t* working_set) {
  PROCESS_MEMORY_COUNTERS_EX pmc = {};
  pmc.cb = sizeof(pmc);
  if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc),
                           sizeof(pmc))) {
    *private_bytes = pmc.PrivateUsage;
    *working_set = pmc.WorkingSetSize;
  }
}
int Cores() {
  SYSTEM_INFO si;
  GetSystemInfo(&si);
  return static_cast<int>(si.dwNumberOfProcessors);
}
#elif defined(__APPLE__)
double ProcessCpuSeconds() {
  rusage usage = {};
  if (getrusage(RUSAGE_SELF, &usage) != 0) return 0;
  auto v = [](const timeval& t) { return static_cast<double>(t.tv_sec) + static_cast<double>(t.tv_usec) / 1e6; };
  return v(usage.ru_utime) + v(usage.ru_stime);
}
void Memory(uint64_t* private_bytes, uint64_t* working_set) {
  // The footprint is what Activity Monitor shows as "Memory" (the private
  // bytes' counterpart); the resident size is the working set.
  task_vm_info_data_t info = {};
  mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
  if (task_info(mach_task_self(), TASK_VM_INFO, reinterpret_cast<task_info_t>(&info), &count) == KERN_SUCCESS) {
    *private_bytes = info.phys_footprint;
    *working_set = info.resident_size;
  }
}
int Cores() {
  const long n = sysconf(_SC_NPROCESSORS_ONLN);
  return n > 0 ? static_cast<int>(n) : 1;
}
#else
double ProcessCpuSeconds() { return 0; }
void Memory(uint64_t*, uint64_t*) {}
int Cores() { return 1; }
#endif

int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

}  // namespace

// Sends one bridge command to the feature as the sidebar of a (private)
// window would, and returns the captured reply.
static CefRefPtr<TestCallback> Call(AmbientFeature* f, const std::string& cmd,
                                    const std::string& json = "{}", bool is_private = false) {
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

void AmbientSelfTest::Begin(AmbientFeature* f) {
  const bool measure =
      CefCommandLine::GetGlobalCommandLine()->GetSwitchValue("veyra-ambient-test").ToString() == "measure";
  LOG(WARNING) << "AMBTEST start" << (measure ? " (measure)" : "") << ", null sink "
               << (f->null_sink_ ? "on" : "off");
  // Measuring: let the new browser settle first (its memory grows for a while).
  Later(f, 0, measure ? 10000 : 2500, measure);
}

void AmbientSelfTest::Later(AmbientFeature* f, int step, int delay_ms, bool measure) {
  std::weak_ptr<int> alive = f->alive_;
  CefPostDelayedTask(TID_UI, base::BindOnce(
                                 [](std::weak_ptr<int> alive, AmbientFeature* f, int step, bool measure) {
                                   if (!alive.lock()) return;
                                   if (measure) {
                                     AmbientSelfTest::Measure(f, step);
                                   } else {
                                     AmbientSelfTest::Step(f, step);
                                   }
                                 },
                                 alive, f, step, measure),
                     delay_ms);
}

void AmbientSelfTest::Finish(AmbientFeature* f) {
  TestState& t = T();
  if (t.done) return;
  t.done = true;
  LOG(WARNING) << "AMBTEST RESULT " << (t.ok ? "PASS" : "FAIL");
  SetBrowserExitCode(t.ok ? 0 : 1);
  if (f->player_) f->player_->StopNow();
  // Closing every tab closes the windows; the last one quits.
  for (const TabInfo& tab : f->host_->AllTabs()) f->host_->CloseTab(tab.tab_id);
}

void AmbientSelfTest::Step(AmbientFeature* f, int step) {
  TestState& t = T();
  prefs::Prefs& prefs = f->host_->Prefs();
  auto stats = [f]() { return f->player_ ? f->player_->stats() : ambient::Player::Stats{}; };
  auto describe = [&]() {
    const ambient::Player::Stats s = stats();
    return "thread=" + std::to_string(s.thread_alive) + " sink=" + std::to_string(s.sink_open) +
           " device=" + std::to_string(s.device_open) + " frames=" + std::to_string(s.frames) +
           " rate=" + std::to_string(s.sample_rate) + " peak=" + Fmt(s.peak) + " fade=" + Fmt(s.fade_gain) +
           " duck=" + Fmt(s.duck_gain) + " layers=" + std::to_string(s.layers) +
           " playing=" + std::to_string(f->playing_);
  };

  switch (step) {
    case 0: {
      Check("null-sink-in-tests", f->null_sink_);
      Check("idle-no-thread", !stats().thread_alive && !stats().sink_open, describe());
      Check("idle-not-playing", !f->playing_);
      auto settings = Call(f, "ambient.setSettings",
                           R"({"fadeInMs":300,"fadeOutMs":300,"timerFadeSec":5,"duckMode":"duck","duckLevel":20})");
      Check("set-settings", settings->ok, settings->reply);
      auto bad = Call(f, "ambient.setSettings", R"({"duckLevel":95})");
      Check("set-settings-validates", bad->failed && bad->code == 400);
      auto play = Call(f, "ambient.play", R"({"preset":"focus"})");
      Check("play-reply", play->ok && play->reply.find("\"playing\":true") != std::string::npos, play->reply);
      Later(f, 1, 1500);
      return;
    }
    case 1: {
      const ambient::Player::Stats s = stats();
      Check("playing-thread", s.thread_alive && s.sink_open, describe());
      Check("playing-no-device", !s.device_open, describe());
      // 1.5 s at the device rate (minus start-up), real-time paced.
      Check("frames-rendered", s.frames > static_cast<uint64_t>(s.sample_rate) &&
                                   s.frames < static_cast<uint64_t>(s.sample_rate) * 3,
            describe());
      Check("audible-output", s.peak > 0.01f && s.peak <= 1.0f, describe());
      Check("finite-output", s.non_finite == 0);
      Check("faded-in", s.fade_gain > 0.99f, describe());
      Check("two-layers", s.layers == 2, describe());
      const std::string last = prefs.GetString("ambient.lastMix");
      Check("last-mix-stored", last == ambient::SerializeMix(ambient::FindPreset("focus")->mix), last);
      t.last_mix_before = last;
#if defined(__APPLE__)
      // A tab opened in the background on macOS (an Alloy browser in a
      // hidden view, platform/mac/tab_host_mac.mm) counts as hidden for
      // Chromium, which defers its media until it is first shown.
      f->host_->OpenUrl(kAudioPage, OpenDisposition::kForegroundTab);
#else
      f->host_->OpenUrl(kAudioPage, OpenDisposition::kBackgroundTab);
#endif
      t.polls = 0;
      Later(f, 2, 300);
      return;
    }
    case 2: {
      // Wait for the tab's speaker (TAB-005).
      if (f->audible_tabs_.empty() && ++t.polls < 50) {
        Later(f, 2, 250);
        return;
      }
      Check("tab-audible-seen", !f->audible_tabs_.empty(), std::to_string(t.polls) + " polls");
      if (!f->audible_tabs_.empty()) t.audio_tab = *f->audible_tabs_.begin();
      Check("ducked-state", f->ducker_.ducked() && f->StateDict()->GetBool("ducked"));
      Later(f, 3, 1200);
      return;
    }
    case 3: {
      const ambient::Player::Stats s = stats();
      Check("ducked-gain", s.duck_gain > 0.15f && s.duck_gain < 0.25f, describe());
      Check("ducked-still-playing", f->playing_ && s.thread_alive, describe());
      if (t.audio_tab) f->host_->CloseTab(t.audio_tab);
      t.polls = 0;
      Later(f, 4, 500);
      return;
    }
    case 4: {
      const ambient::Player::Stats s = stats();
      if (s.duck_gain < 0.99f && ++t.polls < 24) {
        Later(f, 4, 250);
        return;
      }
      Check("unducked-after-tab-closed", s.duck_gain >= 0.99f && f->audible_tabs_.empty(), describe());
      // Pause mode, with an injected speaker state.
      Call(f, "ambient.setSettings", R"({"duckMode":"pause"})");
      TabInfo fake;
      fake.tab_id = 987654;
      fake.audible = true;
      f->OnTabAudioChanged(fake);
      Check("pause-mode-pauses", !f->playing_ && f->paused_by_ == AmbientFeature::PausedBy::kDucking);
      Later(f, 5, 1200);
      return;
    }
    case 5: {
      const ambient::Player::Stats s = stats();
      Check("pause-mode-releases-sink", !s.thread_alive && !s.sink_open, describe());
      TabInfo fake;
      fake.tab_id = 987654;
      fake.audible = false;
      f->OnTabAudioChanged(fake);
      Check("pause-mode-resumes", f->playing_);
      Later(f, 6, 900);
      return;
    }
    case 6: {
      const ambient::Player::Stats s = stats();
      Check("resumed-playing", s.thread_alive && s.fade_gain > 0.99f, describe());
      Call(f, "ambient.setSettings", R"({"duckMode":"duck"})");
      // Sleep timer: 3 s, fading over the last 3 s (fade 5 s clamped).
      auto timer = Call(f, "ambient.setTimer", R"({"seconds":3})");
      Check("timer-set", timer->ok && timer->reply.find("\"timer\":{") != std::string::npos, timer->reply);
      Later(f, 7, 1600);
      return;
    }
    case 7: {
      const ambient::Player::Stats s = stats();
      Check("timer-fading", s.fade_gain > 0.05f && s.fade_gain < 0.95f && s.thread_alive, describe());
      Later(f, 8, 2600);
      return;
    }
    case 8: {
      const ambient::Player::Stats s = stats();
      Check("timer-stopped", !f->playing_ && f->paused_by_ == AmbientFeature::PausedBy::kTimer &&
                                 !f->timer_end_ms_, describe());
      Check("timer-released-sink", !s.thread_alive && !s.sink_open, describe());
      // A private window's changes: played, never written.
      auto priv = Call(f, "ambient.setSound", R"({"sound":"rain","volume":0.5})", /*is_private=*/true);
      Check("private-plays", priv->ok && f->playing_, priv->reply);
      Check("private-not-written", prefs.GetString("ambient.lastMix") == t.last_mix_before,
            prefs.GetString("ambient.lastMix"));
      auto save = Call(f, "ambient.saveMix", R"({"name":"Private"})", /*is_private=*/true);
      Check("private-save-refused", save->failed && save->code == 403);
      auto bad = Call(f, "ambient.setSound", R"({"sound":"birds","volume":0.5})");
      Check("unknown-sound-refused", bad->failed && bad->code == 400);
      Call(f, "ambient.saveMix", R"({"name":"  Test   mix "})");
      Later(f, 9, 600);
      return;
    }
    case 9: {
      bool found = false;
      int64_t id = 0;
      for (const ambient::SavedMix& m : f->mixes_) {
        if (m.name == "Test mix") {
          found = true;
          id = m.id;
        }
      }
      Check("mix-saved", found && f->current_source_ == "mix:" + std::to_string(id),
            f->current_source_ + " " + std::to_string(f->mixes_.size()));
      Check("library-lists-mix", f->LibraryDict()->GetList("mixes")->GetSize() == 1);
      Call(f, "ambient.deleteMix", "{\"id\":" + std::to_string(id) + "}");
      Later(f, 10, 600);
      return;
    }
    case 10: {
      Check("mix-deleted", f->mixes_.empty(), std::to_string(f->mixes_.size()));
      auto pause = Call(f, "ambient.pause");
      Check("pause-reply", pause->ok && pause->reply.find("\"playing\":false") != std::string::npos, pause->reply);
      Later(f, 11, 1200);
      return;
    }
    case 11: {
      const ambient::Player::Stats s = stats();
      Check("stop-released-sink", !s.thread_alive && !s.sink_open && !f->playing_, describe());
      Check("finite-throughout", s.non_finite == 0);
      // The toggle (footer button, palette command) resumes the last mix.
      auto toggle = Call(f, "ambient.toggle");
      Check("toggle-resumes", f->playing_ && toggle->ok);
      Call(f, "ambient.toggle");
      Check("toggle-pauses", !f->playing_);
      Later(f, 12, 900);
      return;
    }
    default:
      Check("toggle-released-sink", !stats().thread_alive, describe());
      Finish(f);
      return;
  }
}

void AmbientSelfTest::Measure(AmbientFeature* f, int step) {
  TestState& t = T();
  auto stats = [f]() { return f->player_ ? f->player_->stats() : ambient::Player::Stats{}; };
  constexpr int kSeconds = 30;
  switch (step) {
    case 0: {
      Memory(&t.idle_private, &t.idle_ws);
      LOG(WARNING) << "AMBMEASURE idle private_mb=" << Fmt(t.idle_private / 1048576.0)
                   << " ws_mb=" << Fmt(t.idle_ws / 1048576.0) << " thread=" << stats().thread_alive;
      Check("measure-silent-device", f->silent_device_ && !f->null_sink_);
      auto play = Call(f, "ambient.play",
                       R"({"mix":{"master":0.8,"layers":[{"sound":"rain","volume":0.7},)"
                       R"({"sound":"wind","volume":0.4},{"sound":"fire","volume":0.6}]}})");
      Check("measure-play", play->ok, play->reply);
      Later(f, 1, 3000, true);
      return;
    }
    case 1: {
      const ambient::Player::Stats s = stats();
      Check("measure-device-open", s.device_open, f->player_ ? f->player_->error() : "");
      t.cpu0 = ProcessCpuSeconds();
      t.thread_cpu0 = s.cpu_seconds;
      t.wall0 = NowMs();
      Later(f, 2, kSeconds * 1000, true);
      return;
    }
    case 2: {
      const ambient::Player::Stats s = stats();
      const double wall = static_cast<double>(NowMs() - t.wall0) / 1000.0;
      const double proc = (ProcessCpuSeconds() - t.cpu0) / wall * 100.0;
      const double thread = (s.cpu_seconds - t.thread_cpu0) / wall * 100.0;
      uint64_t priv = 0, ws = 0;
      Memory(&priv, &ws);
      const int cores = Cores();
      LOG(WARNING) << "AMBMEASURE playing seconds=" << Fmt(wall) << " rate=" << s.sample_rate
                   << " layers=" << s.layers << " underruns=" << s.underruns
                   << " audio_thread_cpu_pct_of_one_core=" << Fmt(thread)
                   << " audio_thread_cpu_pct_of_machine=" << Fmt(thread / cores)
                   << " browser_process_cpu_pct_of_one_core=" << Fmt(proc) << " cores=" << cores
                   << " private_mb=" << Fmt(priv / 1048576.0) << " ws_mb=" << Fmt(ws / 1048576.0)
                   << " delta_private_mb=" << Fmt((static_cast<double>(priv) - t.idle_private) / 1048576.0)
                   << " delta_ws_mb=" << Fmt((static_cast<double>(ws) - t.idle_ws) / 1048576.0);
      Check("measure-no-underruns", s.underruns == 0, std::to_string(s.underruns));
      Check("measure-thread-cpu-under-1pct-of-machine", thread / cores < 1.0, Fmt(thread / cores));
      Call(f, "ambient.pause");
      Later(f, 3, 3000, true);
      return;
    }
    default: {
      uint64_t priv = 0, ws = 0;
      Memory(&priv, &ws);
      const ambient::Player::Stats s = stats();
      LOG(WARNING) << "AMBMEASURE stopped private_mb=" << Fmt(priv / 1048576.0) << " ws_mb="
                   << Fmt(ws / 1048576.0) << " thread=" << s.thread_alive << " device=" << s.device_open
                   << " delta_private_mb=" << Fmt((static_cast<double>(priv) - t.idle_private) / 1048576.0);
      Check("measure-stopped-released", !s.thread_alive && !s.device_open);
      Finish(f);
      return;
    }
  }
}

}  // namespace veyra
