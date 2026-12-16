#include "app/features/screenshot/screenshot_overlay.h"

#include <algorithm>
#include <cmath>
#include <ctime>

#include "app/core/devtools_call.h"
#include "app/core/ui_scheme.h"
#include "app/features/screenshot/core/screenshot_core.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_parser.h"
#include "include/cef_request_context.h"
#include "include/views/cef_fill_layout.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra::screenshot {
namespace {

constexpr char kHost[] = "screenshot";
// An edited full-page picture comes back as base64 (4/3 of its size): room for the largest picture Veyra makes.
constexpr size_t kMaxQueryBytes = 160u * 1024 * 1024;
constexpr int kVkEscape = 0x1B;
constexpr char kTestPrefix[] = "VEYRA_SCREENSHOT";

CefRefPtr<Overlay> g_overlay;
bool g_keep_open_on_blur = false;
Overlay::Counts g_counts;

cef_color_t InitialBackground(const std::string& theme) {
  bool dark = theme == "dark";
  if (theme != "light" && theme != "dark") {
    CefRefPtr<CefRequestContext> global = CefRequestContext::GetGlobalContext();
    dark = global && global->GetChromeColorSchemeMode() == CEF_COLOR_VARIANT_DARK;
  }
  return dark ? CefColorSetARGB(255, 0x1b, 0x1a, 0x24) : CefColorSetARGB(255, 0xf4, 0xf3, 0xf7);
}

std::string Base64(const std::vector<uint8_t>& bytes) {
  if (bytes.empty()) return {};
  return CefBase64Encode(bytes.data(), bytes.size()).ToString();
}

std::vector<uint8_t> FromBase64(const std::string& text) {
  std::vector<uint8_t> out;
  if (text.empty()) return out;
  CefRefPtr<CefBinaryValue> bin = CefBase64Decode(text);
  if (bin && bin->GetSize()) {
    out.resize(bin->GetSize());
    bin->GetData(out.data(), out.size(), 0);
  }
  return out;
}

// The PNG of a Page.captureScreenshot result.
std::vector<uint8_t> PngOf(CefRefPtr<CefDictionaryValue> result) {
  if (!result || result->GetType("data") != VTYPE_STRING) return {};
  return FromBase64(result->GetString("data").ToString());
}

double Number(CefRefPtr<CefDictionaryValue> d, const char* key) {
  if (!d) return 0;
  if (d->GetType(key) == VTYPE_INT) return d->GetInt(key);
  if (d->GetType(key) == VTYPE_DOUBLE) return d->GetDouble(key);
  return 0;
}

CefRefPtr<CefDictionaryValue> RectDict(double x, double y, double w, double h) {
  CefRefPtr<CefDictionaryValue> r = CefDictionaryValue::Create();
  r->SetDouble("x", x);
  r->SetDouble("y", y);
  r->SetDouble("width", w);
  r->SetDouble("height", h);
  return r;
}

void ReplyJson(CefRefPtr<CefMessageRouterBrowserSide::Callback> callback, CefRefPtr<CefDictionaryValue> d) {
  CefRefPtr<CefValue> v = CefValue::Create();
  v->SetDictionary(d);
  callback->Success(CefWriteJSON(v, JSON_WRITER_DEFAULT));
}

// The element under a page point (CSS px of the page's viewport): the smallest box worth a picture, i.e. the element
// itself unless it is a small inline piece of text (then the nearest block around it); never <html> / <body>.
std::string HitScript(double x, double y) {
  return "(() => {const X=" + std::to_string(x) + ",Y=" + std::to_string(y) +
         ";let e=document.elementFromPoint(X,Y);"
         "while(e&&e.shadowRoot&&e.shadowRoot.elementFromPoint){const i=e.shadowRoot.elementFromPoint(X,Y);if(!i||i===e)break;e=i;}"
         "while(e&&e.parentElement&&e!==document.body){const r=e.getBoundingClientRect();"
         "const d=getComputedStyle(e).display;if(r.width>=24&&r.height>=24&&!/^inline$/.test(d))break;e=e.parentElement;}"
         "if(!e||e===document.body||e===document.documentElement)return '';"
         "const r=e.getBoundingClientRect();if(r.width<1||r.height<1)return '';"
         "return JSON.stringify({x:r.left,y:r.top,w:r.width,h:r.height,sx:scrollX,sy:scrollY,"
         "tag:e.tagName.toLowerCase()});})()";
}

void LocalNow(LocalTime* out) {
  const std::time_t now = std::time(nullptr);
  std::tm tm{};
#if defined(_WIN32)
  localtime_s(&tm, &now);
#else
  localtime_r(&now, &tm);
#endif
  out->year = tm.tm_year + 1900;
  out->month = tm.tm_mon + 1;
  out->day = tm.tm_mday;
  out->hour = tm.tm_hour;
  out->minute = tm.tm_min;
  out->second = tm.tm_sec;
}

}  // namespace

