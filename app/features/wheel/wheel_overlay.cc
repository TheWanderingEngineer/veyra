#include "app/features/wheel/wheel_overlay.h"

#include <algorithm>
#include <chrono>
#include <cmath>

#include "app/core/internal_pages.h"
#include "app/core/veyra_app.h"
#include "app/features/taskmanager/process_report.h"
#include "app/features/wheel/core/wheel_model.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_browser.h"
#include "include/cef_client.h"
#include "include/cef_image.h"
#include "include/cef_parser.h"
#include "include/cef_request_context.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra::wheel {
namespace {

constexpr char kWheelHost[] = "wheel";
constexpr char kWheelUrl[] = "veyra://wheel/";
constexpr char kConsolePrefix[] = "VEYRA_WHEEL ";
// The fade-out lasts ~120 ms (+70 ms on a chosen wedge); the surface hides once the page says "closed", or
// after this at the latest.
constexpr int kHideAfterMs = 340;
// While open: how often the release / focus safety net looks (the surface's own events come first).
constexpr int kWatchMs = 60;

int64_t NowMs() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

void Later(base::OnceClosure task, int delay_ms) {
  CefPostDelayedTask(TID_UI, std::move(task), std::max(0, delay_ms));
}

}  // namespace

// ---------------------------------------------------------------------------------------------------------------
// The off-screen browser's client.

class Overlay::Page : public CefClient,
                      public CefRenderHandler,
                      public CefLifeSpanHandler,
                      public CefDisplayHandler,
                      public CefRequestHandler {
 public:
  Page() = default;

  CefRefPtr<CefBrowser> browser() const { return browser_; }

  // The view's side in DIPs and the scale it renders at; tells Chromium when either changed.
  void SetGeometry(int side, float scale) {
    const bool resized = side != side_;
    const bool rescaled = std::abs(scale - scale_) > 0.001f;
    side_ = side;
    scale_ = scale;
    if (!browser_) return;
    if (rescaled) browser_->GetHost()->NotifyScreenInfoChanged();
    if (resized || rescaled) browser_->GetHost()->WasResized();
  }

  void Close() {
    closing_ = true;
    if (browser_) browser_->GetHost()->CloseBrowser(true);
  }

  // CefClient
  CefRefPtr<CefRenderHandler> GetRenderHandler() override { return this; }
  CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
  CefRefPtr<CefDisplayHandler> GetDisplayHandler() override { return this; }
  CefRefPtr<CefRequestHandler> GetRequestHandler() override { return this; }

  // CefRenderHandler
  void GetViewRect(CefRefPtr<CefBrowser> browser, CefRect& rect) override { rect = CefRect(0, 0, side_, side_); }
  bool GetScreenInfo(CefRefPtr<CefBrowser> browser, CefScreenInfo& info) override {
    info.device_scale_factor = scale_;
    info.rect = CefRect(0, 0, side_, side_);
    info.available_rect = info.rect;
    info.depth = 24;
    info.depth_per_component = 8;
    return true;
  }
  void OnPaint(CefRefPtr<CefBrowser> browser, PaintElementType type, const RectList& dirty, const void* buffer,
               int width, int height) override {
    if (type == PET_VIEW && !closing_) Overlay::Get().OnPaint(buffer, width, height);
  }

  // CefLifeSpanHandler
  bool OnBeforePopup(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, int, const CefString&, const CefString&,
                     CefLifeSpanHandler::WindowOpenDisposition, bool, const CefPopupFeatures&, CefWindowInfo&,
                     CefRefPtr<CefClient>&, CefBrowserSettings&, CefRefPtr<CefDictionaryValue>&, bool*) override {
    return true;  // Never.
  }
  void OnAfterCreated(CefRefPtr<CefBrowser> browser) override {
    browser_ = browser;
    process_report::RegisterUiBrowser(browser, "Quick Wheel");  // MEM-007
    BackgroundBrowserOpened();  // Quit waits for it (veyra_app.h).
    if (closing_) {
      browser->GetHost()->CloseBrowser(true);
      return;
    }
    browser->GetHost()->WasHidden(true);
  }
  void OnBeforeClose(CefRefPtr<CefBrowser> browser) override {
    process_report::UnregisterUiBrowser(browser);
    if (browser_ && browser_->IsSame(browser)) browser_ = nullptr;
    BackgroundBrowserClosed();
  }
  bool OnProcessMessageReceived(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, CefProcessId source_process,
                                CefRefPtr<CefProcessMessage> message) override {
    return source_process == PID_RENDERER && process_report::HandleReply(browser, frame, message);  // MEM-007
  }

  // CefDisplayHandler
  bool OnConsoleMessage(CefRefPtr<CefBrowser>, cef_log_severity_t level, const CefString& message,
                        const CefString&, int) override {
    const std::string text = message.ToString();
    if (text.rfind(kConsolePrefix, 0) != 0) {
      if (level >= LOGSEVERITY_WARNING) LOG(WARNING) << "wheel page: " << text;
      return true;
    }
    const std::string what = text.substr(sizeof(kConsolePrefix) - 1);
    if (what == "ready") {
      Overlay::Get().OnPageReady();
    } else if (what == "closed") {
      Overlay::Get().OnPageClosed();
    } else if (what.rfind("shown ", 0) == 0) {
      Overlay::Get().OnShownReport(std::atoll(what.c_str() + 6));
    } else if (what.rfind("frames ", 0) == 0) {
      Overlay::Get().OnFramesReport(what.substr(7));
    }
    return true;
  }

  // CefRequestHandler
  bool OnBeforeBrowse(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> frame, CefRefPtr<CefRequest> request, bool,
                      bool is_redirect) override {
    // Only its own page, once: no subframes, no navigation.
    return !frame->IsMain() || is_redirect || InternalPageHost(request->GetURL().ToString()) != kWheelHost;
  }
  void OnRenderProcessTerminated(CefRefPtr<CefBrowser>, TerminationStatus, int, const CefString&) override {
    CefPostTask(TID_UI, base::BindOnce([] { Overlay::Get().OnPageGone(); }));
  }

 private:
  CefRefPtr<CefBrowser> browser_;
  int side_ = MetricsFor(false).surface;
  float scale_ = 1;
  bool closing_ = false;

  IMPLEMENT_REFCOUNTING(Page);
};

