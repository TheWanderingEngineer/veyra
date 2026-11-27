// --veyra-extpopup-test[=<screenshot dir>]: end-to-end check of extension
// action popups (a VeyraWindow member, kept out of veyra_window.cc). Run with
// the fixture extension loaded unpacked:
//
//   veyra.exe --veyra-user-data-dir=<fresh temp dir>
//             --load-extension=<repo>/tests/fixtures/extensions/popup_size,<repo>/tests/fixtures/extensions/popup_plain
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
// Then the second fixture (tests/fixtures/extensions/popup_plain, a
// light-only popup with no page background, like Google Translate's): its
// popup must be drawn on white (a pixel of the window as Windows composes
// it, plus a DevTools capture: the page itself is not darkened; its body
// background stays transparent as authored), in the light
// theme and in the dark theme with every finish; the same page in a tab and
// a web page without a background are white too, while Veyra's own pages
// follow the theme.
// "EXTPOPUPTEST RESULT PASS|FAIL" in the debug log; exit code 0 only on pass.

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>

#include "app/core/extension_popup.h"
#include "app/core/profile_hub.h"
#include "app/core/veyra_app.h"
#include "app/core/veyra_window.h"
#include "app/features/settings/core/settings_schema.h"
#include "app/platform/page_test.h"
#include "app/platform/popup_window.h"
#include "app/services/prefs/prefs.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_command_line.h"
#include "include/cef_devtools_message_observer.h"
#include "include/cef_image.h"
#include "include/cef_parser.h"
#include "include/cef_registration.h"
#include "include/views/cef_display.h"
#include "include/wrapper/cef_closure_task.h"

namespace veyra {
namespace {

// tests/fixtures/extensions/popup_size (its manifest "key" fixes the id).
constexpr char kFixtureId[] = "johhinhcgfnekhpcedhkbcmcpfbegjik";
constexpr char kFixtureButton[] = "Veyra Popup Size Fixture extension";
constexpr int kTolerance = 3;  // px (DIP) between window and content size.
constexpr int kVkEscape = 0x1B;

// tests/fixtures/extensions/popup_plain: a light-only popup with no page
// background and no color-scheme (like Google Translate's).
constexpr char kPlainId[] = "bbhkiblikobchbomamfanhjggoonehhe";
constexpr char kPlainButton[] = "Veyra Plain Popup Fixture extension";
// A web page without a background of its own (tabs get Chromium's default
// canvas too).
struct TabCase {
  const char* url;  // "plain-extension-page": the plain fixture's page.
  const char* what;
  bool follows_theme;  // Dark in the dark theme (else always white).
};
constexpr TabCase kTabCases[] = {
    {"plain-extension-page", "extension page in a tab: background is white", false},
    {"data:text/html,<title>plain</title><p style='margin:40px'>No background</p>",
     "web page without a background: canvas is white", false},
    {"data:text/html,<meta name='color-scheme' content='light dark'><title>both</title>"
     "<p style='margin:40px'>Supports dark, no background</p>",
     "web page with a dark color-scheme and no background follows the theme", true},
    {"veyra://history/", "Veyra's own page in a tab follows the theme", true},
};

// Page.captureScreenshot through the browser's own DevTools agent (no
// remote-debugging port): what the page itself paints. The base background
// color the browser fills behind a page without a background is NOT in it
// (those pixels come back transparent), so it shows auto-darkening of the
// page but not the bug of 2026-11-27; the on-screen sample covers that.
class PageShot : public CefDevToolsMessageObserver {
 public:
  void Take(CefRefPtr<CefBrowser> browser) {
    done_ = false;
    ok_ = false;
    pixel_ = 0;
    if (!browser) {
      done_ = true;
      return;
    }
    CefRefPtr<CefBrowserHost> host = browser->GetHost();
    if (!registration_ || browser_id_ != browser->GetIdentifier()) {
      registration_ = host->AddDevToolsMessageObserver(this);
      browser_id_ = browser->GetIdentifier();
    }
    CefRefPtr<CefDictionaryValue> params = CefDictionaryValue::Create();
    params->SetString("format", "png");
    message_id_ = host->ExecuteDevToolsMethod(0, "Page.captureScreenshot", params);
    if (message_id_ == 0) done_ = true;
  }
  std::string save_path;  // Also keep the PNG here (screenshot dir).
  bool done() const { return done_; }
  bool ok() const { return ok_; }
  // ARGB of the pixel 10 px in from the top-right corner (page canvas in
  // both fixtures: no text or element there).
  uint32_t pixel() const { return pixel_; }
  std::string size() const { return std::to_string(w_) + "x" + std::to_string(h_); }
  void Reset() {
    registration_ = nullptr;
    browser_id_ = 0;
  }