// static
void Overlay::Open(std::unique_ptr<Session> session) {
  CEF_REQUIRE_UI_THREAD();
  CloseCurrent();
  if (!session || !session->opener) return;
  g_overlay = new Overlay(std::move(session));
  ++g_counts.opened;
  ++g_counts.live;
  CefWindow::CreateTopLevelWindow(g_overlay);
}

// static
void Overlay::CloseCurrent() {
  if (!g_overlay) return;
  CefRefPtr<Overlay> overlay = g_overlay;
  g_overlay = nullptr;
  *overlay->alive_ = false;
  if (overlay->window_ && !overlay->closing_) {
    overlay->closing_ = true;
    overlay->window_->Close();
  }
}

// static
bool Overlay::IsOpen() { return g_overlay != nullptr; }

// static
int Overlay::OpenerWindowId() { return g_overlay ? g_overlay->session_->window_id : 0; }

// static
Overlay::Counts Overlay::GetCounts() { return g_counts; }

// static
bool Overlay::PageReady() { return g_overlay && g_overlay->page_ready_; }

// static
void Overlay::SetKeepOpenOnBlurForTests(bool keep) { g_keep_open_on_blur = keep; }

Overlay::Overlay(std::unique_ptr<Session> session) : session_(std::move(session)) {
  router_ = CefMessageRouterBrowserSide::Create(UiBridgeConfig());
  router_->AddHandler(this, /*first=*/true);
}

std::string Overlay::PageUrl() const {
  const std::string& theme = session_->theme;
  std::string fx;
  for (const auto& [name, value] : session_->finish.params) {
    if (!fx.empty()) fx += ',';
    fx += name + ":" + std::to_string(std::clamp(value, 0, 100));
  }
  return std::string("veyra://screenshot/#theme=") +
         (theme == "light" || theme == "dark" ? theme : std::string("system")) +
         "&finish=" + CefURIEncode(session_->finish.name, false).ToString() +
         "&fx=" + CefURIEncode(fx, false).ToString() + "&private=" + (session_->is_private ? "1" : "0") +
#if defined(OS_MAC)
         "&mac=1";
#else
         "&mac=0";
#endif
}

void Overlay::OnWindowCreated(CefRefPtr<CefWindow> window) {
  window_ = window;
  window_->SetTitle("Screenshot - Veyra");
  window_->SetToFillLayout();
  const cef_color_t background = InitialBackground(session_->theme);
  window_->SetBackgroundColor(background);
  CefBrowserSettings settings;
  settings.background_color = background;
  view_ = CefBrowserView::CreateBrowserView(this, PageUrl(), settings, nullptr, nullptr, this);
  window_->AddChildView(view_);
  window_->Show();
  FitToArea();
  view_->RequestFocus();
}

