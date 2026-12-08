// --veyra-fullscreen-test: end to end check of page (HTML element) full
// screen and of the page's size across minimize / restore (a VeyraWindow
// member, kept out of veyra_window.cc). tests/window/window_e2e.ps1 runs it
// on a fresh profile, at 100 % and with --force-device-scale-factor.
//
// On a loopback fixture page (app/core/test_fixtures.h) the page asks for
// full screen (Element.requestFullscreen through the DevTools protocol, as a
// user gesture) and leaves it in every way there is:
//   page    document.exitFullscreen() (a player's button)
//   os-on   the window in full screen through the OS first (CefWindow::
//           SetFullscreen, not F11: the sidebar stays, like the macOS green
//           button), then the page in and out: the window stays in full
//           screen with its sidebar, then leaves it (SES/WIN, 0.2.10 fix)
//   esc     Esc (DevTools key event: the window's key handling sees it)
//   tab     another tab activated (the page leaves full screen), then back
//   f11     F11 in page full screen: full screen ends altogether
//   f11-on  F11 first, then the page in and out: the window stays in F11's
//           full screen (sidebar and strip still hidden), then F11 off
//   max     the same in a maximized window (stays maximized afterwards)
//   private a private window while the first window stays as it is
// In full screen: the window covers its monitor, the sidebar, title strip
// and bookmarks bar are hidden, the tab container and the page's own window
// fill the window (at the container's origin) and the page's innerWidth x
// devicePixelRatio is the monitor's width. After leaving: window bounds,
// maximized state, sidebar (width, visible), strip, container, the page's
// window position/size and its innerWidth/innerHeight are exactly what they
// were before.
// Then minimize / restore, for a normal and a maximized window, through
// Views (CefWindow::Minimize / Restore) and through the OS directly
// (ShowWindow SW_MINIMIZE / SW_RESTORE, like the taskbar): while
// minimized the page's window and the container keep their size, right
// after the restore innerWidth is the one from before, and the page never
// saw another size (its resize events are logged).
//
// "FSTEST ... PASS|FAIL" lines and "FSTEST RESULT PASS|FAIL" in the debug
// log; exit code 0 only on pass.
//
// Covers: WIN-005, PLT-007 (test support)

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <string>
#include <vector>

#include "app/core/profile_hub.h"
#include "app/core/test_fixtures.h"
#include "app/core/veyra_app.h"
#include "app/core/veyra_window.h"
#include "app/platform/page_test.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_devtools_message_observer.h"
#include "include/cef_parser.h"
#include "include/wrapper/cef_closure_task.h"

