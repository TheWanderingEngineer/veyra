// The window side of the task manager (MEM-007: which browsers run where), the macOS menu bar (UI-051, OSM-001: the
// key window's state, its tabs, feature calls for the dynamic sections) and the commands nav.home and page.saveAs.
// Declared in one block of veyra_window.h. UI thread.
//
// Covers: MEM-007, UI-051, OSM-001

#include <fstream>
#include <memory>
#include <utility>

#include "app/core/devtools_call.h"
#include "app/core/internal_pages.h"
#include "app/core/profile_hub.h"
#include "app/core/veyra_window.h"
#include "app/services/util/utf8_path.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_command_ids.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra {
namespace {

// The most recently active window that is open (g_active_window's rule: highest activation number).
VeyraWindow* KeyWindow(std::vector<VeyraWindow*>& live, int64_t (*seq)(VeyraWindow*), bool (*open)(VeyraWindow*)) {
  VeyraWindow* best = nullptr;
  for (VeyraWindow* w : live) {
    if (open(w) && (!best || seq(w) > seq(best))) best = w;
  }
  return best;
}

bool IsWebUrl(const std::string& url) {
  return url.rfind("http://", 0) == 0 || url.rfind("https://", 0) == 0 || url.rfind("file://", 0) == 0;
}

// Collects a feature's one reply for CallFeatureInActiveWindow.
class MenuCallback : public CefMessageRouterBrowserSide::Callback {
 public:
  using Done = std::function<void(bool, const std::string&)>;
  explicit MenuCallback(Done done) : done_(std::move(done)) {}
  ~MenuCallback() override {
    if (done_) Deliver(false, std::string());
  }
  void Success(const CefString& response) override { Deliver(true, response.ToString()); }
  void Success(const void* data, size_t size) override {
    Deliver(true, std::string(static_cast<const char*>(data), size));
  }
  void Failure(int error_code, const CefString& error_message) override { Deliver(false, error_message.ToString()); }

 private:
  void Deliver(bool ok, std::string json) {
    if (!done_) return;
    Done done = std::move(done_);
    done_ = nullptr;
    // Never re-enter the caller from inside HandleCommand.
    CefPostTask(TID_UI, base::BindOnce([](Done d, bool o, std::string j) { d(o, j); }, std::move(done), ok,
                                       std::move(json)));
  }
  Done done_;
  IMPLEMENT_REFCOUNTING(MenuCallback);
};

// A file name for a saved page: its title without characters file systems refuse.
std::string SaveName(const std::string& title, const std::string& url) {
  std::string name = title.empty() ? url : title;
  std::string out;
  for (char c : name) {
    if (static_cast<unsigned char>(c) < 0x20 || std::string_view("<>:\"/\\|?*").find(c) != std::string_view::npos) {
      out += ' ';
    } else {
      out += c;
    }
    if (out.size() >= 120) break;
  }
  while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
  return (out.empty() ? std::string("Page") : out) + ".mhtml";
}

class SaveDialogCallback : public CefRunFileDialogCallback {
 public:
  explicit SaveDialogCallback(std::function<void(std::string)> done) : done_(std::move(done)) {}
  void OnFileDialogDismissed(const std::vector<CefString>& paths) override {
    if (done_) done_(paths.empty() ? std::string() : paths[0].ToString());
    done_ = nullptr;
  }

 private:
  std::function<void(std::string)> done_;
  IMPLEMENT_REFCOUNTING(SaveDialogCallback);
};

}  // namespace

// static
std::vector<VeyraWindow::PageBrowser> VeyraWindow::PageBrowsers() {
  CEF_REQUIRE_UI_THREAD();
  std::vector<PageBrowser> out;
  for (VeyraWindow* w : LiveWindows()) {
    if (w->ui_browser_) {
      PageBrowser p;
      p.browser = w->ui_browser_;
      p.window_id = w->window_id_;
      p.is_private = w->is_private_;
      p.title = "Sidebar";
      out.push_back(std::move(p));
    }
    for (const auto& t : w->tabs_) {
      if (!t->browser || t->closing) continue;
      PageBrowser p;
      p.browser = t->browser;
      p.is_tab = true;
      p.tab_id = t->id;
      p.window_id = w->window_id_;
      p.is_private = w->is_private_;
      p.active = t->id == w->active_tab_id_;
      p.can_go_back = t->can_go_back;
      p.can_go_forward = t->can_go_forward;
      p.title = t->display_title();
      p.url = t->url;
      p.favicon = t->favicon;
      out.push_back(std::move(p));
    }
  }
  return out;
}

// static
bool VeyraWindow::ActivateTabAnywhere(int tab_id) {
  CEF_REQUIRE_UI_THREAD();
  for (VeyraWindow* w : LiveWindows()) {
    if (!w->window_ || w->closing_) continue;
    Tab* t = w->FindTabById(tab_id);
    if (!t || t->closing) continue;
    if (w->window_->IsMinimized()) w->window_->Restore();
    w->window_->Activate();
    w->ActivateTab(tab_id);
    return true;
  }
  return false;
}