// ---------------------------------------------------------------------------------------------------------------

// static
Overlay& Overlay::Get() {
  static Overlay* const overlay = new Overlay();
  return *overlay;
}

Overlay::Overlay() = default;

void Overlay::Prewarm() {
  CEF_REQUIRE_UI_THREAD();
  if (page_ || shutting_down_) return;
  page_ = new Page();
  page_ready_ = false;
  CefWindowInfo info;
  info.SetAsWindowless(kNullWindowHandle);
  CefBrowserSettings settings;
  settings.windowless_frame_rate = 60;
  settings.background_color = 0;  // Transparent: only the ring paints.
  if (!CefBrowserHost::CreateBrowser(info, page_, kWheelUrl, settings, nullptr,
                                     CefRequestContext::GetGlobalContext())) {
    LOG(ERROR) << "Quick Wheel: the overlay page could not be created";
    page_ = nullptr;
  }
}

void Overlay::Shutdown() {
  shutting_down_ = true;
  if (open_) Close(-1);
  HideNow();
  if (page_) page_->Close();
  page_ = nullptr;
  surface_.reset();
}

bool Overlay::EnsureSurface() {
  if (surface_) return true;
  platform::SurfaceEvents events;
  events.moved = [](double x, double y) { Overlay::Get().PointerMoved(x, y); };
  events.released = [](double x, double y) { Overlay::Get().RightReleased(x, y); };
  events.clicked = [](double x, double y) { Overlay::Get().Clicked(x, y); };
  events.dismissed = [] { Overlay::Get().Dismissed(); };
  surface_ = platform::Surface::Create(std::move(events));
  return surface_ != nullptr;
}