namespace veyra {
namespace {

struct Snapshot {
  CefRect bounds;  // Window, DIP.
  bool maximized = false;
  bool fullscreen = false;
  bool sidebar = false;
  int sidebar_width = 0;
  bool strip = false;
  CefRect container;  // Client-relative px.
  CefSize tab_size;   // Page window px.
  CefPoint tab_offset;  // Page window origin - container origin (px).
  int inner_w = 0, inner_h = 0;
  double dpr = 1;
  bool focused = false;  // document.hasFocus()
};

struct Cycle {
  std::string mode;  // page, esc, tab, f11, f11-on, max, private
};

struct FsState {
  bool ok = true;
  size_t cycle = 0;
  std::vector<Cycle> cycles = {{"page"}, {"os-on"}, {"esc"}, {"tab"}, {"f11"}, {"f11-on"}, {"max"}, {"private"}};
  int tab_a = 0, tab_b = 0;
  VeyraWindow* w = nullptr;  // The window the current cycle drives.
  Snapshot pre;
  Snapshot normal;  // Before F11 (f11-on).
  int minimize_round = 0;  // kMinimizeRounds.
  std::chrono::steady_clock::time_point restored_at;
  int polls = 0;
};

// Minimize / restore rounds: through Views (CefWindow::Minimize/Restore,
// i.e. WM_SYSCOMMAND) and through the OS directly (ShowWindow, like the
// taskbar), for a normal and then a maximized window.
constexpr const char* kMinimizeRounds[] = {"minimize-normal-views", "minimize-normal-os",
                                           "minimize-maximized-views", "minimize-maximized-os"};
bool MinimizeRoundUsesOs(int round) { return round % 2 == 1; }

FsState& State() {
  static FsState state;
  return state;
}

void Check(const std::string& what, bool ok, const std::string& detail = {}) {
  LOG(WARNING) << "FSTEST " << what << (ok ? " PASS" : " FAIL") << (detail.empty() ? "" : " ")
               << detail;
  if (!ok) State().ok = false;
}

bool Near(int a, int b, int tolerance = 2) { return std::abs(a - b) <= tolerance; }

std::string Str(const CefRect& r) {
  return std::to_string(r.x) + "," + std::to_string(r.y) + " " + std::to_string(r.width) + "x" +
         std::to_string(r.height);
}
std::string Str(const CefSize& s) { return std::to_string(s.width) + "x" + std::to_string(s.height); }
std::string Str(const CefPoint& p) { return std::to_string(p.x) + "," + std::to_string(p.y); }

// One DevTools protocol call on |browser|; |done| gets the result (or null).
class DevToolsCall : public CefDevToolsMessageObserver {
 public:
  using Done = std::function<void(CefRefPtr<CefDictionaryValue> result)>;
  static void Run(CefRefPtr<CefBrowser> browser, const std::string& method,
                  CefRefPtr<CefDictionaryValue> params, Done done) {
    if (!browser) {
      if (done) done(nullptr);
      return;
    }
    CefRefPtr<DevToolsCall> call = new DevToolsCall(std::move(done));
    call->registration_ = browser->GetHost()->AddDevToolsMessageObserver(call);
    call->id_ = browser->GetHost()->ExecuteDevToolsMethod(0, method, params);
    if (call->id_ == 0) call->Finish(nullptr);
  }
  void OnDevToolsMethodResult(CefRefPtr<CefBrowser> browser, int message_id, bool success,
                              const void* result, size_t result_size) override {
    if (message_id != id_) return;
    CefRefPtr<CefDictionaryValue> dict;
    if (success && result && result_size > 0) {
      CefRefPtr<CefValue> v = CefParseJSON(result, result_size, JSON_PARSER_RFC);
      if (v && v->GetType() == VTYPE_DICTIONARY) dict = v->GetDictionary();
    }
    CefPostTask(TID_UI, base::BindOnce(
                            [](CefRefPtr<DevToolsCall> self, CefRefPtr<CefDictionaryValue> d) {
                              self->Finish(d);
                            },
                            CefRefPtr<DevToolsCall>(this), dict));
  }

