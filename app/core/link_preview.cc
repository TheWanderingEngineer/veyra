#include "app/core/link_preview.h"

#include <algorithm>
#include <atomic>
#include <cmath>

#include "app/core/internal_pages.h"
#include "app/core/tab_browser.h"
#include "app/core/ui_scheme.h"
#include "app/core/veyra_window.h"
#include "app/core/window_layout.h"
#include "app/platform/split_host.h"
#include "app/platform/tab_host.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_parser.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra {
namespace {

constexpr char kPreviewHost[] = "preview";
constexpr char kPreviewUrl[] = "veyra://preview/";
constexpr size_t kMaxQueryBytes = 16 * 1024;
constexpr int kVkEscape = 0x1B;
constexpr int kVkW = 'W';
// The card's close animation (ui/src/pages/preview) plus a margin: the
// browsers close then even if the page never says it is done.
constexpr int kCloseFallbackMs = 450;

std::atomic<int> g_live_browsers{0};

bool IsWebUrl(const std::string& url) { return url.rfind("https://", 0) == 0 || url.rfind("http://", 0) == 0; }

std::string SiteOf(const std::string& url) {
  CefURLParts parts;
  if (!CefParseURL(url, parts)) return url;
  std::string host = CefString(&parts.host).ToString();
  if (host.rfind("www.", 0) == 0) host = host.substr(4);
  return host;
}

}  // namespace

LinkPreview::LinkPreview(VeyraWindow* window, int opener_tab, const std::string& url, const Look& look)
    : window_id_(window->window_id_), opener_tab_(opener_tab), url_(url), look_(look) {
  router_ = CefMessageRouterBrowserSide::Create(UiBridgeConfig());
  router_->AddHandler(this, /*first=*/true);
  window_requests_ = window;
}

// static
int LinkPreview::LiveBrowsers() { return g_live_browsers.load(); }

VeyraWindow* LinkPreview::Window() const { return VeyraWindow::FromId(window_id_); }

bool LinkPreview::IsPreviewBrowser(CefRefPtr<CefBrowser> browser) const {
  return IsChrome(browser) || IsPage(browser);
}

bool LinkPreview::Start() {
  CEF_REQUIRE_UI_THREAD();
  VeyraWindow* window = Window();
  if (!window || !window->tab_container_ || !window->window_ || !IsWebUrl(url_)) return false;
  const platform::TabContainer& container = *window->tab_container_;
  // The card's chrome: Alloy style, hidden until its page is ready (no flash).
  CefWindowInfo info;
  platform::ConfigureTabWindow(info, container, /*visible=*/false);
  info.runtime_style = CEF_RUNTIME_STYLE_ALLOY;
  CefBrowserSettings chrome_settings;
  chrome_settings.background_color = window->chrome_bg_;
  // Synchronous (Alloy style, UI thread): OnAfterCreated knows it is the card.
  creating_chrome_ = true;
  CefRefPtr<CefBrowser> chrome =
      CefBrowserHost::CreateBrowserSync(info, this, kPreviewUrl, chrome_settings, nullptr, window->request_context_);
  creating_chrome_ = false;
  if (!chrome) {
    LOG(ERROR) << "link preview: the card could not be created";
    return false;
  }
  // The page: like a tab of this window (same profile and kind), hidden until the card has opened.
  TabBrowserParams params;
  params.window = window->window_;
  params.container = &container;
  params.visible = false;
  params.style = window->alloy_tabs_ ? CEF_RUNTIME_STYLE_ALLOY : CEF_RUNTIME_STYLE_CHROME;
  params.client = this;
  params.url = url_;
  params.context = window->request_context_;
  // Shields' per-tab renderer data (scriptlets), as for a tab.
  CefRefPtr<CefDictionaryValue> extra_info = CefDictionaryValue::Create();
  const bool is_private = window->is_private_;
  window->Features().ForEach([&](Feature& f) { f.AddTabExtraInfo(is_private, extra_info); });
  params.extra_info = extra_info;
  if (!CreateTabBrowser(std::move(params))) {
    LOG(ERROR) << "link preview: the page could not be created";
    Close(false);
    return false;
  }
  ++creating_;
  return true;
}

