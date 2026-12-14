// Window chrome of a VeyraWindow (kept out of veyra_window.cc): Veyra's own
// title area with caption buttons (WIN-002, WIN-003, OSW-002), its colors
// following the theme and the finish (OSW-001, THM-013), window placement saved and restored
// (WIN-004) and the resizable / collapsible vertical tab panel (VT-002).
// Decision record: docs/adr/0012-custom-window-frame.md.
//
// Layout (Views):
//   window ── BoxLayout horizontal
//     ├─ ui_view_   sidebar BrowserView (width: SidebarLayoutWidth())
//     └─ content_   BoxLayout vertical
//          ├─ title_strip_  page title + caption buttons (kStripHeight)
//          ├─ bookmarks bar (TB-004, veyra_window_bookmarks_bar.cc; while on)
//          └─ tab_area_     placeholder the native tab container follows
// The platform layer (app/platform/window_frame.h) removes the OS caption
// and asks FrameHitTest() what each point is: the strip and the sidebar's
// -webkit-app-region: drag areas move the window, the buttons are
// HTMINBUTTON / HTMAXBUTTON (Snap Layouts) / HTCLOSE.
//
// Covers: WIN-002, WIN-003, WIN-004, VT-002, VT-004, OSW-001, OSW-002, PLT-007

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "app/core/bookmarks_bar_view.h"
#include "app/core/profile_hub.h"
#include "app/core/veyra_window.h"
#include "app/features/settings/core/palette_spec.h"
#include "app/services/prefs/prefs.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_image.h"
#include "include/cef_parser.h"
#include "include/views/cef_box_layout.h"
#include "include/views/cef_display.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"
#include "veyra_build_config.h"
#if VEYRA_TEST_HOOKS
#include "app/platform/page_test.h"
#endif

namespace veyra {
namespace {

using window::FrameHit;

// Per-profile prefs (UI state, not settings: no settings page entry).
constexpr char kSidebarWidthPref[] = "window.sidebarWidth";
constexpr char kSidebarCollapsedPref[] = "window.sidebarCollapsed";
constexpr char kExpandOnHoverPref[] = "window.sidebarExpandOnHover";
constexpr char kLastPlacementPref[] = "window.lastPlacement";

// Scale factors the caption glyph bitmaps are drawn for (Views picks the
// closest representation).
constexpr float kGlyphScales[] = {1.0f, 1.25f, 1.5f, 1.75f, 2.0f, 2.5f, 3.0f};
constexpr char kTitleFont[] = "Segoe UI Variable Text, Segoe UI, system-ui, 12px";

// Windows 11 close button red (hover; pressed is the same at 90 %).
constexpr uint32_t kCloseRed = 0xFFC42B1C;
constexpr uint32_t kWhite = 0xFFFFFFFF;

// Before the sidebar reports its computed colors (frame.colors): the token
// values of ui/src/styles/tokens.css (--bg, --text-primary) and private.css.
// Every value here and in kFinishBgs is what the sidebar reports, measured
// with tools/design/chrome_colors.mjs; measure again after changing those
// tokens or a finish (a mismatch is a flash of the old color at startup, and
// window_selftest.cc compares the same values).
constexpr uint32_t kLightBg = 0xFFF4F4F8, kLightText = 0xFF14131B;
constexpr uint32_t kDarkBg = 0xFF111016, kDarkText = 0xFFF1F1F6;
constexpr uint32_t kPrivateLightBg = 0xFFF3ECFA, kPrivateLightText = 0xFF1F1029;
constexpr uint32_t kPrivateDarkBg = 0xFF1A1020, kPrivateDarkText = 0xFFF6EFFF;
// The finish (THM-013) with its default parameters: the top of the
// sidebar's background, --fx-bg-top in ui/public/finish.css, mixed with the
// mean of its grain like lib/panel.ts does (the text colors stay the
// theme's). Light and dark, in a normal and in a private window (the private
// tint goes through the finish like the theme's --bg does).
struct FinishBg {
  const char* name;
  uint32_t light, dark, private_light, private_dark;
};
constexpr FinishBg kFinishBgs[] = {
    {"matte", 0xFFEEEEF4, 0xFF15141B, 0xFFEEE6F6, 0xFF1F1424},
    {"glossy", 0xFFFCFCFD, 0xFF1F1E2C, 0xFFFCFAFE, 0xFF2C1E36},
    {"frosted", 0xFFF2F2F5, 0xFF1A191F, 0xFFF1EDF6, 0xFF1F1926},
    {"satin", 0xFFF8F5FA, 0xFF1B1922, 0xFFF7F0FB, 0xFF23192A},
    {"paper", 0xFFE9E5DC, 0xFF221F1F, 0xFFE8E0DE, 0xFF272025},
    {"aurora", 0xFFF3F3F9, 0xFF0D0D14, 0xFFF2EDFA, 0xFF130D1A},
};

uint32_t FinishBgFor(const std::string& finish, bool dark, bool is_private) {
  for (const FinishBg& f : kFinishBgs) {
    if (finish != f.name) continue;
    if (is_private) return dark ? f.private_dark : f.private_light;
    return dark ? f.dark : f.light;
  }
  if (is_private) return dark ? kPrivateDarkBg : kPrivateLightBg;
  return dark ? kDarkBg : kLightBg;
}

bool IsDarkColor(uint32_t argb) {
  // Relative luminance, sRGB approximated (good enough to pick a mode).
  const double r = ((argb >> 16) & 0xFF) / 255.0;
  const double g = ((argb >> 8) & 0xFF) / 255.0;
  const double b = (argb & 0xFF) / 255.0;
  return 0.2126 * r + 0.7152 * g + 0.0722 * b < 0.45;
}

prefs::Prefs& WindowPrefs(BrowserProfile* profile) {
  prefs::Prefs& prefs = profile->prefs();
  if (!prefs.IsRegistered(kSidebarWidthPref)) {
    prefs.Register(kSidebarWidthPref, int64_t{window::kSidebarDefaultWidth});
    prefs.Register(kSidebarCollapsedPref, false);
    prefs.Register(kExpandOnHoverPref, false);
    prefs.Register(kLastPlacementPref, std::string());
  }
  return prefs;
}

window::Rect ToRect(const CefRect& r) { return {r.x, r.y, r.width, r.height}; }
CefRect ToCefRect(const window::Rect& r) { return CefRect(r.x, r.y, r.width, r.height); }

// A caption glyph in |argb| for every scale (window_layout.h draws them; the
// last few are cached since hover changes ask again and again).
CefRefPtr<CefImage> GlyphImage(window::CaptionGlyph glyph, uint32_t argb) {
  struct Entry {
    window::CaptionGlyph glyph;
    uint32_t argb;
    CefRefPtr<CefImage> image;
  };
  // Never destroyed: CEF objects must not be released after CefShutdown.
  static auto* const cache = new std::vector<Entry>();
  for (const Entry& e : *cache) {
    if (e.glyph == glyph && e.argb == argb) return e.image;
  }
  CefRefPtr<CefImage> image = CefImage::CreateImage();
  for (float scale : kGlyphScales) {
    const int size = window::CaptionGlyphPixels(scale);
    const std::vector<uint32_t> pixels =
        window::DrawCaptionGlyph(glyph, size, window::CaptionGlyphStroke(scale), argb);
    image->AddBitmap(scale, size, size, CEF_COLOR_TYPE_BGRA_8888,
                     CEF_ALPHA_TYPE_PREMULTIPLIED, pixels.data(), pixels.size() * 4);
  }
  if (cache->size() >= 16) cache->erase(cache->begin());
  cache->push_back({glyph, argb, image});
  return image;
}

// Work areas of every display in screen DIP, the primary display first.
std::vector<window::Rect> WorkAreas() {
  std::vector<window::Rect> out;
  if (CefRefPtr<CefDisplay> primary = CefDisplay::GetPrimaryDisplay()) {
    out.push_back(ToRect(primary->GetWorkArea()));
  }
  std::vector<CefRefPtr<CefDisplay>> displays;
  CefDisplay::GetAllDisplays(displays);
  for (const auto& d : displays) {
    const window::Rect wa = ToRect(d->GetWorkArea());
    if (std::find(out.begin(), out.end(), wa) == out.end()) out.push_back(wa);
  }
  if (out.empty()) out.push_back({0, 0, 1366, 728});
  return out;
}

// Views reset a view's colors when the theme changes
// (CefViewDelegate::OnThemeChanged): the window paints its strip again once
// the change has gone through the whole hierarchy.
void RepaintChromeLater(int window_id) {
  CefPostTask(TID_UI, base::BindOnce(
                          [](int id) {
                            if (VeyraWindow* w = VeyraWindow::FromId(id)) w->RepaintChrome();
                          },
                          window_id));
}

class StripDelegate : public CefPanelDelegate {
 public:
  explicit StripDelegate(int window_id) : window_id_(window_id) {}
  void OnThemeChanged(CefRefPtr<CefView> view) override { RepaintChromeLater(window_id_); }

