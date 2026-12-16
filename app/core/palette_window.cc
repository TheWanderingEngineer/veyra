#include "app/core/palette_window.h"

#include <algorithm>

#include "app/core/internal_pages.h"
#include "app/core/ui_scheme.h"
#include "app/core/veyra_window.h"
#include "app/features/taskmanager/process_report.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_parser.h"
#include "include/views/cef_display.h"
#include "include/views/cef_fill_layout.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra {
namespace {

constexpr char kPaletteHost[] = "palette";
constexpr size_t kMaxQueryBytes = 64 * 1024;
constexpr int kWidth = 640;
constexpr int kMinHeight = 56;
constexpr int kMaxHeight = 520;
constexpr int kInitialHeight = 404;
constexpr int kTopOffset = 56;  // Below the window's top edge (title area).
constexpr int kVkEscape = 0x1B;
constexpr char kTestPrefix[] = "VEYRA_PALETTE_TEST";

CefRefPtr<PaletteWindow> g_palette;
bool g_keep_open_on_blur = false;
std::string g_test_output;

const char* ModeName(PaletteWindow::Mode mode) {
  switch (mode) {
    case PaletteWindow::Mode::kTabs: return "tabs";
    case PaletteWindow::Mode::kShortcuts: return "keys";
    case PaletteWindow::Mode::kAll: break;
  }
  return "all";
}

// Background of the window and browser before the page paints, so a dark
// palette does not flash white (tokens.css --surface; private: private.css).
cef_color_t InitialBackground(const std::string& theme, bool is_private) {
  bool dark = theme == "dark";
  if (theme != "light" && theme != "dark") {
    // "system": Chromium's color mode of the global context follows the OS
    // unless the Default profile forces one; good enough for one frame.
    CefRefPtr<CefRequestContext> global = CefRequestContext::GetGlobalContext();
    dark = global && global->GetChromeColorSchemeMode() == CEF_COLOR_VARIANT_DARK;
  }
  if (is_private) return dark ? CefColorSetARGB(255, 0x25, 0x17, 0x31) : CefColorSetARGB(255, 0xfc, 0xf9, 0xff);
  return dark ? CefColorSetARGB(255, 0x1b, 0x1a, 0x24) : CefColorSetARGB(255, 0xff, 0xff, 0xff);
}

}  // namespace

// static
void PaletteWindow::Toggle(const Options& options) {
  CEF_REQUIRE_UI_THREAD();
  if (g_palette) {
    const bool same = g_palette->options_.opener_window_id == options.opener_window_id &&
                      g_palette->options_.mode == options.mode;
    CloseCurrent();
    if (same) return;
  }
  if (!options.opener) return;
  g_test_output.clear();
  g_palette = new PaletteWindow(options);
  CefWindow::CreateTopLevelWindow(g_palette);
}

// static
void PaletteWindow::CloseCurrent() {
  if (!g_palette) return;
  CefRefPtr<PaletteWindow> palette = g_palette;
  // Forget it right away: a new palette may open while this one closes.
  g_palette = nullptr;
  if (palette->window_ && !palette->closing_) {
    palette->closing_ = true;
    palette->window_->Close();
  }
}

// static
void PaletteWindow::CloseForOpener(int window_id) {
  if (g_palette && g_palette->options_.opener_window_id == window_id) CloseCurrent();
}

// static
bool PaletteWindow::IsOpen() { return g_palette != nullptr; }

// static
int PaletteWindow::OpenerWindowId() {
  return g_palette ? g_palette->options_.opener_window_id : 0;
}

// static
CefRefPtr<CefBrowser> PaletteWindow::CurrentBrowser() {
  return g_palette ? g_palette->browser_ : nullptr;
}

// static
bool PaletteWindow::PageReady() { return g_palette && g_palette->page_ready_; }

// static
std::string PaletteWindow::TakeTestOutput() {
  std::string out;
  out.swap(g_test_output);
  return out;
}

// static
void PaletteWindow::SetKeepOpenOnBlurForTests(bool keep) { g_keep_open_on_blur = keep; }

PaletteWindow::PaletteWindow(const Options& options)
    : options_(options), height_(kInitialHeight) {
  router_ = CefMessageRouterBrowserSide::Create(UiBridgeConfig());
  router_->AddHandler(this, /*first=*/true);
}

