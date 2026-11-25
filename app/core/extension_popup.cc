#include "app/core/extension_popup.h"

#include <algorithm>
#include <chrono>
#include <cmath>

#include "app/core/internal_pages.h"
#include "app/core/veyra_app.h"
#include "app/core/veyra_window.h"
#include "app/platform/popup_window.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_command_line.h"
#include "include/views/cef_display.h"
#include "include/views/cef_fill_layout.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"
#include "veyra_build_config.h"

namespace veyra {
namespace {

// Chrome's limits for extension popups (ExtensionPopup::kMinSize/kMaxSize).
constexpr int kMinWidth = 25;
constexpr int kMinHeight = 25;
constexpr int kMaxWidth = 800;
constexpr int kMaxHeight = 600;
// Used only if the page never reports a size (shown by the fallback timer).
constexpr int kFallbackWidth = 380;
constexpr int kFallbackHeight = 480;
// Space between the sidebar's edge and the popup, and the margin it keeps
// from the edges of the work area.
constexpr int kGap = 8;
constexpr int kScreenMargin = 8;
// The popup aligns its top with the button, nudged up so the first line of
// a typical popup sits level with the icon.
constexpr int kTopNudge = 4;
// Open animation: fade in while sliding this far out of the sidebar.
constexpr int kSlide = 8;
constexpr int kAnimSteps = 9;
constexpr int kAnimStepMs = 16;
// Reveal once loaded and sized (after one more frame for a second layout
// pass), or after the fallback delay whatever happened.
constexpr int kSettleMs = 40;
constexpr int kRevealFallbackMs = 1500;
// A press on the extension's own button closes the popup (focus loss); the
// click that follows within this time must not reopen it.
constexpr int kToggleWindowMs = 1200;
constexpr int kVkEscape = 0x1B;
#if VEYRA_TEST_HOOKS
constexpr char kTestPrefix[] = "VEYRA_POPUP_TEST";
#endif

CefRefPtr<ExtensionPopup> g_current;
std::string g_test_output;
bool g_test_press = false;
CefPoint g_test_press_point;

// The popup that a press on its own button just closed.
struct ClosedByButton {
  std::string extension_id;
  int opener_window_id = 0;
  std::chrono::steady_clock::time_point when;
};
ClosedByButton g_closed_by_button;

bool KeepOpenForTests() {
#if VEYRA_TEST_HOOKS
  static const bool keep =
      CefCommandLine::GetGlobalCommandLine()->HasSwitch("veyra-test-keep-popups");
  return keep;
#else
  return false;
#endif
}

// Is the primary button held down over |anchor| (screen DIP) right now?
bool PressedOn(const CefRect& anchor) {
  if (anchor.width <= 0 || anchor.height <= 0) return false;
  CefPoint point;
  if (g_test_press) {
    point = g_test_press_point;
  } else {
    CefPoint px;
    if (!platform::PrimaryMouseButtonDown() || !platform::CursorScreenPointPx(&px)) return false;
    point = CefDisplay::ConvertScreenPointFromPixels(px);
  }
  return point.x >= anchor.x && point.x < anchor.x + anchor.width && point.y >= anchor.y &&
         point.y < anchor.y + anchor.height;
}

uint32_t Mix(uint32_t from, uint32_t to, double amount) {
  auto channel = [&](int shift) {
    const double a = (from >> shift) & 0xFF;
    const double b = (to >> shift) & 0xFF;
    return static_cast<uint32_t>(std::lround(a + (b - a) * amount)) << shift;
  };
  return 0xFF000000u | channel(16) | channel(8) | channel(0);
}

bool IsDark(uint32_t argb) {
  const double r = ((argb >> 16) & 0xFF) / 255.0;
  const double g = ((argb >> 8) & 0xFF) / 255.0;
  const double b = (argb & 0xFF) / 255.0;
  return 0.2126 * r + 0.7152 * g + 0.0722 * b < 0.45;
}

double EaseOutCubic(double t) {
  const double u = 1.0 - t;
  return 1.0 - u * u * u;
}

}  // namespace

// static
void ExtensionPopup::Toggle(const Params& params) {
  CEF_REQUIRE_UI_THREAD();
  if (g_current) {
    const bool same = g_current->params_.extension_id == params.extension_id &&
                      g_current->params_.opener_window_id == params.opener_window_id;
    CloseCurrent();
    if (same) return;
  }
  // The press on this button closed the popup a moment ago (it took the
  // focus away): this click completes that press.
  if (g_closed_by_button.extension_id == params.extension_id &&
      g_closed_by_button.opener_window_id == params.opener_window_id) {
    const auto elapsed = std::chrono::steady_clock::now() - g_closed_by_button.when;
    g_closed_by_button = {};
    if (elapsed < std::chrono::milliseconds(kToggleWindowMs)) return;
  }
  if (params.url.empty()) return;
  g_test_output.clear();
  g_current = new ExtensionPopup(params);
  CefWindow::CreateTopLevelWindow(g_current);
}

// static
void ExtensionPopup::CloseCurrent() {
  if (!g_current) return;
  CefRefPtr<ExtensionPopup> popup = g_current;
  // Forget it right away: another popup may open while this one closes.
  g_current = nullptr;
  popup->Close();
}

// static
void ExtensionPopup::CloseForOpener(int window_id) {
  if (g_current && g_current->params_.opener_window_id == window_id) CloseCurrent();
}

// static
ExtensionPopup::TestState ExtensionPopup::GetTestState() {
  TestState s;
  if (!g_current || !g_current->window_) return s;
  ExtensionPopup& p = *g_current;
  s.open = true;
  s.revealed = p.revealed_;
  s.animating = p.animating_;
  s.extension_id = p.params_.extension_id;
  s.bounds = p.window_->GetBounds();
  s.anchor = p.params_.anchor;
  s.sidebar_right = p.params_.sidebar_right;
  s.content = p.content_;
  s.auto_resizes = p.auto_resizes_;
  s.frame = p.frame_;
  s.handle = p.window_->GetWindowHandle();
  s.opacity = platform::PopupWindowOpacity(s.handle);
  s.active = platform::IsActiveWindow(s.handle);
  s.background = p.params_.background;
  return s;
}

// static
CefRefPtr<CefBrowser> ExtensionPopup::CurrentBrowserForTests() {
  return g_current ? g_current->browser_ : nullptr;
}

// static
std::string ExtensionPopup::TakeTestOutput() {
  std::string out;
  out.swap(g_test_output);
  return out;
}

// static
void ExtensionPopup::SetPressForTests(bool active, const CefPoint& screen_dip) {
  g_test_press = active;
  g_test_press_point = screen_dip;
}

void ExtensionPopup::Params::SetThemeColors(uint32_t sidebar_bg, uint32_t sidebar_text) {
  // tokens.css: --surface is white over the light background and a little
  // lighter than the dark one.
  const bool dark = IsDark(sidebar_bg);
  background = dark ? Mix(sidebar_bg, sidebar_text, 0.05) : Mix(sidebar_bg, 0xFFFFFFFF, 0.7);
  border = Mix(sidebar_bg, sidebar_text, dark ? 0.17 : 0.16);
}

ExtensionPopup::ExtensionPopup(const Params& params) : params_(params) {}

CefRect ExtensionPopup::BoundsForSize(const CefSize& size, int slide) const {
  int w = std::clamp(size.width, kMinWidth, kMaxWidth);
  int h = std::clamp(size.height, kMinHeight, kMaxHeight);
  const CefRect& a = params_.anchor;
  const int sidebar_right = params_.sidebar_right > 0 ? params_.sidebar_right : a.x + a.width;
  int x = sidebar_right + kGap;
  int y = a.y - kTopNudge;
  if (CefRefPtr<CefDisplay> display = CefDisplay::GetDisplayMatchingBounds(a, false)) {
    const CefRect area = display->GetWorkArea();
    // Never larger than the screen allows (the page scrolls inside).
    w = std::min(w, std::max(kMinWidth, area.width - 2 * kScreenMargin));
    h = std::min(h, std::max(kMinHeight, area.height - 2 * kScreenMargin));
    // No room on the right (sidebar at the screen's right edge): open on
    // the left of the button instead.
    if (x + w > area.x + area.width - kScreenMargin && a.x - kGap - w >= area.x + kScreenMargin) {
      x = a.x - kGap - w;
      slide = -slide;
    }
    x = std::clamp(x, area.x + kScreenMargin,
                   std::max(area.x + kScreenMargin, area.x + area.width - kScreenMargin - w));
    // Taller than the space below the button: move up, staying on screen.
    y = std::clamp(y, area.y + kScreenMargin,
                   std::max(area.y + kScreenMargin, area.y + area.height - kScreenMargin - h));
  }
  return CefRect(x - slide, y, w, h);
}

void ExtensionPopup::OnWindowCreated(CefRefPtr<CefWindow> window) {
  window_ = window;
  VLOG(1) << "ExtensionPopup: window created for " << params_.url;
  window_->SetTitle(params_.name.empty() ? std::string("Extension") : params_.name);
  window_->SetToFillLayout();
  // Theme color until the page paints (no white flash in dark mode and no
  // black one in light mode).
  window_->SetBackgroundColor(params_.background);
  // Rounded corners, shadow and border before the window is first shown.
  // Until the page has its size (Reveal) the window is a single pixel with
  // no shadow: shown and opaque, so that Chromium treats the page as
  // visible and lays it out (a hidden or translucent window counts as
  // occluded, and an occluded page reports no size).
  frame_ = platform::StylePopupWindow(window_->GetWindowHandle(), params_.border,
                                      IsDark(params_.background));
  // The only BrowserView in this window, so it may be Chrome style.
  // Tell the popup's renderer which tab it belongs to (see VeyraApp: the
  // popup is its own Chromium window, so "current tab" would be itself).
  CefRefPtr<CefDictionaryValue> extra = CefDictionaryValue::Create();
  extra->SetString(kPopupForTabKey, params_.owner_url);
  CefBrowserSettings settings;
  settings.background_color = params_.background;
  view_ = CefBrowserView::CreateBrowserView(this, params_.url, settings, extra,
                                            params_.context, this);
  window_->AddChildView(view_);
  window_->Show();
  view_->RequestFocus();
  if (params_.on_state) params_.on_state(true);
  VLOG(1) << "ExtensionPopup: frame " << frame_;
  // Shown whatever happens with the page.
  CefPostDelayedTask(TID_UI,
                     base::BindOnce(&ExtensionPopup::Reveal, CefRefPtr<ExtensionPopup>(this)),
                     kRevealFallbackMs);
}

void ExtensionPopup::OnWindowDestroyed(CefRefPtr<CefWindow> window) {
  view_ = nullptr;
  window_ = nullptr;
  if (g_current.get() == this) g_current = nullptr;
  if (params_.on_state) params_.on_state(false);
}

void ExtensionPopup::OnWindowActivationChanged(CefRefPtr<CefWindow> window,
                                               bool active) {
  VLOG(1) << "ExtensionPopup: activation " << active;
  if (active) {
    was_active_ = true;
    if (view_) view_->RequestFocus();
    return;
  }
  // Like Chrome: clicking anywhere else dismisses the popup, but only after
  // it actually had focus (Windows may refuse to activate it at all).
  // Tests: --veyra-test-keep-popups disables dismiss-on-focus-loss.
  if (!was_active_ || KeepOpenForTests() || g_current.get() != this) return;
  if (PressedOn(params_.anchor)) {
    // A press on this popup's own button: its click must not reopen it.
    g_closed_by_button = {params_.extension_id, params_.opener_window_id,
                          std::chrono::steady_clock::now()};
  }
  CloseCurrent();
}

bool ExtensionPopup::CanClose(CefRefPtr<CefWindow> window) {
  VLOG(1) << "ExtensionPopup: CanClose";
  closing_ = true;
  if (g_current.get() == this) g_current = nullptr;
  return !browser_ || browser_->GetHost()->TryCloseBrowser();
}

CefRect ExtensionPopup::GetInitialBounds(CefRefPtr<CefWindow> window) {
  // A single pixel where the popup's corner will be, until Reveal.
  const CefRect b = BoundsForSize(CefSize(kMinWidth, kMinHeight));
  return CefRect(b.x, b.y, 1, 1);
}

CefRefPtr<CefWindow> ExtensionPopup::GetParentWindow(CefRefPtr<CefWindow> window,
                                                     bool* is_menu,
                                                     bool* can_activate_menu) {
  // Owned by the browser window: no taskbar button, stays above it, not
  // clipped to it, and it takes the keyboard focus.
  *is_menu = true;
  *can_activate_menu = true;
  return params_.opener;
}

void ExtensionPopup::OnBrowserCreated(CefRefPtr<CefBrowserView> browser_view,
                                      CefRefPtr<CefBrowser> browser) {
  browser_ = browser;
  VLOG(1) << "ExtensionPopup: browser created";
  EnableAutoResize(/*restart=*/false);
}

void ExtensionPopup::EnableAutoResize(bool restart) {
  if (!browser_ || closing_) return;
  // Like Chrome's ExtensionViewViews: the page reports its preferred size
  // (OnAutoResize) and the window follows it.
  CefRefPtr<CefBrowserHost> host = browser_->GetHost();
  if (restart) host->SetAutoResizeEnabled(false, CefSize(), CefSize());
  host->SetAutoResizeEnabled(true, CefSize(kMinWidth, kMinHeight), CefSize(kMaxWidth, kMaxHeight));
}

void ExtensionPopup::OnRenderViewReady(CefRefPtr<CefBrowser> browser) {
  // The page's render widget exists now: a request made before it was
  // created may have been dropped.
  CefPostTask(TID_UI, base::BindOnce(&ExtensionPopup::EnableAutoResize,
                                     CefRefPtr<ExtensionPopup>(this), /*restart=*/false));
}

bool ExtensionPopup::OnBeforeBrowse(CefRefPtr<CefBrowser> browser,
                                    CefRefPtr<CefFrame> frame,
                                    CefRefPtr<CefRequest> request,
                                    bool user_gesture,
                                    bool is_redirect) {
  // The popup shows the extension's page (and whatever it links to), never
  // veyra:// (decided here, in the browser process, so it also holds for a
  // compromised extension renderer; SEC-006, 2026-11-25 audit F3).
  if (IsVeyraUrl(request->GetURL().ToString())) {
    LOG(WARNING) << "Extension popup: blocked navigation to an internal page";
    return true;
  }
  return false;
}

bool ExtensionPopup::OnBeforePopup(
    CefRefPtr<CefBrowser> browser,
    CefRefPtr<CefFrame> frame,
    int popup_id,
    const CefString& target_url,
    const CefString& target_frame_name,
    CefLifeSpanHandler::WindowOpenDisposition target_disposition,
    bool user_gesture,
    const CefPopupFeatures& popup_features,
    CefWindowInfo& window_info,
    CefRefPtr<CefClient>& client,
    CefBrowserSettings& settings,
    CefRefPtr<CefDictionaryValue>& extra_info,
    bool* no_javascript_access) {
  // Links opened from the popup become normal Veyra tabs.
  VeyraWindow::OpenUrlInActiveWindow(target_url.ToString(), params_.context);
  return true;
}

void ExtensionPopup::OnBeforeClose(CefRefPtr<CefBrowser> browser) {
  VLOG(1) << "ExtensionPopup: browser closed";
  browser_ = nullptr;
  if (window_) window_->Close();
}

void ExtensionPopup::OnLoadingStateChange(CefRefPtr<CefBrowser> browser,
                                          bool isLoading,
                                          bool canGoBack,
                                          bool canGoForward) {
  if (isLoading || loaded_) return;
  CefPostTask(TID_UI, base::BindOnce(
                          [](CefRefPtr<ExtensionPopup> self) {
                            self->loaded_ = true;
                            // Loaded but never sized: ask again (see
                            // EnableAutoResize).
                            if (self->auto_resizes_ == 0) self->EnableAutoResize(/*restart=*/true);
                            self->MaybeReveal();
                          },
                          CefRefPtr<ExtensionPopup>(this)));
}

bool ExtensionPopup::OnConsoleMessage(CefRefPtr<CefBrowser> browser,
                                      cef_log_severity_t level,
                                      const CefString& message,
                                      const CefString& source,
                                      int line) {
  // Diagnostics from the popup tab shim (verbose log only) and the test
  // fixture extension.
  const std::string text = message.ToString();
  if (text.rfind("VEYRA_SHIM", 0) == 0) VLOG(1) << text;
  // Only while the popup test runs (test builds): otherwise any extension
  // could write lines into Veyra's log and grow the buffer without bound
  // (2026-11-25 audit, F5).
#if VEYRA_TEST_HOOKS
  static const bool test_run =
      CefCommandLine::GetGlobalCommandLine()->HasSwitch("veyra-extpopup-test");
  if (test_run && text.rfind(kTestPrefix, 0) == 0 && text.size() <= 4096) {
    g_test_output += text + "\n";
    LOG(WARNING) << text;
  }
#endif
  return false;
}

bool ExtensionPopup::OnAutoResize(CefRefPtr<CefBrowser> browser,
                                  const CefSize& new_size) {
  VLOG(1) << "ExtensionPopup: auto-resize " << new_size.width << "x" << new_size.height;
  ++auto_resizes_;
  content_ = new_size;
  if (window_ && !closing_ && revealed_ && !animating_) window_->SetBounds(BoundsForSize(content_));
  MaybeReveal();
  return true;
}

bool ExtensionPopup::OnPreKeyEvent(CefRefPtr<CefBrowser> browser,
                                   const CefKeyEvent& event,
                                   CefEventHandle os_event,
                                   bool* is_keyboard_shortcut) {
  if (event.type == KEYEVENT_RAWKEYDOWN && event.windows_key_code == kVkEscape &&
      (event.modifiers & (EVENTFLAG_SHIFT_DOWN | EVENTFLAG_CONTROL_DOWN | EVENTFLAG_ALT_DOWN |
                          EVENTFLAG_COMMAND_DOWN)) == 0) {
    if (g_current.get() == this) CloseCurrent();
    return true;
  }
  return false;
}

void ExtensionPopup::MaybeReveal() {
  if (revealed_ || reveal_scheduled_ || !loaded_ || auto_resizes_ == 0) return;
  reveal_scheduled_ = true;
  CefPostDelayedTask(TID_UI,
                     base::BindOnce(&ExtensionPopup::Reveal, CefRefPtr<ExtensionPopup>(this)),
                     kSettleMs);
}

void ExtensionPopup::Reveal() {
  if (revealed_ || closing_ || !window_) return;
  revealed_ = true;
  if (auto_resizes_ == 0) {
    LOG(WARNING) << "ExtensionPopup: the page reported no size; showing it at "
                 << kFallbackWidth << "x" << kFallbackHeight;
    content_ = CefSize(kFallbackWidth, kFallbackHeight);
  }
  VLOG(1) << "ExtensionPopup: reveal " << content_.width << "x" << content_.height
          << (loaded_ ? "" : " (still loading)");
  const CefWindowHandle handle = window_->GetWindowHandle();
  translucent_ = !platform::SystemPrefersReducedMotion() &&
                 platform::SetPopupWindowOpacity(handle, 0);
  if (!translucent_) {
    window_->SetBounds(BoundsForSize(content_));
    platform::ClearPopupWindowOpacity(handle);  // Shows the shadow.
    return;
  }
  animating_ = true;
  AnimateStep(0);
}

void ExtensionPopup::AnimateStep(int step) {
  if (closing_ || !window_) return;
  const double t = EaseOutCubic(static_cast<double>(step) / kAnimSteps);
  const CefWindowHandle handle = window_->GetWindowHandle();
  if (step >= kAnimSteps) {
    animating_ = false;
    translucent_ = false;
    // Opaque first: the move that follows makes Chromium look at the
    // window's visibility again with the window opaque.
    platform::ClearPopupWindowOpacity(handle);
    window_->SetBounds(BoundsForSize(content_));
    return;
  }
  window_->SetBounds(BoundsForSize(content_, static_cast<int>(std::lround(kSlide * (1.0 - t)))));
  platform::SetPopupWindowOpacity(handle, t);
  CefPostDelayedTask(TID_UI,
                     base::BindOnce(&ExtensionPopup::AnimateStep, CefRefPtr<ExtensionPopup>(this),
                                    step + 1),
                     kAnimStepMs);
}

void ExtensionPopup::Close() {
  if (!window_ || closing_) return;
  closing_ = true;
  window_->Close();
}

}  // namespace veyra
