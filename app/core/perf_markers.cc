#include "app/core/perf_markers.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <set>
#include <utility>
#include <vector>

#include "include/base/cef_logging.h"
#include "include/cef_frame.h"
#include "veyra_build_config.h"

namespace veyra::perf {

namespace {

constexpr char kPrefix[] = "VEYRAPERF ";

std::atomic<bool> g_enabled{false};

struct State {
  std::mutex mutex;
  bool logging_ready = false;
  std::set<std::string> seen;
  std::vector<std::pair<std::string, double>> pending;
  std::string samples;
};

State& GetState() {
  static State state;
  return state;
}

void LogMark(const std::string& name, double epoch_ms) {
  char buf[64];
  std::snprintf(buf, sizeof(buf), "%.2f", epoch_ms);
  LOG(WARNING) << "PERFMARK " << name << " " << buf;
}

bool Seen(const std::string& name) {
  State& s = GetState();
  std::lock_guard<std::mutex> lock(s.mutex);
  return s.seen.count(name) > 0;
}

// Reports the page's first contentful paint as "VEYRAPERF <line> <epoch ms>".
std::string PaintReporterJs(const std::string& line) {
  return "(()=>{try{new PerformanceObserver((l,o)=>{for(const e of l.getEntries())"
         "if(e.name==='first-contentful-paint'){console.log('" +
         std::string(kPrefix) + line +
         " '+(performance.timeOrigin+e.startTime).toFixed(2));o.disconnect();}})"
         ".observe({type:'paint',buffered:true});}catch(e){}})();";
}

}  // namespace

void Init(CefRefPtr<CefCommandLine> command_line) {
  // --veyra-perf-markers works in every build (timestamps only); the
  // latency self-test --veyra-perf-test exists only in test builds.
#if VEYRA_TEST_HOOKS
  g_enabled = command_line && (command_line->HasSwitch("veyra-perf-markers") ||
                               command_line->HasSwitch("veyra-perf-test"));
#else
  g_enabled = command_line && command_line->HasSwitch("veyra-perf-markers");
#endif
}

bool Enabled() { return g_enabled; }

double NowEpochMs() {
  using namespace std::chrono;
  return duration<double, std::milli>(system_clock::now().time_since_epoch()).count();
}

void Mark(const std::string& name, double epoch_ms) {
  if (!g_enabled) return;
  if (epoch_ms <= 0) epoch_ms = NowEpochMs();
  State& s = GetState();
  std::lock_guard<std::mutex> lock(s.mutex);
  if (!s.seen.insert(name).second) return;
  if (s.logging_ready) {
    LogMark(name, epoch_ms);
  } else {
    s.pending.emplace_back(name, epoch_ms);
  }
}

void LoggingReady() {
  if (!g_enabled) return;
  State& s = GetState();
  std::lock_guard<std::mutex> lock(s.mutex);
  s.logging_ready = true;
  for (const auto& [name, t] : s.pending) LogMark(name, t);
  s.pending.clear();
}

void OnSidebarReady(CefRefPtr<CefBrowser> sidebar) {
  if (!g_enabled || !sidebar) return;
  Mark("ui_ready");
  if (Seen("omnibox_focusable")) return;  // First window only.
  // First frame on which the address field is the focused element.
  const std::string js =
      PaintReporterJs("mark ui_first_paint") +
      "(()=>{let n=0;const f=()=>{const i=document.querySelector('.omnibox input');"
      "if(i&&document.activeElement===i){console.log('" +
      std::string(kPrefix) +
      "mark omnibox_focusable '+(performance.timeOrigin+performance.now()).toFixed(2));"
      "return;}if(++n<1200)requestAnimationFrame(f);};requestAnimationFrame(f);})();";
  sidebar->GetMainFrame()->ExecuteJavaScript(js, sidebar->GetMainFrame()->GetURL(), 0);
}

void OnTabLoaded(CefRefPtr<CefBrowser> tab, const std::string& url) {
  if (!g_enabled || !tab || Seen("ntp_first_paint")) return;
  if (url.rfind("veyra://newtab", 0) != 0) return;
  tab->GetMainFrame()->ExecuteJavaScript(PaintReporterJs("mark ntp_first_paint"), url, 0);
}

bool OnConsoleMessage(const std::string& message) {
  if (!g_enabled || message.rfind(kPrefix, 0) != 0) return false;
  const std::string rest = message.substr(sizeof(kPrefix) - 1);
  if (rest.rfind("mark ", 0) == 0) {
    const std::string body = rest.substr(5);
    const size_t space = body.find(' ');
    if (space != std::string::npos) {
      Mark(body.substr(0, space), std::atof(body.c_str() + space + 1));
    }
    return true;
  }
  State& s = GetState();
  std::lock_guard<std::mutex> lock(s.mutex);
  s.samples += rest + "\n";
  return true;
}

std::string TakeSamples() {
  State& s = GetState();
  std::lock_guard<std::mutex> lock(s.mutex);
  std::string out;
  out.swap(s.samples);
  return out;
}

}  // namespace veyra::perf