  void OnDevToolsMethodResult(CefRefPtr<CefBrowser> browser,
                              int message_id,
                              bool success,
                              const void* result,
                              size_t result_size) override {
    if (message_id != message_id_) return;
    done_ = true;
    if (!success) return;
    CefRefPtr<CefValue> value = CefParseJSON(result, result_size, JSON_PARSER_RFC);
    if (!value || value->GetType() != VTYPE_DICTIONARY) return;
    CefRefPtr<CefBinaryValue> png = CefBase64Decode(value->GetDictionary()->GetString("data"));
    if (!png || png->GetSize() == 0) return;
    std::string bytes(png->GetSize(), '\0');
    png->GetData(bytes.data(), bytes.size(), 0);
    if (!save_path.empty()) {
      std::ofstream out(save_path, std::ios::binary);
      out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }
    CefRefPtr<CefImage> image = CefImage::CreateImage();
    if (!image->AddPNG(1.0f, bytes.data(), bytes.size())) return;
    int w = 0, h = 0;
    CefRefPtr<CefBinaryValue> bitmap =
        image->GetAsBitmap(1.0f, CEF_COLOR_TYPE_BGRA_8888, CEF_ALPHA_TYPE_POSTMULTIPLIED, w, h);
    if (!bitmap || w < 20 || h < 20) return;
    w_ = w;
    h_ = h;
    const size_t at = (static_cast<size_t>(10) * w + (w - 10)) * 4;
    unsigned char px[4] = {};
    if (bitmap->GetData(px, 4, at) != 4) return;
    pixel_ = (static_cast<uint32_t>(px[3]) << 24) | (static_cast<uint32_t>(px[2]) << 16) |
             (static_cast<uint32_t>(px[1]) << 8) | px[0];
    ok_ = true;
  }

