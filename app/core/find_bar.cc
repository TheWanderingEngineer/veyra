#include "app/core/find_bar.h"

#include <algorithm>

#include "app/core/ui_scheme.h"
#include "app/core/veyra_window.h"
#include "app/features/taskmanager/process_report.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_parser.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra {
namespace {

constexpr char kFindBarHost[] = "findbar";
constexpr char kFindBarUrl[] = "veyra://findbar/";
constexpr size_t kMaxQueryBytes = 16 * 1024;
constexpr int kVkEscape = 0x1B;

bool IsDark(const std::string& theme, CefRefPtr<CefRequestContext> context) {
  if (theme == "dark") return true;
  if (theme == "light") return false;
  // "system": Chromium's color mode of the context follows the OS unless the
  // profile forces one.
  if (!context) context = CefRequestContext::GetGlobalContext();
  return context && context->GetChromeColorSchemeMode() == CEF_COLOR_VARIANT_DARK;
}

// The card's colors before and around the page (tokens.css --surface and
// --border-strong over it; private.css for private windows), ARGB. Measured
// with tools/design/chrome_colors.mjs ("card").
struct Style {
  uint32_t background;
  uint32_t border;
};
Style StyleFor(bool dark, bool is_private) {
  if (is_private) return dark ? Style{0xFF251731, 0xFF4A3C56} : Style{0xFFFCF9FF, 0xFFD5CBDE};
  return dark ? Style{0xFF1B1A24, 0xFF3A3941} : Style{0xFFFFFFFF, 0xFFDCDCDD};
}

}  // namespace

// static
CefRefPtr<FindBar> FindBar::Create(int window_id, const platform::TabContainer& tabs,
                                   CefRefPtr<CefRequestContext> context, bool is_private) {
  std::unique_ptr<platform::PageOverlay> overlay = platform::PageOverlay::Create(tabs);
  if (!overlay) return nullptr;
  return new FindBar(window_id, std::move(overlay), context, is_private);
}

FindBar::FindBar(int window_id, std::unique_ptr<platform::PageOverlay> overlay,
                 CefRefPtr<CefRequestContext> context, bool is_private)
    : window_id_(window_id), overlay_(std::move(overlay)), context_(context), is_private_(is_private) {
  router_ = CefMessageRouterBrowserSide::Create(UiBridgeConfig());
  router_->AddHandler(this, /*first=*/true);
}

void FindBar::CreateBrowser() {
  if (browser_ || creating_ || closing_ || !overlay_) return;
  CefWindowInfo info;
  overlay_->ConfigureBrowser(info);
  info.runtime_style = CEF_RUNTIME_STYLE_ALLOY;
  CefBrowserSettings settings;
  const Style style = StyleFor(IsDark(contents_.theme, context_), is_private_);
  settings.background_color = style.background;  // No white flash in dark themes.
  creating_ = CefBrowserHost::CreateBrowser(info, this, kFindBarUrl, settings, nullptr, context_);
  if (!creating_) LOG(ERROR) << "find bar: CreateBrowser failed";
}

void FindBar::Show(const CefRect& bounds_px, const Contents& contents) {
  CEF_REQUIRE_UI_THREAD();
  if (closing_ || !overlay_) return;
  // Shown already with the same contents (a relayout, a tab switch to
  // itself): only the place may change.
  const bool same = shown_ && !contents.focus && contents.tab_id == contents_.tab_id &&
                    contents.text == contents_.text && contents.counter == contents_.counter &&
                    contents.warn == contents_.warn && contents.theme == contents_.theme &&
                    contents.finish.name == contents_.finish.name &&
                    contents.finish.params == contents_.finish.params;
  if (same) {
    SetBounds(bounds_px);
    return;
  }
  contents_ = contents;
  shown_ = true;
  focus_pending_ = focus_pending_ || contents.focus;
  SetBounds(bounds_px);
  ApplyStyle();
  if (!browser_) {
    CreateBrowser();  // Reveal() once the page subscribes.
    return;
  }
  if (!subscription_) return;  // Loading (again): Reveal() follows.
  Push();
  Reveal();
}

void FindBar::Update(const Contents& contents) {
  if (closing_) return;
  const bool focus = contents.focus;
  contents_ = contents;
  contents_.focus = false;
  if (focus) focus_pending_ = true;
  Push();
  if (focus && shown_) Reveal();
}

void FindBar::Hide() {
  shown_ = false;
  focus_pending_ = false;
  if (overlay_) overlay_->SetVisible(false);
}