void Overlay::FitToArea() {
  // The overlay must cover exactly the page. macOS gives a frameless window more than asked (a title bar's room
  // above the content: 32 DIP taller, as high): the difference is measured and taken off once.
  const CefRect want = session_->area;
  const CefRect got = window_->GetBounds();
  if (got == want || got.IsEmpty()) return;
  const CefRect ask(want.x - (got.x - want.x), want.y - (got.y - want.y), want.width - (got.width - want.width),
                    want.height - (got.height - want.height));
  if (ask.width < 40 || ask.height < 40) return;
  window_->SetBounds(ask);
  ++g_counts.refitted;
  const CefRect now = window_->GetBounds();
  if (now != want) {
    LOG(WARNING) << "screenshot: overlay at " << now.x << "," << now.y << " " << now.width << "x" << now.height
                 << ", the page at " << want.x << "," << want.y << " " << want.width << "x" << want.height;
  }
}

void Overlay::OnWindowDestroyed(CefRefPtr<CefWindow> window) {
  router_->RemoveHandler(this);
  view_ = nullptr;
  window_ = nullptr;
  *alive_ = false;
  ++g_counts.closed;
  --g_counts.live;
  if (g_overlay.get() == this) g_overlay = nullptr;
  // The picture data goes with the overlay.
  session_.reset();
  capture_png_.clear();
  capture_png_.shrink_to_fit();
}

void Overlay::OnWindowActivationChanged(CefRefPtr<CefWindow> window, bool active) {
  // Like a menu: activating anything else (another window, the sidebar) cancels the capture, but only after the
  // overlay really had the focus (Windows may refuse to activate a window of a background process).
  if (active) {
    was_active_ = true;
    if (view_) view_->RequestFocus();
  } else if (was_active_ && !g_keep_open_on_blur && !capturing_ && g_overlay.get() == this) {
    CloseCurrent();
  }
}

bool Overlay::CanClose(CefRefPtr<CefWindow> window) {
  closing_ = true;
  *alive_ = false;
  if (g_overlay.get() == this) g_overlay = nullptr;
  return !browser_ || browser_->GetHost()->TryCloseBrowser();
}

CefRect Overlay::GetInitialBounds(CefRefPtr<CefWindow> window) { return session_->area; }

CefRefPtr<CefWindow> Overlay::GetParentWindow(CefRefPtr<CefWindow> window, bool* is_menu, bool* can_activate_menu) {
  *is_menu = true;
  *can_activate_menu = true;
  return session_->opener;
}

void Overlay::OnBrowserCreated(CefRefPtr<CefBrowserView> browser_view, CefRefPtr<CefBrowser> browser) {
  browser_ = browser;
  ++g_counts.browsers_created;
}

bool Overlay::OnProcessMessageReceived(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                                       CefProcessId source_process, CefRefPtr<CefProcessMessage> message) {
  return router_->OnProcessMessageReceived(browser, frame, source_process, message);
}

void Overlay::OnBeforeClose(CefRefPtr<CefBrowser> browser) {
  router_->OnBeforeClose(browser);
  browser_ = nullptr;
  ++g_counts.browsers_closed;
  if (window_) window_->Close();
}

bool Overlay::OnBeforeBrowse(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, CefRefPtr<CefRequest> request,
                             bool user_gesture, bool is_redirect) {
  router_->OnBeforeBrowse(browser, frame);
  return !frame->IsMain() || is_redirect || InternalPageHost(request->GetURL().ToString()) != kHost;
}

void Overlay::OnRenderProcessTerminated(CefRefPtr<CefBrowser> browser, TerminationStatus status, int error_code,
                                        const CefString& error_string) {
  router_->OnRenderProcessTerminated(browser);
  CefPostTask(TID_UI, base::BindOnce(&Overlay::CloseCurrent));
}