void LinkPreview::Layout() {
  VeyraWindow* window = Window();
  if (!window || !window->tab_container_ || phase_ == Phase::kClosed) return;
  const CefSize size = window->tab_container_->size();
  if (size.width <= 0 || size.height <= 0) return;
  const float scale = window->DeviceScale();
  if (chrome_ && chrome_shown_) {
    const CefWindowHandle h = chrome_->GetHost()->GetWindowHandle();
    platform::SetTabWindowRect(h, CefRect(0, 0, size.width, size.height));
    platform::RaiseTabWindow(h);
  }
  if (page_ && phase_ == Phase::kOpen) {
    const window::PreviewGeometry g = window::LayoutPreview(static_cast<int>(std::lround(size.width / scale)),
                                                            static_cast<int>(std::lround(size.height / scale)));
    auto px = [scale](int v) { return static_cast<int>(std::lround(v * scale)); };
    const CefWindowHandle h = page_->GetHost()->GetWindowHandle();
    platform::SetTabWindowRect(h, CefRect(px(g.page.x), px(g.page.y), px(g.page.width), px(g.page.height)));
    platform::SetTabWindowBottomRadius(h, px(radius_dip_));  // The card's inner corner.
    platform::RaiseTabWindow(h);
  }
  Push();
}

void LinkPreview::SetSnapshot(std::string data_url) {
  if (snapshot_set_) return;
  snapshot_set_ = true;
  snapshot_ = std::move(data_url);
  MaybeShowChrome();
}

void LinkPreview::MaybeShowChrome() {
  if (chrome_shown_ || !chrome_ || !subscription_ || !snapshot_set_ || phase_ != Phase::kOpening) return;
  chrome_shown_ = true;
  Push();  // The picture first: the card's page paints it before it shows.
  Layout();
  // The window's own tab windows (macOS Chrome-style tabs lie above the
  // container) step aside while the card shows: the picture stands in.
  if (VeyraWindow* window = Window()) window->LayoutLinkPreview();
}

void LinkPreview::Reveal() {
  if (phase_ != Phase::kOpening || !page_) return;
  phase_ = Phase::kOpen;
  Layout();
  page_->GetHost()->SetFocus(true);
  platform::FocusTabWindow(page_->GetHost()->GetWindowHandle());
}

void LinkPreview::Close(bool animate) {
  if (phase_ == Phase::kClosing || phase_ == Phase::kClosed) {
    if (!animate && phase_ == Phase::kClosing) Finish();
    return;
  }
  phase_ = Phase::kClosing;
  if (page_) {
    platform::SetTabWindowVisible(page_->GetHost()->GetWindowHandle(), false, CefSize());
  }
  if (!animate || !subscription_ || !chrome_shown_) {
    Finish();
    return;
  }
  Push();  // The card animates away, then says preview.closed.
  const int seq = ++close_seq_;
  CefPostDelayedTask(TID_UI, base::BindOnce(
                                 [](CefRefPtr<LinkPreview> self, int seq) {
                                   if (self->close_seq_ == seq && self->phase_ == Phase::kClosing) self->Finish();
                                 },
                                 CefRefPtr<LinkPreview>(this), seq),
                     kCloseFallbackMs);
}

void LinkPreview::Finish() {
  if (phase_ == Phase::kClosed) return;
  phase_ = Phase::kClosed;
  ++close_seq_;
  subscription_ = nullptr;
  for (CefRefPtr<CefBrowser> b : {page_, chrome_}) {
    if (!b) continue;
    platform::SetTabWindowVisible(b->GetHost()->GetWindowHandle(), false, CefSize());
    b->GetHost()->CloseBrowser(true);
  }
  if (VeyraWindow* window = Window()) window->OnLinkPreviewFinished(this);
}

bool LinkPreview::TryClose() {
  if (phase_ != Phase::kClosed) Close(false);
  return live_ == 0 && creating_ == 0;
}

