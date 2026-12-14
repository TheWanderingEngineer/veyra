#include "app/core/extension_agent.h"

#include <utility>

#include "app/core/devtools_call.h"
#include "app/core/tab_browser.h"
#include "app/core/veyra_window.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra {
namespace {

constexpr char kExtensionsUrl[] = "chrome://extensions/";

bool IsExtensionsPage(const std::string& url) {
  return url.rfind("chrome://extensions/", 0) == 0 || url == "chrome://extensions";
}

}  // namespace

// static
CefRefPtr<ExtensionAgent> ExtensionAgent::Create(int window_id, const platform::TabContainer* container,
                                                 CefRefPtr<CefRequestContext> context) {
  if (!container || !platform::TabWindowsCanBeChromeStyle()) return nullptr;
  return new ExtensionAgent(window_id, container, context);
}

ExtensionAgent::ExtensionAgent(int window_id, const platform::TabContainer* container,
                               CefRefPtr<CefRequestContext> context)
    : window_id_(window_id), container_(container), context_(context) {}

void ExtensionAgent::Evaluate(const std::string& expression, int64_t timeout_ms, Done done) {
  CEF_REQUIRE_UI_THREAD();
  if (closing_) {
    if (done) done(nullptr, "the window is closing");
    return;
  }
  ++idle_generation_;  // Busy again: no idle close.
  queue_.push_back({next_id_++, expression, timeout_ms, std::move(done)});
  if (!browser_) {
    CreateBrowser();
    return;
  }
  Next();
}

void ExtensionAgent::CreateBrowser() {
  if (browser_ || creating_ || closing_ || !container_) return;
  // A hidden Chrome-style page in the tab container (macOS: in a hidden own
  // window over it, tab_browser.h).
  VeyraWindow* window = VeyraWindow::FromId(window_id_);
  TabBrowserParams params;
  params.window = window ? window->cef_window() : nullptr;
  params.container = container_;
  params.visible = false;
  params.style = CEF_RUNTIME_STYLE_CHROME;
  params.client = this;
  params.url = kExtensionsUrl;
  params.context = context_;
  creating_ = CreateTabBrowser(std::move(params));
  if (!creating_) {
    LOG(ERROR) << "extensions: cannot create the management page";
    FailAll("extension management is not available");
  }
}

void ExtensionAgent::OnAfterCreated(CefRefPtr<CefBrowser> browser) {
  CEF_REQUIRE_UI_THREAD();
  creating_ = false;
  browser_ = browser;
  if (closing_) {
    browser->GetHost()->CloseBrowser(true);
    return;
  }
  // CEF shows a Chrome-style child window right after this call (see
  // ConfigureTabWindow): hidden again in the next task, as background tabs are.
  CefPostTask(TID_UI, base::BindOnce(
                          [](CefRefPtr<ExtensionAgent> self) {
                            if (self->browser_) {
                              platform::SetTabWindowVisible(self->browser_->GetHost()->GetWindowHandle(), false,
                                                            CefSize());
                            }
                          },
                          CefRefPtr<ExtensionAgent>(this)));
}

bool ExtensionAgent::DoClose(CefRefPtr<CefBrowser> browser) {
  // The window is closing: the standard flow. Otherwise (idle) the page's own
  // window goes, like a single tab's (VeyraWindow::DoClose).
  if (closing_) return false;
  CefPostTask(TID_UI, base::BindOnce(&platform::DestroyTabWindow, browser->GetHost()->GetWindowHandle()));
  return true;
}

void ExtensionAgent::OnBeforeClose(CefRefPtr<CefBrowser> browser) {
  browser_ = nullptr;
  creating_ = false;
  ready_ = false;
  if (running_) Finish(running_id_, nullptr, "extension management closed");
  if (closing_) {
    FailAll("the window is closing");
    if (VeyraWindow* window = VeyraWindow::FromId(window_id_)) window->OnExtensionAgentClosed();
    return;
  }
  // Work that arrived while it was closing (idle close): start again.
  if (!queue_.empty()) CreateBrowser();
}