std::string PaletteWindow::PageUrl() const {
  // Everything the page needs for its first paint, in the fragment (never
  // sent anywhere): start mode, theme, finish, private tint, shortcut style.
  const std::string theme =
      options_.theme == "light" || options_.theme == "dark" ? options_.theme : "system";
  // The finish and its parameters (fx=name:value,...); the page validates both.
  std::string fx;
  for (const auto& [name, value] : options_.finish.params) {
    if (!fx.empty()) fx += ',';
    fx += name + ":" + std::to_string(std::clamp(value, 0, 100));
  }
  const std::string finish = CefURIEncode(options_.finish.name, false).ToString();
  return std::string("veyra://palette/#mode=") + ModeName(options_.mode) + "&theme=" + theme +
         "&finish=" + finish + "&fx=" + CefURIEncode(fx, false).ToString() +
         "&private=" + (options_.is_private ? "1" : "0") +
#if defined(OS_MAC)
         "&mac=1";
#else
         "&mac=0";
#endif
}

CefRect PaletteWindow::BoundsForHeight(int height) const {
  CefRect owner = options_.opener ? options_.opener->GetBounds() : CefRect(0, 0, 1280, 800);
  const int width = std::max(320, std::min(kWidth, owner.width - 32));
  int x = owner.x + (owner.width - width) / 2;
  int y = owner.y + std::min(kTopOffset, std::max(0, owner.height / 10));
  if (CefRefPtr<CefDisplay> display = CefDisplay::GetDisplayMatchingBounds(owner, false)) {
    const CefRect area = display->GetWorkArea();
    x = std::clamp(x, area.x, std::max(area.x, area.x + area.width - width));
    y = std::clamp(y, area.y, std::max(area.y, area.y + area.height - height));
  }
  return CefRect(x, y, width, height);
}

void PaletteWindow::OnWindowCreated(CefRefPtr<CefWindow> window) {
  window_ = window;
  window_->SetTitle("Command palette - Veyra");
  window_->SetToFillLayout();
  const cef_color_t background = InitialBackground(options_.theme, options_.is_private);
  window_->SetBackgroundColor(background);
  CefBrowserSettings settings;
  settings.background_color = background;
  view_ = CefBrowserView::CreateBrowserView(this, PageUrl(), settings, nullptr, nullptr, this);
  window_->AddChildView(view_);
  window_->Show();
  view_->RequestFocus();
}

void PaletteWindow::OnWindowDestroyed(CefRefPtr<CefWindow> window) {
  router_->RemoveHandler(this);
  view_ = nullptr;
  window_ = nullptr;
  if (g_palette.get() == this) g_palette = nullptr;
}

void PaletteWindow::OnWindowActivationChanged(CefRefPtr<CefWindow> window, bool active) {
  // Like a menu: clicking anywhere else dismisses the palette, but only after
  // it actually had focus (Windows may refuse to activate a window of a
  // background process).
  if (active) {
    was_active_ = true;
    if (view_) view_->RequestFocus();
  } else if (was_active_ && !g_keep_open_on_blur && g_palette.get() == this) {
    CloseCurrent();
  }
}

bool PaletteWindow::CanClose(CefRefPtr<CefWindow> window) {
  closing_ = true;
  if (g_palette.get() == this) g_palette = nullptr;
  return !browser_ || browser_->GetHost()->TryCloseBrowser();
}

CefRect PaletteWindow::GetInitialBounds(CefRefPtr<CefWindow> window) {
  return BoundsForHeight(height_);
}

CefRefPtr<CefWindow> PaletteWindow::GetParentWindow(CefRefPtr<CefWindow> window, bool* is_menu,
                                                    bool* can_activate_menu) {
  // Owned by the browser window: no taskbar button, stays above it, and it
  // is not clipped to the owner (a menu-style window that takes focus).
  *is_menu = true;
  *can_activate_menu = true;
  return options_.opener;
}

void PaletteWindow::OnBrowserCreated(CefRefPtr<CefBrowserView> browser_view,
                                     CefRefPtr<CefBrowser> browser) {
  browser_ = browser;
  process_report::RegisterUiBrowser(browser, "Command palette");  // MEM-007
}

bool PaletteWindow::OnProcessMessageReceived(CefRefPtr<CefBrowser> browser,
                                             CefRefPtr<CefFrame> frame,
                                             CefProcessId source_process,
                                             CefRefPtr<CefProcessMessage> message) {
  if (source_process == PID_RENDERER && process_report::HandleReply(browser, frame, message)) return true;
  return router_->OnProcessMessageReceived(browser, frame, source_process, message);
}

