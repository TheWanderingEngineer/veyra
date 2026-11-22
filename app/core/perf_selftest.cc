// --veyra-perf-test=<mode>: in-app latency measurements (a VeyraWindow member,
// kept out of veyra_window.cc). Run by tests/perf/measure_latency.ps1 and
// tests/perf/measure_restore.ps1; results in docs/PERF_REFERENCE.md.
// Covers: PERF-003, PERF-004, PERF-005 (measurement harness)
//
// Modes:
//   newtab   PERF-004. 20 x "tab.new" (the command Ctrl+T runs; OS input
//            dispatch is not included). Per iteration: command issued ->
//            (a) first animation frame of the sidebar with the address field
//            focused, (b) the new tab page's first contentful paint.
//   switch   PERF-005. 10 loaded loopback fixture tabs, 50 x "tab.next"
//            (Ctrl+Tab's command). Per switch: command issued -> first
//            animation frame of the target page after it became visible.
//   restore-setup
//            PERF-003 preparation: 100 loopback fixture tabs in 3 windows,
//            startup mode "restore", quit. Needs a fixed fixture port
//            (--veyra-test-fixtures=<port>) so the restored URLs stay valid;
//            the measured run then starts with --veyra-perf-markers only.
//
// Times: the command is timestamped in the browser process (wall clock), the
// frames in the renderers (performance.timeOrigin + now(), also wall clock).
// Lines: "PERFTEST <mode> <metric> n=.. p50=.. p95=.. max=.. (ms)", raw
// values in "PERFTEST <mode> raw ...", "PERFTEST RESULT DONE".

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "app/core/perf_markers.h"
#include "app/core/profile_hub.h"
#include "app/core/test_fixtures.h"
#include "app/core/ui_scheme.h"
#include "app/core/veyra_app.h"
#include "app/core/veyra_window.h"
#include "app/features/feature.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_command_line.h"
#include "include/wrapper/cef_closure_task.h"

namespace veyra {

namespace {

constexpr int kNewTabRuns = 20;
constexpr int kSwitchTabs = 10;
constexpr int kSwitchRuns = 50;
constexpr int kRestoreTabs = 100;

struct PerfTestState {
  std::string mode;
  int polls = 0;
  int iteration = 0;
  std::map<int, double> issued;            // iteration -> command time (epoch ms)
  std::map<int, int> tab_of;               // iteration -> tab id (newtab)
  std::map<int, std::string> target_of;    // iteration -> "?i=<n>" (switch)
  std::vector<int> fixture_tabs;
};

PerfTestState& PerfTest() {
  static PerfTestState state;
  return state;
}

std::string Fmt(double v) {
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%.1f", v);
  return buf;
}

void Report(const std::string& mode, const std::string& metric, std::vector<double> values) {
  std::ostringstream raw;
  for (size_t i = 0; i < values.size(); ++i) raw << (i ? "," : "") << Fmt(values[i]);
  LOG(WARNING) << "PERFTEST " << mode << " raw " << metric << " " << raw.str();
  if (values.empty()) {
    LOG(WARNING) << "PERFTEST " << mode << " " << metric << " n=0";
    return;
  }
  std::sort(values.begin(), values.end());
  auto pct = [&values](double p) {
    const size_t idx = static_cast<size_t>(p * static_cast<double>(values.size() - 1) + 0.5);
    return values[std::min(idx, values.size() - 1)];
  };
  LOG(WARNING) << "PERFTEST " << mode << " " << metric << " n=" << values.size()
               << " p50=" << Fmt(pct(0.5)) << " p95=" << Fmt(pct(0.95))
               << " max=" << Fmt(values.back()) << " (ms)";
}

// Samples "<kind> <key> <epoch ms> [extra]" lines from perf::TakeSamples().
struct Sample {
  std::string kind, key, extra;
  double t = 0;
};

std::vector<Sample> ParseSamples(const std::string& text) {
  std::vector<Sample> out;
  std::istringstream in(text);
  std::string line;
  while (std::getline(in, line)) {
    std::istringstream l(line);
    Sample s;
    std::string t;
    if (!(l >> s.kind)) continue;
    if (s.kind == "visible") {  // "visible <epoch> ?i=<n>" from /perf/tab.
      l >> t >> s.key;
    } else {
      l >> s.key >> t;
    }
    s.t = std::atof(t.c_str());
    out.push_back(s);
  }
  return out;
}

class PerfStartupCallback : public CefMessageRouterBrowserSide::Callback {
 public:
  void Success(const CefString&) override {}
  void Success(const void*, size_t) override {}
  void Failure(int code, const CefString& message) override {
    LOG(WARNING) << "PERFTEST session.setStartup failed " << code << " " << message.ToString();
  }

