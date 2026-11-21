#include "app/core/extension_popup.h"

#include <algorithm>

#include "app/core/veyra_window.h"
#include "include/base/cef_logging.h"
#include "include/views/cef_display.h"
#include "include/views/cef_fill_layout.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra {
namespace {

// Chrome's limits for extension popups.
constexpr int kMinWidth = 25;
constexpr int kMinHeight = 25;
constexpr int kMaxWidth = 800;
constexpr int kMaxHeight = 600;
// Size used until the page reports its own size.
// Fixed popup size (Bitwarden's design size; Chrome allows up to 800x600).
constexpr int kInitialWidth = 380;
constexpr int kInitialHeight = 600;
constexpr int kGap = 6;
constexpr int kVkEscape = 0x1B;

CefRefPtr<ExtensionPopup> g_current;

}  // namespace

// static
void ExtensionPopup::Show(const std::string& url, const CefRect& anchor) {
  CEF_REQUIRE_UI_THREAD();
  CloseCurrent();
  g_current = new ExtensionPopup(url, anchor);
  CefWindow::CreateTopLevelWindow(g_current);
}

// static
void ExtensionPopup::CloseCurrent() {
  if (g_current && g_current->window_ && !g_current->closing_) {
    g_current->closing_ = true;
    g_current->window_->Close();
  }
}

ExtensionPopup::ExtensionPopup(std::string url, const CefRect& anchor)
    : url_(std::move(url)), anchor_(anchor) {}

CefRect ExtensionPopup::BoundsForSize(const CefSize& size) const {
  const int w = std::clamp(size.width, kMinWidth, kMaxWidth);
  const int h = std::clamp(size.height, kMinHeight, kMaxHeight);
  int x = anchor_.x + anchor_.width + kGap;
  int y = anchor_.y + anchor_.height - h;  // Bottom-aligned to the anchor.
  if (CefRefPtr<CefDisplay> display =
          CefDisplay::GetDisplayMatchingBounds(anchor_, false)) {
    const CefRect area = display->GetWorkArea();
    x = std::clamp(x, area.x, std::max(area.x, area.x + area.width - w));
    y = std::clamp(y, area.y, std::max(area.y, area.y + area.height - h));
  }
  return CefRect(x, y, w, h);
}

void ExtensionPopup::OnWindowCreated(CefRefPtr<CefWindow> window) {
  window_ = window;
  VLOG(1) << "ExtensionPopup: window created for " << url_;
  window_->SetToFillLayout();
  // The only BrowserView in this window, so it may be Chrome style.
  view_ = CefBrowserView::CreateBrowserView(this, url_, CefBrowserSettings(),
                                            nullptr, nullptr, this);
  window_->AddChildView(view_);
  window_->Show();
  view_->RequestFocus();
}

void ExtensionPopup::OnWindowDestroyed(CefRefPtr<CefWindow> window) {
  view_ = nullptr;
  window_ = nullptr;
  if (g_current.get() == this) g_current = nullptr;
}

void ExtensionPopup::OnWindowActivationChanged(CefRefPtr<CefWindow> window,
                                               bool active) {
  VLOG(1) << "ExtensionPopup: activation " << active;
  // Like Chrome: clicking anywhere else dismisses the popup — but only after
  // it has actually had focus (Windows may refuse to activate it at all).
  if (active) {
    was_active_ = true;
  } else if (was_active_) {
    CloseCurrent();
  }
}

bool ExtensionPopup::CanClose(CefRefPtr<CefWindow> window) {
  VLOG(1) << "ExtensionPopup: CanClose";
  closing_ = true;
  return !browser_ || browser_->GetHost()->TryCloseBrowser();
}

CefRect ExtensionPopup::GetInitialBounds(CefRefPtr<CefWindow> window) {
  return BoundsForSize(CefSize(kInitialWidth, kInitialHeight));
}

void ExtensionPopup::OnBrowserCreated(CefRefPtr<CefBrowserView> browser_view,
                                      CefRefPtr<CefBrowser> browser) {
  browser_ = browser;
  VLOG(1) << "ExtensionPopup: browser created";
  // No auto-resize: with Chrome-style views the page stays laid out at the
  // (often tiny) measured width instead of filling the window — Bitwarden
  // measured 25-48 px. Fixed size for now; per-extension sizing later.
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
  VeyraWindow::OpenUrlInActiveWindow(target_url.ToString());
  return true;
}

void ExtensionPopup::OnBeforeClose(CefRefPtr<CefBrowser> browser) {
  VLOG(1) << "ExtensionPopup: browser closed";
  browser_ = nullptr;
  if (window_) window_->Close();
}

bool ExtensionPopup::OnAutoResize(CefRefPtr<CefBrowser> browser,
                                  const CefSize& new_size) {
  return false;  // Auto-resize is not enabled (see OnBrowserCreated).
}

bool ExtensionPopup::OnPreKeyEvent(CefRefPtr<CefBrowser> browser,
                                   const CefKeyEvent& event,
                                   CefEventHandle os_event,
                                   bool* is_keyboard_shortcut) {
  if (event.type == KEYEVENT_RAWKEYDOWN && event.windows_key_code == kVkEscape) {
    CloseCurrent();
    return true;
  }
  return false;
}

}  // namespace veyra