bool Overlay::OnPreKeyEvent(CefRefPtr<CefBrowser> browser, const CefKeyEvent& event, CefEventHandle os_event,
                            bool* is_keyboard_shortcut) {
  if (event.type == KEYEVENT_RAWKEYDOWN && event.windows_key_code == kVkEscape &&
      (event.modifiers & (EVENTFLAG_SHIFT_DOWN | EVENTFLAG_CONTROL_DOWN | EVENTFLAG_ALT_DOWN |
                          EVENTFLAG_COMMAND_DOWN)) == 0) {
    if (g_overlay.get() == this) CloseCurrent();
    return true;
  }
  return false;
}

bool Overlay::OnConsoleMessage(CefRefPtr<CefBrowser> browser, cef_log_severity_t level, const CefString& message,
                               const CefString& source, int line) {
  const std::string text = message.ToString();
  if (text.rfind(kTestPrefix, 0) == 0 || level >= LOGSEVERITY_WARNING) LOG(WARNING) << "screenshot: " << text;
  return false;
}

std::string Overlay::FileBaseName() const {
  LocalTime t;
  LocalNow(&t);
  const std::string name = FileName(t, SiteForFileName(session_->url), "png");
  return name.substr(0, name.size() - 4);  // Without ".png".
}

void Overlay::Init(CefRefPtr<Callback> callback) {
  page_ready_ = true;
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  d->SetString("png", Base64(session_->frozen_png));
  d->SetInt("width", session_->frozen_width);
  d->SetInt("height", session_->frozen_height);
  d->SetInt("viewWidth", session_->area.width);
  d->SetInt("viewHeight", session_->area.height);
  d->SetDouble("zoom", session_->zoom);
  d->SetString("name", FileBaseName());
  d->SetBool("vault", static_cast<bool>(session_->vault));
  d->SetBool("private", session_->is_private);
  ReplyJson(callback, d);
}

void Overlay::Hit(CefRefPtr<CefDictionaryValue> args, CefRefPtr<Callback> callback) {
  double px = 0, py = 0;
  OverlayToPage(Number(args, "x"), Number(args, "y"), session_->zoom, &px, &py);
  if (!session_->page) return callback->Failure(410, "the page is gone");
  const double zoom = session_->zoom;
  std::weak_ptr<bool> alive = alive_;
  devtools::Evaluate(session_->page, HitScript(px, py), /*user_gesture=*/false,
                     [alive, zoom, callback](CefRefPtr<CefValue> value, const std::string&) {
                       if (auto a = alive.lock(); !a || !*a) return callback->Failure(410, "closed");
                       CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
                       CefRefPtr<CefValue> parsed;
                       if (value && value->GetType() == VTYPE_STRING && !value->GetString().empty()) {
                         parsed = CefParseJSON(value->GetString(), JSON_PARSER_RFC);
                       }
                       if (parsed && parsed->GetType() == VTYPE_DICTIONARY) {
                         CefRefPtr<CefDictionaryValue> h = parsed->GetDictionary();
                         const Rect page{Number(h, "x"), Number(h, "y"), Number(h, "w"), Number(h, "h")};
                         const Rect o = PageToOverlay(page, zoom);
                         out->SetDictionary("rect", RectDict(o.x, o.y, o.width, o.height));
                         out->SetDictionary("doc", RectDict(page.x + Number(h, "sx"), page.y + Number(h, "sy"),
                                                            page.width, page.height));
                         if (h->GetType("tag") == VTYPE_STRING) out->SetString("tag", h->GetString("tag"));
                       }
                       ReplyJson(callback, out);
                     });
}