 private:
  IMPLEMENT_REFCOUNTING(PerfStartupCallback);
};

}  // namespace

void VeyraWindow::RunPerfTestStep(int step) {
  if (!window_ || closing_) return;
  PerfTestState& t = PerfTest();
  auto next = [this](int s, int delay_ms) {
    CefPostDelayedTask(TID_UI,
                       base::BindOnce(&VeyraWindow::RunPerfTestStep,
                                      CefRefPtr<VeyraWindow>(this), s),
                       delay_ms);
  };
  auto finish = [this]() {
    LOG(WARNING) << "PERFTEST RESULT DONE";
    SetBrowserExitCode(0);
    CefPostTask(TID_UI, base::BindOnce(&VeyraWindow::CloseAll));
  };
  auto run_ui_js = [this](const std::string& js) {
    if (ui_browser_) ui_browser_->GetMainFrame()->ExecuteJavaScript(js, "veyra://ui/", 0);
  };
  if (step == 0) {
    t.mode = CefCommandLine::GetGlobalCommandLine()->GetSwitchValue("veyra-perf-test").ToString();
    if (test_fixtures::BaseUrl().empty() && ++t.polls < 40) {
      next(0, 250);
      return;
    }
    LOG(WARNING) << "PERFTEST mode " << t.mode << " fixtures " << test_fixtures::BaseUrl();
  }
  const std::string fixture = test_fixtures::BaseUrl();

  // ---------------------------------------------------------------- newtab
  if (t.mode == "newtab") {
    // Steps: 1 + 2*i = arm the sidebar probe, 2 + 2*i = issue the command.
    if (step == 0) {
      next(1, 1500);
      return;
    }
    const int i = (step - 1) / 2;
    if (i < kNewTabRuns) {
      if ((step - 1) % 2 == 0) {
        // Blur the field, then report the first frame on which it is focused.
        run_ui_js(
            "(()=>{const a=document.activeElement;if(a&&a.blur)a.blur();let n=0;"
            "requestAnimationFrame(()=>{const f=()=>{const i=document.querySelector('.omnibox "
            "input');if(i&&document.activeElement===i){console.log('VEYRAPERF focus " +
            std::to_string(i) +
            " '+(performance.timeOrigin+performance.now()).toFixed(2));return;}"
            "if(++n<600)requestAnimationFrame(f);};f();});})();");
        next(step + 1, 400);
        return;
      }
      t.issued[i] = perf::NowEpochMs();
      RunCommand("tab.new");
      t.tab_of[i] = active_tab_id_;
      // The new tab page reports its first contentful paint (buffered entry,
      // so asking after the load is fine).
      CefPostDelayedTask(
          TID_UI,
          base::BindOnce(
              [](CefRefPtr<VeyraWindow> self, int iteration, int tab_id) {
                if (Tab* tab = self->FindTabById(tab_id); tab && tab->browser) {
                  tab->browser->GetMainFrame()->ExecuteJavaScript(
                      "(()=>{try{new PerformanceObserver((l,o)=>{for(const e of l.getEntries())"
                      "if(e.name==='first-contentful-paint'){console.log('VEYRAPERF ntp " +
                          std::to_string(iteration) +
                          " '+(performance.timeOrigin+e.startTime).toFixed(2));o.disconnect();}})"
                          ".observe({type:'paint',buffered:true});}catch(e){}})();",
                      tab->url, 0);
                }
              },
              CefRefPtr<VeyraWindow>(this), i, active_tab_id_),
          1200);
      next(step + 1, 1800);
      return;
    }
    // Collect.
    std::vector<double> focus, paint;
    for (const Sample& s : ParseSamples(perf::TakeSamples())) {
      const int it = std::atoi(s.key.c_str());
      if (!t.issued.count(it)) continue;
      const double ms = s.t - t.issued[it];
      if (s.kind == "focus") focus.push_back(ms);
      if (s.kind == "ntp") paint.push_back(ms);
    }
    Report("newtab", "omnibox_focused_ms", focus);
    Report("newtab", "ntp_first_paint_ms", paint);
    finish();
    return;
  }

  // ---------------------------------------------------------------- switch
  if (t.mode == "switch") {
    if (step == 0) {
      for (int i = 0; i < kSwitchTabs; ++i) {
        NewTab(fixture + "/perf/tab?i=" + std::to_string(i), /*activate=*/false);
      }
      next(1, 6000);
      return;
    }
    if (step == 1) {
      // Every fixture tab must have a loaded browser before measuring.
      int ready = 0;
      t.fixture_tabs.clear();
      for (const auto& tab : tabs_) {
        if (tab->url.find("/perf/tab?i=") == std::string::npos) continue;
        t.fixture_tabs.push_back(tab->id);
        if (tab->browser && !tab->loading) ++ready;
      }
      if (ready < kSwitchTabs && ++t.polls < 60) {
        next(1, 500);
        return;
      }
      LOG(WARNING) << "PERFTEST switch tabs ready=" << ready;
      if (!t.fixture_tabs.empty()) ActivateTab(t.fixture_tabs.back());
      perf::TakeSamples();  // Drop the warm-up activations.
      next(2, 2000);
      return;
    }
    const int i = step - 2;
    if (i < kSwitchRuns) {
      t.issued[i] = perf::NowEpochMs();
      RunCommand("tab.next");
      if (const Tab* active = ActiveTab()) {
        const size_t q = active->url.find("?i=");
        t.target_of[i] = q == std::string::npos ? std::string("ntp") : active->url.substr(q);
      }
      next(step + 1, 350);
      return;
    }
    // Collect: match each switch with the first "visible" report of its
    // target page after the command.
    std::vector<Sample> samples = ParseSamples(perf::TakeSamples());
    std::vector<double> paint;
    int unmatched = 0;
    for (int it = 0; it < kSwitchRuns; ++it) {
      const std::string& target = t.target_of[it];
      if (target == "ntp") continue;  // The NTP is not instrumented.
      bool found = false;
      for (Sample& s : samples) {
        if (s.kind == "visible" && s.key == target && s.t >= t.issued[it]) {
          paint.push_back(s.t - t.issued[it]);
          s.kind = "used";
          found = true;
          break;
        }
      }
      if (!found) ++unmatched;
    }
    LOG(WARNING) << "PERFTEST switch unmatched=" << unmatched
                 << " (no visibilitychange seen for these switches)";
    Report("switch", "content_frame_ms", paint);
    finish();
    return;
  }

  // ---------------------------------------------------------- restore-setup
  if (t.mode == "restore-setup") {
    if (step == 0) {
      // Window 1 (this one) gets 34 tabs, two more windows 33 each.
      for (int n = 0; n < 34; ++n) {
        NewTab(fixture + "/corpus/" + std::to_string(n), /*activate=*/n == 33);
      }
      std::vector<std::string> w2, w3;
      for (int n = 34; n < 67; ++n) w2.push_back(fixture + "/corpus/" + std::to_string(n));
      for (int n = 67; n < kRestoreTabs; ++n) w3.push_back(fixture + "/corpus/" + std::to_string(n));
      VeyraWindow::Create(w2, 0, false, profile_->id());
      VeyraWindow::Create(w3, 0, false, profile_->id());
      next(1, 20000);
      return;
    }
    if (step == 1) {
      if (Feature* session = profile_->features().FindForCommand("session.setStartup")) {
        BridgeRequest req;
        req.cmd = "session.setStartup";
        req.args = CefDictionaryValue::Create();
        req.args->SetString("mode", "restore");
        req.page_host = kUiHost;
        session->HandleCommand(req, new PerfStartupCallback());
      }
      size_t total = 0;
      for (VeyraWindow* w : LiveWindows()) total += w->tabs_.size();
      LOG(WARNING) << "PERFTEST restore-setup tabs=" << total;
      next(2, 8000);  // Session saves are debounced (5 s).
      return;
    }
    finish();
    return;
  }

  LOG(WARNING) << "PERFTEST unknown mode '" << t.mode << "'";
  SetBrowserExitCode(2);
  CefPostTask(TID_UI, base::BindOnce(&VeyraWindow::CloseAll));
}

}  // namespace veyra
