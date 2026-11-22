#include "app/core/profile_picker.h"

#include <algorithm>
#include <fstream>
#include <iterator>

#include "app/core/internal_pages.h"
#include "app/core/profile_hub.h"
#include "app/core/ui_scheme.h"
#include "app/core/veyra_window.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_image.h"
#include "include/cef_parser.h"
#include "include/views/cef_display.h"
#include "include/views/cef_fill_layout.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra {
namespace {

constexpr char kPickerUrl[] = "veyra://profiles/";
constexpr char kPickerHost[] = "profiles";
constexpr size_t kMaxQueryBytes = 64 * 1024;

CefRefPtr<ProfilePicker> g_picker;

// The Fold mark, as for browser windows (resources/icons).
CefRefPtr<CefImage> LoadPickerIcon() {
  CefRefPtr<CefImage> image = CefImage::CreateImage();
  const std::string dir = AppResourceDir() + "/icons/";
  for (const auto& [scale, name] :
       {std::pair<float, const char*>{1.0f, "icon-16.png"}, {2.0f, "icon-32.png"}}) {
    std::ifstream in(dir + name, std::ios::binary);
    if (!in) continue;
    const std::string bytes((std::istreambuf_iterator<char>(in)),
                            std::istreambuf_iterator<char>());
    image->AddPNG(scale, bytes.data(), bytes.size());
  }
  return image->IsEmpty() ? nullptr : image;
}

}  // namespace

// static
void ProfilePicker::Show() {
  CEF_REQUIRE_UI_THREAD();
  if (g_picker) {
    if (g_picker->window_) g_picker->window_->Activate();
    return;
  }
  g_picker = new ProfilePicker();
  CefWindow::CreateTopLevelWindow(g_picker);
}

// static
bool ProfilePicker::IsOpen() { return g_picker != nullptr; }

// static
void ProfilePicker::CloseCurrent() {
  if (g_picker && g_picker->window_ && !g_picker->closing_) {
    g_picker->closing_ = true;
    g_picker->window_->Close();
  }
}

// static
void ProfilePicker::OnProfilesChanged() {
  if (!g_picker || !g_picker->events_callback_) return;
  g_picker->events_callback_->Success(
      "{\"event\":\"profiles.changed\",\"data\":{}}");
}

ProfilePicker::ProfilePicker() {
  router_ = CefMessageRouterBrowserSide::Create(UiBridgeConfig());
  router_->AddHandler(this, /*first=*/true);
}

void ProfilePicker::OnWindowCreated(CefRefPtr<CefWindow> window) {
  window_ = window;
  window_->SetTitle("Choose a profile - Veyra");
  if (CefRefPtr<CefImage> icon = LoadPickerIcon()) window_->SetWindowIcon(icon);
  window_->SetToFillLayout();
  view_ = CefBrowserView::CreateBrowserView(this, kPickerUrl, CefBrowserSettings(),
                                            nullptr, nullptr, this);
  window_->AddChildView(view_);
  window_->Show();
  view_->RequestFocus();
}

void ProfilePicker::OnWindowDestroyed(CefRefPtr<CefWindow> window) {
  router_->RemoveHandler(this);
  events_callback_ = nullptr;
  view_ = nullptr;
  window_ = nullptr;
  if (g_picker.get() == this) g_picker = nullptr;
  // Closed without choosing (and no browser window): the app quits.
  VeyraWindow::QuitIfIdle();
}

bool ProfilePicker::CanClose(CefRefPtr<CefWindow> window) {
  closing_ = true;
  return !browser_ || browser_->GetHost()->TryCloseBrowser();
}

CefRect ProfilePicker::GetInitialBounds(CefRefPtr<CefWindow> window) {
  CefRefPtr<CefDisplay> display = CefDisplay::GetPrimaryDisplay();
  const CefRect area = display ? display->GetWorkArea() : CefRect(0, 0, 1366, 768);
  const int width = std::min(480, area.width - 40);
  const int height = std::min(560, area.height - 40);
  return CefRect(area.x + (area.width - width) / 2,
                 area.y + (area.height - height) / 2, width, height);
}

void ProfilePicker::OnBrowserCreated(CefRefPtr<CefBrowserView> browser_view,
                                     CefRefPtr<CefBrowser> browser) {
  browser_ = browser;
}

bool ProfilePicker::OnProcessMessageReceived(CefRefPtr<CefBrowser> browser,
                                             CefRefPtr<CefFrame> frame,
                                             CefProcessId source_process,
                                             CefRefPtr<CefProcessMessage> message) {
  return router_->OnProcessMessageReceived(browser, frame, source_process, message);
}

void ProfilePicker::OnBeforeClose(CefRefPtr<CefBrowser> browser) {
  router_->OnBeforeClose(browser);
  browser_ = nullptr;
  if (window_) window_->Close();
}

bool ProfilePicker::OnBeforeBrowse(CefRefPtr<CefBrowser> browser,
                                   CefRefPtr<CefFrame> frame,
                                   CefRefPtr<CefRequest> request,
                                   bool user_gesture,
                                   bool is_redirect) {
  router_->OnBeforeBrowse(browser, frame);
  // The picker only ever shows its own page.
  return !frame->IsMain() ||
         InternalPageHost(request->GetURL().ToString()) != kPickerHost;
}

void ProfilePicker::OnRenderProcessTerminated(CefRefPtr<CefBrowser> browser,
                                              TerminationStatus status,
                                              int error_code,
                                              const CefString& error_string) {
  router_->OnRenderProcessTerminated(browser);
  browser->Reload();
}

bool ProfilePicker::OnQuery(CefRefPtr<CefBrowser> browser,
                            CefRefPtr<CefFrame> frame,
                            int64_t query_id,
                            const CefString& request,
                            bool persistent,
                            CefRefPtr<Callback> callback) {
  if (!frame->IsMain() ||
      InternalPageHost(frame->GetURL().ToString()) != kPickerHost) {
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
  const std::string cmd = msg->GetString("cmd").ToString();
  CefRefPtr<CefDictionaryValue> args =
      msg->GetType("args") == VTYPE_DICTIONARY ? msg->GetDictionary("args")
                                               : CefDictionaryValue::Create();
  if (cmd == "events.subscribe") {
    if (!persistent) {
      callback->Failure(400, "events.subscribe must be persistent");
      return true;
    }
    events_callback_ = callback;
    events_query_id_ = query_id;
    return true;
  }
  if (persistent) {
    callback->Failure(400, "only events.subscribe may be persistent");
    return true;
  }
  if (cmd.rfind("profiles.", 0) != 0) {
    callback->Failure(404, "unknown command");  // No profile here (theme etc.).
    return true;
  }
  if (!ProfileHub::AllowCommandFromPage(kPickerHost, cmd)) {
    callback->Failure(403, "forbidden");
    return true;
  }
  ProfileHub::Get().HandleCommand(cmd, args, /*caller=*/nullptr, callback,
                                  []() { ProfilePicker::CloseCurrent(); });
  return true;
}

void ProfilePicker::OnQueryCanceled(CefRefPtr<CefBrowser> browser,
                                    CefRefPtr<CefFrame> frame,
                                    int64_t query_id) {
  if (query_id == events_query_id_) {
    events_callback_ = nullptr;
    events_query_id_ = 0;
  }
}

}  // namespace veyra