 private:
  explicit DevToolsCall(Done done) : done_(std::move(done)) {}
  void Finish(CefRefPtr<CefDictionaryValue> result) {
    registration_ = nullptr;
    if (!done_) return;
    Done done = std::move(done_);
    done_ = nullptr;
    done(result);
  }
  Done done_;
  int id_ = 0;
  CefRefPtr<CefRegistration> registration_;
  IMPLEMENT_REFCOUNTING(DevToolsCall);
};

// Evaluates |js| as a user gesture (awaiting promises); |done| gets the
// value (null on failure).
void Eval(CefRefPtr<CefBrowser> browser, const std::string& js,
          std::function<void(CefRefPtr<CefValue>)> done) {
  CefRefPtr<CefDictionaryValue> p = CefDictionaryValue::Create();
  p->SetString("expression", js);
  p->SetBool("returnByValue", true);
  p->SetBool("awaitPromise", true);
  p->SetBool("userGesture", true);
  DevToolsCall::Run(browser, "Runtime.evaluate", p, [done](CefRefPtr<CefDictionaryValue> r) {
    CefRefPtr<CefValue> value;
    if (r && r->GetType("result") == VTYPE_DICTIONARY && !r->HasKey("exceptionDetails")) {
      CefRefPtr<CefDictionaryValue> res = r->GetDictionary("result");
      if (res->HasKey("value")) value = res->GetValue("value");
    }
    if (done) done(value);
  });
}

void PressEscape(CefRefPtr<CefBrowser> browser) {
  for (const char* type : {"rawKeyDown", "keyUp"}) {
    CefRefPtr<CefDictionaryValue> p = CefDictionaryValue::Create();
    p->SetString("type", type);
    p->SetString("key", "Escape");
    p->SetString("code", "Escape");
    p->SetInt("windowsVirtualKeyCode", 27);
    p->SetInt("nativeVirtualKeyCode", 27);
    DevToolsCall::Run(browser, "Input.dispatchKeyEvent", p, nullptr);
  }
}

// [innerWidth, innerHeight, devicePixelRatio, in full screen, has the focus]
constexpr char kGeometryJs[] =
    "[innerWidth, innerHeight, devicePixelRatio, !!document.fullscreenElement, document.hasFocus()]";

// The fixture: a "player" and a grid of thumbnails sized by the viewport,
// like a video site (and a resize log for the minimize checks).
constexpr char kFixtureJs[] =
    "(() => { document.body.style.cssText = 'margin:0;background:#0f0f0f;color:#fff;font:16px "
    "system-ui';"
    "document.body.innerHTML = '<div style=\"display:flex;gap:16px;padding:16px\"><div id=v "
    "style=\"flex:2;aspect-ratio:16/9;background:linear-gradient(135deg,#c33,#36c)\"></div><div "
    "id=g style=\"flex:1;display:grid;grid-template-columns:repeat(auto-fill,minmax(140px,1fr));"
    "gap:8px\"></div></div>';"
    "for (let i = 0; i < 12; i++) document.getElementById('g').insertAdjacentHTML('beforeend', "
    "'<div style=\"aspect-ratio:16/9;background:hsl(' + i * 30 + ',60%,45%)\"></div>');"
    "return true; })()";

}  // namespace

void VeyraWindow::RunFullscreenTestStep(int step) {
  if (!window_ || closing_) return;
  FsState& t = State();
  auto next = [this](int s, int delay_ms) {
    CefPostDelayedTask(TID_UI,
                       base::BindOnce(&VeyraWindow::RunFullscreenTestStep,
                                      CefRefPtr<VeyraWindow>(this), s),
                       delay_ms);
  };
  auto finish = [&t]() {
    LOG(WARNING) << "FSTEST RESULT " << (t.ok ? "PASS" : "FAIL");
    SetBrowserExitCode(t.ok ? 0 : 1);
    CefPostTask(TID_UI, base::BindOnce(&VeyraWindow::CloseAll));
  };
  auto alive = [](VeyraWindow* w) {
    for (VeyraWindow* v : LiveWindows()) {
      if (v == w) return w->window_ && !w->closing_;
    }
    return false;
  };
  auto browser_of = [](VeyraWindow* w) -> CefRefPtr<CefBrowser> {
    Tab* tab = w ? w->ActiveTab() : nullptr;
    return tab ? tab->browser : nullptr;
  };
  // The window part of a snapshot (the page part comes from kGeometryJs).
  auto snap = [](VeyraWindow* w) {
    Snapshot s;
    s.bounds = w->window_->GetBounds();
    s.maximized = w->window_->IsMaximized();
    s.fullscreen = w->window_->IsFullscreen();
    s.sidebar = w->ui_view_ && w->ui_view_->IsVisible();
    s.sidebar_width = w->ui_view_ ? w->ui_view_->GetBounds().width : -1;
    s.strip = w->title_strip_ && w->title_strip_->IsVisible();
    if (w->tab_container_) {
      const CefPoint origin = platform::ClientToScreenPx(w->tab_container_->handle(), CefPoint());
      const CefPoint client =
          platform::ClientToScreenPx(w->window_->GetWindowHandle(), CefPoint());
      const CefSize size = w->tab_container_->size();
      s.container = CefRect(origin.x - client.x, origin.y - client.y, size.width, size.height);
      Tab* tab = w->ActiveTab();
      const CefWindowHandle h =
          tab && tab->browser ? tab->browser->GetHost()->GetWindowHandle() : nullptr;
      s.tab_size = platform::TabWindowSize(h);
      const CefPoint page = platform::ClientToScreenPx(h, CefPoint());
      s.tab_offset = CefPoint(page.x - origin.x, page.y - origin.y);
    }
    return s;
  };
  auto describe = [](const Snapshot& s) {
    return "window=" + Str(s.bounds) + (s.maximized ? " max" : "") + (s.fullscreen ? " fs" : "") +
           " sidebar=" + (s.sidebar ? std::to_string(s.sidebar_width) : std::string("hidden")) +
           (s.strip ? " strip" : " nostrip") + " container=" + Str(s.container) +
           " page=" + Str(s.tab_size) + "@" + Str(s.tab_offset) +
           " inner=" + std::to_string(s.inner_w) + "x" + std::to_string(s.inner_h) +
           (s.focused ? " focused" : " unfocused");
  };
  // Takes |w|'s snapshot with the page's size, then runs |then|.
  auto measure = [browser_of, snap](VeyraWindow* w, std::function<void(Snapshot)> then) {
    Snapshot s = snap(w);
    Eval(browser_of(w), kGeometryJs, [s, then](CefRefPtr<CefValue> v) mutable {
      if (v && v->GetType() == VTYPE_LIST && v->GetList()->GetSize() == 5) {
        CefRefPtr<CefListValue> l = v->GetList();
        // JSON numbers without a fraction arrive as INT.
        auto number = [&l](size_t i) {
          return l->GetType(i) == VTYPE_INT ? static_cast<double>(l->GetInt(i)) : l->GetDouble(i);
        };
        s.inner_w = static_cast<int>(number(0));
        s.inner_h = static_cast<int>(number(1));
        s.dpr = number(2);
        if (l->GetBool(3)) s.inner_w = -s.inner_w;  // Marks "page in full screen".
        s.focused = l->GetBool(4);
      } else {
        s.inner_w = s.inner_h = -1;
      }
      then(s);
    });
  };
  const std::string label =
      t.cycle < t.cycles.size() ? t.cycles[t.cycle].mode : std::string("minimize");

  switch (step) {
    // ------------------------------------------------------------- setup
    case 0: {
      const std::string base = test_fixtures::BaseUrl();
      if (base.empty() && ++t.polls < 40) {
        next(0, 250);
        return;
      }
      t.polls = 0;
      Check("fixture-server", !base.empty());
      Tab* tab = ActiveTab();
      if (!tab || !tab->browser || base.empty()) {
        Check("first-tab", false);
        finish();
        return;
      }
      t.tab_a = tab->id;
      tab->browser->GetMainFrame()->LoadURL(base + "/page?title=fs-a");
      NewTab(base + "/page?title=fs-b", false);
      t.tab_b = tabs_.empty() ? 0 : tabs_.back()->id;
      t.w = this;
      next(1, 2500);
      return;
    }
    case 1:
      Eval(browser_of(t.w), kFixtureJs, [next](CefRefPtr<CefValue> v) {
        Check("fixture-page", v && v->GetType() == VTYPE_BOOL && v->GetBool());
        next(100, 500);
      });
      return;

    // ------------------------------------------------------------ a cycle
    case 100:
      if (!alive(t.w)) {
        Check(label + "-window", false);
        finish();
        return;
      }
      measure(t.w, [next, &t, describe, label, browser_of](Snapshot s) {
        t.pre = s;
        LOG(WARNING) << "FSTEST info " << label << " before: " << describe(s);
        Check(label + "-before-normal", s.inner_w > 0 && !t.w->page_fullscreen_tab_, describe(s));
        Eval(browser_of(t.w),
             "document.getElementById('v').requestFullscreen().then(() => true, e => String(e))",
             [next, label](CefRefPtr<CefValue> v) {
               Check(label + "-request-fullscreen", v && v->GetType() == VTYPE_BOOL && v->GetBool(),
                     v && v->GetType() == VTYPE_STRING ? v->GetString().ToString() : "");
               next(101, 1200);
             });
      });
      return;
    case 101:
      if (!alive(t.w)) return finish();
      measure(t.w, [next, &t, describe, label, browser_of](Snapshot s) {
        VeyraWindow* w = t.w;
        // The monitor from the OS, in pixels (CEF's display DIP rectangles are
        // off with --force-device-scale-factor; PLT-007).
        const CefRect monitor = platform::MonitorRectPx(w->window_->GetWindowHandle());
        const CefPoint client = platform::ClientToScreenPx(w->window_->GetWindowHandle(), CefPoint());
        const int screen_w = monitor.width;
        const int screen_h = monitor.height;
        const std::string d = describe(s) + " monitor_px=" + Str(monitor) +
                              " client_origin_px=" + Str(client);
        LOG(WARNING) << "FSTEST info " << label << " in: " << d;
        Check(label + "-in-state",
              w->page_fullscreen_tab_ == w->active_tab_id_ && w->page_fullscreen_tab_ != 0, d);
        // The client area starts at the monitor's corner and the tab
        // container, at the client's origin, is the monitor's size.
        Check(label + "-in-window-covers-monitor",
              s.fullscreen && !monitor.IsEmpty() && client.x == monitor.x && client.y == monitor.y,
              d);
        Check(label + "-in-chrome-hidden", !s.sidebar && !s.strip && !w->BookmarksBarShown() &&
                                               !(w->notice_bar_ && w->notice_bar_->visible()),
              d);
        Check(label + "-in-page-fills-monitor",
              s.container.x == 0 && s.container.y == 0 && Near(s.container.width, screen_w) &&
                  Near(s.container.height, screen_h) && s.tab_size.width == s.container.width &&
                  s.tab_size.height == s.container.height && s.tab_offset.x == 0 &&
                  s.tab_offset.y == 0,
              d);
        Check(label + "-in-page-viewport",
              s.inner_w < 0 && Near(static_cast<int>(std::lround(-s.inner_w * s.dpr)), screen_w, 3) &&
                  Near(static_cast<int>(std::lround(s.inner_h * s.dpr)), screen_h, 3),
              d);
        // Leave.
        const std::string& mode = t.cycles[t.cycle].mode;
        CefRefPtr<CefBrowser> b = browser_of(w);
        if (mode == "page" || mode == "max" || mode == "f11-on" || mode == "os-on") {
          Eval(b, "document.exitFullscreen().then(() => true)", nullptr);
          next(102, 1200);
        } else if (mode == "esc" || mode == "private") {
          PressEscape(b);
          next(102, 1200);
        } else if (mode == "f11") {
          w->RunCommand("window.fullscreen");
          next(102, 1200);
        } else if (mode == "tab") {
          w->ActivateTab(t.tab_b);
          next(110, 1000);
        }
      });
      return;
    case 110: {
      // Another tab is active: the window is back, the first page is out
      // of full screen (and hidden); then back to it.
      VeyraWindow* w = t.w;
      Tab* a = w->FindTabById(t.tab_a);
      const bool a_hidden =
          a && a->browser && !platform::IsTabWindowVisible(a->browser->GetHost()->GetWindowHandle());
      Check("tab-switch-leaves", !w->page_fullscreen_tab_ && !w->window_->IsFullscreen() &&
                                     w->active_tab_id_ == t.tab_b && a_hidden &&
                                     w->ui_view_->IsVisible());
      if (a && a->browser) {
        Eval(a->browser, "!!document.fullscreenElement", [](CefRefPtr<CefValue> v) {
          Check("tab-switch-page-left", v && v->GetType() == VTYPE_BOOL && !v->GetBool());
        });
      }
      w->ActivateTab(t.tab_a);
      next(102, 1000);
      return;
    }
    case 102:
      if (!alive(t.w)) return finish();
      measure(t.w, [next, &t, describe, label, measure](Snapshot s) {
        const Snapshot& p = t.pre;
        const std::string d = describe(s) + " | before: " + describe(p);
        LOG(WARNING) << "FSTEST info " << label << " out: " << describe(s);
        VeyraWindow* w = t.w;
        Check(label + "-out-state", !w->page_fullscreen_tab_ && s.inner_w > 0, d);
        Check(label + "-out-window",
              s.bounds == p.bounds && s.maximized == p.maximized && s.fullscreen == p.fullscreen, d);
        Check(label + "-out-chrome",
              s.sidebar == p.sidebar && s.sidebar_width == p.sidebar_width && s.strip == p.strip, d);
        Check(label + "-out-page-window",
              s.container == p.container && s.tab_size == p.tab_size && s.tab_offset == p.tab_offset &&
                  s.tab_offset.x == 0 && s.tab_offset.y == 0,
              d);
        Check(label + "-out-page-viewport", s.inner_w == p.inner_w && s.inner_h == p.inner_h, d);
        // The keys stay with the page (its shortcuts work, it may ask again).
        Check(label + "-out-page-focused", s.focused, d);
        // Between cycles.
        const std::string mode = t.cycles[t.cycle].mode;
        if (mode == "f11-on") {
          // F11 off again: everything as before F11.
          w->RunCommand("window.fullscreen");
          next(103, 1200);
          return;
        }
        if (mode == "os-on") {
          // The window stayed in the system's full screen (the macOS green
          // button's, which keeps the sidebar); now it leaves it.
          w->window_->SetFullscreen(false);
          next(104, 1500);
          return;
        }
        ++t.cycle;
        const std::string upcoming = t.cycle < t.cycles.size() ? t.cycles[t.cycle].mode : "";
        if (upcoming == "os-on") {
          // Full screen through the OS (not Veyra's F11): |fullscreen_| stays
          // false and the sidebar stays, like the macOS green button.
          measure(w, [w, next, &t](Snapshot n) {
            t.normal = n;
            w->window_->SetFullscreen(true);
            next(100, 1500);
          });
        } else if (upcoming == "f11-on") {
          measure(w, [w, next, &t](Snapshot n) {
            t.normal = n;
            w->RunCommand("window.fullscreen");
            next(100, 1500);
          });
        } else if (upcoming == "max") {
          w->window_->Maximize();
          next(100, 1500);
        } else if (upcoming == "private") {
          w->window_->Restore();
          const std::string base = test_fixtures::BaseUrl();
          VeyraWindow::Create({base + "/page?title=fs-private"}, 0, /*is_private=*/true,
                              w->profile_->id());
          next(120, 3500);
        } else if (upcoming.empty()) {
          next(200, 500);
        } else {
          next(100, 300);
        }
      });
      return;
    case 103:
      measure(t.w, [next, &t, describe](Snapshot s) {
        const Snapshot& n = t.normal;
        const std::string d = describe(s) + " | before F11: " + describe(n);
        Check("f11-off-restores", s.bounds == n.bounds && !s.fullscreen && s.sidebar && s.strip &&
                                      s.container == n.container && s.tab_size == n.tab_size &&
                                      s.inner_w == n.inner_w && s.inner_h == n.inner_h,
              d);
        ++t.cycle;
        t.w->window_->Maximize();  // Next: "max".
        next(100, 1500);
      });
      return;
    case 104:
      measure(t.w, [next, &t, describe](Snapshot s) {
        const Snapshot& n = t.normal;
        const std::string d = describe(s) + " | before: " + describe(n);
        // In the system's full screen the sidebar stayed (checked against
        // |pre| in 102); leaving it restores the window as it was.
        Check("os-on-off-restores", s.bounds == n.bounds && !s.fullscreen && s.sidebar && s.strip &&
                                        s.container == n.container && s.tab_size == n.tab_size &&
                                        s.inner_w == n.inner_w && s.inner_h == n.inner_h,
              d);
        ++t.cycle;
        next(100, 300);  // Next: "esc".
      });
      return;
    case 120: {
      VeyraWindow* p = nullptr;
      for (VeyraWindow* v : LiveWindows()) {
        if (v->is_private_ && v->window_ && !v->closing_) p = v;
      }
      Check("private-window", p != nullptr);
      if (!p) return finish();
      t.w = p;
      Eval(browser_of(p), kFixtureJs, [next](CefRefPtr<CefValue> v) {
        Check("private-fixture-page", v && v->GetType() == VTYPE_BOOL && v->GetBool());
        next(121, 300);
      });
      return;
    }
    case 121: {
      // The first window is not touched by the private window's full screen;
      // checked after the cycle (122) through the normal snapshot.
      t.normal = snap(this);
      next(100, 100);
      return;
    }

    // ------------------------------------------------- minimize / restore
    case 200: {
      // Private window done: close it; drive this window again.
      if (t.w != this) {
        const Snapshot s = snap(this);
        Check("private-left-first-window-alone",
              !page_fullscreen_tab_ && !s.fullscreen && s.sidebar && s.strip &&
                  s.container == t.normal.container,
              describe(s));
        if (alive(t.w)) t.w->window_->Close();
        t.w = this;
      }
      if (t.minimize_round == 2) window_->Maximize();
      next(201, 1500);
      return;
    }
    case 201: {
      const char* round = kMinimizeRounds[t.minimize_round];
      Eval(browser_of(this),
           "(() => { window.__sizes = []; if (!window.__sizesHooked) { window.__sizesHooked = true; "
           "addEventListener('resize', () => __sizes.push(innerWidth + 'x' + innerHeight)); } "
           "return true; })()",
           nullptr);
      measure(this, [this, next, &t, describe, round](Snapshot s) {
        t.pre = s;
        LOG(WARNING) << "FSTEST info " << round << " before: " << describe(s);
        if (!MinimizeRoundUsesOs(t.minimize_round) ||
            !platform::SetOwnWindowMinimized(window_->GetWindowHandle(), true)) {
          window_->Minimize();
        }
        next(202, 1200);
      });
      return;
    }
    case 202: {
      const char* round = kMinimizeRounds[t.minimize_round];
      const Snapshot s = snap(this);
      Check(std::string(round) + "-minimized", window_->IsMinimized());
      Check(std::string(round) + "-page-keeps-size-while-minimized",
            s.container.width == t.pre.container.width &&
                s.container.height == t.pre.container.height && s.tab_size == t.pre.tab_size,
            "container=" + Str(s.container) + " page=" + Str(s.tab_size) + " | before: " +
                describe(t.pre));
      if (!MinimizeRoundUsesOs(t.minimize_round) ||
          !platform::SetOwnWindowMinimized(window_->GetWindowHandle(), false)) {
        window_->Restore();
      }
      t.restored_at = std::chrono::steady_clock::now();
      t.polls = 0;
      next(204, 0);
      return;
    }
    case 204: {
      // The OS restore runs on another thread: wait (briefly) until the
      // window is restored, then at once ask the page for its size.
      const char* round = kMinimizeRounds[t.minimize_round];
      if (window_->IsMinimized() && ++t.polls < 200) {
        next(204, 5);
        return;
      }
      t.polls = 0;
      Eval(browser_of(this), "innerWidth + 'x' + innerHeight", [next, &t, round](CefRefPtr<CefValue> v) {
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now() - t.restored_at)
                            .count();
        const std::string got = v && v->GetType() == VTYPE_STRING ? v->GetString().ToString() : "?";
        const std::string want = std::to_string(t.pre.inner_w) + "x" + std::to_string(t.pre.inner_h);
        Check(std::string(round) + "-page-size-right-after-restore", got == want,
              "got=" + got + " want=" + want + " after " + std::to_string(ms) + " ms");
        next(203, 1000);
      });
      return;
    }
    case 203: {
      const char* round = kMinimizeRounds[t.minimize_round];
      Eval(browser_of(this), "JSON.stringify(window.__sizes || null)",
           [this, next, &t, round, describe, measure](CefRefPtr<CefValue> v) {
             const std::string sizes =
                 v && v->GetType() == VTYPE_STRING ? v->GetString().ToString() : "?";
             Check(std::string(round) + "-page-never-resized", sizes == "[]", "resizes=" + sizes);
             measure(this, [next, &t, round, describe](Snapshot s) {
               const Snapshot& p = t.pre;
               Check(std::string(round) + "-restored-as-before",
                     s.bounds == p.bounds && s.maximized == p.maximized && s.container == p.container &&
                         s.tab_size == p.tab_size && s.inner_w == p.inner_w,
                     describe(s) + " | before: " + describe(p));
               if (++t.minimize_round < 4) {
                 next(200, 300);
               } else {
                 next(300, 300);
               }
             });
           });
      return;
    }
    case 300:
      finish();
      return;
    default:
      return;
  }
}

}  // namespace veyra
