// Chromium's own extension management for the extension button's right-click
// menu (EXT-011): site access and removal go through the APIs Chromium gives
// its chrome://extensions page (chrome.developerPrivate, chrome.management),
// never through Veyra's own edits of profile files.
//
// How: one hidden Chrome-style browser per window, created on first use as a
// hidden child of the window's tab container (like a background tab, but in
// no tab list), showing chrome://extensions/ in the window's own request
// context (so it sees that profile's extensions). Calls run as
// Runtime.evaluate with a user gesture (devtools_call.h), one at a time; the
// browser closes again after kIdleCloseMs without calls and with its window.
//
// Removal: chrome.management.uninstall always shows Chromium's own
// confirmation ("Remove "<name>"?", Remove / Cancel), parented to the
// browser window; that dialog is the confirmation step (an API without it
// does not exist outside Chromium's tests). The call resolves when the user
// chose.
//
// Windows only: macOS tabs are Alloy style (KNOWN_GAPS #14), where
// chrome://extensions does not load and extensions are not available.
// UI thread only.

#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include <string>

#include "app/platform/tab_host.h"
#include "include/cef_client.h"
#include "include/cef_request_context.h"
#include "include/cef_values.h"

namespace veyra {

class ExtensionAgent : public CefClient,
                       public CefLifeSpanHandler,
                       public CefLoadHandler,
                       public CefRequestHandler,
                       public CefJSDialogHandler {
 public:
  static constexpr int64_t kIdleCloseMs = 60 * 1000;
  static constexpr int64_t kCallTimeoutMs = 20 * 1000;
  // A removal waits for the user's choice in Chromium's dialog.
  static constexpr int64_t kRemoveTimeoutMs = 10 * 60 * 1000;

  // |value| on success (may be null), else |error|.
  using Done = std::function<void(CefRefPtr<CefValue> value, const std::string& error)>;

  // Null where tabs cannot be Chrome style (macOS).
  static CefRefPtr<ExtensionAgent> Create(int window_id, const platform::TabContainer* container,
                                          CefRefPtr<CefRequestContext> context);

  // Runs |expression| (a promise is awaited) in chrome://extensions with a
  // user gesture; |done| is always called once, later.
  void Evaluate(const std::string& expression, int64_t timeout_ms, Done done);

  // The window is closing: closes the browser. True once it is gone.
  bool TryClose();

  // CefClient
  CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
  CefRefPtr<CefLoadHandler> GetLoadHandler() override { return this; }
  CefRefPtr<CefRequestHandler> GetRequestHandler() override { return this; }
  CefRefPtr<CefJSDialogHandler> GetJSDialogHandler() override { return this; }

  // CefLifeSpanHandler
  bool OnBeforePopup(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, int, const CefString&, const CefString&,
                     CefLifeSpanHandler::WindowOpenDisposition, bool, const CefPopupFeatures&, CefWindowInfo&,
                     CefRefPtr<CefClient>&, CefBrowserSettings&, CefRefPtr<CefDictionaryValue>&,
                     bool*) override {
    return true;  // Never.
  }
  void OnAfterCreated(CefRefPtr<CefBrowser> browser) override;
  bool DoClose(CefRefPtr<CefBrowser> browser) override;
  void OnBeforeClose(CefRefPtr<CefBrowser> browser) override;

  // CefLoadHandler
  void OnLoadingStateChange(CefRefPtr<CefBrowser> browser, bool is_loading, bool can_go_back,
                            bool can_go_forward) override;
  void OnLoadError(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, ErrorCode error_code,
                   const CefString& error_text, const CefString& failed_url) override;

  // CefRequestHandler: chrome://extensions only.
  bool OnBeforeBrowse(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, CefRefPtr<CefRequest> request,
                      bool user_gesture, bool is_redirect) override;
  void OnRenderProcessTerminated(CefRefPtr<CefBrowser> browser, TerminationStatus status, int error_code,
                                 const CefString& error_string) override;

  // CefJSDialogHandler: the page shows none.
  bool OnJSDialog(CefRefPtr<CefBrowser>, const CefString&, JSDialogType, const CefString&, const CefString&,
                  CefRefPtr<CefJSDialogCallback>, bool& suppress_message) override {
    suppress_message = true;
    return false;
  }

 private:
  struct Job {
    int id = 0;
    std::string expression;
    int64_t timeout_ms = 0;
    Done done;
  };

  ExtensionAgent(int window_id, const platform::TabContainer* container, CefRefPtr<CefRequestContext> context);
  void CreateBrowser();
  void Next();
  void Finish(int id, CefRefPtr<CefValue> value, const std::string& error);
  void FailAll(const std::string& error);
  void ScheduleIdleClose();
  void CloseNow();

  int window_id_;
  const platform::TabContainer* container_;
  CefRefPtr<CefRequestContext> context_;
  CefRefPtr<CefBrowser> browser_;
  bool creating_ = false;
  bool ready_ = false;     // chrome://extensions loaded.
  bool closing_ = false;   // The window closes: no new work.
  bool running_ = false;   // A job is being evaluated.
  int running_id_ = 0;
  int next_id_ = 1;
  int idle_generation_ = 0;
  std::deque<Job> queue_;
  Job current_;

  IMPLEMENT_REFCOUNTING(ExtensionAgent);
};

}  // namespace veyra