void FindBar::SetBounds(const CefRect& bounds_px) {
  bounds_px_ = bounds_px;
  if (overlay_ && !bounds_px.IsEmpty()) overlay_->SetBounds(bounds_px);
}

bool FindBar::TryClose() {
  closing_ = true;
  shown_ = false;
  if (overlay_) overlay_->SetVisible(false);
  if (!browser_) return !creating_;
  return browser_->GetHost()->TryCloseBrowser();
}

bool FindBar::IsVisible() const { return shown_ && subscription_ && overlay_ && overlay_->IsVisible(); }

bool FindBar::HasKeyboardFocus() const { return overlay_ && overlay_->HasKeyboardFocus(); }

void FindBar::ApplyStyle() {
  if (!overlay_) return;
  const bool dark = IsDark(contents_.theme, context_);
  const Style style = StyleFor(dark, is_private_);
  overlay_->SetStyle(style.border, style.background, dark);
}

void FindBar::Push() {
  if (!subscription_) return;
  CefRefPtr<CefDictionaryValue> data = CefDictionaryValue::Create();
  data->SetInt("seq", ++seq_);
  data->SetInt("tab", contents_.tab_id);
  data->SetString("text", contents_.text);
  data->SetString("counter", contents_.counter);
  data->SetBool("warn", contents_.warn);
  data->SetBool("focus", focus_pending_ && shown_);
  data->SetString("theme", contents_.theme);
  data->SetString("finish", contents_.finish.name);
  CefRefPtr<CefDictionaryValue> params = CefDictionaryValue::Create();
  for (const auto& [name, value] : contents_.finish.params) params->SetInt(name, value);
  data->SetDictionary("params", params);
  data->SetBool("private", is_private_);
#if defined(OS_MAC)
  data->SetBool("mac", true);
#else
  data->SetBool("mac", false);
#endif
  CefRefPtr<CefDictionaryValue> event = CefDictionaryValue::Create();
  event->SetString("event", "findbar.state");
  event->SetDictionary("data", data);
  CefRefPtr<CefValue> value = CefValue::Create();
  value->SetDictionary(event);
  subscription_->Success(CefWriteJSON(value, JSON_WRITER_DEFAULT));
}

void FindBar::Reveal() {
  if (!shown_ || !subscription_ || !overlay_ || closing_) return;
  overlay_->SetVisible(true);
  if (focus_pending_ && browser_) {
    focus_pending_ = false;
    // The keys go to the bar's page view (it becomes the window's first
    // responder, as a tab's page does); the page focuses its field.
    browser_->GetHost()->SetFocus(true);
  }
}

bool FindBar::OnProcessMessageReceived(CefRefPtr<CefBrowser> browser,
                                       CefRefPtr<CefFrame> frame,
                                       CefProcessId source_process,
                                       CefRefPtr<CefProcessMessage> message) {
  if (source_process == PID_RENDERER && process_report::HandleReply(browser, frame, message)) return true;
  return router_->OnProcessMessageReceived(browser, frame, source_process, message);
}

void FindBar::OnAfterCreated(CefRefPtr<CefBrowser> browser) {
  creating_ = false;
  browser_ = browser;
  process_report::RegisterUiBrowser(browser, "Find bar");  // MEM-007
  if (closing_) browser->GetHost()->CloseBrowser(true);
}

bool FindBar::DoClose(CefRefPtr<CefBrowser> browser) {
  // The window is closing: the standard flow (the window closes anyway).
  // Otherwise returning false would send a close request to the browser
  // window, so the bar's own view goes instead (CEF then calls
  // OnBeforeClose), like a single tab (VeyraWindow::DoClose).
  if (closing_) return false;
  CefPostTask(TID_UI, base::BindOnce(&platform::DestroyTabWindow, browser->GetHost()->GetWindowHandle()));
  return true;
}

void FindBar::OnBeforeClose(CefRefPtr<CefBrowser> browser) {
  process_report::UnregisterUiBrowser(browser);
  router_->OnBeforeClose(browser);
  browser_ = nullptr;
  creating_ = false;
  subscription_ = nullptr;
  if (overlay_) overlay_->SetVisible(false);
  if (VeyraWindow* window = VeyraWindow::FromId(window_id_)) window->OnFindBarClosed();
}

