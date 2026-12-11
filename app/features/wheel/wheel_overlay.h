// Quick Wheel (UI-060): the overlay. One per process (one wheel at a time), UI thread.
//
// The ring is veyra://wheel/ (ui/src/pages/wheel) rendered off-screen by a transparent Alloy browser of the global
// context (CEF windowless rendering, 60 fps) and shown in a borderless per-pixel transparent window above the page
// (wheel_platform.h Surface). The page has no bridge and no input of its own: this class drives it with
// veyraWheel.open/select/close (CefFrame::ExecuteJavaScript) and reads its "VEYRA_WHEEL ..." console lines; the
// pointer comes from the surface (moves, the right release, clicks) as screen DIPs, and the selection is computed
// here (wheel_gesture.h Selector), so the page only draws.
//
// Pre-warmed: Prewarm() creates the browser and loads the page in the background a few seconds after the first
// window opens, and the browser stays (hidden: WasHidden) between openings, so an opening only places the window,
// unhides the browser and runs one script: the first frame comes about one frame later.
//
// The page is overlay-only (internal_pages.h IsOverlayOnlyPage): tabs refuse it, and this browser may load nothing
// else (OnBeforeBrowse); popups are refused.

#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "app/core/internal_pages.h"
#include "app/features/wheel/core/wheel_gesture.h"
#include "app/features/wheel/wheel_platform.h"
#include "include/cef_base.h"
#include "include/cef_browser.h"
#include "include/internal/cef_types_wrappers.h"
#include "veyra_build_config.h"

namespace veyra::wheel {

struct WedgeView {
  std::string id;
  std::string label;
  std::string icon;
  // False: the action cannot run here (no history for Back, a private window for Vault...). It keeps its slot, so
  // every action is always in the same direction (muscle memory), drawn dimmed and never selectable.
  bool enabled = true;
};

struct Look {
  std::string theme = "system";  // "system" | "light" | "dark"
  FinishMarkup finish;
  bool is_private = false;
  bool labels = true;
  bool compact = false;
};

struct OpenRequest {
  int window_id = 0;
  CefWindowHandle owner = kNullWindowHandle;  // The browser window.
  double x = 0, y = 0;                        // The press (screen DIPs): the ring's centre.
  CefRect area;                               // The page's view (screen DIPs): the ring stays inside if it fits.
  std::vector<WedgeView> wedges;
  Look look;
  bool click_mode = false;
  // Opened by two fingers resting on the Mac trackpad (wheel_platform.h FingerHooks): no button is held; the
  // selection follows FingersMoved and FingersLifted is the release.
  bool fingers = false;
  // Runs wedge |id| (UI thread, as the ring fades). Never called for a cancel.
  std::function<void(const std::string& id)> run;
  // Optional: a second ring for wedge |id| instead of running it (e.g. "Send" with several devices). Returns its
  // wedges (fewer than 2: run |id| as usual) and sets |*sub_run| to what runs a wedge of that ring.
  std::function<std::vector<WedgeView>(const std::string& id, std::function<void(const std::string&)>* sub_run)>
      submenu;
};

class Overlay {
 public:
  static Overlay& Get();

  // Creates the off-screen browser and loads the page if not done yet.
  void Prewarm();
  // A right press that may become a hold: lets the hidden page's renderer wake up now, so the first frame of an
  // opening is one frame away instead of a renderer wake-up (~150 ms) away. Hidden again after 3 s without an opening.
  void Wake();
  // Closes the browser (quit).
  void Shutdown();

  // Shows the ring. False if it cannot (fewer than 2 wedges).
  bool Open(OpenRequest request);
  // Replaces the open ring's wedges (a second ring, e.g. the devices of "Send"); it then stays open for a click.
  void Replace(std::vector<WedgeView> wedges, std::function<void(const std::string& id)> run);
  // Closes without running anything.
  void Cancel();
  // Closes the ring if |window_id| opened it (that window is closing or lost focus).
  void CancelForWindow(int window_id);
  bool IsOpen() const { return open_; }
  int window_id() const { return open_ ? request_.window_id : 0; }

  // Pointer input while open (screen DIPs), from the surface or tests.
  void PointerMoved(double x, double y);
  void RightReleased(double x, double y);
  void Clicked(double x, double y);
  void Dismissed();
  // Opened by fingers: the virtual pointer's offset from the centre (DIPs), and the lift.
  void FingersMoved(double dx, double dy);
  void FingersLifted();

#if VEYRA_TEST_HOOKS
  struct TestState {
    bool page_ready = false;
    bool open = false;
    bool surface_visible = false;
    bool click_mode = false;
    int selected = -1;
    std::vector<std::string> wedges;   // Every slot, in ring order.
    std::vector<std::string> off;      // The slots that cannot run (dimmed).
    std::vector<std::string> labels;   // Each slot's label, in ring order.
    double cx = 0, cy = 0;             // The ring's centre (screen DIPs).
    double radius = 0;
    double scale = 1;                  // The display's device scale factor.
    int surface = 0;                   // The overlay window's side, DIPs.
    int opens = 0;
    int64_t last_open_ms = 0;           // Open() called -> first painted frame, ms.
    int64_t last_shown_ms = 0;          // The page's own "shown" (open -> first animation frame).
    std::string last_ran;               // Last wedge run.
    std::string close_reason;           // Why the last opening closed (or failed to open).
    std::string frames;                 // The page's last frame report.
    int paints = 0;
  };
  TestState GetTestState() const;
  void SetPerfForTests(bool on) { perf_ = on; }
  CefRefPtr<CefBrowser> BrowserForTests() const;
  // The last frame painted while open (test mode only), as a base64 PNG with transparency; empty if none.
  std::string LastFramePngForTests() const;
#endif

  // Internal (the off-screen client).
  class Page;
  void OnPageReady();
  void OnPageClosed();
  void OnPaint(const void* bgra, int width, int height);
  void OnPageGone();
  void OnShownReport(int64_t ms);
  void OnFramesReport(const std::string& text);

 private:
  Overlay();
  void Close(int chosen);
  // i if that slot can be chosen, else -1 (out of range or a dimmed slot).
  int Usable(int i) const;
  void HideSoon();
  void Push(const std::string& script);
  std::string StateJson() const;
  bool EnsureSurface();
  void Watch(int seq);
  void HideNow();
  void SleepIfIdle(int wake);

  CefRefPtr<Page> page_;
  std::unique_ptr<platform::Surface> surface_;
  OpenRequest request_;
  Metrics metrics_;
  Selector selector_;
  bool open_ = false;
  bool click_mode_ = false;
  bool page_ready_ = false;
  bool awaiting_frame_ = false;
  bool perf_ = false;
  bool shutting_down_ = false;
  bool right_held_ = false;   // Release mode, until the right button comes up (or the fingers lift).
  bool showing_ = false;      // The surface is up (open, or fading out).
  int seq_ = 0;
  int wake_seq_ = 0;
  int page_retries_ = 0;
  double cx_ = 0, cy_ = 0;
  float scale_ = 1;
  CefRect bounds_;
  int64_t open_started_ms_ = 0;
#if VEYRA_TEST_HOOKS
  TestState test_;
  std::vector<unsigned char> test_frame_;
  int test_frame_w_ = 0, test_frame_h_ = 0;
#endif
};

}  // namespace veyra::wheel