void LinkPreview::Push() {
  if (!subscription_) return;
  VeyraWindow* window = Window();
  CefRefPtr<CefDictionaryValue> data = CefDictionaryValue::Create();
  data->SetInt("seq", ++seq_);
  data->SetString("phase", phase_ == Phase::kOpening ? (chrome_shown_ ? "opening" : "loading")
                           : phase_ == Phase::kOpen  ? "open"
                                                     : "closing");
  data->SetString("url", url_);
  data->SetString("site", SiteOf(url_));
  data->SetString("title", title_);
  data->SetBool("loading", loading_);
  data->SetString("snapshot", snapshot_);
  data->SetString("theme", look_.theme);
  data->SetString("finish", look_.finish.name);
  CefRefPtr<CefDictionaryValue> params = CefDictionaryValue::Create();
  for (const auto& [name, value] : look_.finish.params) params->SetInt(name, value);
  data->SetDictionary("params", params);
  data->SetBool("private", look_.is_private);
  bool can_split = false;
  if (window && window->tab_container_) {
    const CefSize size = window->tab_container_->size();
    const float scale = window->DeviceScale();
    const window::PreviewGeometry g = window::LayoutPreview(static_cast<int>(std::lround(size.width / scale)),
                                                            static_cast<int>(std::lround(size.height / scale)));
    CefRefPtr<CefDictionaryValue> card = CefDictionaryValue::Create();
    card->SetInt("x", g.card.x);
    card->SetInt("y", g.card.y);
    card->SetInt("width", g.card.width);
    card->SetInt("height", g.card.height);
    card->SetInt("header", window::kPreviewHeaderDip);
    data->SetDictionary("card", card);
    const tabs::TabEntry* opener = window->strip_.Find(opener_tab_);
    can_split = opener && !opener->pinned;
  }
  data->SetBool("canSplit", can_split);
  CefRefPtr<CefDictionaryValue> event = CefDictionaryValue::Create();
  event->SetString("event", "preview.state");
  event->SetDictionary("data", data);
  CefRefPtr<CefValue> value = CefValue::Create();
  value->SetDictionary(event);
  subscription_->Success(CefWriteJSON(value, JSON_WRITER_DEFAULT));
}

// ---------------------------------------------------------------------------
// CefClient

CefRefPtr<CefDownloadHandler> LinkPreview::GetDownloadHandler() {
  VeyraWindow* window = Window();
  return window ? window->GetDownloadHandler() : nullptr;
}

CefRefPtr<CefContextMenuHandler> LinkPreview::GetContextMenuHandler() {
  // The page's menu without the items that reach Google (the window's rules).
  VeyraWindow* window = Window();
  return window ? window->GetContextMenuHandler() : nullptr;
}

CefRefPtr<CefDialogHandler> LinkPreview::GetDialogHandler() {
  VeyraWindow* window = Window();
  return window ? window->GetDialogHandler() : nullptr;
}

bool LinkPreview::OnProcessMessageReceived(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                                           CefProcessId source_process, CefRefPtr<CefProcessMessage> message) {
  if (!IsChrome(browser)) return false;  // The page's renderer has nothing to say here.
  return router_->OnProcessMessageReceived(browser, frame, source_process, message);
}

// ---------------------------------------------------------------------------
// CefLifeSpanHandler

bool LinkPreview::OnBeforePopup(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, int popup_id,
                                const CefString& target_url, const CefString& target_frame_name,
                                CefLifeSpanHandler::WindowOpenDisposition target_disposition, bool user_gesture,
                                const CefPopupFeatures& popup_features, CefWindowInfo& window_info,
                                CefRefPtr<CefClient>& client, CefBrowserSettings& settings,
                                CefRefPtr<CefDictionaryValue>& extra_info, bool* no_javascript_access) {
  if (!IsPage(browser)) return true;  // The card never opens anything.
  VeyraWindow* window = Window();
  const std::string url = target_url.ToString();
  if (!window || url.empty() || IsVeyraUrl(url)) return true;
  // Pop-ups and new-tab links of the previewed page become normal tabs; a
  // foreground one ends the preview (the user goes there).
  const bool background = target_disposition == CEF_WOD_NEW_BACKGROUND_TAB;
  if (!background) Close(false);
  window->OpenChildTab(opener_tab_, url, !background);
  return true;
}

