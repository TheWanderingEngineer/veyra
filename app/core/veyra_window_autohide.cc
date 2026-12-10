// VT-006: the auto-hiding tab panel ("Hide the sidebar automatically", Settings > Appearance > Sidebar).
//
// With the profile's appearance.autoHideSidebar on, every window's panel shrinks to a 1 DIP edge and the page gets
// the window's width. The pointer is polled here (platform::CursorScreenPointPx), not taken from mouse events: over
// the page it is in the tab's own native window (Windows: a child HWND of another process; macOS: the page's view),
// which the sidebar never hears about. Resting at the window's left edge for the reveal delay (instant / quick /
// normal / relaxed) slides the panel in; leaving it for the hide delay slides it out, unless something keeps it:
//
//   - a sidebar menu or popover (sidebar_popup_open_), a tab's name field (sidebar_field_open_);
//   - sidebar.autoHideHold {on}: the sidebar has the keyboard focus (the address field, a dialog; the sidebar sends
//     it on focusin / focusout, components/PanelChrome.svelte), and any page taking the focus clears it;
//   - the primary button held down (dragging a tab, the panel's resize grip, a text selection);
//   - the window not being the active one (the palette or another app in front): nothing changes then.
//
// The slide is native: the panel's width goes 1 -> width over kShowMs (ease-out), the tab container follows it, and
// on Windows the page keeps its place and size the way the icon rail's peek does (TabOverlayPx: the container moves
// right and the page window moves left inside it by as much), so the page does not reflow. macOS cannot do that (a
// page view reaching left of its container renders only its visible part, see SetSidebarPopupOpen), so there the
// page moves beside the panel. The sidebar page itself pins its content to the full width at the panel's right edge
// while it slides (<html data-autohide>, styles/autohide.css), so the content moves in instead of reflowing.
// Reduced motion: no slide.
//
// Focus mode (WIN-007), Veyra's own full screen and a hidden sidebar (Ctrl/Cmd+Shift+E) take precedence; the OS
// window full screen keeps auto-hide working (the edge is the screen's).

#include <algorithm>
#include <chrono>
#include <cmath>
#include <string>

#include "app/core/profile_hub.h"
#include "app/core/veyra_window.h"
#include "app/core/window_layout.h"
#include "app/features/settings/core/settings_schema.h"
#include "app/platform/popup_window.h"
#include "app/platform/tab_host.h"
#include "app/services/prefs/prefs.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_parser.h"
#include "include/cef_task.h"
#include "include/views/cef_display.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"
#include "veyra_build_config.h"

