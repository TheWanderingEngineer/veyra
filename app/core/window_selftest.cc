// --veyra-window-test=<phase>: end-to-end check of the window chrome (a
// VeyraWindow member, kept out of veyra_window.cc). tests/window/window_e2e.ps1
// runs the phases on one fresh profile:
//
//   setup    DPI awareness; the title strip and caption buttons are laid out
//            above the tab area; WM_NCHITTEST (routed like a real mouse
//            message, children first) answers HTMINBUTTON / HTMAXBUTTON (the
//            Snap Layouts anchor) / HTCLOSE over the buttons, HTCAPTION over
//            the strip and the sidebar's drag region, HTTOP / HTTOPLEFT in the
//            top band, HTLEFT / HTRIGHT / HTBOTTOM on the borders, HTCLIENT on
//            the tab list and the page; maximize / restore / minimize through
//            synthetic clicks on the caption buttons (sent to this window
//            only) and maximize / restore by double-clicking the strip; tab
//            panel resize, collapse, peek (the page keeps its size) and their
//            prefs; the strip follows a live theme change and a private
//            window's tint (colors reported by the sidebar); the Glossy /
//            Matte finish applies live to the strip and an open history page
//            (THM-013); then three windows: A at known bounds, B cascaded from A
//            and maximized (then full screen), C moved far off-screen;
//            startup mode "restore";
//            quit.
//   restore  the three windows come back: A at its bounds, B in full screen
//            (it went maximized -> full screen), C
//            moved onto a visible monitor; the panel is still collapsed and
//            keeps its width; C closes through its close button; quit.
//   last     startup mode "new tab page": the single new window opens where
//            the last closed window was (maximized).
//   demo-<words>   poses for screenshots ("light" (else dark), "glossy"
//            (else matte), "max", "rail", "peek"); the window stays open
//            (the script kills it).
//
// "WINDOWTEST ... PASS|FAIL" lines and "WINDOWTEST RESULT PASS|FAIL" in the
// debug log; exit code 0 only on pass.
//
// Covers: WIN-002, WIN-003, WIN-004, OSW-002, VT-002, PLT-007, THM-013

#include <cmath>
#include <cstdio>
#include <algorithm>
#include <cstdlib>
#include <string>
#include <vector>

#include "app/core/profile_hub.h"
#include "app/core/veyra_app.h"
#include "app/core/veyra_window.h"
#include "app/core/ui_scheme.h"
#include "app/services/prefs/prefs.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/views/cef_display.h"
#include "include/wrapper/cef_closure_task.h"

namespace veyra {
namespace {

using window::FrameHit;

// Win32 hit-test codes (WinUser.h), spelled out so this file builds
// everywhere; the checks only run where the platform installs a frame.
constexpr int kHtClient = 1, kHtCaption = 2, kHtMinButton = 8, kHtMaxButton = 9,
              kHtLeft = 10, kHtRight = 11, kHtTop = 12, kHtTopLeft = 13,
              kHtBottom = 15, kHtClose = 20;

struct WindowTestState {
  bool ok = true;
  int polls = 0;
  window::Rect bounds_a;
  CefSize tab_size_before_peek;
  int frame_failures = 0;  // Bridge replies with an error code.
};

WindowTestState& WindowTest() {
  static WindowTestState state;
  return state;
}

void Check(const std::string& what, bool ok, const std::string& detail = {}) {
  LOG(WARNING) << "WINDOWTEST " << what << (ok ? " PASS" : " FAIL")
               << (detail.empty() ? "" : " ") << detail;
  if (!ok) WindowTest().ok = false;
}

std::string Str(const CefRect& r) {
  return std::to_string(r.x) + "," + std::to_string(r.y) + " " + std::to_string(r.width) +
         "x" + std::to_string(r.height);
}
std::string Hex(uint32_t argb) {
  char buf[12];
  std::snprintf(buf, sizeof(buf), "#%06x", argb & 0xFFFFFF);
  return buf;
}
std::string Str(const window::Rect& r) {
  return Str(CefRect(r.x, r.y, r.width, r.height));
}


bool Near(int a, int b, int tolerance = 2) { return std::abs(a - b) <= tolerance; }

// Records a bridge reply (frame commands called directly).
class WindowTestCallback : public CefMessageRouterBrowserSide::Callback {
 public:
  explicit WindowTestCallback(int expect_error) : expect_error_(expect_error) {}
  void Success(const CefString&) override {
    if (expect_error_) Check("bridge-expected-error", false, std::to_string(expect_error_));
  }
  void Success(const void*, size_t) override {}
  void Failure(int code, const CefString& message) override {
    if (code != expect_error_) {
      Check("bridge-reply", false, std::to_string(code) + " " + message.ToString());
    }
  }

 private:
  const int expect_error_;
  IMPLEMENT_REFCOUNTING(WindowTestCallback);
};

class WindowTestFeatureCallback : public CefMessageRouterBrowserSide::Callback {
 public:
  void Success(const CefString&) override {}
  void Success(const void*, size_t) override {}
  void Failure(int code, const CefString& message) override {
    Check("feature-command", false, std::to_string(code) + " " + message.ToString());
  }