 private:
  CefRefPtr<CefRegistration> registration_;
  int browser_id_ = 0;
  int message_id_ = 0;
  bool done_ = true;
  bool ok_ = false;
  uint32_t pixel_ = 0;
  int w_ = 0;
  int h_ = 0;
  IMPLEMENT_REFCOUNTING(PageShot);
};

struct ExtPopupTestState {
  bool ok = true;
  int polls = 0;
  bool dark = false;  // Second round.
  CefSize loaded;     // Content size the page reported after loading.
  CefSize grown;
  std::string output;  // Console lines of the fixture page.
  // Plain popup: in the dark round once per finish (index into kFinishes).
  size_t finish = 0;
  CefRefPtr<PageShot> shot = new PageShot();
  size_t tab_case = 0;  // Index into kTabCases.
  int tab_id = 0;       // The tab the current tab check opened.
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

// "key=<value>" (up to the next space) from the last "<label> " line.
std::string LineValue(const std::string& output, const std::string& label, const char* key) {
  const std::string tag = "VEYRA_POPUP_TEST " + label + " ";
  const size_t line = output.rfind(tag);
  if (line == std::string::npos) return {};
  const size_t eol = output.find('\n', line);
  const std::string needle = std::string(" ") + key + "=";
  const size_t at = output.find(needle, line);
  if (at == std::string::npos || (eol != std::string::npos && at > eol)) return {};
  const size_t start = at + needle.size();
  const size_t end = output.find_first_of(" \n", start);
  return output.substr(start, end == std::string::npos ? std::string::npos : end - start);
}

// Screen pixels in from a window's top-right corner for the on-screen
// sample (clear of the popup's rounded corner and border).
constexpr int kScreenInset = 14;

// A DevTools capture pixel the page painted itself: transparent (nothing
// painted; the browser's base color is not part of the capture) or white.
bool PagePaintsNoDark(uint32_t argb) {
  return (argb >> 24) == 0 || (((argb >> 16) & 0xFF) >= 0xF8 && ((argb >> 8) & 0xFF) >= 0xF8 &&
                               (argb & 0xFF) >= 0xF8);
}

bool IsWhite(uint32_t argb) {
  return ((argb >> 16) & 0xFF) >= 0xF8 && ((argb >> 8) & 0xFF) >= 0xF8 && (argb & 0xFF) >= 0xF8;
}

std::string Hex(uint32_t argb) {
  static const char kDigits[] = "0123456789abcdef";
  std::string s = "#";
  for (int shift = 28; shift >= 0; shift -= 4) s += kDigits[(argb >> shift) & 0xF];
  return s;
}

bool IsDarkArgb(uint32_t argb) {
  const double l = 0.2126 * ((argb >> 16) & 0xFF) + 0.7152 * ((argb >> 8) & 0xFF) +
                   0.0722 * (argb & 0xFF);
  return l < 0.45 * 255;
}

// Clicks a fixture's button in the sidebar, through the page.
std::string ClickButtonJs(const char* label = kFixtureButton) {
  return std::string("(() => { const b = document.querySelector('[aria-label=\"") + label +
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

  // Where the DevTools screenshot of a page is kept (PNG), if anywhere.
  auto page_shot_path = [&t](const std::string& name) -> std::string {
    const std::string dir =
        CefCommandLine::GetGlobalCommandLine()->GetSwitchValue("veyra-extpopup-test").ToString();
    if (dir.empty()) return {};
    return dir + "/extpopup-" + (t.dark ? "dark" : "light") + "-" + name + "-page.png";
  };

  switch (step) {
    case 0:  // Theme for this round.
      profile_->prefs().Set("appearance.theme", std::string(t.dark ? "dark" : "light"));
      next(1, 300);
      return;

    case 1: {  // The fixture extension is known and the sidebar has its colors.
      auto listed = [this](const char* id) {
        return std::any_of(extensions_.begin(), extensions_.end(), [id](const auto& e) {
          return e.id == id && e.enabled && !e.popup_url.empty();
        });
      };
      const bool known = listed(kFixtureId) && listed(kPlainId);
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
      t.finish = 0;
      next(30, 0);
      return;

    // A light-only popup without a page background (Google Translate's
    // case, owner's report 2026-11-27): drawn on white like in Chrome, never
    // on Veyra's theme color, in both themes and (dark round) every finish.
    case 30:
      if (t.dark) {
        profile_->prefs().Set(settings::kFinishKey,
                              std::string(settings::FinishName(settings::kFinishes[t.finish])));
      }
      next(31, 400);
      return;

    case 31: {
      const bool themed = chrome_colors_reported_ && IsDarkArgb(chrome_bg_) == t.dark;
      if (!wait(themed, 100, "theme applied for the plain popup")) return;
      ExtensionPopup::TakeTestOutput();
      t.output.clear();
      if (ui_browser_) {
        ui_browser_->GetMainFrame()->ExecuteJavaScript(ClickButtonJs(kPlainButton), "", 0);
      }
      next(32, 100);
      return;
    }

    case 32: {
      collect();
      const bool reported = t.output.find("VEYRA_POPUP_TEST plain ") != std::string::npos;
      const ExtensionPopup::TestState s = ExtensionPopup::GetTestState();
      if (!wait(shown() && reported && s.extension_id == kPlainId, 100, "plain popup shown")) {
        return;
      }
      const std::string finish =
          t.dark ? std::string(settings::FinishName(settings::kFinishes[t.finish])) : "default";
      // What the page asked for: no background, and the OS-style color
      // scheme preference of the theme (pages with a dark style use it).
      // (root-bg: transparent, or Canvas = white from Veyra's canvas
      // fallback in the dark theme, app/core/page_canvas.h.)
      Check("plain popup: page's own body background untouched",
            LineValue(t.output, "plain", "body-bg") == "rgba(0,0,0,0)",
            "finish=" + finish + " body-bg=" + LineValue(t.output, "plain", "body-bg") +
                " root-bg=" + LineValue(t.output, "plain", "root-bg"));
      Check("plain popup: prefers-color-scheme follows the theme",
            LineValue(t.output, "plain", "prefers-dark") == (t.dark ? "true" : "false"),
            "prefers-dark=" + LineValue(t.output, "plain", "prefers-dark"));
      // Light theme: the canvas script installs nothing (no adopted sheet);
      // dark theme: its one sheet.
      Check(t.dark ? "plain popup: canvas sheet installed in the dark theme"
                   : "plain popup: nothing installed in the light theme",
            LineValue(t.output, "plain", "adopted") == (t.dark ? "1" : "0"),
            "adopted=" + LineValue(t.output, "plain", "adopted"));
      screenshot("plain-" + finish);
      t.shot->save_path = page_shot_path("plain-" + finish);
      t.shot->Take(ExtensionPopup::CurrentBrowserForTests());
      next(33, 100);
      return;
    }

    case 33: {
      if (!wait(t.shot->done(), 50, "plain popup screenshot")) return;
      const std::string finish =
          t.dark ? std::string(settings::FinishName(settings::kFinishes[t.finish])) : "default";
      // The page's own paint (DevTools capture: the canvas Chromium fills
      // with the base color is left transparent there): nothing dark, i.e.
      // no auto-darkening.
      Check("plain popup: page paints nothing dark (no auto-dark)",
            t.shot->ok() && PagePaintsNoDark(t.shot->pixel()),
            "finish=" + finish + " page-pixel=" + Hex(t.shot->pixel()) + " image=" +
                t.shot->size());
      // What the user sees: the screen inside the popup's top-right corner.
      uint32_t screen = 0;
      const bool sampled = platform::SampleWindowTopRightPixel(
          ExtensionPopup::GetTestState().handle, kScreenInset, &screen);
      Check("plain popup: on screen its background is white", sampled && IsWhite(screen),
            "finish=" + finish + " screen-pixel=" + Hex(screen) +
                (sampled ? "" : " (screen not readable)"));
      t.shot->Reset();
      if (t.dark && t.finish == 0) {
        next(35, 0);  // Cost checks, once.
        return;
      }
      ExtensionPopup::CloseCurrent();
      next(34, 300);
      return;
    }

    // Cost of the canvas script (dark theme, sheet active, html/body watch
    // on): 1000 body class toggles with a forced style read each, in the
    // popup document (script installed) vs the same content in an iframe
    // (no script); then a page that keeps replacing adoptedStyleSheets.
    case 35:
      if (CefRefPtr<CefBrowser> b = ExtensionPopup::CurrentBrowserForTests()) {
        b->GetMainFrame()->ExecuteJavaScript("veyraBench(9);", "", 0);
      }
      next(36, 200);
      return;

    case 36: {
      collect();
      if (!wait(t.output.find("VEYRA_POPUP_TEST bench ") != std::string::npos, 300,
                "canvas script benchmark")) {
        return;
      }
      const double with_ms = std::atof(LineValue(t.output, "bench", "with").c_str());
      const double without_ms = std::atof(LineValue(t.output, "bench", "without").c_str());
      // At most 15 % (plus 2 ms of timer noise) slower with the script.
      Check("canvas script: 1000 body class toggles cost about the same",
            with_ms > 0 && without_ms > 0 && with_ms <= without_ms * 1.15 + 2.0,
            "with=" + LineValue(t.output, "bench", "with") + "ms without=" +
                LineValue(t.output, "bench", "without") + "ms (median of 9)");
      if (CefRefPtr<CefBrowser> b = ExtensionPopup::CurrentBrowserForTests()) {
        b->GetMainFrame()->ExecuteJavaScript("veyraReplaceSheets(6);", "", 0);
      }
      next(37, 200);
      return;
    }

    case 37:
      collect();
      if (!wait(t.output.find("VEYRA_POPUP_TEST replaced ") != std::string::npos, 100,
                "page replacing adoptedStyleSheets")) {
        return;
      }
      // Re-added at most 3 times, then left alone: after 6 replacements the
      // page's (empty) list stays.
      Check("canvas script: re-adds its sheet at most 3 times, then leaves the page alone",
            LineValue(t.output, "replaced", "history") == "1,1,1,0,0,0",
            "adopted after each replacement=" + LineValue(t.output, "replaced", "history"));
      next(38, 11000);  // The page has been stable for 10 s: html/body watch ends.
      return;

    case 38:
      if (CefRefPtr<CefBrowser> b = ExtensionPopup::CurrentBrowserForTests()) {
        b->GetMainFrame()->ExecuteJavaScript("veyraBench(9, 'bench-idle');", "", 0);
      }
      next(39, 200);
      return;

    case 39: {
      collect();
      if (!wait(t.output.find("VEYRA_POPUP_TEST bench-idle ") != std::string::npos, 300,
                "canvas script benchmark after 10 s idle")) {
        return;
      }
      const double with_ms = std::atof(LineValue(t.output, "bench-idle", "with").c_str());
      const double without_ms = std::atof(LineValue(t.output, "bench-idle", "without").c_str());
      Check("canvas script: after 10 s stable, class toggles cost the same",
            with_ms > 0 && without_ms > 0 && with_ms <= without_ms * 1.15 + 2.0,
            "with=" + LineValue(t.output, "bench-idle", "with") + "ms without=" +
                LineValue(t.output, "bench-idle", "without") + "ms (median of 9)");
      ExtensionPopup::CloseCurrent();
      next(34, 300);
      return;
    }

    case 34:
      if (!wait(!ExtensionPopup::GetTestState().open, 30, "plain popup closes")) return;
      if (t.dark && t.finish + 1 < std::size(settings::kFinishes)) {
        ++t.finish;
        next(30, 0);
        return;
      }
      if (t.dark) profile_->prefs().Set(settings::kFinishKey, std::string(settings::kDefaultFinish));
      next(40, 0);
      return;

    // Tabs: an extension page opened as a tab (options pages) and a web page
    // without a background also get the default white canvas; Veyra's own
    // pages (light dark color-scheme) still follow the theme.
    case 40: {
      if (t.tab_case >= std::size(kTabCases)) {
        t.tab_case = 0;
        if (!t.dark) {
          t.dark = true;
          next(0, 300);
          return;
        }
        next(90, 300);
        return;
      }
      const std::string url = kTabCases[t.tab_case].url;
      NewTab(url == "plain-extension-page"
                 ? std::string("chrome-extension://") + kPlainId + "/popup.html"
                 : url,
             /*activate=*/true);
      Tab* tab = ActiveTab();
      t.tab_id = tab ? tab->id : 0;
      next(41, 300);
      return;
    }

    case 41: {
      Tab* tab = FindTabById(t.tab_id);
      const bool ready = tab && tab->browser && !tab->browser->IsLoading();
      if (!wait(ready, 100, "tab loads")) return;
      next(42, 600);  // Some frames after the load.
      return;
    }

    case 42: {
      Tab* tab = FindTabById(t.tab_id);
      t.shot->save_path = page_shot_path("tab" + std::to_string(t.tab_case));
      t.shot->Take(tab ? tab->browser : nullptr);
      next(43, 100);
      return;
    }

    case 43: {
      if (!wait(t.shot->done(), 50, "tab screenshot")) return;
      const TabCase& c = kTabCases[t.tab_case];
      // Veyra's pages: dark in the dark theme, light (not necessarily pure
      // white) in the light one. Everything else: white.
      Tab* tab = FindTabById(t.tab_id);
      uint32_t screen = 0;
      const bool sampled =
          tab && tab->browser &&
          platform::SampleWindowTopRightPixel(tab->browser->GetHost()->GetWindowHandle(),
                                              kScreenInset, &screen);
      const bool ok = sampled && (c.follows_theme ? IsDarkArgb(screen) == t.dark : IsWhite(screen)) &&
                      (c.follows_theme || (t.shot->ok() && PagePaintsNoDark(t.shot->pixel())));
      const char* want = c.follows_theme ? (t.dark ? "dark" : "light") : "white";
      Check(c.what, ok,
            std::string("want=") + want + " screen-pixel=" + Hex(screen) + " page-pixel=" +
                Hex(t.shot->pixel()) + (sampled ? "" : " (screen not readable)"));
      t.shot->Reset();
      CloseTab(t.tab_id);
      t.tab_id = 0;
      ++t.tab_case;
      next(40, 300);
      return;
    }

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
