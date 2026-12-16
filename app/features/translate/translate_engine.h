// The local translation engine (TRN-002): Mozilla's Bergamot translator (WebAssembly) running in Web Workers of a
// hidden browser of its own, so no translation work ever runs on a UI thread of Veyra or of a tab.
//
//  - One engine per process, shared by every profile (it holds no profile data: text in, text out). Started on
//    the first translation, closed after kIdleCloseMs without work (its memory is returned) and when the last
//    profile shuts down.
//  - The browser: Alloy style, in a never-shown off-screen window (ambient_host, as the ambient player's), on an
//    in-memory request context of its own. Its page is https://translate.veyra.browser/engine.html, served by a
//    scheme handler registered only on that context: the page's three scripts (ui/public/translate-engine/) and,
//    under /models/, the files TranslationModels verified. Nothing else loads: the page's CSP is "default-src
//    'none'" plus its own scripts, workers and WebAssembly. That host does not exist on the network.
//  - Jobs go to the page with ExecuteJavaScript (veyraEngine.event), answers come back as POSTs to
//    /result (the scheme handler hands them to the UI thread). A job that takes more than kJobTimeoutMs fails.
//  - While jobs run, the page holds a silent audio stream so its process keeps normal priority.
// UI thread.
//
// Covers: TRN-002 (local engine), TRN-007 (performance: off the UI thread, viewport-first priorities)

#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "include/cef_browser.h"
#include "include/cef_client.h"
#include "include/cef_request_context.h"

namespace veyra {

class TranslateEngine : public CefClient,
                        public CefLifeSpanHandler,
                        public CefRequestHandler,
                        public CefLoadHandler,
                        public CefDisplayHandler,
                        public CefJSDialogHandler,
                        public CefPermissionHandler {
 public:
  static constexpr char kOrigin[] = "https://translate.veyra.browser";
  static constexpr int64_t kJobTimeoutMs = 90 * 1000;
  static constexpr int64_t kIdleCloseMs = 10 * 60 * 1000;

  // A selection the user waits for, the visible part of a page, the rest of a page.
  enum Priority { kSelection = 0, kVisible = 1, kBackground = 2 };

  // |texts| translated (same order and count), or |error|; |ms| the engine's own time.
  using Done = std::function<void(std::vector<std::string> texts, std::string error, int ms)>;

  static TranslateEngine& Get();

  // Each profile's translate feature, from Start / Shutdown: the engine closes when the last one leaves.
  void AddUser();
  void RemoveUser();

  // Queues a translation along |route| (pair ids of TranslationModels' catalog: one, or two through English).
  // |html|: the texts carry inline markup to keep (and to align: a <b> around a word comes back around its
  // translation). Returns the job id (for Cancel); |done| is always called exactly once, later.
  int Translate(const std::vector<std::string>& route, std::vector<std::string> texts, bool html, Priority priority,
                Done done);
  // Drops queued jobs (their |done| gets "cancelled").
  void Cancel(const std::vector<int>& job_ids);
  // The engine runs (the page is loaded and its workers can take jobs).
  bool running() const { return page_ready_; }

  // From the engine context's handler and the page's scheme handler (UI thread).
  void OnContextReadyFromHandler();
  void OnPagePost(const std::string& path, const std::string& body);

  // CefClient
  CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
  CefRefPtr<CefRequestHandler> GetRequestHandler() override { return this; }
  CefRefPtr<CefLoadHandler> GetLoadHandler() override { return this; }
  CefRefPtr<CefDisplayHandler> GetDisplayHandler() override { return this; }
  CefRefPtr<CefJSDialogHandler> GetJSDialogHandler() override { return this; }
  CefRefPtr<CefPermissionHandler> GetPermissionHandler() override { return this; }
  // CefLifeSpanHandler
  void OnAfterCreated(CefRefPtr<CefBrowser> browser) override;
  bool DoClose(CefRefPtr<CefBrowser> browser) override;
  void OnBeforeClose(CefRefPtr<CefBrowser> browser) override;
  // MEM-007: the task manager asks which process runs the engine (app/features/taskmanager/process_report.h).
  bool OnProcessMessageReceived(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, CefProcessId source_process,
                                CefRefPtr<CefProcessMessage> message) override;
  bool OnBeforePopup(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, int, const CefString&, const CefString&,
                     CefLifeSpanHandler::WindowOpenDisposition, bool, const CefPopupFeatures&, CefWindowInfo&,
                     CefRefPtr<CefClient>&, CefBrowserSettings&, CefRefPtr<CefDictionaryValue>&, bool*) override {
    return true;
  }
  // CefRequestHandler
  bool OnBeforeBrowse(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, CefRefPtr<CefRequest> request,
                      bool user_gesture, bool is_redirect) override;
  void OnRenderProcessTerminated(CefRefPtr<CefBrowser> browser, TerminationStatus status, int error_code,
                                 const CefString& error_string) override;
  // CefLoadHandler
  void OnLoadError(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, ErrorCode error_code,
                   const CefString& error_text, const CefString& failed_url) override;
  // CefDisplayHandler
  bool OnConsoleMessage(CefRefPtr<CefBrowser> browser, cef_log_severity_t level, const CefString& message,
                        const CefString& source, int line) override;
  // CefJSDialogHandler
  bool OnJSDialog(CefRefPtr<CefBrowser>, const CefString&, JSDialogType, const CefString&, const CefString&,
                  CefRefPtr<CefJSDialogCallback>, bool& suppress_message) override {
    suppress_message = true;
    return false;
  }
  // CefPermissionHandler
  bool OnShowPermissionPrompt(CefRefPtr<CefBrowser>, uint64_t, const CefString&, uint32_t,
                              CefRefPtr<CefPermissionPromptCallback> callback) override {
    callback->Continue(CEF_PERMISSION_RESULT_DENY);
    return true;
  }

 private:
  struct Job {
    std::vector<std::string> route;
    std::vector<std::string> texts;
    bool html = false;
    Priority priority = kSelection;
    Done done;
    bool sent = false;
  };

  TranslateEngine() = default;
  void Start();
  void CreateBrowser();
  void Close();
  void FailAll(const std::string& error);
  void Send(int id, Job& job);
  void Event(const std::string& event, const std::string& data_json);
  void UpdateBusy();
  void ScheduleIdleCheck();
  void OnIdleCheck(int generation);
  void OnTimeout(int id);
  void Finish(int id, std::vector<std::string> texts, const std::string& error, int ms);

  int users_ = 0;
  CefRefPtr<CefRequestContext> context_;
  CefWindowHandle window_ = {};
  CefRefPtr<CefBrowser> browser_;
  bool starting_ = false;   // context or browser on the way
  bool closing_ = false;    // CloseBrowser sent
  bool counted_ = false;    // BackgroundBrowserOpened
  bool page_ready_ = false;
  bool busy_ = false;
  bool verbose_ = false;
  int next_id_ = 1;
  int idle_generation_ = 0;
  int64_t last_work_ms_ = 0;
  std::map<int, Job> jobs_;

  IMPLEMENT_REFCOUNTING(TranslateEngine);
};

}  // namespace veyra