 private:
  IMPLEMENT_REFCOUNTING(WindowTestFeatureCallback);
};

void SetStartupMode(FeatureRegistry& features, const std::string& mode) {
  Feature* session = features.FindForCommand("session.setStartup");
  if (!session) {
    Check("session-feature", false);
    return;
  }
  BridgeRequest req;
  req.cmd = "session.setStartup";
  req.args = CefDictionaryValue::Create();
  req.args->SetString("mode", mode);
  req.page_host = kUiHost;
  session->HandleCommand(req, new WindowTestFeatureCallback());
}

constexpr char kDemoPage[] =
    "data:text/html,<title>Window chrome</title><body style='font:16px system-ui;"
    "margin:40px;background:Canvas;color:CanvasText;color-scheme:light dark'>"
    "<h1>Veyra window chrome</h1><p>Custom title strip, caption buttons, "
    "resizable and collapsible tab panel.</p>";

}  // namespace

void VeyraWindow::RunWindowTestStep(int step) {
  if (!window_ || closing_) return;
  WindowTestState& t = WindowTest();
  const std::string& phase = window_test_phase_;
  auto next = [this](int s, int delay_ms) {
    CefPostDelayedTask(TID_UI,
                       base::BindOnce(&VeyraWindow::RunWindowTestStep,
                                      CefRefPtr<VeyraWindow>(this), s),
                       delay_ms);
  };
  auto finish = [&t]() {
    LOG(WARNING) << "WINDOWTEST RESULT " << (t.ok ? "PASS" : "FAIL");
    SetBrowserExitCode(t.ok ? 0 : 1);
    CefPostTask(TID_UI, base::BindOnce(&VeyraWindow::CloseAll));
  };
  auto frame_cmd = [this](const std::string& cmd, CefRefPtr<CefDictionaryValue> args,
                          int expect_error = 0) {
    HandleFrameCommand(cmd, args, new WindowTestCallback(expect_error));
  };
  auto int_args = [](const char* key, int value) {
    CefRefPtr<CefDictionaryValue> a = CefDictionaryValue::Create();
    a->SetInt(key, value);
    return a;
  };
  auto bool_args = [](const char* key, bool value) {
    CefRefPtr<CefDictionaryValue> a = CefDictionaryValue::Create();
    a->SetBool(key, value);
    return a;
  };
  auto others = [this]() {
    std::vector<VeyraWindow*> out;
    for (VeyraWindow* w : LiveWindows()) {
      if (w != this && w->window_ && !w->closing_ && !w->is_private_ && w->profile_ == profile_) {
        out.push_back(w);
      }
    }
    return out;
  };
  auto hit = [this](const CefPoint& p) { return frame_ ? frame_->HitTestForTest(p) : -1; };
  auto ui_width = [this]() { return ui_view_ ? ui_view_->GetBounds().width : -1; };
  // Screen pixels of a view's center / of a client-relative DIP point, scaled
  // by the window's own display like the frame code does (PLT-007).
  auto center_of = [](VeyraWindow* w, CefRefPtr<CefView> v) {
    const CefRect r = w->ClientRectPx(v);
    const CefPoint o = w->frame_->ClientOriginPx();
    return CefPoint(o.x + r.x + r.width / 2, o.y + r.y + r.height / 2);
  };
  auto px_of = [this](int dip_x, int dip_y) {
    const CefPoint o = frame_->ClientOriginPx();
    const float s = DeviceScale();
    return CefPoint(o.x + static_cast<int>(std::lround(dip_x * s)),
                    o.y + static_cast<int>(std::lround(dip_y * s)));
  };
  auto center_dip = [&px_of](const window::Rect& r) {
    return px_of(r.x + r.width / 2, r.y + r.height / 2);
  };
  const bool has_frame = frame_ != nullptr;
  // macOS: AppKit draws the window buttons (traffic lights) and owns the
  // edges; the frame layer only moves the window and runs double-clicks.
  const bool os_buttons = has_frame && !platform::DrawsOwnCaptionButtons();
  // The traffic lights' centers (where AppKit put them): close, minimize,
  // zoom.
  auto light_of = [](VeyraWindow* w, FrameHit which) { return w->frame_->OsButtonCenterForTest(which); };
  // A caption button (Windows) or traffic light (macOS) to click.
  auto button_of = [&](VeyraWindow* w, FrameHit which) {
    if (os_buttons) return light_of(w, which);
    return center_of(w, which == FrameHit::kClose      ? w->close_button_
                        : which == FrameHit::kMinimize ? w->minimize_button_
                                                       : w->maximize_button_);
  };
  prefs::Prefs& prefs = profile_->prefs();

  // ------------------------------------------------------------------ demo
  if (phase.rfind("demo", 0) == 0) {
    if (step == 0) {
      const auto has = [&phase](const char* word) { return phase.find(word) != std::string::npos; };
      prefs.Set("appearance.theme", std::string(has("light") ? "light" : "dark"));
      prefs.Set("appearance.finish", std::string(has("glossy") ? "glossy" : "matte"));
      if (Tab* tab = ActiveTab(); tab && tab->browser) {
        tab->browser->GetMainFrame()->LoadURL(kDemoPage);
      }
      NewTab("https://example.com/", false);
      if (has("max")) window_->Maximize();
      if (has("rail") || has("peek")) SetSidebarCollapsed(true);
      if (has("peek")) next(1, 2500);
      LOG(WARNING) << "WINDOWTEST demo ready " << phase;
    } else if (step == 1) {
      SetSidebarPeek(true);
    }
    return;
  }

  // ----------------------------------------------------------------- setup
  if (phase == "setup") {
    switch (step) {
      case 0: {
        const std::string dpi = platform::DescribeDpiAwareness(window_->GetWindowHandle());
        CefRefPtr<CefDisplay> display = window_->GetDisplay();
        const float scale = display ? display->GetDeviceScaleFactor() : 0.f;
        Check("dpi-awareness",
              !has_frame || dpi.rfind(os_buttons ? "retina" : "per-monitor-v2", 0) == 0,
              dpi + " scale=" + std::to_string(scale));
        Check("frame-installed", has_frame);
        // The strip sits above the tab area, the buttons are 46 x 32 DIP at
        // the right edge, and the native tab container follows the tab area.
        const CefRect strip = title_strip_->GetBoundsInScreen();
        const CefRect area = tab_area_->GetBoundsInScreen();
        const CefRect client = window_->GetClientAreaBoundsInScreen();
        bool ok = strip.height == window::kStripHeight && area.y == strip.y + strip.height &&
                  strip.y == client.y && area.x == strip.x;
        if (close_button_) {
          const CefRect close = close_button_->GetBoundsInScreen();
          ok = ok && close.width == window::kCaptionButtonWidth &&
               close.height == window::kStripHeight && close.x + close.width == client.x + client.width &&
               close.y == client.y;
        }
        Check("strip-layout", ok,
              "client=" + Str(client) + " strip=" + Str(strip) + " area=" + Str(area));
        if (has_frame && tab_container_) {
          // The container covers the tab area: client-relative pixels at the
          // window's scale (the strip height above it), and the page's own
          // window fills it.
          const CefRect area_px = ClientRectPx(tab_area_);
          const CefSize size = tab_container_->size();
          const float s = DeviceScale();
          Check("tab-container-bounds",
                Near(size.width, area_px.width) && Near(size.height, area_px.height) &&
                    Near(area_px.y, static_cast<int>(std::lround(window::kStripHeight * s))),
                "container=" + std::to_string(size.width) + "x" + std::to_string(size.height) +
                    " area_px=" + Str(area_px) + " scale=" + std::to_string(s));
        }
        next(1, 500);
        return;
      }
      case 1: {
        // Wait for the sidebar's drag regions (it reports them after layout).
        if (ui_drag_regions_.empty() && ++t.polls < 20) {
          next(1, 250);
          return;
        }
        Check("sidebar-drag-regions", !ui_drag_regions_.empty(),
              std::to_string(ui_drag_regions_.size()) + " regions");
        if (!has_frame) {
          next(8, 100);
          return;
        }
        const window::FrameGeometry g = FrameGeometryDip();  // Client-relative DIP.
        const CefRect wr = frame_->WindowRectPx();
        const CefPoint co = frame_->ClientOriginPx();
        auto expect = [&](const char* name, const CefPoint& p, int code) {
          const int got = hit(p);
          Check(std::string("hit-") + name, got == code,
                "at " + std::to_string(p.x) + "," + std::to_string(p.y) + " got=" +
                    std::to_string(got) + " want=" + std::to_string(code));
        };
        if (os_buttons) {
          // macOS: the traffic lights sit level with the sidebar's nav row
          // (their centers at 22 DIP), left of its first button; the corner
          // around them, the strip and the nav row's spacer move the window;
          // the sidebar's buttons, the tab list and the page do not.
          LOG(WARNING) << "WINDOWTEST info buttons " << frame_->DescribeButtonsForTest();
          const CefPoint zoom = light_of(this, FrameHit::kMaximize);
          const float s = DeviceScale();
          Check("traffic-lights-level-with-nav",
                Near(zoom.y - co.y, static_cast<int>(std::lround(window::kMacTitlebarHeight / 2 * s))),
                "center_y_px=" + std::to_string(zoom.y - co.y));
          Check("traffic-lights-left-of-nav",
                zoom.x - co.x + static_cast<int>(7 * s) <=
                    static_cast<int>(std::lround(platform::SystemButtonsInset() * s)),
                "zoom_center_x_px=" + std::to_string(zoom.x - co.x) +
                    " inset=" + std::to_string(platform::SystemButtonsInset()));
          expect("traffic-close", light_of(this, FrameHit::kClose), kHtClose);
          expect("traffic-minimize", light_of(this, FrameHit::kMinimize), kHtMinButton);
          expect("traffic-zoom", light_of(this, FrameHit::kMaximize), kHtMaxButton);
          // The sidebar's title bar row: the lights' corner (a drag area up
          // to the tools on the right); Back / Forward / Reload in the row
          // below (ui/src/components/NavBar.svelte, two rows).
          const int inset = platform::SystemButtonsInset();
          const int mid = window::kMacTitlebarHeight / 2;
          expect("lights-corner", px_of(inset - 4, mid), kHtCaption);
          expect("lights-corner-top", px_of(inset - 4, 1), kHtCaption);
          expect("lights-row", px_of(inset + 20, mid), kHtCaption);
          expect("lights-row-left-edge", px_of(1, mid), kHtCaption);
          expect("nav-back-button", px_of(8 + 14, 4 + 36 + 18), kHtClient);
          expect("strip", px_of(g.strip.x + g.strip.width / 3, g.strip.y + g.strip.height / 2),
                 kHtCaption);
          // The second row's spacer (right of Reload).
          const window::DragRegion* spacer = nullptr;
          for (const window::DragRegion& r : ui_drag_regions_) {
            if (r.draggable && r.bounds.y >= 36 && (!spacer || r.bounds.width > spacer->bounds.width)) {
              spacer = &r;
            }
          }
          Check("nav-second-row-spacer", spacer != nullptr);
          if (spacer) {
            expect("sidebar-drag",
                   center_dip({g.sidebar.x + spacer->bounds.x, g.sidebar.y + spacer->bounds.y,
                               spacer->bounds.width, spacer->bounds.height}),
                   kHtCaption);
          }
          expect("sidebar-tabs", center_dip(g.sidebar), kHtClient);
          expect("page", center_of(this, tab_area_), kHtClient);
          LOG(WARNING) << "WINDOWTEST info window_px=" << Str(wr) << " client_origin_px=" << co.x
                       << "," << co.y << " scale=" << DeviceScale() << " strip=" << Str(g.strip)
                       << " double_click=" << static_cast<int>(platform::SystemTitleDoubleClick());
          // The green button: macOS full screen (its own space).
          frame_->ClickForTest(button_of(this, FrameHit::kMaximize), false);
          t.polls = 0;
          next(40, 1000);
          return;
        }
        expect("minimize", center_dip(g.minimize), kHtMinButton);
        expect("maximize", center_dip(g.maximize), kHtMaxButton);
        expect("close", center_dip(g.close), kHtClose);
        // Near the corner of a button (DIP rounding at 125 % / 150 %).
        expect("close-corner", px_of(g.close.x + 1, g.close.bottom() - 2), kHtClose);
        const CefPoint strip_point = px_of(g.strip.x + g.strip.width / 3, g.strip.y + g.strip.height * 2 / 3);
        expect("strip", strip_point, kHtCaption);
        // The first draggable sidebar region (the nav row's spacer).
        for (const window::DragRegion& r : ui_drag_regions_) {
          if (!r.draggable) continue;
          expect("sidebar-drag",
                 center_dip({g.sidebar.x + r.bounds.x, g.sidebar.y + r.bounds.y, r.bounds.width,
                             r.bounds.height}),
                 kHtCaption);
          break;
        }
        expect("sidebar-tabs", center_dip(g.sidebar), kHtClient);
        expect("page", center_of(this, tab_area_), kHtClient);
        const int band = frame_->TopResizeBandPx();
        expect("top-edge", CefPoint(strip_point.x, co.y + band / 2), kHtTop);
        expect("top-left", CefPoint(co.x + 1, co.y + 1), kHtTopLeft);
        expect("left-border", CefPoint(wr.x + 2, wr.y + wr.height / 2), kHtLeft);
        expect("right-border", CefPoint(wr.x + wr.width - 2, wr.y + wr.height / 2), kHtRight);
        expect("bottom-border", CefPoint(wr.x + wr.width / 2, wr.y + wr.height - 2), kHtBottom);
        LOG(WARNING) << "WINDOWTEST info window_px=" << Str(wr) << " client_origin_px=" << co.x << ","
                     << co.y << " band=" << band << " scale=" << DeviceScale()
                     << " strip=" << Str(g.strip) << " close=" << Str(g.close);
        // Maximize through the caption button.
        frame_->ClickForTest(center_of(this, maximize_button_), false);
        next(2, 1500);
        return;
      }
      case 2: {
        Check("caption-maximize", window_->IsMaximized());
        Check("restore-glyph", restore_glyph_shown_);
        // Maximized: the strip starts at the work area's top (not cut off by
        // the frame overhang) and there is no top resize band.
        CefRefPtr<CefDisplay> display = window_->GetDisplay();
        const CefRect wa = display ? display->GetWorkArea() : CefRect();
        const CefRect strip = title_strip_->GetBoundsInScreen();
        Check("maximized-strip-on-screen", strip.y >= wa.y && strip.y <= wa.y + 1,
              "strip=" + Str(strip) + " work_area=" + Str(wa));
        const CefPoint co = frame_->ClientOriginPx();
        const int top = hit(CefPoint(center_of(this, title_strip_).x, co.y + 1));
        Check("maximized-no-top-band", top == kHtCaption, "got=" + std::to_string(top));
        frame_->ClickForTest(center_of(this, maximize_button_), false);
        next(3, 1500);
        return;
      }
      case 3: {
        Check("caption-restore", !window_->IsMaximized() && !window_->IsMinimized());
        // Double-click on the strip: maximize, then restore.
        const CefPoint p = center_of(this, title_strip_);
        frame_->ClickForTest(CefPoint(p.x - 100, p.y), true);
        next(4, 1500);
        return;
      }
      case 4: {
        Check("double-click-maximize", window_->IsMaximized());
        const CefPoint p = center_of(this, title_strip_);
        frame_->ClickForTest(CefPoint(p.x - 100, p.y), true);
        next(5, 1500);
        return;
      }
      case 5: {
        Check("double-click-restore", !window_->IsMaximized());
        frame_->ClickForTest(center_of(this, minimize_button_), false);
        next(6, 1500);
        return;
      }
      case 6:
        Check("caption-minimize", window_->IsMinimized());
        window_->Restore();
        next(7, 1500);
        return;
      case 7:
        Check("restored-after-minimize", !window_->IsMinimized() && window_->IsVisible());
        next(8, 200);
        return;
      // ---- macOS: traffic lights, full screen, double-click (os_buttons).
      case 40: {
        // Polled (up to 6 s): the full-screen animation.
        const bool full = window_->IsFullscreen();
        if (!full && ++t.polls < 24) {
          next(40, 250);
          return;
        }
        t.polls = 0;
        // OS full screen keeps the sidebar (only Veyra's own full screen,
        // Ctrl+Cmd+F, hides it); the strip hides and the page moves up.
        const CefRect area_px = ClientRectPx(tab_area_);
        Check("green-button-fullscreen",
              full && !fullscreen_ && !title_strip_->IsVisible() && ui_view_->IsVisible() &&
                  area_px.y == 0,
              "fullscreen=" + std::to_string(full) + " area_px=" + Str(area_px));
        window_->SetFullscreen(false);
        next(41, 1000);
        return;
      }
      case 41: {
        const bool full = window_->IsFullscreen();
        if (full && ++t.polls < 24) {
          next(41, 250);
          return;
        }
        t.polls = 0;
        Check("fullscreen-exit", !full && title_strip_->IsVisible() && !window_->IsMaximized());
        // A double-click on the strip: the user's title bar action.
        const window::FrameGeometry g = FrameGeometryDip();
        frame_->ClickForTest(px_of(g.strip.x + g.strip.width / 3, g.strip.y + g.strip.height / 2), true);
        next(42, 1500);
        return;
      }
      case 42:
      case 43: {
        const window::TitleDoubleClick action = platform::SystemTitleDoubleClick();
        const bool second = step == 43;
        const char* name = second ? "double-click-again" : "double-click";
        if (action == window::TitleDoubleClick::kZoom) {
          Check(std::string(name) + "-zoom", window_->IsMaximized() != second);
        } else if (action == window::TitleDoubleClick::kMinimize) {
          Check(std::string(name) + "-minimize", window_->IsMinimized());
          window_->Restore();
          next(44, 1500);
          return;
        } else {
          Check(std::string(name) + "-none", !window_->IsMaximized() && !window_->IsMinimized());
          next(44, 200);
          return;
        }
        if (!second) {
          const window::FrameGeometry g = FrameGeometryDip();
          frame_->ClickForTest(px_of(g.strip.x + g.strip.width / 3, g.strip.y + g.strip.height / 2),
                               true);
          next(43, 1500);
          return;
        }
        next(44, 200);
        return;
      }
      case 44:
        // The yellow button.
        frame_->ClickForTest(button_of(this, FrameHit::kMinimize), false);
        next(45, 1500);
        return;
      case 45:
        Check("traffic-minimize", window_->IsMinimized());
        window_->Restore();
        next(7, 1500);
        return;
      case 8: {
        // Tab panel (VT-002): resize, invalid widths, collapse, peek.
        frame_cmd("sidebar.setWidth", int_args("width", 5000), 400);
        frame_cmd("sidebar.setWidth", int_args("width", 199), 400);
        CefRefPtr<CefDictionaryValue> bad = CefDictionaryValue::Create();
        bad->SetString("width", "320");
        frame_cmd("sidebar.setWidth", bad, 400);
        CefRefPtr<CefDictionaryValue> commit = int_args("width", 320);
        commit->SetBool("commit", true);
        frame_cmd("sidebar.setWidth", commit);
        Check("panel-resize", ui_width() == 320 && prefs.GetInt("window.sidebarWidth") == 320 &&
                                  tab_area_->GetBoundsInScreen().x ==
                                      ui_view_->GetBoundsInScreen().x + 320,
              "width=" + std::to_string(ui_width()));
        frame_cmd("sidebar.peek", bool_args("open", true), 409);  // Not collapsed.
        frame_cmd("sidebar.setCollapsed", bool_args("collapsed", true));
        Check("panel-collapse", ui_width() == window::kRailWidth &&
                                    prefs.GetBool("window.sidebarCollapsed"),
              "width=" + std::to_string(ui_width()));
        Tab* active = ActiveTab();
        const CefWindowHandle h = active && active->browser ? active->browser->GetHost()->GetWindowHandle()
                                                            : nullptr;
        t.tab_size_before_peek = platform::TabWindowSize(h);
        frame_cmd("sidebar.peek", bool_args("open", true));
        const CefSize peek_size = platform::TabWindowSize(h);
        // 0.2.9: a peek moves the page beside the panel (narrower, same height); only rail menus cover it.
        Check("panel-peek", ui_width() == 320 && TabOverlayPx() == 0 &&
                                peek_size.width < t.tab_size_before_peek.width &&
                                peek_size.height == t.tab_size_before_peek.height,
              "width=" + std::to_string(ui_width()) + " overlay=" + std::to_string(TabOverlayPx()) +
                  " page=" + std::to_string(peek_size.width) + " before=" +
                  std::to_string(t.tab_size_before_peek.width));
        frame_cmd("sidebar.peek", bool_args("open", false));
        Check("panel-peek-closed", ui_width() == window::kRailWidth && TabOverlayPx() == 0);
        // A menu opened from the rail opens the panel over the page; a peek
        // close asked for meanwhile (the pointer left) waits for the menu; the
        // rail comes back shortly after the menu closes.
        frame_cmd("sidebar.popup", bool_args("open", true));
#if defined(OS_MAC)
        const bool menu_layout_ok = TabOverlayPx() == 0;  // macOS: beside the panel (SetSidebarPopupOpen).
#else
        const bool menu_layout_ok = TabOverlayPx() > 0;
#endif
        Check("rail-menu-peeks", sidebar_peek_ && popup_peek_ && ui_width() == 320 && menu_layout_ok,
              "width=" + std::to_string(ui_width()) + " overlay=" + std::to_string(TabOverlayPx()));
        frame_cmd("sidebar.peek", bool_args("open", false));
        Check("rail-menu-keeps-peek", sidebar_peek_ && ui_width() == 320);
        frame_cmd("sidebar.popup", bool_args("open", false));
        Check("rail-menu-closed-lingers", sidebar_peek_);
        next(46, 300 + window::kPopupPeekLingerMs);
        return;
      }
      case 46: {
        Check("rail-menu-closed-rail", !sidebar_peek_ && !popup_peek_ && ui_width() == window::kRailWidth,
              "width=" + std::to_string(ui_width()));
        // Ctrl+L on a collapsed panel opens it over the page (address field).
        RunCommand("location.focus");
        Check("address-focus-peeks", sidebar_peek_ && ui_width() == 320);
        frame_cmd("sidebar.peek", bool_args("open", false));
        frame_cmd("sidebar.setCollapsed", bool_args("collapsed", false));
        Check("panel-expand", ui_width() == 320 && !prefs.GetBool("window.sidebarCollapsed"));
        // Toggle command (Ctrl+Shift+,): collapsed again for the restore run.
        Check("panel-toggle-command", RunCommand("tabPanel.toggle") && sidebar_collapsed_);
        // OSW-001: the strip follows the theme live. The sidebar reports its
        // computed colors; switch the theme setting and wait for them.
        Check("frame-colors-from-sidebar", chrome_colors_reported_);
        // THM-013: Matte without grain and tint, so the strip is exactly the
        // theme's --bg (reset after the finish checks below).
        prefs.Set("appearance.matte.grain", int64_t{0});
        prefs.Set("appearance.matte.tint", int64_t{0});
        prefs.Set("appearance.theme", std::string("dark"));
        t.polls = 0;
        next(20, 500);
        return;
      }
      // Polled (up to 8 s): the sidebar reports its colors on its own time,
      // which takes longer on a loaded machine.
      case 20: {
        const bool ok = chrome_bg_ == 0xFF111016 && chrome_text_ == 0xFFF1F1F6;
        if (!ok && ++t.polls < 32) {
          next(20, 250);
          return;
        }
        t.polls = 0;
        Check("theme-dark-strip", ok, Hex(chrome_bg_) + "/" + Hex(chrome_text_));
        prefs.Set("appearance.theme", std::string("light"));
        next(21, 500);
        return;
      }
      case 21: {
        const bool ok = chrome_bg_ == 0xFFF4F4F8 && chrome_text_ == 0xFF14131B;
        if (!ok && ++t.polls < 32) {
          next(21, 250);
          return;
        }
        t.polls = 0;
        Check("theme-light-strip", ok, Hex(chrome_bg_) + "/" + Hex(chrome_text_));
        // THM-013: the finish applies live to the strip, the sidebar and an
        // open internal page (history: the new tab page's title is fixed).
        // The page is opened first (served Matte), so Glossy reaches it
        // through the settings.changed event.
        NewTab("veyra://history/", true);
        next(30, 2500);
        return;
      }
      case 30:
        prefs.Set("appearance.finish", std::string("glossy"));
        next(31, 300);
        return;
      case 31:
      case 33:
      case 34: {
        // Light theme: Glossy's strip is the top of the sidebar's gradient
        // (--fx-bg-top, lighter than the Matte --bg), the text stays the
        // theme's. The page reports its finish, whether the finish's
        // background layer (body::before) is drawn and its grain parameter,
        // through its title. Then Matte's parameters back to their defaults
        // (grain 30, tint 15): they reach the page live, and the strip takes
        // the tinted top mixed with the grain's mean (ui/src/lib/panel.ts;
        // kFinishBgs in veyra_window_frame.cc). Polled (up to 10 s): the
        // sidebar reports its colors and the page restyles on their own time.
        const bool glossy = step == 31;
        const uint32_t want_bg = glossy ? 0xFFFCFCFD : step == 33 ? 0xFFF4F4F8 : 0xFFEEEEF4;
        const std::string want_title = glossy      ? "finish:glossy:true:"
                                       : step == 33 ? "finish:matte:false:0"
                                                    : "finish:matte:false:30";
        Tab* tab = ActiveTab();
        const bool strip_ok = chrome_bg_ == want_bg && chrome_text_ == 0xFF14131B;
        const bool page_ok = tab && tab->title == want_title;
        if ((!strip_ok || !page_ok) && ++t.polls < 40) {
          if (!page_ok && tab && tab->browser) {
            tab->browser->GetMainFrame()->ExecuteJavaScript(
                "document.title='finish:'+document.documentElement.dataset.finish+':'+"
                "(getComputedStyle(document.body,'::before').content!=='none')+':'+"
                "(document.documentElement.getAttribute('data-fx-grain')||'')",
                tab->url, 0);
          }
          next(step, 250);
          return;
        }
        t.polls = 0;
        const char* name = glossy ? "finish-glossy" : step == 33 ? "finish-matte" : "finish-matte-params";
        Check(std::string(name) + "-strip", strip_ok, Hex(chrome_bg_) + "/" + Hex(chrome_text_));
        Check(std::string(name) + "-page", page_ok, tab ? tab->title : "no tab");
        if (glossy) {
          prefs.Set("appearance.finish", std::string("matte"));
          next(33, 300);
          return;
        }
        if (step == 33) {
          prefs.Reset("appearance.matte.grain");
          prefs.Reset("appearance.matte.tint");
          next(34, 300);
          return;
        }
        if (tab) CloseTab(tab->id);
        prefs.Set("appearance.theme", std::string("system"));
        // A private window's strip carries the private tint (INC-003): exactly,
        // with Matte's grain and tint off again.
        prefs.Set("appearance.matte.grain", int64_t{0});
        prefs.Set("appearance.matte.tint", int64_t{0});
        VeyraWindow::Create({}, 0, /*is_private=*/true, profile_->id());
        next(22, 3000);
        return;
      }
      case 22: {
        VeyraWindow* p = nullptr;
        for (VeyraWindow* w : LiveWindows()) {
          if (w->is_private_ && w->window_ && !w->closing_) p = w;
        }
        Check("private-strip-tint",
              p && p->chrome_colors_reported_ &&
                  (p->chrome_bg_ == 0xFFF3ECFA || p->chrome_bg_ == 0xFF1A1020),
              p ? Hex(p->chrome_bg_) : "no private window");
        if (p) p->window_->Close();
        if (!has_frame) {
          finish();
          return;
        }
        // Placement (WIN-004): window A at known bounds.
        if (window_->IsMaximized()) window_->Restore();
        CefRefPtr<CefDisplay> display = window_->GetDisplay();
        const CefRect wa = display ? display->GetWorkArea() : CefRect(0, 0, 1366, 728);
        t.bounds_a = {wa.x + 96, wa.y + 64, std::min(1000, wa.width - 200),
                      std::min(700, wa.height - 160)};
        window_->SetBounds(CefRect(t.bounds_a.x, t.bounds_a.y, t.bounds_a.width, t.bounds_a.height));
        next(9, 1200);
        return;
      }
      case 9: {
        Check("placement-tracked", normal_bounds_ == t.bounds_a,
              "tracked=" + Str(normal_bounds_) + " want=" + Str(t.bounds_a));
        VeyraWindow::Create({"data:text/html,<title>B</title>B"}, 0, false, profile_->id());
        next(10, 2500);
        return;
      }
      case 10: {
        std::vector<VeyraWindow*> w = others();
        VeyraWindow* b = w.size() == 1 ? w[0] : nullptr;
        CefRefPtr<CefDisplay> display = window_->GetDisplay();
        const window::Rect wa = display ? window::Rect{display->GetWorkArea().x, display->GetWorkArea().y,
                                                       display->GetWorkArea().width,
                                                       display->GetWorkArea().height}
                                        : window::Rect{};
        const window::Rect want = window::CascadeBounds(t.bounds_a, wa);
        Check("cascade", b && b->normal_bounds_ == want && b->window_->GetBounds().x == want.x &&
                             b->window_->GetBounds().y == want.y,
              b ? "got=" + Str(b->window_->GetBounds()) + " want=" + Str(want) : "no window B");
        if (b) b->window_->Maximize();
        next(11, 1500);
        return;
      }
      case 11:
        VeyraWindow::Create({"data:text/html,<title>C</title>C"}, 0, false, profile_->id());
        next(12, 2500);
        return;
      case 12: {
        std::vector<VeyraWindow*> w = others();
        VeyraWindow* c = w.size() == 2 ? w[1] : nullptr;
        if (!c) {
          Check("window-c", false);
          finish();
          return;
        }
        // Cascaded from the maximized B: maximized too (like Chrome).
        Check("cascade-maximized", c->window_->IsMaximized());
        c->window_->Restore();
        // Far beyond every monitor (a monitor that is gone by the next start).
        int right = 0;
        std::vector<CefRefPtr<CefDisplay>> displays;
        CefDisplay::GetAllDisplays(displays);
        for (const auto& d : displays) right = std::max(right, d->GetBounds().x + d->GetBounds().width);
        c->window_->SetBounds(CefRect(right + 3000, 200, 900, 640));
        next(13, 1500);
        return;
      }
      case 13: {
        std::vector<VeyraWindow*> w = others();
        VeyraWindow* c = w.size() == 2 ? w[1] : nullptr;
        Check("off-screen-saved", c && c->normal_bounds_.x > 1000,
              c ? Str(c->normal_bounds_) : "");
        // B goes from maximized to full screen (F11): restored in full screen.
        if (!w.empty()) w[0]->RunCommand("window.fullscreen");
        SetStartupMode(Features(), "restore");
        next(14, 6500);  // Session saves are debounced (at most 5 s).
        return;
      }
      case 14:
        finish();
        return;
      default:
        return;
    }
  }

  // --------------------------------------------------------------- restore
  if (phase == "restore") {
    switch (step) {
      case 0: {
        std::vector<VeyraWindow*> w = others();
        Check("restored-windows", w.size() == 2, std::to_string(w.size() + 1) + " windows");
        // A: where it was. The test expects it at work area + (96, 64).
        CefRefPtr<CefDisplay> display = window_->GetDisplay();
        const CefRect wa = display ? display->GetWorkArea() : CefRect();
        const CefRect a = window_->GetBounds();
        Check("restored-bounds", a.x == wa.x + 96 && a.y == wa.y + 64 && !window_->IsMaximized(),
              "got=" + Str(a) + " work_area=" + Str(wa));
        if (w.size() == 2) {
          Check("restored-fullscreen", w[0]->window_->IsFullscreen() && w[0]->fullscreen_ &&
                                           !w[0]->title_strip_->IsVisible());
          const CefRect c = w[1]->window_->GetBounds();
          bool visible = false;
          std::vector<CefRefPtr<CefDisplay>> displays;
          CefDisplay::GetAllDisplays(displays);
          for (const auto& d : displays) {
            // 2 DIP of slack: DIP <-> pixel rounding at a monitor edge.
            const CefRect area = d->GetWorkArea();
            visible = visible || (c.x >= area.x - 2 && c.y >= area.y - 2 &&
                                  c.x + c.width <= area.x + area.width + 2 &&
                                  c.y + c.height <= area.y + area.height + 2);
            LOG(WARNING) << "WINDOWTEST info display bounds=" << Str(d->GetBounds())
                         << " work=" << Str(area) << " scale=" << d->GetDeviceScaleFactor();
          }
          // The size may follow another monitor's DPI (Windows rescales a
          // window that lands on a monitor with a different DPI).
          Check("off-screen-corrected", visible && c.width >= window::kMinWindowWidth &&
                                            c.width <= 900 && c.height == 640,
                "got=" + Str(c));
        }
        Check("panel-still-collapsed", sidebar_collapsed_ && ui_width() == window::kRailWidth &&
                                           sidebar_width_ == 320,
              "width=" + std::to_string(ui_width()) + " expanded=" + std::to_string(sidebar_width_));
        frame_cmd("sidebar.setCollapsed", bool_args("collapsed", false));
        Check("panel-width-kept", ui_width() == 320, "width=" + std::to_string(ui_width()));
        // Close window C through its close button (WIN-002).
        // (macOS: its red traffic light.)
        if (w.size() == 2 && w[1]->frame_ && (os_buttons || w[1]->close_button_)) {
          w[1]->frame_->ClickForTest(button_of(w[1], FrameHit::kClose), false);
        }
        next(1, 2500);
        return;
      }
      case 1:
        Check("caption-close", others().size() == 1, std::to_string(others().size() + 1) + " windows");
        SetStartupMode(Features(), "newtab");
        next(2, 1500);
        return;
      case 2:
        finish();
        return;
      default:
        return;
    }
  }

  // ------------------------------------------------------------------ last
  if (phase == "last") {
    // The last window to close in "restore" was B (maximized).
    Check("new-window-uses-last-placement", window_->IsMaximized() && others().empty(),
          prefs.GetString("window.lastPlacement"));
    finish();
    return;
  }

  Check("phase", false, "unknown phase " + phase);
  finish();
}

}  // namespace veyra