void LinkPreview::OnAfterCreated(CefRefPtr<CefBrowser> browser) {
  CEF_REQUIRE_UI_THREAD();
  ++live_;
  ++g_live_browsers;
  if (creating_chrome_) {
    chrome_ = browser;
    chrome_id_ = browser->GetIdentifier();
  } else {
    creating_ = std::max(0, creating_ - 1);
    page_ = browser;
    page_id_ = browser->GetIdentifier();
  }
  if (phase_ == Phase::kClosed) {
    platform::SetTabWindowVisible(browser->GetHost()->GetWindowHandle(), false, CefSize());
    browser->GetHost()->CloseBrowser(true);
    return;
  }
  // CEF shows a Chrome-style child window right after this call; hide it
  // again until the card has opened (as VeyraWindow does for background tabs).
  if (IsPage(browser) && phase_ == Phase::kOpening) {
    CefPostTask(TID_UI, base::BindOnce(
                            [](CefRefPtr<LinkPreview> self) {
                              if (self->page_ && self->phase_ == Phase::kOpening) {
                                platform::SetTabWindowVisible(self->page_->GetHost()->GetWindowHandle(), false,
                                                              CefSize());
                              }
                            },
                            CefRefPtr<LinkPreview>(this)));
  }
  MaybeShowChrome();
}

bool LinkPreview::DoClose(CefRefPtr<CefBrowser> browser) {
  // The window is closing: the standard flow. Otherwise like a tab's window
  // (VeyraWindow::DoClose): destroying it closes the browser (OnBeforeClose).
  if (VeyraWindow* window = Window(); window && window->closing_) return false;
  CefPostTask(TID_UI, base::BindOnce(&platform::DestroyTabWindow, browser->GetHost()->GetWindowHandle()));
  return true;
}

void LinkPreview::OnBeforeClose(CefRefPtr<CefBrowser> browser) {
  router_->OnBeforeClose(browser);
  live_ = std::max(0, live_ - 1);
  --g_live_browsers;
  if (IsChrome(browser)) {
    chrome_ = nullptr;
    subscription_ = nullptr;
  }
  if (IsPage(browser)) page_ = nullptr;
  // Closed from outside (the page called window.close()): the preview ends.
  if (phase_ != Phase::kClosed) Close(false);
  if (live_ == 0 && creating_ == 0) {
    if (VeyraWindow* window = Window()) window->OnLinkPreviewGone(this);
  }
}

// ---------------------------------------------------------------------------
// CefRequestHandler

bool LinkPreview::OnBeforeBrowse(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                                 CefRefPtr<CefRequest> request, bool user_gesture, bool is_redirect) {
  const std::string url = request->GetURL().ToString();
  if (IsChrome(browser)) {
    router_->OnBeforeBrowse(browser, frame);
    // The card's page only ever shows itself.
    return !frame->IsMain() || is_redirect || InternalPageHost(url) != kPreviewHost;
  }
  // The previewed page: web content never opens internal pages (SEC-006).
  return IsVeyraUrl(url);
}

bool LinkPreview::OnOpenURLFromTab(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                                   const CefString& target_url,
                                   CefRequestHandler::WindowOpenDisposition target_disposition, bool user_gesture) {
  if (!IsPage(browser)) return true;
  VeyraWindow* window = Window();
  const std::string url = target_url.ToString();
  if (target_disposition == CEF_WOD_CURRENT_TAB || !window || url.empty()) return false;
  if (IsVeyraUrl(url)) return true;
  // Ctrl / Cmd / middle clicks: a tab of the window (a background one keeps the preview).
  const bool background = target_disposition == CEF_WOD_NEW_BACKGROUND_TAB;
  if (!background) Close(false);
  window->OpenChildTab(opener_tab_, url, !background);
  return true;
}

CefRefPtr<CefResourceRequestHandler> LinkPreview::GetResourceRequestHandler(
    CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, CefRefPtr<CefRequest> request, bool is_navigation,
    bool is_download, const CefString& request_initiator, bool& disable_default_handling) {
  // IO thread. The card's own page is an internal page, served like the find
  // bar's. The previewed page: the window's handler, like a tab's (Shields,
  // no web loads of veyra://, SEC-006).
  if (!browser || browser->GetIdentifier() != page_id_.load() || !window_requests_) return nullptr;
  return window_requests_->GetResourceRequestHandler(browser, frame, request, is_navigation, is_download,
                                                     request_initiator, disable_default_handling);
}

void LinkPreview::OnRenderProcessTerminated(CefRefPtr<CefBrowser> browser, TerminationStatus status,
                                            int error_code, const CefString& error_string) {
  if (IsChrome(browser)) router_->OnRenderProcessTerminated(browser);
  LOG(WARNING) << "link preview: renderer ended (" << static_cast<int>(status) << ")";
  // A crashed page or card: the preview goes (the link can be opened again).
  CefPostTask(TID_UI, base::BindOnce([](CefRefPtr<LinkPreview> self) { self->Close(false); },
                                     CefRefPtr<LinkPreview>(this)));
}

