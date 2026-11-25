// --veyra-omnibox-test=<fixture base URL>: end-to-end check of the address
// field's keywords, keyword mode, remote suggestions and their privacy rules
// (a VeyraWindow member, kept out of veyra_window.cc). Also
// --veyra-omnibox-demo=<chip|settings>[,dark|light] for screenshots.
//
// Covers: OMN-002, OMN-003, OMN-004 (latency measured), OMN-006, OMN-007,
// OMN-009, OMN-015, INC-005
//
// The fixture (tests/omnibox/fixture_server.mjs, started by
// tests/omnibox/omnibox_e2e.ps1) is a local HTTP server: "/search", "/two"
// and "/page" are pages that set a cookie; "/suggest" and "/two-suggest"
// answer OpenSearch suggestions and log every request (query, Cookie header).
// No real search engine is ever contacted: the profile's default engine and a
// keyword engine both point at the fixture before anything is typed.
//
// Steps (synthetic DOM events in the sidebar, no OS input):
//   1. "fx2 omnicats" + Enter navigates to the keyword engine (/two?q=...).
//   2. "fx2" + Tab shows the "Fixture Two" chip with an empty field; typing
//      "kittens" there brings suggestions from /two-suggest; Backspace on the
//      empty query leaves keyword mode with "fx2" back in the field.
//   3. "alphaon" shows the default engine's suggestions (suggestions on).
//   4. Suggestions off: "betaoff" shows none (and the fixture sees nothing).
//   5. A private window (suggestions on for normal windows, private off):
//      "gammapriv" shows none (and the fixture sees nothing).
//   6. Local suggestion latency (OMN-004): keystroke to rows in the DOM.
//   7. Shift+Delete removes the selected history suggestion (OMN-009).
// "OMNIBOXTEST RESULT PASS|FAIL" in the debug log; exit code 0 only on pass.
// The driver checks the fixture's log for what must and must not be there.

#include <algorithm>
#include <numeric>
#include <sstream>
#include <string>
#include <vector>

#include "app/core/perf_markers.h"
#include "app/core/profile_hub.h"
#include "app/core/veyra_app.h"
#include "app/core/veyra_window.h"
#include "app/services/prefs/prefs.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_command_line.h"
#include "include/wrapper/cef_closure_task.h"