void Overlay::Capture(CefRefPtr<CefDictionaryValue> args, CefRefPtr<Callback> callback) {
  if (!session_->page) return callback->Failure(410, "the page is gone");
  if (capturing_) return callback->Failure(409, "a capture is running");
  const std::string kind = args->GetType("kind") == VTYPE_STRING ? args->GetString("kind").ToString() : "";
  if (kind != "full" && kind != "element") return callback->Failure(400, "kind: full or element");
  CefRefPtr<CefDictionaryValue> doc = args->GetType("doc") == VTYPE_DICTIONARY ? args->GetDictionary("doc") : nullptr;
  if (kind == "element" && !doc) return callback->Failure(400, "doc: expected a rectangle");
  capturing_ = true;
  CefRefPtr<CefBrowser> page = session_->page;
  std::weak_ptr<bool> alive = alive_;
  CefRefPtr<Overlay> self = this;
  // The picture's scale: device pixels per page CSS pixel (window.devicePixelRatio includes the page zoom).
  devtools::Evaluate(page, "JSON.stringify({dpr: devicePixelRatio})", false, [=](CefRefPtr<CefValue> v, const std::string&) {
    double dpr = 1;
    if (v && v->GetType() == VTYPE_STRING) {
      CefRefPtr<CefValue> p = CefParseJSON(v->GetString(), JSON_PARSER_RFC);
      if (p && p->GetType() == VTYPE_DICTIONARY) dpr = std::max(0.25, Number(p->GetDictionary(), "dpr"));
    }
    devtools::Call(page, "Page.getLayoutMetrics", CefDictionaryValue::Create(), [=](CefRefPtr<CefDictionaryValue> m) {
      if (auto a = alive.lock(); !a || !*a) return callback->Failure(410, "closed");
      Rect clip;
      bool truncated = false;
      if (kind == "full") {
        CefRefPtr<CefDictionaryValue> size =
            m && m->GetType("cssContentSize") == VTYPE_DICTIONARY ? m->GetDictionary("cssContentSize") : nullptr;
        const FullPagePlan plan = PlanFullPage(Number(size, "width"), Number(size, "height"), dpr);
        if (!plan.ok) {
          self->capturing_ = false;
          return callback->Failure(500, "the page has no size");
        }
        clip = {0, 0, plan.clip_width, plan.clip_height};
        truncated = plan.truncated;
      } else {
        clip = {std::max(0.0, Number(doc, "x")), std::max(0.0, Number(doc, "y")), Number(doc, "width"),
                Number(doc, "height")};
        const FullPagePlan plan = PlanFullPage(clip.width, clip.height, dpr);
        if (!plan.ok) {
          self->capturing_ = false;
          return callback->Failure(400, "the element has no size");
        }
        truncated = plan.truncated;
        clip.width = plan.clip_width;
        clip.height = plan.clip_height;
      }
      CefRefPtr<CefDictionaryValue> p = CefDictionaryValue::Create();
      p->SetString("format", "png");
      p->SetBool("captureBeyondViewport", true);
      CefRefPtr<CefDictionaryValue> c = RectDict(clip.x, clip.y, clip.width, clip.height);
      c->SetDouble("scale", 1);
      p->SetDictionary("clip", c);
      devtools::Call(page, "Page.captureScreenshot", p, [=](CefRefPtr<CefDictionaryValue> result) {
        if (auto a = alive.lock(); !a || !*a) return callback->Failure(410, "closed");
        self->capturing_ = false;
        std::vector<uint8_t> png = PngOf(result);
        int w = 0, h = 0;
        if (png.empty() || !PngSize(png.data(), png.size(), &w, &h)) return callback->Failure(500, "capture failed");
        CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
        out->SetString("png", Base64(png));
        out->SetInt("width", w);
        out->SetInt("height", h);
        out->SetBool("truncated", truncated);
        self->capture_png_ = std::move(png);
        ReplyJson(callback, out);
      });
    });
  });
}

std::vector<uint8_t> Overlay::PictureOf(CefRefPtr<CefDictionaryValue> args, std::string* error) const {
  if (args->GetType("original") == VTYPE_STRING) {
    const std::string which = args->GetString("original").ToString();
    if (which == "frozen") return session_->frozen_png;
    if (which == "capture" && !capture_png_.empty()) return capture_png_;
    *error = "original: frozen or capture";
    return {};
  }
  if (args->GetType("data") != VTYPE_STRING) {
    *error = "data: expected base64";
    return {};
  }
  std::vector<uint8_t> bytes = FromBase64(args->GetString("data").ToString());
  if (bytes.empty()) *error = "data: not base64";
  return bytes;
}