namespace veyra {
namespace {

constexpr int kShowMs = 200;  // Slide in (ease-out).
constexpr int kHideMs = 160;  // Slide out (ease-in).
constexpr int kFrameMs = 16;  // While sliding.
constexpr int kPollMs = 33;   // Watching the edge or the panel (active window).
constexpr int kIdleMs = 250;  // Inactive window.
constexpr int kEdgeDip = 1;   // The panel's width while out.

int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

int RevealMs(const std::string& id) {
  if (id == "instant") return 0;
  if (id == "normal") return 300;
  if (id == "relaxed") return 600;
  return 120;  // "quick"
}

}  // namespace

bool VeyraWindow::AutoHideActive() const {
  return auto_hide_ && !focus_mode_ && !fullscreen_ && !sidebar_hidden_ && ui_view_ && ui_view_->IsVisible();
}

int VeyraWindow::AutoHideWidth() const {
  const double t = std::clamp(autohide_progress_, 0.0, 1.0);
  // Ease-out when sliding in, ease-in when sliding out (both cubic).
  const double eased = autohide_shown_ ? 1 - std::pow(1 - t, 3) : t * t * t;
  return std::max(kEdgeDip, static_cast<int>(std::lround(kEdgeDip + (sidebar_width_ - kEdgeDip) * eased)));
}

void VeyraWindow::ApplyAutoHidePrefs() {
  if (!window_ || closing_) return;
  const prefs::Prefs& p = profile_->prefs();
  const bool on = p.GetBool(settings::kAutoHideSidebarKey);
  autohide_reveal_ms_ = RevealMs(p.GetString(settings::kAutoHideRevealKey));
  autohide_edge_ = static_cast<int>(
      std::clamp<int64_t>(p.GetInt(settings::kAutoHideEdgeKey), settings::kMinAutoHideEdge, settings::kMaxAutoHideEdge));
  autohide_linger_ms_ = std::clamp(std::atoi(p.GetString(settings::kAutoHideLingerKey).c_str()), 150, 1000);
  if (on == auto_hide_) return;
  auto_hide_ = on;
  LOG(INFO) << "AUTOHIDE " << (on ? "on" : "off") << " window=" << window_id_;
  autohide_shown_ = false;
  autohide_progress_ = 0;
  autohide_anim_start_ = 0;
  platform::SetPreciseTimers(false);
  autohide_edge_since_ = 0;
  autohide_hold_ = false;
  sidebar_peek_ = false;
  popup_peek_ = false;
  ApplySidebarLayout();
  if (on) ScheduleAutoHideTick(kPollMs);
}

void VeyraWindow::AutoHideShow(bool show, int hold_ms) {
  if (!AutoHideActive()) return;
  const int64_t now = NowMs();
  if (show) {
    autohide_last_inside_ = now;
    autohide_hold_until_ = std::max(autohide_hold_until_, now + hold_ms);
  }
  if (show == autohide_shown_) return;
  LOG(INFO) << "AUTOHIDE " << (show ? "show" : "hide") << " window=" << window_id_;
  // Keep the panel's width where it is: the new curve starts from the current progress.
  const int width = AutoHideWidth();
  autohide_shown_ = show;
  // Solve for the progress that gives the same width on the new curve.
  const double f = sidebar_width_ > kEdgeDip ? std::clamp(double(width - kEdgeDip) / (sidebar_width_ - kEdgeDip), 0.0, 1.0)
                                             : (show ? 0.0 : 1.0);
  autohide_progress_ = show ? 1 - std::cbrt(1 - f) : std::cbrt(f);
  autohide_from_ = autohide_progress_;
  if (platform::SystemPrefersReducedMotion()) {
    autohide_progress_ = show ? 1 : 0;
    autohide_anim_start_ = 0;
  } else {
    autohide_anim_start_ = now;
    platform::SetPreciseTimers(true);  // 60 fps steps on Windows (off when the slide ends).
  }
  if (!show) DismissSidebarPopups("autohide");
  ApplySidebarLayout();  // Also the "layout" event (autoHide.shown).
  ScheduleAutoHideTick(autohide_anim_start_ ? kFrameMs : kPollMs);
}

void VeyraWindow::ScheduleAutoHideTick(int delay_ms) {
  const int seq = ++autohide_seq_;
  CefPostDelayedTask(TID_UI,
                     base::BindOnce(
                         [](int id, int seq) {
                           if (VeyraWindow* w = VeyraWindow::FromId(id)) w->AutoHideTick(seq);
                         },
                         window_id_, seq),
                     delay_ms);
}

void VeyraWindow::AutoHideTick(int seq) {
  if (seq != autohide_seq_ || closing_ || !window_ || !auto_hide_) return;
  if (!AutoHideActive()) {
    ScheduleAutoHideTick(kIdleMs);  // Focus mode, full screen or hidden: wait.
    return;
  }
  const int64_t now = NowMs();

  // 1. The slide.
  if (autohide_anim_start_) {
    const double span = autohide_shown_ ? kShowMs : kHideMs;
    const double t = std::min(1.0, (now - autohide_anim_start_) / span);
    const double goal = autohide_shown_ ? 1.0 : 0.0;
    const double next = autohide_from_ + (goal - autohide_from_) * t;
    const int before = AutoHideWidth();
    autohide_progress_ = next;
    if (t >= 1) {
      autohide_progress_ = goal;
      autohide_anim_start_ = 0;
      platform::SetPreciseTimers(false);
    }
    if (AutoHideWidth() != before) {
      // Only the widths change: no "layout" event per frame.
      ui_view_->InvalidateLayout();
      UpdateStripLead();
      window_->Layout();
      OnTabAreaLayoutChanged();
    }
  }

  // 2. Where the pointer is.
  bool known = false, pressed = false;
  CefPoint dip;
  if (autohide_test_pointer_) {
    const CefRect client = window_->GetClientAreaBoundsInScreen();
    dip = CefPoint(client.x + autohide_test_point_.x, client.y + autohide_test_point_.y);
    pressed = autohide_test_pressed_;
    known = true;
  } else {
    CefPoint px;
    if (platform::CursorScreenPointPx(&px)) {
      dip = CefDisplay::ConvertScreenPointFromPixels(px);
      pressed = platform::PrimaryMouseButtonDown();
      known = true;
    }
  }
  const bool active = autohide_test_pointer_ || platform::IsActiveWindow(window_->GetWindowHandle());
  if (!known || !active) {
    autohide_edge_since_ = 0;
    if (autohide_shown_) autohide_last_inside_ = now;  // Frozen while another window is in front.
    ScheduleAutoHideTick(autohide_anim_start_ ? kFrameMs : (active ? kPollMs : kIdleMs));
    return;
  }
  const CefRect client = window_->GetClientAreaBoundsInScreen();
  const int x = dip.x - client.x;
  const bool in_rows = dip.y >= client.y && dip.y < client.y + client.height;
  const bool at_edge = in_rows && x >= -2 && x < autohide_edge_;
  const bool over_panel = in_rows && x >= -2 && x < AutoHideWidth();

  // 3. In or out.
  if (autohide_shown_) {
    autohide_edge_since_ = 0;
    const bool keep = over_panel || pressed || autohide_hold_ || sidebar_popup_open_ || sidebar_field_open_ ||
                      now < autohide_hold_until_;
    if (keep) {
      autohide_last_inside_ = now;
    } else if (now - autohide_last_inside_ >= autohide_linger_ms_) {
      AutoHideShow(false);
      return;
    }
  } else if (at_edge && !pressed) {
    if (!autohide_edge_since_) autohide_edge_since_ = now;
    if (now - autohide_edge_since_ >= autohide_reveal_ms_) {
      autohide_edge_since_ = 0;
      AutoHideShow(true);
      return;
    }
  } else {
    autohide_edge_since_ = 0;
  }
  // Frames on a 16 ms grid from the slide's start (the layout work of a frame does not push the next one back).
  ScheduleAutoHideTick(autohide_anim_start_
                           ? std::max<int>(2, kFrameMs - static_cast<int>((NowMs() - autohide_anim_start_) % kFrameMs))
                           : kPollMs);
}

bool VeyraWindow::HandleAutoHideCommand(const std::string& cmd, CefRefPtr<CefDictionaryValue> args,
                                        CefRefPtr<Callback> callback) {
  if (cmd == "sidebar.autoHideHold") {
    // The sidebar got (true) or lost (false) the keyboard focus.
    if (args->GetType("on") != VTYPE_BOOL) {
      callback->Failure(400, "on must be a boolean");
      return true;
    }
    autohide_hold_ = args->GetBool("on");
    // Focus arriving while it is out (Tab into the sidebar, Ctrl/Cmd+L): it comes in.
    if (autohide_hold_ && !autohide_shown_) AutoHideShow(true);
    if (!autohide_hold_) autohide_last_inside_ = NowMs();
    callback->Success("{}");
    return true;
  }
#if VEYRA_TEST_HOOKS
  if (cmd == "sidebar.autoHideTest") {
    // Test builds (tests/window/autohide_cdp.mjs): {pointer: [x, y] (client DIP) | null, pressed?: bool,
    // show?: bool} first, then the state: on, shown, progress, width (DIP), the panel, tab area and page
    // rectangles (client px, as sidebar.layoutTest), and whether the page sits under the panel (overlay px).
    if (args->GetType("pointer") == VTYPE_LIST) {
      CefRefPtr<CefListValue> l = args->GetList("pointer");
      if (l && l->GetSize() == 2) {
        autohide_test_pointer_ = true;
        autohide_test_point_ = CefPoint(l->GetInt(0), l->GetInt(1));
      }
    } else if (args->GetType("pointer") == VTYPE_NULL) {
      autohide_test_pointer_ = false;
    }
    if (args->GetType("pressed") == VTYPE_BOOL) autohide_test_pressed_ = args->GetBool("pressed");
    if (args->GetType("show") == VTYPE_BOOL) AutoHideShow(args->GetBool("show"));
    auto rect = [](const CefRect& r) {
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
    const std::string json =
        std::string("{\"on\":") + (auto_hide_ ? "true" : "false") + ",\"active\":" +
        (AutoHideActive() ? "true" : "false") + ",\"shown\":" + (autohide_shown_ ? "true" : "false") +
        ",\"sliding\":" + (autohide_anim_start_ ? "true" : "false") + ",\"progress\":" +
        std::to_string(autohide_progress_) + ",\"width\":" + std::to_string(SidebarLayoutWidth()) +
        ",\"fullWidth\":" + std::to_string(sidebar_width_) + ",\"overlay\":" + std::to_string(TabOverlayPx()) +
        ",\"hold\":" + (autohide_hold_ ? "true" : "false") + ",\"edge\":" + std::to_string(autohide_edge_) +
        ",\"revealMs\":" + std::to_string(autohide_reveal_ms_) + ",\"lingerMs\":" +
        std::to_string(autohide_linger_ms_) + ",\"scale\":" + std::to_string(DeviceScale()) +
        ",\"sidebar\":" + rect(ClientRectPx(ui_view_)) + ",\"area\":" + rect(ClientRectPx(tab_area_)) +
        ",\"page\":" + rect(page) + ",\"clientDip\":[" + std::to_string(client.width) + "," +
        std::to_string(client.height) + "]}";
    callback->Success(json);
    return true;
  }
#endif
  return false;
}

}  // namespace veyra