 private:
  const int window_id_;
  IMPLEMENT_REFCOUNTING(StripDelegate);
};

// Caption buttons and the title are not focusable and get no client mouse
// events (the frame answers HT* codes over them); presses arrive through
// OnCaptionButtonClicked instead.
class CaptionButtonDelegate : public CefButtonDelegate {
 public:
  explicit CaptionButtonDelegate(int window_id) : window_id_(window_id) {}
  void OnButtonPressed(CefRefPtr<CefButton> button) override {}
  void OnThemeChanged(CefRefPtr<CefView> view) override { RepaintChromeLater(window_id_); }

 private:
  const int window_id_;
  IMPLEMENT_REFCOUNTING(CaptionButtonDelegate);
};

}  // namespace

// ---------------------------------------------------------------------------
// Layout

void VeyraWindow::BuildChromeLayout() {
  prefs::Prefs& prefs = WindowPrefs(profile_);
  sidebar_width_ = window::ClampSidebarWidth(prefs.GetInt(kSidebarWidthPref));
  sidebar_collapsed_ = prefs.GetBool(kSidebarCollapsedPref);
  expand_on_hover_ = prefs.GetBool(kExpandOnHoverPref);

  content_ = CefPanel::CreatePanel(nullptr);
  CefBoxLayoutSettings vertical;
  vertical.horizontal = false;
  CefRefPtr<CefBoxLayout> content_layout = content_->SetToBoxLayout(vertical);

  title_strip_ = CefPanel::CreatePanel(new StripDelegate(window_id_));
  CefBoxLayoutSettings row;
  row.horizontal = true;
  row.cross_axis_alignment = CEF_AXIS_ALIGNMENT_STRETCH;
  CefRefPtr<CefBoxLayout> strip_layout = title_strip_->SetToBoxLayout(row);
  CefRefPtr<CefButtonDelegate> delegate = new CaptionButtonDelegate(window_id_);
  if (platform::SystemButtonsInset() > 0) {
    // macOS: room for the traffic lights next to a narrow sidebar
    // (UpdateStripLead sizes it; zero wide otherwise).
    strip_lead_ = CefLabelButton::CreateLabelButton(delegate, CefString());
    strip_lead_->SetEnabled(false);
    strip_lead_->SetFocusable(false);
    strip_lead_->SetInkDropEnabled(false);
    title_strip_->AddChildView(strip_lead_);
    strip_layout->SetFlexForView(strip_lead_, 0);
  }
  strip_title_ = CefLabelButton::CreateLabelButton(delegate, CefString());
  strip_title_->SetFontList(kTitleFont);
  strip_title_->SetHorizontalAlignment(CEF_HORIZONTAL_ALIGNMENT_LEFT);
  strip_title_->SetEnabled(false);  // Text only; never takes events.
  strip_title_->SetFocusable(false);
  strip_title_->SetInkDropEnabled(false);
  strip_title_->SetMinimumSize(CefSize(0, window::kStripHeight));
  title_strip_->AddChildView(strip_title_);
  strip_layout->SetFlexForView(strip_title_, 1);
  if (platform::DrawsOwnCaptionButtons()) {
    auto make = [&](const char* name) {
      // Image only (UpdateChromeColors draws the glyph in the theme color).
      CefRefPtr<CefLabelButton> b = CefLabelButton::CreateLabelButton(delegate, CefString());
      b->SetHorizontalAlignment(CEF_HORIZONTAL_ALIGNMENT_CENTER);
      b->SetFocusable(false);
      b->SetInkDropEnabled(false);
      b->SetAccessibleName(name);
      const CefSize size(window::kCaptionButtonWidth, window::kStripHeight);
      b->SetMinimumSize(size);
      b->SetMaximumSize(size);
      title_strip_->AddChildView(b);
      return b;
    };
    minimize_button_ = make("Minimize");
    maximize_button_ = make("Maximize");
    close_button_ = make("Close");
  }
  content_->AddChildView(title_strip_);
  BuildBookmarksBar();  // TB-004: between the strip and the page.
  // Notice bar (SES-006, REL-004/009): below the bookmarks bar, hidden until
  // a notice is shown. By window id, not a reference: the window owns the bar.
  notice_bar_ = new NoticeBar([window_id = window_id_](const std::string& id, int action) {
    for (VeyraWindow* w : LiveWindows()) {
      if (w->window_id_ == window_id) return w->OnNoticeClicked(id, action);
    }
  });
  content_->AddChildView(notice_bar_->panel());
  content_->AddChildView(tab_area_);
  content_layout->SetFlexForView(title_strip_, 0);
  if (bookmarks_bar_) content_layout->SetFlexForView(bookmarks_bar_->panel(), 0);
  content_layout->SetFlexForView(notice_bar_->panel(), 0);
  content_layout->SetFlexForView(tab_area_, 1);

  CefBoxLayoutSettings box;
  box.horizontal = true;
  CefRefPtr<CefBoxLayout> layout = window_->SetToBoxLayout(box);
  window_->AddChildView(ui_view_);
  window_->AddChildView(content_);
  layout->SetFlexForView(ui_view_, 0);
  layout->SetFlexForView(content_, 1);

  // Colors until the sidebar reports its own (frame.colors): the theme
  // setting, else the OS preference, and the finish.
  const std::string theme = profile_->prefs().GetString("appearance.theme");
  const bool dark = theme == "dark" || (theme != "light" && platform::SystemPrefersDark());
  const std::string finish = profile_->prefs().GetString("appearance.finish");
  chrome_bg_ = FinishBgFor(finish, dark, is_private_);
  // THM-014: a palette's own window color (the sidebar refines it at once).
  if (!is_private_) {
    if (auto bg = settings::PaletteBackground(profile_->prefs().GetString(settings::kPaletteKey), dark)) chrome_bg_ = *bg;
  }
  chrome_text_ = is_private_ ? (dark ? kPrivateDarkText : kPrivateLightText)
                             : (dark ? kDarkText : kLightText);
  UpdateChromeColors();
}

void VeyraWindow::InstallFrame() {
  if (!window_ || frame_) return;
  frame_ = platform::WindowFrame::Install(window_->GetWindowHandle(), this);
  if (frame_) frame_->SetDarkMode(IsDarkColor(chrome_bg_));
  LOG(INFO) << "window " << window_id_ << " DPI awareness: "
            << platform::DescribeDpiAwareness(window_->GetWindowHandle());
}

bool VeyraWindow::IsFrameless(CefRefPtr<CefWindow> window) {
  return platform::UseFramelessCefWindow();
}

bool VeyraWindow::WithStandardWindowButtons(CefRefPtr<CefWindow> window) {
  return true;  // macOS traffic lights (ignored elsewhere).
}

bool VeyraWindow::GetTitlebarHeight(CefRefPtr<CefWindow> window,
                                    float* titlebar_height) {
  if (!platform::UseFramelessCefWindow()) return false;
  // macOS: the traffic lights' centers at half of this, level with the
  // sidebar's Back / Forward / Reload.
  *titlebar_height = static_cast<float>(window::kMacTitlebarHeight);
  return true;
}

int VeyraWindow::SidebarLayoutWidth() const {
  // VT-006: an edge that slides the panel in (veyra_window_autohide.cc).
  if (AutoHideActive()) return AutoHideWidth();
  // WIN-007: focus mode leaves a thin edge that peeks the panel on hover.
  if (focus_mode_ && !sidebar_peek_) return window::kFocusEdgeWidth;
  if (sidebar_collapsed_ && !sidebar_peek_) return window::kRailWidth;
  return sidebar_width_;
}

int VeyraWindow::TabOverlayPx() const {
  // VT-006: the page keeps the whole window; the panel (and its edge) covers its left part. Unlike a rail menu's
  // peek, the page view never changes size here (only its place in the moved container), which macOS renders
  // whole too (innerWidth and the page's frame stay full width: tests/tabs/tabs3_cdp.mjs).
  if (AutoHideActive() && window_) return static_cast<int>(std::lround(AutoHideWidth() * DeviceScale()));
  if (!(sidebar_collapsed_ || focus_mode_) || !sidebar_peek_ || !peek_over_page_ || !window_ ||
      !ui_view_ || !ui_view_->IsVisible()) {
    return 0;
  }
  // Exactly how far the tab area moved right (same rounding as ClientRectPx).
  const float s = DeviceScale();
  const int base = focus_mode_ ? window::kFocusEdgeWidth : window::kRailWidth;
  return static_cast<int>(std::lround(sidebar_width_ * s) - std::lround(base * s));
}

CefSize VeyraWindow::TabWindowSize() const {
  if (!tab_container_) return CefSize();
  CefSize size = tab_container_->size();
  size.width += TabOverlayPx();
  return size;
}

void VeyraWindow::ApplySidebarLayout() {
  if (!window_ || !ui_view_) return;
  // The sidebar's preferred width changed: let the box layout ask again.
  ui_view_->InvalidateLayout();
  UpdateStripLead();
  window_->Layout();
  OnTabAreaLayoutChanged();
  PushLayout();
}

void VeyraWindow::UpdateStripLead() {
  if (!strip_lead_ || !window_ || !ui_view_) return;
  const bool fullscreen = fullscreen_ || window_->IsFullscreen();
  const int sidebar = ui_view_->IsVisible() ? SidebarLayoutWidth() : 0;
  const int lead = window::StripLeadForButtons(platform::SystemButtonsInset(), sidebar, fullscreen);
  if (lead == strip_lead_dip_) return;
  strip_lead_dip_ = lead;
  const CefSize size(lead, window::kStripHeight);
  strip_lead_->SetMinimumSize(size);
  strip_lead_->SetMaximumSize(size);
  strip_lead_->SetVisible(lead > 0);
  title_strip_->InvalidateLayout();
  title_strip_->Layout();
}

void VeyraWindow::ApplyStripVisibility() {
  if (!title_strip_ || !window_) return;
  ApplyBookmarksBarVisibility();  // Hidden in full screen too.
  UpdateStripLead();
  const bool visible = !fullscreen_ && !window_->IsFullscreen();
  if (title_strip_->IsVisible() == visible) return;
  title_strip_->SetVisible(visible);
  content_->Layout();
  OnTabAreaLayoutChanged();
}

void VeyraWindow::SetStripTitle(const std::string& title) {
  if (strip_title_) strip_title_->SetText(title);
}

// ---------------------------------------------------------------------------
// Colors (OSW-001)

void VeyraWindow::RepaintChrome() {
  // A theme change resets fonts and colors of every view.
  if (strip_title_) strip_title_->SetFontList(kTitleFont);
  UpdateChromeColors();
}

void VeyraWindow::UpdateChromeColors() {
  if (!title_strip_) return;
  title_strip_->SetBackgroundColor(chrome_bg_);
  if (bookmarks_bar_) bookmarks_bar_->SetColors(chrome_bg_, chrome_text_);
  if (notice_bar_) notice_bar_->SetColors(chrome_bg_, chrome_text_);
  // Inactive windows dim their caption like Windows does.
  const bool active = !window_ || WindowIsActive();
  const uint32_t glyph = active ? chrome_text_ : window::WithAlpha(chrome_text_, 0x73);
  strip_title_->SetTextColor(CEF_BUTTON_STATE_DISABLED,
                             window::WithAlpha(chrome_text_, active ? 0xB3 : 0x73));
  strip_title_->SetBackgroundColor(window::WithAlpha(chrome_bg_, 0));
  if (frame_) frame_->SetDarkMode(IsDarkColor(chrome_bg_));
  if (!close_button_) return;
  const bool maximized = window_ && window_->IsMaximized();
  const struct {
    CefRefPtr<CefLabelButton> button;
    FrameHit hit;
    window::CaptionGlyph glyph;
  } buttons[] = {
      {minimize_button_, FrameHit::kMinimize, window::CaptionGlyph::kMinimize},
      {maximize_button_, FrameHit::kMaximize,
       maximized ? window::CaptionGlyph::kRestore : window::CaptionGlyph::kMaximize},
      {close_button_, FrameHit::kClose, window::CaptionGlyph::kClose}};
  for (const auto& [button, hit, kind] : buttons) {
    const bool hovered = hovered_button_ == hit;
    const bool pressed = pressed_button_ == hit;
    uint32_t bg = window::WithAlpha(chrome_bg_, 0);
    uint32_t fg = glyph;
    if (hit == FrameHit::kClose && (hovered || pressed)) {
      bg = pressed ? window::WithAlpha(kCloseRed, 0xE6) : kCloseRed;
      fg = pressed ? window::WithAlpha(kWhite, 0xCC) : kWhite;
    } else if (pressed) {
      bg = window::WithAlpha(chrome_text_, 0x0F);
    } else if (hovered) {
      bg = window::WithAlpha(chrome_text_, 0x17);
    }
    button->SetBackgroundColor(bg);
    button->SetImage(CEF_BUTTON_STATE_NORMAL, GlyphImage(kind, fg));
  }
  maximize_button_->SetAccessibleName(maximized ? "Restore" : "Maximize");
  restore_glyph_shown_ = maximized;
}

// ---------------------------------------------------------------------------
// platform::WindowFrameDelegate

float VeyraWindow::DeviceScale() const {
  CefRefPtr<CefDisplay> display = window_ ? window_->GetDisplay() : nullptr;
  const float scale = display ? display->GetDeviceScaleFactor() : 1.0f;
  return scale > 0.0f ? scale : 1.0f;
}

CefRect VeyraWindow::ClientRectPx(CefRefPtr<CefView> view) const {
  if (!window_ || !view) return CefRect();
  // Relative to the window's own client area and scaled by its own display:
  // Chromium's screen-wide DIP space can place displays with other scale
  // factors so that a DIP rectangle is converted with the wrong monitor
  // (seen with --force-device-scale-factor and two monitors, PLT-007).
  const CefRect client = window_->GetClientAreaBoundsInScreen();
  const CefRect r = view->GetBoundsInScreen();
  const float s = DeviceScale();
  const int x = static_cast<int>(std::lround((r.x - client.x) * s));
  const int y = static_cast<int>(std::lround((r.y - client.y) * s));
  const int right = static_cast<int>(std::lround((r.x + r.width - client.x) * s));
  const int bottom = static_cast<int>(std::lround((r.y + r.height - client.y) * s));
  return CefRect(x, y, right - x, bottom - y);
}

window::FrameGeometry VeyraWindow::FrameGeometryDip() {
  window::FrameGeometry g;
  if (!window_) return g;
  // Client-relative DIP (the client area at 0,0).
  const CefRect client = window_->GetClientAreaBoundsInScreen();
  g.client = {0, 0, client.width, client.height};
  auto bounds = [&client](const CefRefPtr<CefView>& v) {
    if (!v || !v->IsDrawn()) return window::Rect{};
    const CefRect r = v->GetBoundsInScreen();
    return window::Rect{r.x - client.x, r.y - client.y, r.width, r.height};
  };
  g.strip = bounds(title_strip_);
  g.minimize = bounds(minimize_button_);
  g.maximize = bounds(maximize_button_);
  g.close = bounds(close_button_);
  g.sidebar = bounds(ui_view_);
  g.sidebar_regions = ui_drag_regions_;
  return g;
}

FrameHit VeyraWindow::FrameHitTest(const CefPoint& client_px) {
  const float s = DeviceScale();
  const int x = static_cast<int>(std::floor(client_px.x / s));
  const int y = static_cast<int>(std::floor(client_px.y / s));
  const FrameHit hit = window::HitTestFrame(FrameGeometryDip(), x, y);
  // kNowhere can only be a rounding edge case inside the client area.
  return hit == FrameHit::kNowhere ? FrameHit::kClient : hit;
}

bool VeyraWindow::IsSidebarPress(CefWindowHandle target, const CefPoint& client_px) {
  // The page's native windows (and the container) are never the sidebar,
  // even where they sit next to or under it.
  if (tab_container_ && (target == tab_container_->handle() || tab_container_->Contains(target))) {
    return false;
  }
  const float s = DeviceScale();
  const window::FrameGeometry g = FrameGeometryDip();
  return g.sidebar.Contains(static_cast<int>(std::floor(client_px.x / s)),
                            static_cast<int>(std::floor(client_px.y / s)));
}

void VeyraWindow::OnOutsidePress() {
  // From inside the message hook: the bridge event goes out from a task.
  if (!sidebar_popup_open_) return;
  CefPostTask(TID_UI, base::BindOnce(
                          [](CefRefPtr<VeyraWindow> self) { self->DismissSidebarPopups("press"); },
                          CefRefPtr<VeyraWindow>(this)));
}

void VeyraWindow::SetSidebarPopupOpen(bool open) {
  sidebar_popup_open_ = open && !closing_;
  if (frame_) frame_->WatchOutsidePresses(sidebar_popup_open_);
  // VT-002 (popup_peek_): menus opened from the icon rail get the panel's
  // full width over the page, and the rail comes back when they close.
  const int seq = ++popup_seq_;
  if (sidebar_popup_open_) {
    if ((sidebar_collapsed_ || focus_mode_) && !sidebar_peek_) {
#if defined(OS_MAC)
      // macOS: a page view reaching left of the tab container renders only its visible part's width (the
      // renderer got the narrower area's width while its view kept the rail's), so the page moves beside the
      // panel there too (layout_e2e_mac.sh).
      SetSidebarPeek(true, /*over_page=*/false);
#else
      SetSidebarPeek(true, /*over_page=*/true);
#endif
      popup_peek_ = sidebar_peek_;
    }
  } else if (popup_peek_) {
    CefPostDelayedTask(TID_UI,
                       base::BindOnce(
                           [](int id, int seq) {
                             VeyraWindow* w = VeyraWindow::FromId(id);
                             if (!w || w->closing_ || w->popup_seq_ != seq ||
                                 w->sidebar_popup_open_ || !w->popup_peek_) {
                               return;
                             }
                             w->popup_peek_ = false;
                             w->SetSidebarPeek(false);
                           },
                           window_id_, seq),
                       window::kPopupPeekLingerMs);
  }
}

void VeyraWindow::DismissSidebarPopups(const char* reason) {
  if (!sidebar_popup_open_) return;
  // Once per opening: the sidebar reports again when it opens the next one.
  SetSidebarPopupOpen(false);
  ++sidebar_dismissals_;
  last_dismiss_reason_ = reason;
  CefRefPtr<CefDictionaryValue> data = CefDictionaryValue::Create();
  data->SetString("reason", reason);
  PushEvent("sidebar.dismiss", data);
}

void VeyraWindow::OnCaptionButtonsChanged(FrameHit hovered, FrameHit pressed) {
  hovered_button_ = hovered;
  pressed_button_ = pressed;
  UpdateChromeColors();
}

void VeyraWindow::OnCaptionButtonClicked(FrameHit button) {
  if (!window_) return;
  hovered_button_ = pressed_button_ = FrameHit::kClient;
  UpdateChromeColors();
  switch (button) {
    case FrameHit::kMinimize:
      RunCommand("window.minimize");
      break;
    case FrameHit::kMaximize:
      RunCommand("window.maximize");
      break;
    case FrameHit::kClose:
      RunCommand("window.close");
      break;
    default:
      break;
  }
}

void VeyraWindow::OnDraggableRegionsChanged(
    CefRefPtr<CefBrowser> browser,
    CefRefPtr<CefFrame> frame,
    const std::vector<CefDraggableRegion>& regions) {
  // Only the sidebar's own document may define drag areas; a web page in a
  // tab never moves the window.
  if (!IsUiBrowser(browser) || (frame && !frame->IsMain())) return;
  ui_drag_regions_.clear();
  for (const CefDraggableRegion& r : regions) {
    ui_drag_regions_.push_back(
        {{r.bounds.x, r.bounds.y, r.bounds.width, r.bounds.height}, r.draggable != 0});
  }
  VLOG(1) << "window " << window_id_ << ": " << ui_drag_regions_.size()
          << " sidebar drag regions";
}

// ---------------------------------------------------------------------------
// Tab panel (VT-002)

void VeyraWindow::SetSidebarWidth(int width, bool persist) {
  sidebar_width_ = window::ClampSidebarWidth(width);
  if (persist && !is_private_) {
    WindowPrefs(profile_).Set(kSidebarWidthPref, int64_t{sidebar_width_});
  }
  ApplySidebarLayout();
}

void VeyraWindow::SetSidebarCollapsed(bool collapsed) {
  // Showing the panel again after Ctrl+Shift+E hid it.
  if (sidebar_hidden_ && !fullscreen_) {
    sidebar_hidden_ = false;
    SetSidebarVisible(true);
  }
  sidebar_collapsed_ = collapsed;
  sidebar_peek_ = false;
  popup_peek_ = false;
  if (!is_private_) WindowPrefs(profile_).Set(kSidebarCollapsedPref, collapsed);
  ApplySidebarLayout();
}

void VeyraWindow::SetSidebarPeek(bool peek, bool over_page) {
  if (!sidebar_collapsed_ && !focus_mode_) peek = false;
  if (peek) {
    popup_peek_ = false;  // Asked for (hover, address field): stays open.
  } else if (sidebar_peek_ && sidebar_popup_open_) {
    // The pointer or the focus left while a menu is open: the panel stays
    // until the menu closes (SetSidebarPopupOpen).
    popup_peek_ = true;
    return;
  }
  if (sidebar_peek_ == peek) return;
  sidebar_peek_ = peek;
  // How this peek lays out the page is decided when it opens.
  if (peek) peek_over_page_ = over_page;
  ApplySidebarLayout();
}

void VeyraWindow::SetExpandOnHover(bool enabled) {
  expand_on_hover_ = enabled;
  if (!is_private_) WindowPrefs(profile_).Set(kExpandOnHoverPref, enabled);
  PushLayout();
}

void VeyraWindow::PushLayout() {
  CefRefPtr<CefDictionaryValue> data = CefDictionaryValue::Create();
  // VT-006: the auto-hiding panel always comes in whole (never the icon rail).
  const bool auto_hide = AutoHideActive();
  data->SetBool("collapsed", sidebar_collapsed_ && !auto_hide);
  data->SetBool("peek", sidebar_peek_);
  if (auto_hide) data->SetBool("autoHide", true);
  if (auto_hide) data->SetBool("autoHideShown", autohide_shown_);
  data->SetBool("expandOnHover", expand_on_hover_);
  data->SetBool("zen", focus_mode_);  // WIN-007 (veyra_window_tabsplus.cc).
  data->SetInt("width", sidebar_width_);
  // The traffic lights' room (macOS; none in full screen, where they hide).
  data->SetInt("inset", window::SidebarButtonsInset(platform::SystemButtonsInset(),
                                                    window_ && window_->IsFullscreen()));
  PushEvent("layout", data);
}

bool VeyraWindow::HandleFrameCommand(const std::string& cmd,
                                     CefRefPtr<CefDictionaryValue> args,
                                     CefRefPtr<Callback> callback) {
  auto bool_arg = [&](const char* key, bool* out) {
    if (args->GetType(key) != VTYPE_BOOL) return false;
    *out = args->GetBool(key);
    return true;
  };
  if (HandleAutoHideCommand(cmd, args, callback)) return true;
  if (cmd == "sidebar.setWidth") {
    // Integers only (JSON numbers without a fraction arrive as INT).
    if (args->GetType("width") != VTYPE_INT ||
        !window::IsValidSidebarWidth(args->GetInt("width"))) {
      callback->Failure(400, "width must be an integer 200..480");
      return true;
    }
    bool commit = false;
    if (args->HasKey("commit") && !bool_arg("commit", &commit)) {
      callback->Failure(400, "commit must be a boolean");
      return true;
    }
    SetSidebarWidth(args->GetInt("width"), commit);
  } else if (cmd == "sidebar.setCollapsed") {
    bool collapsed = false;
    if (!bool_arg("collapsed", &collapsed)) {
      callback->Failure(400, "collapsed must be a boolean");
      return true;
    }
    SetSidebarCollapsed(collapsed);
  } else if (cmd == "sidebar.peek") {
    bool open = false, focus = false;
    if (!bool_arg("open", &open) || (args->HasKey("focus") && !bool_arg("focus", &focus))) {
      callback->Failure(400, "open (and focus) must be booleans");
      return true;
    }
    if (open && !sidebar_collapsed_ && !focus_mode_) {
      callback->Failure(409, "the tab panel is not collapsed");
      return true;
    }
    SetSidebarPeek(open);
    if (open && focus) FocusAddressField();
  } else if (cmd == "sidebar.popup") {
    bool open = false;
    if (!bool_arg("open", &open)) {
      callback->Failure(400, "open must be a boolean");
      return true;
    }
    SetSidebarPopupOpen(open);
  } else if (cmd == "frame.colors") {
    const std::string bg = args->GetType("background") == VTYPE_STRING
                               ? args->GetString("background").ToString()
                               : std::string();
    const std::string text = args->GetType("text") == VTYPE_STRING
                                 ? args->GetString("text").ToString()
                                 : std::string();
    const auto bg_color = window::ParseHexColor(bg);
    const auto text_color = window::ParseHexColor(text);
    if (!bg_color || !text_color) {
      callback->Failure(400, "background and text must be #rrggbb");
      return true;
    }
    chrome_bg_ = *bg_color;
    chrome_text_ = *text_color;
    chrome_colors_reported_ = true;
    UpdateChromeColors();
#if VEYRA_TEST_HOOKS
  } else if (cmd == "sidebar.layoutTest") {
    // Test builds (tests/window/layout_e2e*): where the panel, the strip, the
    // tab area and the active page's own window are, in client pixels. An
    // optional "width" (DIP, 600..4000) first resizes a normal window.
    if (args->GetType("width") == VTYPE_INT && window_ && !window_->IsMaximized() && !window_->IsFullscreen()) {
      const int w = args->GetInt("width");
      if (w >= 600 && w <= 4000) {
        CefRect b = window_->GetBounds();
        b.width = w;
        window_->SetBounds(b);
      }
    }
    auto rect =[](const CefRect& r) {
      return "[" + std::to_string(r.x) + "," + std::to_string(r.y) + "," + std::to_string(r.width) + "," +
             std::to_string(r.height) + "]";
    };
    CefRect page;
    if (Tab* active = ActiveTab(); active && active->browser && tab_container_) {
      const CefWindowHandle h = active->browser->GetHost()->GetWindowHandle();
      const CefRect area = ClientRectPx(tab_area_);
      const CefSize size = platform::TabWindowSize(h);
      page = CefRect(area.x + platform::TabWindowX(h), area.y, size.width, size.height);
    }
    const CefRect client = window_ ? window_->GetClientAreaBoundsInScreen() : CefRect();
    const CefRect outer = window_ ? window_->GetBounds() : CefRect();
    const std::string json =
        "{\"scale\":" + std::to_string(DeviceScale()) + ",\"collapsed\":" + (sidebar_collapsed_ ? "true" : "false") +
        ",\"peek\":" + (sidebar_peek_ ? "true" : "false") + ",\"overPage\":" + (TabOverlayPx() ? "true" : "false") +
        ",\"sidebar\":" + rect(ClientRectPx(ui_view_)) + ",\"strip\":" + rect(ClientRectPx(title_strip_)) +
        ",\"area\":" + rect(ClientRectPx(tab_area_)) + ",\"page\":" + rect(page) + ",\"clientDip\":[" +
        std::to_string(client.width) + "," + std::to_string(client.height) + "],\"windowDip\":[" +
        std::to_string(outer.width) + "," + std::to_string(outer.height) + "]}";
    callback->Success(json);
    return true;
  } else if (cmd == "window.stateTest") {
    // Test builds (tests/session/session_cdp.mjs, tests/window/fullscreen_cdp.mjs):
    // this window's tabs and groups (what the sidebar gets), its full screen
    // and panel state. {setFullscreen?: bool} first puts the window itself in
    // or out of the OS full screen the way the macOS green button does
    // (Veyra's own F11 mode stays off).
    if (args->GetType("setFullscreen") == VTYPE_BOOL && window_) {
      window_->SetFullscreen(args->GetBool("setFullscreen"));
    }
    CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
    out->SetInt("windowId", window_id_);
    out->SetDictionary("state", StateData());
    out->SetBool("fullscreen", window_ && window_->IsFullscreen());
    out->SetBool("veyraFullscreen", fullscreen_);
    out->SetBool("pageFullscreen", page_fullscreen_tab_ != 0);
    out->SetBool("pageSetWindow", page_fullscreen_set_window_);
    out->SetBool("sidebarHidden", sidebar_hidden_);
    out->SetBool("maximized", window_ && window_->IsMaximized());
    CefRefPtr<CefListValue> bounds = CefListValue::Create();
    const CefRect b = window_ ? window_->GetBounds() : CefRect();
    bounds->SetInt(0, b.x);
    bounds->SetInt(1, b.y);
    bounds->SetInt(2, b.width);
    bounds->SetInt(3, b.height);
    out->SetList("bounds", bounds);
    CefRefPtr<CefValue> v = CefValue::Create();
    v->SetDictionary(out);
    callback->Success(CefWriteJSON(v, JSON_WRITER_DEFAULT));
    return true;
#if defined(OS_MAC)
  } else if (cmd == "window.macInputTest") {
    // Test builds, macOS (tests/tabs/rename_e2e_mac.sh): real NSEvents posted
    // to this window's own queue (never global input) at sidebar CSS pixels:
    // {activate?: bool, doubleClick?: [x, y], click?: [x, y], keys?: string}.
    // Replies where the keys go now.
    const CefWindowHandle handle = window_ ? window_->GetWindowHandle() : CefWindowHandle();
    auto point = [&](const char* key, CefPoint* out) {
      CefRefPtr<CefListValue> l = args->GetType(key) == VTYPE_LIST ? args->GetList(key) : nullptr;
      if (!l || l->GetSize() != 2) return false;
      // Sidebar CSS pixels, or with {inPage: true} the active page's (its tab area).
      const bool in_page = args->GetType("inPage") == VTYPE_BOOL && args->GetBool("inPage");
      const CefRect sidebar = in_page ? ClientRectPx(tab_area_) : ClientRectPx(ui_view_);
      const double s = DeviceScale();
      const auto num = [&](size_t i) { return l->GetType(i) == VTYPE_INT ? l->GetInt(i) : l->GetDouble(i); };
      *out = CefPoint(sidebar.x + static_cast<int>(num(0) * s), sidebar.y + static_cast<int>(num(1) * s));
      return true;
    };
    bool key_window = false;
    if (args->GetType("activate") == VTYPE_BOOL && args->GetBool("activate")) {
      key_window = platform::ActivateOwnWindowForTest(handle);
    }
    CefPoint p;
    if (point("move", &p)) platform::PostMouseMoveToOwnWindow(handle, p);
    if (point("doubleClick", &p)) platform::PostDoubleClickToOwnWindow(handle, p);
    if (point("click", &p)) platform::PostClickToOwnWindow(handle, p);
    if (args->GetType("keys") == VTYPE_STRING) {
      platform::PostKeysToOwnWindow(handle, args->GetString("keys").ToString(), 0);
    }
    CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
    out->SetBool("keyWindow", key_window);
    out->SetString("focus", platform::DescribeKeyFocusForTest(handle));
    CefRefPtr<CefValue> v = CefValue::Create();
    v->SetDictionary(out);
    callback->Success(CefWriteJSON(v, JSON_WRITER_DEFAULT));
    return true;
  } else if (cmd == "window.macTabWindowsTest") {
    // Test builds, macOS (tests/window/mac_chrome_tabs_e2e_mac.sh): the
    // Chrome-style tabs' own windows (tab_host.h TabsAreOwnWindows) and the
    // active tab's browser style.
    const CefWindowHandle handle = window_ ? window_->GetWindowHandle() : CefWindowHandle();
    CefRefPtr<CefValue> info = CefParseJSON(
        platform::DescribeTabWindowsForTest(handle, tab_container_ ? tab_container_->handle() : CefWindowHandle()),
        JSON_PARSER_RFC);
    CefRefPtr<CefDictionaryValue> out =
        info && info->GetType() == VTYPE_DICTIONARY ? info->GetDictionary() : CefDictionaryValue::Create();
    Tab* tab = ActiveTab();
    if (tab && tab->browser) {
      const cef_runtime_style_t style = tab->browser->GetHost()->GetRuntimeStyle();
      out->SetString("activeStyle", style == CEF_RUNTIME_STYLE_CHROME ? "chrome" : "alloy");
      out->SetBool("activeVisible", platform::IsTabWindowVisible(tab->browser->GetHost()->GetWindowHandle()));
      char view[32];
      std::snprintf(view, sizeof(view), "%p", tab->browser->GetHost()->GetWindowHandle());
      out->SetString("activeView", view);
      out->SetBool("activeOnTop", platform::IsTabWindowOnTop(tab->browser->GetHost()->GetWindowHandle()));
    }
    out->SetBool("windowActive", WindowIsActive());
    out->SetBool("ownWindows", platform::TabsAreOwnWindows() && !alloy_tabs_);
    CefRefPtr<CefValue> v = CefValue::Create();
    v->SetDictionary(out);
    callback->Success(CefWriteJSON(v, JSON_WRITER_DEFAULT));
    return true;
#endif
  } else if (cmd == "window.focusTest") {
    // Test builds (tests/clipguard): {target: "ui" | "page"} replays CEF's
    // OnGotFocus for the sidebar or the active tab's page, as a click there
    // would in an active window (a test window behind the owner's apps gets
    // no focus events for the sidebar). Replies {focused: browser id}.
    const std::string target = args->GetType("target") == VTYPE_STRING ? args->GetString("target").ToString() : "";
    Tab* active = ActiveTab();
    CefRefPtr<CefBrowser> b = target == "ui"                      ? ui_browser_
                              : target == "page" && active != nullptr ? active->browser
                                                                    : nullptr;
    if (!b) {
      callback->Failure(400, "target must be \"ui\" or \"page\" (with a live tab)");
      return true;
    }
    OnGotFocus(b);
    callback->Success("{\"focused\":" + std::to_string(b->GetIdentifier()) + "}");
    return true;
  } else if (cmd == "window.noticeTest") {
    // Test builds: the notice bar's notice ({id, text, actions, style,
    // tabId}, id "" when none; style "calm" | "warning" | "danger"; tabId
    // 0 for a window notice) and, with {click: n}, runs action n as a click
    // would (-1: the close button).
    CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
    const bool shown = notice_bar_ && notice_bar_->visible();
    const std::string id = shown ? notice_bar_->id() : std::string();
    out->SetString("id", id);
    out->SetString("text", shown ? notice_bar_->text() : std::string());
    const NoticeStyle style = shown ? notice_bar_->style() : NoticeStyle::kCalm;
    out->SetString("style", style == NoticeStyle::kDanger    ? "danger"
                            : style == NoticeStyle::kWarning ? "warning"
                                                             : "calm");
    int notice_tab = 0;
    for (const WindowNotice& n : notices_) {
      if (shown && n.id == id) notice_tab = n.tab_id;
    }
    out->SetInt("tabId", notice_tab);
    CefRefPtr<CefListValue> actions = CefListValue::Create();
    if (shown) {
      for (const std::string& a : notice_bar_->actions()) actions->SetString(actions->GetSize(), a);
    }
    out->SetList("actions", actions);
    CefRefPtr<CefValue> v = CefValue::Create();
    v->SetDictionary(out);
    callback->Success(CefWriteJSON(v, JSON_WRITER_DEFAULT));
    if (shown && args->GetType("click") == VTYPE_INT) OnNoticeClicked(id, args->GetInt("click"));
    return true;
#endif
  } else {
    return false;
  }
  callback->Success("{\"ok\":true}");
  return true;
}

// ---------------------------------------------------------------------------
// Placement (WIN-004)

void VeyraWindow::EnsureInitialPlacement() {
  if (placement_chosen_) return;
  placement_chosen_ = true;
  const std::vector<window::Rect> areas = WorkAreas();
  window::Placement p;
  if (initial_placement_.valid()) {
    // Session restore / reopened window: where it was.
    p = initial_placement_;
  } else {
    // A new window cascades from the most recently active window...
    VeyraWindow* anchor = nullptr;
    for (VeyraWindow* w : LiveWindows()) {
      if (w == this || !w->window_ || w->closing_ || !w->placement_chosen_) continue;
      if (!anchor || w->last_active_seq_ > anchor->last_active_seq_) anchor = w;
    }
    if (anchor) {
      window::Rect area = areas.front();
      if (CefRefPtr<CefDisplay> d =
              CefDisplay::GetDisplayMatchingBounds(ToCefRect(anchor->normal_bounds_), false)) {
        area = ToRect(d->GetWorkArea());
      }
      p.bounds = window::CascadeBounds(anchor->normal_bounds_, area);
      p.state = anchor->placement_state_ == window::ShowState::kMaximized
                    ? window::ShowState::kMaximized
                    : window::ShowState::kNormal;
    } else if (auto last = window::ParsePlacement(
                   WindowPrefs(profile_).GetString(kLastPlacementPref))) {
      // ...else opens where the profile's last window was.
      p = *last;
    } else {
      p.bounds = window::DefaultBounds(areas.front());
    }
    // A new window never starts in full screen.
    if (p.state == window::ShowState::kFullscreen) p.state = window::ShowState::kMaximized;
  }
  p.bounds = window::FitOnScreen(p.bounds, areas);
  normal_bounds_ = p.bounds;
  placement_state_ = p.state;
  initial_show_state_ = p.state;
}

CefRect VeyraWindow::GetInitialBounds(CefRefPtr<CefWindow> window) {
  EnsureInitialPlacement();
  return ToCefRect(normal_bounds_);
}

cef_show_state_t VeyraWindow::GetInitialShowState(CefRefPtr<CefWindow> window) {
  EnsureInitialPlacement();
  // Full screen is entered after the window shows (ToggleFullscreen keeps
  // the sidebar and strip in sync), from a maximized start.
  return initial_show_state_ == window::ShowState::kNormal ? CEF_SHOW_STATE_NORMAL
                                                           : CEF_SHOW_STATE_MAXIMIZED;
}

void VeyraWindow::OnWindowBoundsChanged(CefRefPtr<CefWindow> window,
                                        const CefRect& new_bounds) {
  if (!window_ || closing_) return;
  DismissSidebarPopups("bounds");  // Moved, resized, snapped, maximized.
  // Maximize / restore glyph.
  if (restore_glyph_shown_ != window_->IsMaximized()) UpdateChromeColors();
  if (window_->IsMinimized()) return;  // Restores to what it was.
  // A page's full screen is no window state to keep (a new start never
  // comes back in it); F11's is.
  if (page_fullscreen_tab_ && !fullscreen_) return;
  placement_state_ = window_->IsFullscreen()  ? window::ShowState::kFullscreen
                     : window_->IsMaximized() ? window::ShowState::kMaximized
                                              : window::ShowState::kNormal;
  if (placement_state_ == window::ShowState::kNormal && new_bounds.width > 0 &&
      new_bounds.height > 0) {
    normal_bounds_ = ToRect(new_bounds);
  }
  ReportPlacement();
}

window::Placement VeyraWindow::CurrentPlacement() const {
  return window::Placement{normal_bounds_, placement_state_};
}

void VeyraWindow::ReportPlacement() {
  if (is_private_ || closing_ || !placement_chosen_) return;
  const window::Placement p = CurrentPlacement();
  if (!p.valid()) return;
  // SES-001: the window's own look comes back too. Full screen that is not
  // Veyra's (F11 / Ctrl+Cmd+F) is the system's (macOS green button).
  const bool system_fullscreen = p.state == window::ShowState::kFullscreen && !fullscreen_;
  const WindowPlacement info{p.bounds.x, p.bounds.y, p.bounds.width, p.bounds.height,
                             static_cast<int>(p.state), sidebar_hidden_, system_fullscreen};
  if (info == reported_placement_) return;
  reported_placement_ = info;
  NotifyFeatures([&](Feature& f) { f.OnWindowPlacementChanged(window_id_, info); });
}

void VeyraWindow::SaveLastPlacement() {
  if (is_private_ || !placement_chosen_) return;
  const window::Placement p = CurrentPlacement();
  if (p.valid()) WindowPrefs(profile_).Set(kLastPlacementPref, window::SerializePlacement(p));
}

}  // namespace veyra