std::string Overlay::StateJson() const {
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  CefRefPtr<CefListValue> wedges = CefListValue::Create();
  for (const WedgeView& w : request_.wedges) {
    CefRefPtr<CefDictionaryValue> item = CefDictionaryValue::Create();
    item->SetString("id", w.id);
    item->SetString("label", w.label);
    item->SetString("icon", w.icon);
    if (!w.enabled) item->SetBool("off", true);
    wedges->SetDictionary(wedges->GetSize(), item);
  }
  d->SetList("wedges", wedges);
  d->SetDouble("outer", metrics_.outer_radius);
  d->SetDouble("inner", metrics_.inner_radius);
  d->SetInt("surface", metrics_.surface);
  d->SetBool("labels", request_.look.labels);
  d->SetBool("compact", request_.look.compact);
  d->SetString("theme", request_.look.theme);
  d->SetString("finish", request_.look.finish.name);
  CefRefPtr<CefDictionaryValue> fx = CefDictionaryValue::Create();
  for (const auto& [name, value] : request_.look.finish.params) fx->SetInt(name, std::clamp(value, 0, 100));
  for (const auto& [name, value] : request_.look.finish.palette) fx->SetString(name, value);
  d->SetDictionary("fx", fx);
  d->SetBool("private", request_.look.is_private);
  d->SetBool("click", click_mode_);
  d->SetBool("perf", perf_);
  d->SetInt("selected", selector_.current());
  CefRefPtr<CefValue> v = CefValue::Create();
  v->SetDictionary(d);
  return CefWriteJSON(v, JSON_WRITER_DEFAULT).ToString();
}

void Overlay::Push(const std::string& script) {
  CefRefPtr<CefBrowser> browser = page_ ? page_->browser() : nullptr;
  if (!browser) return;
  CefRefPtr<CefFrame> frame = browser->GetMainFrame();
  if (frame) frame->ExecuteJavaScript("window.veyraWheel&&" + script, kWheelUrl, 0);
}

bool Overlay::Open(OpenRequest request) {
  CEF_REQUIRE_UI_THREAD();
  if (shutting_down_ || request.wedges.size() < 2 || !request.owner) {
#if VEYRA_TEST_HOOKS
    test_.close_reason = "open-refused";
#endif
    return false;
  }
  if (request.wedges.size() > static_cast<size_t>(kMaxWedges)) request.wedges.resize(kMaxWedges);
  Prewarm();
  if (!page_ || !page_->browser() || !page_ready_ || !EnsureSurface()) {
    LOG(WARNING) << "Quick Wheel: the overlay is not ready yet; showing the normal menu";
#if VEYRA_TEST_HOOKS
    test_.close_reason = "not-ready";
#endif
    return false;
  }
#if VEYRA_TEST_HOOKS
  test_.close_reason.clear();
#endif
  if (open_) Close(-1);
  request_ = std::move(request);
  metrics_ = MetricsFor(request_.look.compact);
  CefRect work;
  scale_ = platform::ScaleAt(request_.x, request_.y, &work);
  double cx = request_.x, cy = request_.y;
  const double keep = metrics_.outer_radius + 8;
  if (!request_.area.IsEmpty()) {
    ClampCenter(&cx, &cy, keep, request_.area.x, request_.area.y, request_.area.width, request_.area.height);
  }
  if (!work.IsEmpty()) ClampCenter(&cx, &cy, keep, work.x, work.y, work.width, work.height);
  const int side = metrics_.surface;
  bounds_ = CefRect(static_cast<int>(std::lround(cx - side / 2.0)), static_cast<int>(std::lround(cy - side / 2.0)),
                    side, side);
  cx_ = bounds_.x + side / 2.0;
  cy_ = bounds_.y + side / 2.0;
  selector_ = Selector(static_cast<int>(request_.wedges.size()), metrics_.dead_zone, metrics_.cancel_radius);
  click_mode_ = request_.click_mode;
  open_ = true;
  right_held_ = true;
  showing_ = false;
  awaiting_frame_ = true;
  ++seq_;
  open_started_ms_ = NowMs();
  page_->SetGeometry(side, scale_);
  surface_->Place(request_.owner, bounds_, scale_);
  CefRefPtr<CefBrowserHost> host = page_->browser()->GetHost();
  host->WasHidden(false);
  Push("veyraWheel.open(" + StateJson() + ")");
  host->Invalidate(PET_VIEW);
  if (!request_.fingers) surface_->TrackRightButton(true);
#if VEYRA_TEST_HOOKS
  ++test_.opens;
  test_.last_ran.clear();
#endif
  // The pointer may already have moved a little since the press.
  double px = 0, py = 0;
  if (!request_.fingers) {
#if VEYRA_TEST_HOOKS
    if (!input::TestMode())
#endif
      if (platform::PointerPosition(&px, &py)) PointerMoved(px, py);
  }
  Later(base::BindOnce([](int seq) { Overlay::Get().Watch(seq); }, seq_), kWatchMs);
  LOG(INFO) << "Quick Wheel: open with " << request_.wedges.size() << " wedges at " << cx_ << "," << cy_
            << (click_mode_ ? " (click mode)" : "") << (request_.fingers ? " (trackpad)" : "");
  return true;
}