namespace veyra {
namespace {

constexpr char kTestSwitch[] = "veyra-omnibox-test";
constexpr char kDemoSwitch[] = "veyra-omnibox-demo";
constexpr char kPrefix[] = "VEYRA_OMNIBOX_TEST";

struct OmniboxTestState {
  bool ok = true;
  std::string base;    // Fixture base URL, no trailing slash.
  std::string output;  // Console lines from the sidebar(s) with kPrefix.
  int polls = 0;       // Waits for the current step's end marker.
  int url_polls = 0;   // Waits for the keyword search navigation.
  bool running = false;  // Console capture on (test or demo started).
};

OmniboxTestState& State() {
  static OmniboxTestState state;
  return state;
}

void Check(const char* what, bool ok, const std::string& detail = {}) {
  LOG(WARNING) << "OMNIBOXTEST " << what << (ok ? " PASS" : " FAIL")
               << (detail.empty() ? "" : " ") << detail;
  if (!ok) State().ok = false;
}

// "name=value" from the captured output (last occurrence; values have no
// spaces: the page replaces them with '_').
std::string Field(const std::string& output, const std::string& name) {
  const std::string key = " " + name + "=";
  const size_t at = output.rfind(key);
  if (at == std::string::npos) return {};
  const size_t start = at + key.size();
  const size_t end = output.find_first_of(" \n", start);
  return output.substr(start, end == std::string::npos ? std::string::npos : end - start);
}

// Helpers defined in the sidebar page for every script: the field, typing,
// keys, waiting, rows of a kind, logging.
std::string Lib() {
  return "for(let i=0;i<100&&!document.querySelector('.omnibox input');i++)"
         "await new Promise(r=>setTimeout(r,100));"
         "const I=document.querySelector('.omnibox input');"
         "const S=ms=>new Promise(r=>setTimeout(r,ms));"
         "const L=m=>console.log('" + std::string(kPrefix) + " '+m);"
         "const T=v=>{I.value=v;I.dispatchEvent(new Event('input',{bubbles:true}))};"
         "const K=(k,o)=>I.dispatchEvent(new KeyboardEvent('keydown',"
         "Object.assign({key:k,bubbles:true,cancelable:true},o)));"
         "const R=k=>[...document.querySelectorAll('[role=option]'+(k?'[data-kind='+k+']':''))]"
         ".map(e=>e.textContent.trim().replace(/\\s+/g,'_'));"
         // The window may not have OS focus (background test run): the
         // synthetic focus event runs the field's handler either way.
         "const F=async()=>{I.focus();I.dispatchEvent(new FocusEvent('focus'));await S(700)};";
}

// Runs |body| in the sidebar; its last line is "<kPrefix> end=<end>" (the
// next step waits for it instead of guessing how long the script takes).
void RunJs(CefRefPtr<CefBrowser> browser, const std::string& body, const std::string& end) {
  if (!browser) return;
  browser->GetMainFrame()->ExecuteJavaScript(
      "(async()=>{" + Lib() + "try{" + body + "}catch(e){console.log('" + kPrefix +
          " error='+String(e).replace(/\\s+/g,'_'))}finally{console.log('" + kPrefix +
          " end=" + end + "')}})();",
      "veyra://ui/", 0);
}

std::string Join(const std::vector<double>& v) {
  std::ostringstream s;
  for (size_t i = 0; i < v.size(); ++i) s << (i ? "," : "") << v[i];
  return s.str();
}

}  // namespace

bool VeyraWindow::OnConsoleMessage(CefRefPtr<CefBrowser> browser, cef_log_severity_t level,
                                   const CefString& message, const CefString& source,
                                   int line) {
  // Perf runs: "VEYRAPERF" lines from Veyra's pages (app/core/perf_markers.h).
  if (perf::OnConsoleMessage(message.ToString())) return false;
  // The sidebar menus test listens to the sidebar and the new tab page
  // (app/core/sidebarnav_selftest.cc).
  if (OnSidebarNavConsole(browser, message.ToString())) return false;
  // Only the omnibox and bookmarks bar tests listen, and only to sidebars
  // (never web pages); everything else keeps Chromium's default.
  if (!ui_browser_ || !browser || !browser->IsSame(ui_browser_)) return false;
  const std::string text = message.ToString();
  if (!bookmarks_bar_test_phase_.empty() && text.rfind("BARTEST ", 0) == 0) {
    LOG(WARNING) << text;  // app/core/bookmarks_bar_selftest.cc
    return false;
  }
  if (!State().running) return false;
  if (text.rfind(kPrefix, 0) == 0) {
    State().output += text + "\n";
    LOG(WARNING) << text;
  }
  return false;
}

void VeyraWindow::StartOmniboxTestIfRequested() {
  CefRefPtr<CefCommandLine> cl = CefCommandLine::GetGlobalCommandLine();
  if (cl->HasSwitch(kTestSwitch) && !is_private_ && LiveWindows().size() == 1) {
    LOG(WARNING) << "OMNIBOXTEST start";
    State().running = true;
    CefPostDelayedTask(TID_UI,
                       base::BindOnce(&VeyraWindow::RunOmniboxTestStep,
                                      CefRefPtr<VeyraWindow>(this), 0),
                       3000);
  } else if (cl->HasSwitch(kDemoSwitch) && !is_private_ && LiveWindows().size() == 1) {
    CefPostDelayedTask(TID_UI,
                       base::BindOnce(&VeyraWindow::RunOmniboxTestStep,
                                      CefRefPtr<VeyraWindow>(this), 100),
                       3000);
  }
}

void VeyraWindow::RunOmniboxTestStep(int step) {
  if (!window_ || closing_) return;
  OmniboxTestState& t = State();
  prefs::Prefs& prefs = profile_->prefs();
  auto next = [this](int s, int delay_ms) {
    CefPostDelayedTask(TID_UI,
                       base::BindOnce(&VeyraWindow::RunOmniboxTestStep,
                                      CefRefPtr<VeyraWindow>(this), s),
                       delay_ms);
  };
  auto active_url = [this]() {
    Tab* tab = ActiveTab();
    return tab && tab->browser ? tab->browser->GetMainFrame()->GetURL().ToString()
                               : std::string();
  };
  auto take = [&t]() {
    std::string out;
    out.swap(t.output);
    return out;
  };
  // True once the script that ends with |end| is done; otherwise polls this
  // step again (up to 40 s: the machine may be busy).
  auto ready = [&](const std::string& end) {
    const bool done = t.output.find(" end=" + end + "\n") != std::string::npos;
    if (done || t.polls >= 160) {
      if (!done) Check(("script-" + end + "-finished").c_str(), false);
      t.polls = 0;
      return true;
    }
    ++t.polls;
    next(step, 250);
    return false;
  };

  switch (step) {
    case 0: {  // Point every engine used here at the fixture.
      t.base = CefCommandLine::GetGlobalCommandLine()->GetSwitchValue(kTestSwitch).ToString();
      while (!t.base.empty() && t.base.back() == '/') t.base.pop_back();
      if (t.base.rfind("http://127.0.0.1:", 0) != 0 && t.base.rfind("http://localhost:", 0) != 0) {
        Check("fixture-url-is-local", false, t.base);
        next(99, 0);
        return;
      }
      prefs.Set("search.customEngines",
                std::string("custom-1\tFixture\tfx\t") + t.base + "/search?q=%s\t" + t.base +
                    "/suggest?q=%s\ncustom-2\tFixture Two\tfx2\t" + t.base + "/two?q=%s\t" +
                    t.base + "/two-suggest?q=%s");
      prefs.Set("search.engine", std::string("custom-1"));
      prefs.Set("search.suggest", true);
      prefs.Set("search.suggestPrivate", false);
      // Authoritative Enter-time resolution with this profile's settings.
      Check("resolve-keyword", Resolve("fx2 omnicats") == t.base + "/two?q=omnicats",
            Resolve("fx2 omnicats"));
      Check("resolve-default-engine", Resolve("two words") == t.base + "/search?q=two+words");
      Check("resolve-builtin-keyword",
            Resolve("yt cats") == "https://www.youtube.com/results?search_query=cats");
      Check("resolve-localhost-stays-navigation", Resolve("localhost:3000") == "http://localhost:3000");
      Check("resolve-forced-search", Resolve("example.com", true) == t.base + "/search?q=example.com");
      if (Tab* tab = ActiveTab(); tab && tab->browser) {
        tab->browser->GetMainFrame()->LoadURL(t.base + "/page?start");
      }
      next(1, 2500);
      return;
    }
    case 1:  // Keyword search typed in full, then Enter.
      take();
      RunJs(ui_browser_, "await F();T('fx2 omnicats');await S(400);K('Enter');", "1");
      next(2, 500);
      return;
    case 2: {
      if (!ready("1")) return;
      const std::string url = active_url();
      if (url != t.base + "/two?q=omnicats" && ++t.url_polls < 40) {
        next(2, 250);  // The navigation is still on its way.
        return;
      }
      Check("keyword-enter-navigates", url == t.base + "/two?q=omnicats", url);
      take();
      // Keyword mode: Tab after an exact keyword; then a query in the chip.
      RunJs(ui_browser_,
            "await F();T('fx2');await S(250);K('Tab');await S(150);"
            "const c=document.querySelector('.omnibox .chip');"
            "L('chip name='+(c?c.textContent.trim().replace(/\\s+/g,'_'):'')+' value=['+I.value+']"
            " placeholder='+I.placeholder.replace(/\\s+/g,'_'));"
            "T('kittens');await S(1500);"
            "L('chipsuggest rows='+R('search').join('|'));"
            "T('');K('Backspace');await S(300);"
            "L('chipleft leftchip='+(document.querySelector('.omnibox .chip')?'1':'0')+' left=['+I.value+']');"
            // Space after an exact keyword enters keyword mode too.
            "T('');await S(100);T('fx2');await S(250);K(' ');await S(150);"
            "L('spacechip chip='+(document.querySelector('.omnibox .chip')?'1':'0'));"
            "K('Escape');K('Escape');I.blur();",
            "2");
      next(3, 1000);
      return;
    }
    case 3: {
      if (!ready("2")) return;
      const std::string out = take();
      Check("tab-enters-keyword-mode",
            Field(out, "name") == "Fixture_Two" && Field(out, "value") == "[]" &&
                Field(out, "placeholder") == "Search_Fixture_Two",
            out);
      const std::string chip_rows = Field(out, "rows");
      Check("keyword-mode-suggestions-from-its-engine",
            chip_rows.find("kittens_two-a") != std::string::npos, chip_rows);
      Check("backspace-leaves-keyword-mode",
            Field(out, "leftchip") == "0" && Field(out, "left") == "[fx2]", out);
      Check("space-enters-keyword-mode", out.find("spacechip chip=1") != std::string::npos, out);
      // Remote suggestions from the default engine (enabled).
      RunJs(ui_browser_,
            "await F();T('alphaon');await S(1500);L('on rows='+R('search').join('|'));"
            // A typed address never goes out (the fixture must not see it).
            "T('secret-host.example');await S(800);L('addr rows='+R('search').join('|'));"
            // OMN-010 quick answer row.
            "T('=2^10');await S(400);L('answer rows='+R('answer').join('|'));"
            "K('Escape');K('Escape');I.blur();",
            "3");
      next(4, 1000);
      return;
    }
    case 4: {
      if (!ready("3")) return;
      const std::string out = take();
      const size_t on = out.find("on rows=");
      const std::string on_rows = on == std::string::npos ? "" : out.substr(on, out.find('\n', on) - on);
      Check("suggestions-arrive-when-enabled", on_rows.find("alphaon_one") != std::string::npos,
            on_rows);
      // (The driver also checks that the fixture never saw it.)
      Check("address-gets-no-remote-suggestions", out.find("addr rows=\n") != std::string::npos,
            out);
      Check("quick-answer-row", out.find("1024") != std::string::npos, out);
      // Suggestions off: nothing may be requested.
      prefs.Set("search.suggest", false);
      RunJs(ui_browser_,
            "await F();T('betaoff');await S(1500);L('off rows=['+R('search').join('|')+']');"
            "K('Escape');K('Escape');I.blur();",
            "4");
      next(5, 1000);
      return;
    }
    case 5: {
      if (!ready("4")) return;
      const std::string out = take();
      Check("no-suggestions-when-disabled", out.find("off rows=[]") != std::string::npos, out);
      prefs.Set("search.suggest", true);  // Normal windows on; private stays off.
      VeyraWindow::Create({t.base + "/page?private"}, 0, /*is_private=*/true, profile_->id());
      next(6, 3500);
      return;
    }
    case 6: {
      VeyraWindow* priv = nullptr;
      for (VeyraWindow* w : LiveWindows()) {
        if (w != this && w->is_private_ && w->ui_browser_) priv = w;
      }
      Check("private-window-open", priv != nullptr);
      take();
      if (priv) {
        RunJs(priv->ui_browser_,
              "await F();T('gammapriv');await S(1500);L('priv rows=['+R('search').join('|')+']"
              " history='+R('history').length);K('Escape');K('Escape');I.blur();",
              "6");
      } else {
        t.output += std::string(kPrefix) + " end=6\n";
      }
      next(7, 1000);
      return;
    }
    case 7: {
      if (!ready("6")) return;
      const std::string out = take();
      Check("no-suggestions-in-private-window", out.find("priv rows=[]") != std::string::npos, out);
      for (VeyraWindow* w : LiveWindows()) {
        if (w != this && w->is_private_ && w->window_) w->window_->Close();
      }
      // OMN-004: keystroke -> local rows in the DOM, for URL-like text (no
      // remote request) that matches this profile's history.
      std::string host = t.base.substr(7);  // "127.0.0.1:port"
      std::string queries = "[";
      const std::string target = host + "/page";
      for (size_t n = 2; n <= target.size(); ++n) {
        queries += (n > 2 ? ",'" : "'") + target.substr(0, n) + "'";
      }
      queries += "]";
      RunJs(ui_browser_,
            "await F();const qs=" + queries + ";const out=[];"
            "for(const q of qs){T('');await S(60);const t0=performance.now();"
            "const done=new Promise(res=>{const ob=new MutationObserver(()=>{"
            "if(document.querySelector('[role=option]')){ob.disconnect();res(performance.now()-t0)}});"
            "ob.observe(document.body,{childList:true,subtree:true});"
            "setTimeout(()=>{ob.disconnect();res(-1)},2000)});"
            "T(q);out.push((await done).toFixed(1));await S(60);}"
            "L('latency ms='+out.join(','));K('Escape');K('Escape');I.blur();",
            "7");
      next(8, 1000);
      return;
    }
    case 8: {
      if (!ready("7")) return;
      const std::string out = take();
      std::vector<double> ms;
      std::string list = Field(out, "ms");
      std::stringstream ss(list);
      for (std::string item; std::getline(ss, item, ',');) {
        if (!item.empty()) ms.push_back(std::stod(item));
      }
      const bool all_found = !ms.empty() && std::none_of(ms.begin(), ms.end(),
                                                         [](double v) { return v < 0; });
      std::vector<double> sorted = ms;
      std::sort(sorted.begin(), sorted.end());
      const double median = sorted.empty() ? -1 : sorted[sorted.size() / 2];
      const double p95 = sorted.empty() ? -1 : sorted[std::min(sorted.size() - 1,
                                                               sorted.size() * 95 / 100)];
      const double max = sorted.empty() ? -1 : sorted.back();
      // Reported, not enforced beyond a sanity bound: debug-log timing on a
      // loaded machine is noisy (docs/PERF_REFERENCE.md has the numbers).
      Check("local-suggestions-latency", all_found && median <= 100,
            "n=" + std::to_string(ms.size()) + " median=" + std::to_string(median) +
                " p95=" + std::to_string(p95) + " max=" + std::to_string(max) + " all=" + Join(ms));
      // OMN-009: Shift+Delete on the selected history suggestion.
      const std::string q = t.base.substr(7) + "/two";
      RunJs(ui_browser_,
            "await F();T('" + q + "');await S(600);const before=R('history');K('ArrowDown');await S(80);"
            "const sel=document.querySelector('[role=option][aria-selected=true]');"
            "const kind=sel?sel.dataset.kind:'';"
            "K('Delete',{shiftKey:true});await S(900);T('');await S(80);T('" + q + "');await S(700);"
            "L('shiftdel kind='+kind+' before='+before.length+' after='+R('history').length);"
            "K('Escape');K('Escape');I.blur();",
            "8");
      next(9, 1000);
      return;
    }
    case 9: {
      if (!ready("8")) return;
      const std::string out = take();
      Check("shift-delete-removes-history-suggestion",
            Field(out, "kind") == "history" && Field(out, "before") != "0" &&
                Field(out, "after") == "0",
            out);
      next(99, 200);
      return;
    }
    case 99:
    default:
      LOG(WARNING) << "OMNIBOXTEST RESULT " << (t.ok ? "PASS" : "FAIL");
      SetBrowserExitCode(t.ok ? 0 : 1);
      window_->Close();
      return;

    // --veyra-omnibox-demo=<chip|settings>[,dark|light]: leaves the window in
    // that state for screenshots. Suggestions are turned off first, so the
    // demo sends nothing to any search engine.
    case 100: {
      const std::string value =
          CefCommandLine::GetGlobalCommandLine()->GetSwitchValue(kDemoSwitch).ToString();
      prefs.Set("search.suggest", false);
      if (value.find("dark") != std::string::npos) {
        prefs.Set("appearance.theme", std::string("dark"));
      } else if (value.find("light") != std::string::npos) {
        prefs.Set("appearance.theme", std::string("light"));
      }
      if (value.rfind("settings", 0) == 0) {
        if (Tab* tab = ActiveTab(); tab && tab->browser) {
          tab->browser->GetMainFrame()->LoadURL("veyra://settings/#search");
        }
        return;
      }
      RunJs(ui_browser_, "await F();T('yt');await S(300);K('Tab');await S(100);T('cats');", "demo");
      return;
    }
  }
}

}  // namespace veyra