// ---------------------------------------------------------------------------
// Keys, title, address, loading

bool LinkPreview::OnPreKeyEvent(CefRefPtr<CefBrowser> browser, const CefKeyEvent& event, CefEventHandle os_event,
                                bool* is_keyboard_shortcut) {
  if (event.type != KEYEVENT_RAWKEYDOWN) return false;
  const uint32_t mods =
      event.modifiers & (EVENTFLAG_SHIFT_DOWN | EVENTFLAG_CONTROL_DOWN | EVENTFLAG_ALT_DOWN | EVENTFLAG_COMMAND_DOWN);
#if defined(OS_MAC)
  const uint32_t close_mod = EVENTFLAG_COMMAND_DOWN;
#else
  const uint32_t close_mod = EVENTFLAG_CONTROL_DOWN;
#endif
  if ((event.windows_key_code == kVkEscape && mods == 0) || (event.windows_key_code == kVkW && mods == close_mod)) {
    CefPostTask(TID_UI, base::BindOnce(
                            [](int window_id) {
                              if (VeyraWindow* w = VeyraWindow::FromId(window_id)) w->CloseLinkPreview(true);
                            },
                            window_id_));
    return true;
  }
  return false;
}

void LinkPreview::OnAddressChange(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, const CefString& url) {
  if (!IsPage(browser) || !frame->IsMain()) return;
  url_ = url.ToString();
  Push();
}

void LinkPreview::OnTitleChange(CefRefPtr<CefBrowser> browser, const CefString& title) {
  if (!IsPage(browser)) return;
  title_ = title.ToString().substr(0, 300);
  Push();
}

void LinkPreview::OnLoadingStateChange(CefRefPtr<CefBrowser> browser, bool is_loading, bool can_go_back,
                                       bool can_go_forward) {
  if (!IsPage(browser) || loading_ == is_loading) return;
  loading_ = is_loading;
  Push();
}

// ---------------------------------------------------------------------------
// The card's page (veyra://preview/)

bool LinkPreview::OnQuery(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, int64_t query_id,
                          const CefString& request, bool persistent, CefRefPtr<Callback> callback) {
  if (!IsChrome(browser) || !frame->IsMain() || InternalPageHost(frame->GetURL().ToString()) != kPreviewHost) {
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
  if (cmd == "events.subscribe") {
    if (!persistent) {
      callback->Failure(400, "events.subscribe must be persistent");
      return true;
    }
    subscription_ = callback;
    subscription_id_ = query_id;
    Push();
    MaybeShowChrome();
    return true;
  }
  if (persistent) {
    callback->Failure(400, "only events.subscribe is persistent");
    return true;
  }
  VeyraWindow* window = Window();
  if (!window || phase_ == Phase::kClosed) {
    callback->Failure(410, "the preview is closed");
    return true;
  }
  if (cmd == "preview.revealed") {
    // {radius}: the card's inner corner radius (CSS px), which the page's corners follow.
    CefRefPtr<CefDictionaryValue> args =
        msg->GetType("args") == VTYPE_DICTIONARY ? msg->GetDictionary("args") : nullptr;
    if (args && (args->GetType("radius") == VTYPE_INT || args->GetType("radius") == VTYPE_DOUBLE)) {
      const double r = args->GetType("radius") == VTYPE_INT ? args->GetInt("radius") : args->GetDouble("radius");
      if (std::isfinite(r)) radius_dip_ = std::clamp(static_cast<int>(std::lround(r)), 0, 32);
    }
    Reveal();
  } else if (cmd == "preview.close") {
    window->CloseLinkPreview(true);
  } else if (cmd == "preview.closed") {
    if (phase_ == Phase::kClosing) Finish();
  } else if (cmd == "preview.openTab" || cmd == "preview.openSplit") {
    window->OpenLinkPreviewAsTab(cmd == "preview.openSplit");
  } else {
    callback->Failure(404, "unknown command");
    return true;
  }
  callback->Success("{\"ok\":true}");
  return true;
}

void LinkPreview::OnQueryCanceled(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, int64_t query_id) {
  if (query_id == subscription_id_) subscription_ = nullptr;
}

}  // namespace veyra