void Overlay::Watch(int seq) {
  if (!open_ || seq != seq_) return;
  // The surface reports the release itself; this is the safety net (a release it could not see).
#if VEYRA_TEST_HOOKS
  const bool check = !input::TestMode();
#else
  const bool check = true;
#endif
  if (check && right_held_ && !request_.fingers && !platform::RightButtonHeld()) {
    double x = cx_, y = cy_;
    platform::PointerPosition(&x, &y);
    RightReleased(x, y);
    if (!open_) return;
  }
  Later(base::BindOnce([](int s) { Overlay::Get().Watch(s); }, seq), kWatchMs);
}

void Overlay::Replace(std::vector<WedgeView> wedges, std::function<void(const std::string& id)> run) {
  if (!open_ || wedges.size() < 2) return;
  if (wedges.size() > static_cast<size_t>(kMaxWedges)) wedges.resize(kMaxWedges);
  request_.wedges = std::move(wedges);
  request_.run = std::move(run);
  request_.submenu = nullptr;
  selector_ = Selector(static_cast<int>(request_.wedges.size()), metrics_.dead_zone, metrics_.cancel_radius);
  click_mode_ = true;
  right_held_ = false;
  if (surface_) {
    surface_->TrackRightButton(false);
    surface_->SetClickMode(true);
  }
  Push("veyraWheel.replace(" + StateJson() + ")");
}

int Overlay::Usable(int i) const {
  return i >= 0 && i < static_cast<int>(request_.wedges.size()) && request_.wedges[static_cast<size_t>(i)].enabled
             ? i
             : -1;
}

void Overlay::PointerMoved(double x, double y) {
  if (!open_) return;
  const int before = Usable(selector_.current());
  const int now = Usable(selector_.Update(x - cx_, y - cy_));
  if (now != before) Push("veyraWheel.select(" + std::to_string(now) + ")");
}

void Overlay::RightReleased(double x, double y) {
  if (!open_ || !right_held_) return;
  PointerMoved(x, y);
  right_held_ = false;
  if (surface_) surface_->TrackRightButton(false);
  if (click_mode_) {
    if (surface_) surface_->SetClickMode(true);
    return;
  }
  Close(Usable(selector_.current()));  // Over a dimmed slot: nothing runs.
}

void Overlay::FingersMoved(double dx, double dy) {
  if (!open_ || !right_held_ || !request_.fingers) return;
  const int before = Usable(selector_.current());
  const int now = Usable(selector_.Update(dx, dy));
  if (now != before) Push("veyraWheel.select(" + std::to_string(now) + ")");
}