bool FindBar::OnBeforeBrowse(CefRefPtr<CefBrowser> browser,
                             CefRefPtr<CefFrame> frame,
                             CefRefPtr<CefRequest> request,
                             bool user_gesture,
                             bool is_redirect) {
  router_->OnBeforeBrowse(browser, frame);
  // The bar only ever shows its own page (no subframes, no navigation).
  return !frame->IsMain() || is_redirect || InternalPageHost(request->GetURL().ToString()) != kFindBarHost;
}

void FindBar::OnRenderProcessTerminated(CefRefPtr<CefBrowser> browser,
                                        TerminationStatus status,
                                        int error_code,
                                        const CefString& error_string) {
  router_->OnRenderProcessTerminated(browser);
  subscription_ = nullptr;
  if (overlay_) overlay_->SetVisible(false);
  LOG(WARNING) << "find bar: renderer ended (" << static_cast<int>(status) << ")";
  // Loads again; the bar comes back when the page subscribes (if shown).
  CefPostTask(TID_UI, base::BindOnce(
                          [](CefRefPtr<FindBar> self) {
                            if (self->browser_ && !self->closing_) self->browser_->Reload();
                          },
                          CefRefPtr<FindBar>(this)));
}

bool FindBar::OnPreKeyEvent(CefRefPtr<CefBrowser> browser,
                            const CefKeyEvent& event,
                            CefEventHandle os_event,
                            bool* is_keyboard_shortcut) {
  VeyraWindow* window = VeyraWindow::FromId(window_id_);
  if (!window) return false;
  if (event.type == KEYEVENT_RAWKEYDOWN && event.windows_key_code == kVkEscape &&
      (event.modifiers & (EVENTFLAG_SHIFT_DOWN | EVENTFLAG_CONTROL_DOWN | EVENTFLAG_ALT_DOWN |
                          EVENTFLAG_COMMAND_DOWN)) == 0) {
    window->CloseFindBar(/*focus_page=*/true);
    return true;
  }
  return window->OnFindBarKey(event, /*pre=*/true, is_keyboard_shortcut);
}

bool FindBar::OnKeyEvent(CefRefPtr<CefBrowser> browser, const CefKeyEvent& event,
                         CefEventHandle os_event) {
  VeyraWindow* window = VeyraWindow::FromId(window_id_);
  return window && window->OnFindBarKey(event, /*pre=*/false, nullptr);
}

bool FindBar::OnConsoleMessage(CefRefPtr<CefBrowser> browser,
                               cef_log_severity_t level,
                               const CefString& message,
                               const CefString& source,
                               int line) {
  if (level >= LOGSEVERITY_WARNING) LOG(WARNING) << "find bar: " << message.ToString();
  return false;
}

bool FindBar::OnQuery(CefRefPtr<CefBrowser> browser,
                      CefRefPtr<CefFrame> frame,
                      int64_t query_id,
                      const CefString& request,
                      bool persistent,
                      CefRefPtr<Callback> callback) {
  if (!frame->IsMain() || InternalPageHost(frame->GetURL().ToString()) != kFindBarHost) {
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
  if (msg->GetType("v") != VTYPE_INT || msg->GetInt("v") != 1 || msg->GetType("cmd") != VTYPE_STRING) {
    callback->Failure(400, "invalid message");
    return true;
  }
  const std::string cmd = msg->GetString("cmd").ToString();
  CefRefPtr<CefDictionaryValue> args =
      msg->GetType("args") == VTYPE_DICTIONARY ? msg->GetDictionary("args") : CefDictionaryValue::Create();
  if (cmd == "events.subscribe") {
    if (!persistent) {
      callback->Failure(400, "events.subscribe must be persistent");
      return true;
    }
    // The page is loaded and listens: show what it should show.
    subscription_ = callback;
    subscription_id_ = query_id;
    ApplyStyle();
    Push();
    Reveal();
    return true;
  }
  if (persistent) {
    callback->Failure(400, "only events.subscribe is persistent");
    return true;
  }
  VeyraWindow* window = VeyraWindow::FromId(window_id_);
  if (!window || closing_) {
    callback->Failure(410, "the window is closing");
    return true;
  }
  const std::string error = window->OnFindBarCommand(cmd, args);
  if (error.empty()) {
    callback->Success("{\"ok\":true}");
  } else {
    callback->Failure(error.rfind("unknown", 0) == 0 ? 404 : 400, error);
  }
  return true;
}

void FindBar::OnQueryCanceled(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, int64_t query_id) {
  if (query_id == subscription_id_) subscription_ = nullptr;
}

}  // namespace veyra