bool Overlay::OnQuery(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, int64_t query_id,
                      const CefString& request, bool persistent, CefRefPtr<Callback> callback) {
  if (!frame->IsMain() || InternalPageHost(frame->GetURL().ToString()) != kHost) {
    callback->Failure(403, "forbidden");
    return true;
  }
  const std::string raw = request.ToString();
  if (raw.size() > kMaxQueryBytes) {
    callback->Failure(413, "request too large");
    return true;
  }
  CefRefPtr<CefValue> value = CefParseJSON(raw, JSON_PARSER_RFC);
  if (!value || value->GetType() != VTYPE_DICTIONARY) {
    callback->Failure(400, "invalid json");
    return true;
  }
  CefRefPtr<CefDictionaryValue> msg = value->GetDictionary();
  if (msg->GetType("v") != VTYPE_INT || msg->GetInt("v") != 1 || msg->GetType("cmd") != VTYPE_STRING || persistent) {
    callback->Failure(400, "invalid message");
    return true;
  }
  const std::string cmd = msg->GetString("cmd").ToString();
  CefRefPtr<CefDictionaryValue> args =
      msg->GetType("args") == VTYPE_DICTIONARY ? msg->GetDictionary("args") : CefDictionaryValue::Create();
  if (closing_ || !session_ || g_overlay.get() != this) {
    callback->Failure(410, "the screenshot tool is closing");
    return true;
  }
  if (cmd == "screenshot.close") {
    callback->Success("{\"ok\":true}");
    CloseCurrent();
  } else if (cmd == "screenshot.init") {
    Init(callback);
  } else if (cmd == "screenshot.hit") {
    Hit(args, callback);
  } else if (cmd == "screenshot.capture") {
    Capture(args, callback);
  } else if (cmd == "screenshot.copy" || cmd == "screenshot.save" || cmd == "screenshot.vault") {
    std::string error;
    std::vector<uint8_t> bytes = PictureOf(args, &error);
    if (bytes.empty()) {
      callback->Failure(400, error);
      return true;
    }
    const std::string format = args->GetType("format") == VTYPE_STRING ? args->GetString("format").ToString() : "png";
    const bool jpeg = format == "jpeg";
    const std::string mime = jpeg ? "image/jpeg" : "image/png";
    const std::string name = FileBaseName() + (jpeg ? ".jpg" : ".png");
    if (cmd == "screenshot.copy") {
      int w = 0, h = 0;
      if (!PngSize(bytes.data(), bytes.size(), &w, &h)) {
        callback->Failure(400, "copy takes a PNG");
        return true;
      }
      const bool ok = session_->copy && session_->copy(bytes);
      if (ok) callback->Success("{\"ok\":true}");
      else callback->Failure(500, "the clipboard refused the picture");
    } else if (cmd == "screenshot.save") {
      if (!session_->save) {
        callback->Failure(503, "saving is not available");
        return true;
      }
      session_->save(name, mime, std::move(bytes), [callback](const std::string& path) {
        if (path.empty()) return callback->Failure(500, "the file could not be written");
        CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
        out->SetString("path", path);
        const size_t slash = path.find_last_of("/\\");
        out->SetString("name", slash == std::string::npos ? path : path.substr(slash + 1));
        ReplyJson(callback, out);
      });
    } else {
      if (!session_->vault) {
        callback->Failure(503, "the Vault is not available");
        return true;
      }
      if (session_->vault(name, mime, std::move(bytes))) callback->Success("{\"queued\":true}");
      else callback->Failure(500, "the Vault refused the picture");
    }
  } else {
    callback->Failure(404, "unknown command");
  }
  return true;
}

}  // namespace veyra::screenshot