void Overlay::FingersLifted() {
  if (!open_ || !right_held_ || !request_.fingers) return;
  right_held_ = false;
  if (click_mode_) {
    // The ring stays: the pointer (one finger) and a click or tap choose, as after a right release.
    if (surface_) surface_->SetClickMode(true);
    return;
  }
  Close(Usable(selector_.current()));
}

void Overlay::Clicked(double x, double y) {
  if (!open_) return;
  if (right_held_) return;  // Release mode decides on the release.
  const int at = WedgeAt(x - cx_, y - cy_, static_cast<int>(request_.wedges.size()), metrics_.dead_zone,
                         metrics_.outer_radius + 12);
  if (at >= 0 && Usable(at) < 0) return;  // A click on a dimmed slot: the ring stays open.
  Close(at);
}

void Overlay::Dismissed() {
#if VEYRA_TEST_HOOKS
  if (open_) test_.close_reason = "dismissed";
#endif
  if (open_) Close(-1);
}

void Overlay::Cancel() {
#if VEYRA_TEST_HOOKS
  if (open_) test_.close_reason = "cancel";
#endif
  if (open_) Close(-1);
}

void Overlay::CancelForWindow(int window_id) {
#if VEYRA_TEST_HOOKS
  if (open_ && request_.window_id == window_id) test_.close_reason = "window";
#endif
  if (open_ && request_.window_id == window_id) Close(-1);
}

void Overlay::Close(int chosen) {
  if (!open_) return;
  if (chosen >= static_cast<int>(request_.wedges.size())) chosen = -1;
  const std::string id = chosen >= 0 ? request_.wedges[static_cast<size_t>(chosen)].id : std::string();
  // A wedge with a second ring (e.g. "Send" to one of several devices).
  if (!id.empty() && request_.submenu) {
    std::function<void(const std::string&)> sub_run;
    std::vector<WedgeView> sub = request_.submenu(id, &sub_run);
    if (sub.size() >= 2 && sub_run) {
      Replace(std::move(sub), std::move(sub_run));
      return;
    }
  }
  open_ = false;
  right_held_ = false;
  if (request_.fingers) input::FingersClosed();  // The rest of that contact never scrolls the page.
  if (surface_) {
    surface_->TrackRightButton(false);
    surface_->SetClickMode(false);
  }
  Push("veyraWheel.close(" + std::to_string(chosen) + ")");
  HideSoon();
  std::function<void(const std::string&)> run = request_.run;
  request_.run = nullptr;
  request_.submenu = nullptr;
#if VEYRA_TEST_HOOKS
  test_.last_ran = id;
#endif
  if (!id.empty() && run) {
    LOG(INFO) << "Quick Wheel: run " << id;
    CefPostTask(TID_UI, base::BindOnce([](std::function<void(const std::string&)> r, std::string what) { r(what); },
                                       std::move(run), id));
  } else {
    LOG(INFO) << "Quick Wheel: cancelled";
  }
}

void Overlay::HideSoon() {
  Later(base::BindOnce(
            [](int seq) {
              Overlay& o = Overlay::Get();
              if (seq == o.seq_ && !o.open_) o.HideNow();
            },
            seq_),
        kHideAfterMs);
}

void Overlay::Wake() {
  if (open_ || showing_ || !page_ready_ || !page_ || !page_->browser()) return;
  page_->browser()->GetHost()->WasHidden(false);
  const int wake = ++wake_seq_;
  Later(base::BindOnce([](int w) { Overlay::Get().SleepIfIdle(w); }, wake), 3000);
}

void Overlay::SleepIfIdle(int wake) {
  if (wake != wake_seq_ || open_ || showing_) return;
  if (page_ && page_->browser()) page_->browser()->GetHost()->WasHidden(true);
}

