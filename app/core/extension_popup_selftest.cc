// --veyra-extpopup-test[=<screenshot dir>]: end-to-end check of extension
// action popups (a VeyraWindow member, kept out of veyra_window.cc). Run with
// the fixture extension loaded unpacked:
//
//   veyra.exe --veyra-user-data-dir=<fresh temp dir>
//             --load-extension=<repo>/tests/fixtures/extensions/popup_size
//             --veyra-extpopup-test=<dir for screenshots>
//             --disable-backgrounding-occluded-windows
//
// (tests/extensions/extension_popup_e2e.ps1 does this; the last switch keeps
// the popup page rendering while other apps cover the test window.)
//
// Covers: EXT-001 (unpacked MV3 extension), EXT-003, EXT-009
//
// For the light and then the dark theme: click the fixture's button in the
// sidebar (through the page, like a user); the popup must appear sized to
// the page's own content size (within 3 px, no scrollbars), to the right of
// the sidebar and top-aligned with the button, on screen, with the rounded
// / shadowed / bordered frame, fully opaque after its fade-in, focused and
// with the theme's background; a screenshot of it is saved. Then press the
// page's "Grow" button: the window must follow the larger content. Then the
// dismissals: Esc closes it; clicking its button while it is open closes it;
// a press on its button (focus loss) followed by the click closes it and
// does not reopen it; focusing the browser window (a click outside) closes
// it; and opening another one replaces it (one popup at a time).
// "EXTPOPUPTEST RESULT PASS|FAIL" in the debug log; exit code 0 only on pass.

#include <algorithm>
#include <cstdlib>
#include <string>

#include "app/core/extension_popup.h"
#include "app/core/profile_hub.h"
#include "app/core/veyra_app.h"
#include "app/core/veyra_window.h"
#include "app/platform/page_test.h"
#include "app/platform/popup_window.h"
#include "app/services/prefs/prefs.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_command_line.h"
#include "include/views/cef_display.h"
#include "include/wrapper/cef_closure_task.h"