void PaletteWindow::OnBeforeClose(CefRefPtr<CefBrowser> browser) {
  process_report::UnregisterUiBrowser(browser);
  router_->OnBeforeClose(browser);
  browser_ = nullptr;
  if (window_) window_->Close();
}

bool PaletteWindow::OnBeforeBrowse(CefRefPtr<CefBrowser> browser,
                                   CefRefPtr<CefFrame> frame,
                                   CefRefPtr<CefRequest> request,
                                   bool user_gesture,
                                   bool is_redirect) {
  router_->OnBeforeBrowse(browser, frame);
  // The palette only ever shows its own page (no subframes, no navigation).
  return !frame->IsMain() || is_redirect ||
         InternalPageHost(request->GetURL().ToString()) != kPaletteHost;
}

void PaletteWindow::OnRenderProcessTerminated(CefRefPtr<CefBrowser> browser,
                                              TerminationStatus status,
                                              int error_code,
                                              const CefString& error_string) {
  router_->OnRenderProcessTerminated(browser);
  CefPostTask(TID_UI, base::BindOnce(&PaletteWindow::CloseCurrent));
}

bool PaletteWindow::OnPreKeyEvent(CefRefPtr<CefBrowser> browser,
                                  const CefKeyEvent& event,
                                  CefEventHandle os_event,
                                  bool* is_keyboard_shortcut) {
  // Esc always closes, even if the page failed to load.
  if (event.type == KEYEVENT_RAWKEYDOWN && event.windows_key_code == kVkEscape &&
      (event.modifiers & (EVENTFLAG_SHIFT_DOWN | EVENTFLAG_CONTROL_DOWN | EVENTFLAG_ALT_DOWN |
                          EVENTFLAG_COMMAND_DOWN)) == 0) {
    if (g_palette.get() == this) CloseCurrent();
    return true;
  }
  return false;
}

bool PaletteWindow::OnConsoleMessage(CefRefPtr<CefBrowser> browser,
                                     cef_log_severity_t level,
                                     const CefString& message,
                                     const CefString& source,
                                     int line) {
  const std::string text = message.ToString();
  if (text.rfind(kTestPrefix, 0) == 0) {
    g_test_output += text + "\n";
    LOG(WARNING) << text;
  } else if (level >= LOGSEVERITY_WARNING) {
    LOG(WARNING) << "palette: " << text;
  }
  return false;
}

bool PaletteWindow::OnQuery(CefRefPtr<CefBrowser> browser,
                            CefRefPtr<CefFrame> frame,
                            int64_t query_id,
                            const CefString& request,
                            bool persistent,
                            CefRefPtr<Callback> callback) {
  if (!frame->IsMain() || InternalPageHost(frame->GetURL().ToString()) != kPaletteHost) {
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
  if (msg->GetType("v") != VTYPE_INT || msg->GetInt("v") != 1 ||
      msg->GetType("cmd") != VTYPE_STRING) {
    callback->Failure(400, "invalid message");
    return true;
  }
  if (persistent) {
    callback->Failure(400, "the palette has no event subscription");
    return true;
  }
  const std::string cmd = msg->GetString("cmd").ToString();
  CefRefPtr<CefDictionaryValue> args = msg->GetType("args") == VTYPE_DICTIONARY
                                           ? msg->GetDictionary("args")
                                           : CefDictionaryValue::Create();
  if (cmd == "palette.close") {
    callback->Success("{\"ok\":true}");
    if (g_palette.get() == this) CloseCurrent();
    return true;
  }
  if (cmd == "palette.resize") {
    if (args->GetType("height") != VTYPE_INT) {
      callback->Failure(400, "expected {height: integer}");
      return true;
    }
    height_ = std::clamp(args->GetInt("height"), kMinHeight, kMaxHeight);
    if (window_ && !closing_) window_->SetBounds(BoundsForHeight(height_));
    callback->Success("{\"ok\":true}");
    return true;
  }
  if (cmd == "palette.list") page_ready_ = true;
  // Everything else acts in (or reads from) the window that opened us.
  if (closing_ || g_palette.get() != this) {
    callback->Failure(410, "the palette is closing");
    return true;
  }
  VeyraWindow::HandlePaletteQuery(options_.opener_window_id, cmd, args, callback);
  return true;
}

}  // namespace veyra