void Overlay::HideNow() {
  showing_ = false;
  awaiting_frame_ = false;
  if (surface_) surface_->Hide();
  if (page_ && page_->browser()) page_->browser()->GetHost()->WasHidden(true);
}

void Overlay::OnPageReady() {
  page_ready_ = true;
  page_retries_ = 0;
  LOG(INFO) << "Quick Wheel: overlay ready";
}

void Overlay::OnPageClosed() {
  if (!open_) HideNow();
}

void Overlay::OnPaint(const void* bgra, int width, int height) {
  if (!surface_ || (!open_ && !showing_ && !awaiting_frame_)) return;
  if (!open_ && !showing_) return;
  surface_->Paint(bgra, width, height);
  if (awaiting_frame_) {
    awaiting_frame_ = false;
    showing_ = true;
    surface_->Show();
#if VEYRA_TEST_HOOKS
    test_.last_open_ms = NowMs() - open_started_ms_;
#endif
  }
#if VEYRA_TEST_HOOKS
  ++test_.paints;
  if (input::TestMode() && width > 0 && height > 0) {
    const auto* p = static_cast<const unsigned char*>(bgra);
    test_frame_.assign(p, p + static_cast<size_t>(width) * height * 4);
    test_frame_w_ = width;
    test_frame_h_ = height;
  }
#endif
}

void Overlay::OnPageGone() {
  LOG(WARNING) << "Quick Wheel: the overlay's renderer ended; it is created again on the next opening";
  if (open_) Close(-1);
  HideNow();
  if (page_) page_->Close();
  page_ = nullptr;
  page_ready_ = false;
  if (++page_retries_ <= 3 && !shutting_down_) {
    Later(base::BindOnce([] { Overlay::Get().Prewarm(); }), 2000);
  }
}

void Overlay::OnShownReport(int64_t ms) {
#if VEYRA_TEST_HOOKS
  test_.last_shown_ms = ms;
#endif
}

void Overlay::OnFramesReport(const std::string& text) {
  LOG(INFO) << "Quick Wheel frames: " << text;
#if VEYRA_TEST_HOOKS
  test_.frames = text;
#endif
}

#if VEYRA_TEST_HOOKS
Overlay::TestState Overlay::GetTestState() const {
  TestState s = test_;
  s.page_ready = page_ready_;
  s.open = open_;
  s.surface_visible = surface_ && surface_->visible();
  s.click_mode = click_mode_;
  s.selected = Usable(selector_.current());
  s.wedges.clear();
  s.off.clear();
  s.labels.clear();
  for (const WedgeView& w : request_.wedges) {
    s.wedges.push_back(w.id);
    s.labels.push_back(w.label);
    if (!w.enabled) s.off.push_back(w.id);
  }
  s.cx = cx_;
  s.cy = cy_;
  s.radius = metrics_.outer_radius;
  s.scale = scale_;
  s.surface = metrics_.surface;
  return s;
}

CefRefPtr<CefBrowser> Overlay::BrowserForTests() const { return page_ ? page_->browser() : nullptr; }

std::string Overlay::LastFramePngForTests() const {
  if (test_frame_.empty()) return std::string();
  CefRefPtr<CefImage> image = CefImage::CreateImage();
  if (!image->AddBitmap(1.0f, test_frame_w_, test_frame_h_, CEF_COLOR_TYPE_BGRA_8888, CEF_ALPHA_TYPE_PREMULTIPLIED,
                        test_frame_.data(), test_frame_.size())) {
    return std::string();
  }
  int w = 0, h = 0;
  CefRefPtr<CefBinaryValue> png = image->GetAsPNG(1.0f, /*with_transparency=*/true, w, h);
  if (!png || !png->GetSize()) return std::string();
  std::vector<unsigned char> bytes(png->GetSize());
  png->GetData(bytes.data(), bytes.size(), 0);
  return CefBase64Encode(bytes.data(), bytes.size()).ToString();
}
#endif

}  // namespace veyra::wheel