// static
bool VeyraWindow::MenuBarState(menubar::State* state, std::vector<MenuTab>* tabs) {
  CEF_REQUIRE_UI_THREAD();
  *state = menubar::State();
  if (tabs) tabs->clear();
  VeyraWindow* w = KeyWindow(
      LiveWindows(), [](VeyraWindow* v) { return v->last_active_seq_; },
      [](VeyraWindow* v) { return v->window_ && !v->closing_; });
  if (!w) return false;
  state->has_window = true;
  state->is_private = w->is_private_;
  state->sidebar_visible = !w->sidebar_hidden_ && !w->fullscreen_;
  state->fullscreen = w->fullscreen_ || w->window_->IsFullscreen();
  state->bookmarks_bar = w->BookmarksBarShown();
  state->focus_mode = w->focus_mode_;
  state->profile_id = w->profile_ ? w->profile_->id() : 0;
  for (const auto& t : w->tabs_) {
    if (t->closing) continue;
    ++state->tab_count;
    if (tabs) {
      tabs->push_back({t->id, menubar::MenuTitleForPage(t->display_title(), t->url), t->url, t->id == w->active_tab_id_});
    }
  }
  Tab* t = w->ActiveTab();
  if (t && !t->closing) {
    state->tab_pinned = t->pinned;
    state->tab_muted = t->muted;
    if (t->browser && !t->lazy) {
      state->has_tab = true;
      state->web_page = IsWebUrl(t->url);
      state->can_go_back = t->can_go_back;
      state->can_go_forward = t->can_go_forward;
      state->loading = t->loading;
      CefRefPtr<CefBrowserHost> host = t->browser->GetHost();
      state->can_zoom_in = host->CanZoom(CEF_ZOOM_COMMAND_IN);
      state->can_zoom_out = host->CanZoom(CEF_ZOOM_COMMAND_OUT);
      state->can_zoom_reset = host->CanZoom(CEF_ZOOM_COMMAND_RESET);
    }
  }
  return true;
}

// static
bool VeyraWindow::CallFeatureInActiveWindow(const std::string& cmd, CefRefPtr<CefDictionaryValue> args,
                                            std::function<void(bool ok, const std::string& json)> done) {
  CEF_REQUIRE_UI_THREAD();
  VeyraWindow* w = KeyWindow(
      LiveWindows(), [](VeyraWindow* v) { return v->last_active_seq_; },
      [](VeyraWindow* v) { return v->window_ && !v->closing_; });
  if (!w || !w->profile_) return false;
  Feature* feature = w->profile_->features().FindForCommand(cmd);
  if (!feature) return false;
  BridgeRequest request;
  request.cmd = cmd;
  request.args = args ? args : CefDictionaryValue::Create();
  request.page_host = "ui";  // As the window's sidebar asks (same rules for private windows).
  request.window_id = w->window_id_;
  request.is_private = w->is_private_;
  feature->HandleCommand(request, new MenuCallback(std::move(done)));
  return true;
}

// static
bool VeyraWindow::OpenInActiveWindow(const std::string& url, bool new_tab) {
  CEF_REQUIRE_UI_THREAD();
  VeyraWindow* w = KeyWindow(
      LiveWindows(), [](VeyraWindow* v) { return v->last_active_seq_; },
      [](VeyraWindow* v) { return v->window_ && !v->closing_; });
  if (!w || url.empty()) return false;
  Tab* t = w->ActiveTab();
  if (new_tab || !t || !t->browser || t->lazy) {
    w->NewTab(url, /*activate=*/true);
  } else {
    t->browser->GetMainFrame()->LoadURL(url);
  }
  w->window_->Activate();
  return true;
}

bool VeyraWindow::GoHome() {
  Tab* t = ActiveTab();
  if (!t || t->closing) return false;
  if (!t->browser || t->lazy) {
    NewTab(kNewTabPageUrl, /*activate=*/true);
  } else {
    t->browser->GetMainFrame()->LoadURL(kNewTabPageUrl);
  }
  FocusAddressField();
  return true;
}

bool VeyraWindow::SavePageAs() {
  Tab* t = ActiveTab();
  if (!t || !t->browser || t->lazy || t->closing || !IsWebUrl(t->url)) return false;
  CefRefPtr<CefBrowserHost> host = t->browser->GetHost();
  // Chrome-style tabs: Chrome's own Save Page dialog (complete page, HTML only or MHTML).
  if (host->CanExecuteChromeCommand(IDC_SAVE_PAGE)) {
    host->ExecuteChromeCommand(IDC_SAVE_PAGE, CEF_WOD_CURRENT_TAB);
    return true;
  }
  // Alloy tabs: the page as one MHTML file (Page.captureSnapshot), where the user picks.
  CefRefPtr<CefBrowser> browser = t->browser;
  const std::string name = SaveName(t->display_title(), t->url);
  const int window_id = window_id_;
  host->RunFileDialog(
      FILE_DIALOG_SAVE, "Save page as", name, {".mhtml"},
      new SaveDialogCallback([browser, window_id](std::string path) {
        if (path.empty() || !FromId(window_id)) return;
        CefRefPtr<CefDictionaryValue> params = CefDictionaryValue::Create();
        params->SetString("format", "mhtml");
        devtools::Call(browser, "Page.captureSnapshot", params, [path](CefRefPtr<CefDictionaryValue> result) {
          if (!result || result->GetType("data") != VTYPE_STRING) {
            LOG(WARNING) << "save page: the page could not be captured";
            return;
          }
          CefPostTask(TID_FILE_USER_VISIBLE, base::BindOnce(
                                                 [](std::string p, std::string data) {
                                                   std::ofstream out(PathFromUtf8(p), std::ios::binary | std::ios::trunc);
                                                   out.write(data.data(), static_cast<std::streamsize>(data.size()));
                                                   if (!out) LOG(WARNING) << "save page: could not write the file";
                                                 },
                                                 path, result->GetString("data").ToString()));
        });
      }));
  return true;
}

}  // namespace veyra