namespace veyra {
namespace {

// tests/fixtures/extensions/popup_size (its manifest "key" fixes the id).
constexpr char kFixtureId[] = "johhinhcgfnekhpcedhkbcmcpfbegjik";
constexpr char kFixtureButton[] = "Veyra Popup Size Fixture extension";
constexpr int kTolerance = 3;  // px (DIP) between window and content size.
constexpr int kVkEscape = 0x1B;

struct ExtPopupTestState {
  bool ok = true;
  int polls = 0;
  bool dark = false;  // Second round.
  CefSize loaded;     // Content size the page reported after loading.
  CefSize grown;
  std::string output;  // Console lines of the fixture page.
};

ExtPopupTestState& T() {
  static ExtPopupTestState state;
  return state;
}

void Check(const char* what, bool ok, const std::string& detail = {}) {
  LOG(WARNING) << "EXTPOPUPTEST " << (T().dark ? "dark " : "light ") << what
               << (ok ? " PASS" : " FAIL") << (detail.empty() ? "" : " ") << detail;
  if (!ok) T().ok = false;
}

std::string RectText(const CefRect& r) {
  return std::to_string(r.x) + "," + std::to_string(r.y) + " " + std::to_string(r.width) + "x" +
         std::to_string(r.height);
}

// "<label> content=WxH ..." from the fixture's console lines (last match).
bool ParseSize(const std::string& output, const std::string& label, const char* key,
               CefSize* out) {
  const std::string tag = "VEYRA_POPUP_TEST " + label + " ";
  const size_t line = output.rfind(tag);
  if (line == std::string::npos) return false;
  const size_t at = output.find(std::string(key) + "=", line);
  if (at == std::string::npos) return false;
  const char* p = output.c_str() + at + std::char_traits<char>::length(key) + 1;
  char* end = nullptr;
  const long w = std::strtol(p, &end, 10);
  if (!end || *end != 'x') return false;
  const long h = std::strtol(end + 1, nullptr, 10);
  *out = CefSize(static_cast<int>(w), static_cast<int>(h));
  return true;
}

bool Near(int a, int b) { return std::abs(a - b) <= kTolerance; }

bool IsDarkArgb(uint32_t argb) {
  const double l = 0.2126 * ((argb >> 16) & 0xFF) + 0.7152 * ((argb >> 8) & 0xFF) +
                   0.0722 * (argb & 0xFF);
  return l < 0.45 * 255;
}

// Clicks the fixture's button in the sidebar, through the page.
std::string ClickButtonJs() {
  return std::string("(() => { const b = document.querySelector('[aria-label=\"") + kFixtureButton +
         "\"]'); if (b) b.click(); })();";
}

}  // namespace

void VeyraWindow::RunExtPopupTestStep(int step) {
  if (!window_ || closing_) return;
  ExtPopupTestState& t = T();
  auto next = [this](int s, int delay_ms) {
    CefPostDelayedTask(TID_UI,
                       base::BindOnce(&VeyraWindow::RunExtPopupTestStep,
                                      CefRefPtr<VeyraWindow>(this), s),
                       delay_ms);
  };
  // Polls the current step (every 100 ms) until |done| or |max_polls|.
  // On a timeout the popup's state goes into the log (a popup that lost the
  // focus to another app closes, like in Chrome).
  auto wait = [&](bool done, int max_polls, const char* what) {
    if (done) {
      t.polls = 0;
      return true;
    }
    if (++t.polls > max_polls) {
      const ExtensionPopup::TestState s = ExtensionPopup::GetTestState();
      Check(what, false,
            std::string("timed out: popup ") + (s.open ? "open" : "closed") +
                (s.revealed ? " revealed" : "") + " window=" + RectText(s.bounds) +
                " content=" + std::to_string(s.content.width) + "x" +
                std::to_string(s.content.height) + " auto-resizes=" +
                std::to_string(s.auto_resizes) + " page lines: " +
                std::to_string(std::count(t.output.begin(), t.output.end(), '\n')));
      t.polls = 0;
      next(90, 0);  // Give up: report.
      return false;
    }
    next(step, 100);
    return false;
  };
  auto click_button = [this]() {
    if (ui_browser_) ui_browser_->GetMainFrame()->ExecuteJavaScript(ClickButtonJs(), "", 0);
  };
  auto collect = [&t]() { t.output += ExtensionPopup::TakeTestOutput(); };
  auto shown = []() {
    const ExtensionPopup::TestState s = ExtensionPopup::GetTestState();
    return s.open && s.revealed && !s.animating;
  };
  auto screenshot = [&t](const std::string& name) {
    const std::string dir =
        CefCommandLine::GetGlobalCommandLine()->GetSwitchValue("veyra-extpopup-test").ToString();
    if (dir.empty()) return;
    const ExtensionPopup::TestState s = ExtensionPopup::GetTestState();
    // The button and the popup together, with room for the shadow.
    const int left = std::min(s.anchor.x - 12, s.bounds.x - 32);
    const CefRect dip(left, std::min(s.anchor.y, s.bounds.y) - 32,
                      s.bounds.x + s.bounds.width + 32 - left, s.bounds.height + 64);
    const std::string path =
        dir + "/extpopup-" + (t.dark ? "dark" : "light") + "-" + name + ".bmp";
    const bool saved =
        platform::CaptureScreenRectToBmp(CefDisplay::ConvertScreenRectToPixels(dip), path);
    LOG(WARNING) << "EXTPOPUPTEST screenshot " << (saved ? path : "FAILED " + path);
  };

  switch (step) {
    case 0:  // Theme for this round.
      profile_->prefs().Set("appearance.theme", std::string(t.dark ? "dark" : "light"));
      next(1, 300);
      return;

    case 1: {  // The fixture extension is known and the sidebar has its colors.
      const bool known = std::any_of(extensions_.begin(), extensions_.end(), [](const auto& e) {
        return e.id == kFixtureId && e.enabled && !e.popup_url.empty();
      });
      if (!known && t.polls % 30 == 29) RefreshExtensions(/*force=*/true);
      const bool themed = chrome_colors_reported_ && IsDarkArgb(chrome_bg_) == t.dark;
      if (!wait(known && themed, 300, "fixture extension listed and theme applied")) return;
      Check("fixture extension listed", true);
      next(2, 500);  // Let the sidebar render the button.
      return;
    }

    case 2:  // Open it like a user: click its button in the sidebar.
      ExtensionPopup::TakeTestOutput();
      t.output.clear();
      click_button();
      next(3, 100);
      return;

    case 3: {  // Shown, sized to its content, next to its button.
      collect();
      const bool loaded = ParseSize(t.output, "loaded", "content", &t.loaded);
      if (!wait(shown() && loaded, 100, "popup shown after a click on its button")) return;
      const ExtensionPopup::TestState s = ExtensionPopup::GetTestState();
      CefSize viewport, scroll;
      ParseSize(t.output, "loaded", "viewport", &viewport);
      ParseSize(t.output, "loaded", "scroll", &scroll);
      const std::string sizes = "window=" + RectText(s.bounds) + " content=" +
                                std::to_string(t.loaded.width) + "x" +
                                std::to_string(t.loaded.height) + " auto-resizes=" +
                                std::to_string(s.auto_resizes);
      Check("auto-resize reported the page size", s.auto_resizes > 0 && s.content.width > 0, sizes);
      Check("window size = content size", Near(s.bounds.width, t.loaded.width) &&
                                              Near(s.bounds.height, t.loaded.height), sizes);
      Check("no scrollbars (viewport = content)",
            viewport.width == scroll.width && viewport.height == scroll.height &&
                Near(viewport.width, t.loaded.width),
            "viewport=" + std::to_string(viewport.width) + "x" + std::to_string(viewport.height) +
                " scroll=" + std::to_string(scroll.width) + "x" + std::to_string(scroll.height));
      const bool right_of_sidebar =
          s.bounds.x >= s.sidebar_right && s.bounds.x <= s.sidebar_right + 16;
      const bool top_aligned = std::abs(s.bounds.y - s.anchor.y) <= 12;
      Check("next to its button", right_of_sidebar && top_aligned,
            "window=" + RectText(s.bounds) + " button=" + RectText(s.anchor) +
                " sidebar-right=" + std::to_string(s.sidebar_right));
      bool on_screen = false;
      if (CefRefPtr<CefDisplay> d = CefDisplay::GetDisplayMatchingBounds(s.bounds, false)) {
        const CefRect a = d->GetWorkArea();
        on_screen = s.bounds.x >= a.x && s.bounds.y >= a.y &&
                    s.bounds.x + s.bounds.width <= a.x + a.width &&
                    s.bounds.y + s.bounds.height <= a.y + a.height;
      }
      Check("on screen", on_screen);
      Check("native frame (rounded, shadow, border)",
            s.frame.find("round") != std::string::npos &&
                s.frame.find("border") != std::string::npos &&
                s.frame.find("shadow") != std::string::npos,
            "frame=" + s.frame);
      Check("fully opaque after the fade-in", s.opacity >= 0.999,
            "opacity=" + std::to_string(s.opacity));
      Check("theme background", IsDarkArgb(s.background) == t.dark);
      Check("keyboard focus in the popup", s.active);
      screenshot("open");
      next(4, 0);
      return;
    }

    case 4:  // The content grows: the window follows.
      if (CefRefPtr<CefBrowser> b = ExtensionPopup::CurrentBrowserForTests()) {
        b->GetMainFrame()->ExecuteJavaScript("document.getElementById('grow').click();", "", 0);
      }
      next(5, 100);
      return;

    case 5: {
      collect();
      const bool grown = ParseSize(t.output, "grown", "content", &t.grown);
      const ExtensionPopup::TestState s = ExtensionPopup::GetTestState();
      const bool follows =
          grown && Near(s.bounds.width, t.grown.width) && Near(s.bounds.height, t.grown.height);
      // The page did not see the click (busy machine): press it again.
      if (!grown && t.polls == 20) {
        if (CefRefPtr<CefBrowser> b = ExtensionPopup::CurrentBrowserForTests()) {
          b->GetMainFrame()->ExecuteJavaScript("document.getElementById('grow').click();", "", 0);
        }
      }
      if (!wait(follows, 50, "window follows the grown content")) return;
      Check("content grew", t.grown.width > t.loaded.width && t.grown.height > t.loaded.height,
            "grown=" + std::to_string(t.grown.width) + "x" + std::to_string(t.grown.height));
      Check("window follows the grown content", true, "window=" + RectText(s.bounds));
      Check("still next to its button", std::abs(s.bounds.y - s.anchor.y) <= 12 &&
                                            s.bounds.x >= s.sidebar_right);
      screenshot("grown");
      next(6, 0);
      return;
    }

    case 6:  // Esc closes it.
      platform::PostKeyToOwnWindow(ExtensionPopup::GetTestState().handle, kVkEscape);
      next(7, 100);
      return;

    case 7:
      if (!wait(!ExtensionPopup::GetTestState().open, 30, "Esc closes the popup")) return;
      Check("Esc closes the popup", true);
      click_button();
      next(8, 100);
      return;

    case 8:  // Open again; a click on its button while it is open closes it.
      if (!wait(shown(), 100, "popup reopens")) return;
      click_button();
      next(9, 100);
      return;

    case 9:
      if (!wait(!ExtensionPopup::GetTestState().open, 30, "its button closes the popup")) return;
      next(10, 700);  // ...and it stays closed.
      return;

    case 10:
      Check("its button closes the popup", !ExtensionPopup::GetTestState().open);
      click_button();
      next(11, 100);
      return;

    case 11: {  // A real press: the popup loses focus first, then the click.
      if (!wait(shown() && ExtensionPopup::GetTestState().active, 100,
                "popup reopens with focus")) {
        return;
      }
      const ExtensionPopup::TestState s = ExtensionPopup::GetTestState();
      ExtensionPopup::SetPressForTests(
          true, CefPoint(s.anchor.x + s.anchor.width / 2, s.anchor.y + s.anchor.height / 2));
      window_->Activate();
      next(12, 100);
      return;
    }

    case 12:
      if (!wait(!ExtensionPopup::GetTestState().open, 30, "press on its button closes it")) {
        ExtensionPopup::SetPressForTests(false);
        return;
      }
      ExtensionPopup::SetPressForTests(false);
      click_button();  // The click that completes the press.
      next(13, 700);
      return;

    case 13:
      Check("press + click on its button closes it (no reopen)",
            !ExtensionPopup::GetTestState().open);
      click_button();
      next(14, 100);
      return;

    case 14:  // A click outside (the browser window takes the focus) closes it.
      if (!wait(shown() && ExtensionPopup::GetTestState().active, 100,
                "popup reopens with focus")) {
        return;
      }
      window_->Activate();
      next(15, 100);
      return;

    case 15:
      if (!wait(!ExtensionPopup::GetTestState().open, 30, "a click outside closes the popup")) {
        return;
      }
      Check("a click outside closes the popup", true);
      next(16, 300);
      return;

    case 16:  // After an outside click, its button opens it again at once.
      click_button();
      next(17, 100);
      return;

    case 17:
      if (!wait(shown(), 100, "its button opens it after an outside click")) return;
      Check("its button opens it after an outside click", true);
      ExtensionPopup::CloseCurrent();
      next(18, 300);
      return;

    case 18:
      Check("closed", !ExtensionPopup::GetTestState().open);
      if (!t.dark) {
        t.dark = true;
        next(0, 0);
        return;
      }
      next(90, 0);
      return;

    case 90:
    default:
      ExtensionPopup::SetPressForTests(false);
      LOG(WARNING) << "EXTPOPUPTEST RESULT " << (t.ok ? "PASS" : "FAIL");
      SetBrowserExitCode(t.ok ? 0 : 1);
      ExtensionPopup::CloseCurrent();
      window_->Close();
      return;
  }
}

}  // namespace veyra