void ExtensionAgent::OnLoadingStateChange(CefRefPtr<CefBrowser> browser, bool is_loading, bool, bool) {
  if (is_loading || browser_ == nullptr || !browser->IsSame(browser_)) return;
  if (!IsExtensionsPage(browser->GetMainFrame()->GetURL().ToString())) return;
  if (ready_) return;
  ready_ = true;
  Next();
}

void ExtensionAgent::OnLoadError(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, ErrorCode error_code,
                                 const CefString& error_text, const CefString& failed_url) {
  if (!frame->IsMain() || error_code == ERR_ABORTED) return;
  LOG(ERROR) << "extensions: the management page did not load (" << error_code << ")";
  FailAll("extension management is not available");
  CloseNow();
}

bool ExtensionAgent::OnBeforeBrowse(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                                    CefRefPtr<CefRequest> request, bool user_gesture, bool is_redirect) {
  // Only Chromium's extensions page (its subframes are its own WebUI too).
  return frame->IsMain() && !IsExtensionsPage(request->GetURL().ToString());
}

void ExtensionAgent::OnRenderProcessTerminated(CefRefPtr<CefBrowser> browser, TerminationStatus status,
                                               int error_code, const CefString& error_string) {
  FailAll("extension management stopped");
  CloseNow();
}

void ExtensionAgent::Next() {
  if (running_ || !ready_ || !browser_ || queue_.empty()) {
    if (!running_ && queue_.empty()) ScheduleIdleClose();
    return;
  }
  current_ = std::move(queue_.front());
  queue_.pop_front();
  running_ = true;
  running_id_ = current_.id;
  const int id = current_.id;
  CefPostDelayedTask(TID_UI, base::BindOnce(
                                 [](CefRefPtr<ExtensionAgent> self, int id) {
                                   if (self->running_ && self->running_id_ == id) {
                                     self->Finish(id, nullptr, "timed out");
                                   }
                                 },
                                 CefRefPtr<ExtensionAgent>(this), id),
                     current_.timeout_ms);
  devtools::Evaluate(browser_, current_.expression, /*user_gesture=*/true,
                     [self = CefRefPtr<ExtensionAgent>(this), id](CefRefPtr<CefValue> value, const std::string& error) {
                       self->Finish(id, value, error);
                     });
}

void ExtensionAgent::Finish(int id, CefRefPtr<CefValue> value, const std::string& error) {
  if (!running_ || running_id_ != id) return;
  running_ = false;
  running_id_ = 0;
  Done done = std::move(current_.done);
  current_ = Job();
  if (done) done(value, error);
  Next();
}

void ExtensionAgent::FailAll(const std::string& error) {
  std::deque<Job> jobs;
  jobs.swap(queue_);
  for (Job& job : jobs) {
    if (job.done) job.done(nullptr, error);
  }
}

void ExtensionAgent::ScheduleIdleClose() {
  const int generation = ++idle_generation_;
  CefPostDelayedTask(TID_UI, base::BindOnce(
                                 [](CefRefPtr<ExtensionAgent> self, int generation) {
                                   if (self->idle_generation_ == generation && !self->running_ &&
                                       self->queue_.empty()) {
                                     self->CloseNow();
                                   }
                                 },
                                 CefRefPtr<ExtensionAgent>(this), generation),
                     kIdleCloseMs);
}

void ExtensionAgent::CloseNow() {
  ready_ = false;
  if (browser_) browser_->GetHost()->CloseBrowser(true);
}

bool ExtensionAgent::TryClose() {
  closing_ = true;
  FailAll("the window is closing");
  if (running_) Finish(running_id_, nullptr, "the window is closing");
  if (!browser_) return !creating_;
  return browser_->GetHost()->TryCloseBrowser();
}

}  // namespace veyra
