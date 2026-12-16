// The hidden browser that plays the ambient player's YouTube sources
// (AMB-006). Nothing is downloaded or ripped: each source is YouTube's own
// embedded player (https://www.youtube-nocookie.com/embed/<id>), driven with
// the IFrame Player API's messages.
//
//   - One browser hosts every playing source: its page (served from memory at
//     kOrigin, never from the network) holds one <iframe> per source and
//     relays commands and player events. All players share one renderer
//     process.
//   - It is not a tab: its window is never shown (youtube_host_window.h), not in
//     the tab list, the session, the history or "recently closed", no speaker
//     icon, no ducking of the ambient player by its own sound. Popups,
//     navigations away, downloads, permission requests and dialogs are
//     refused; it never takes the focus. Its frames stay on the player's
//     origin, and neither its page nor its frames get Veyra's bridge
//     (cefQuery exists only on veyra:// pages, and this client routes no
//     queries).
//   - Its own in-memory request context: no cookies, cache or storage on
//     disk, nothing shared with the profile or with private windows (YouTube
//     sees no signed-in account, and nothing of it survives the browser).
//     Autoplay is allowed in that context only.
//   - The features' request handlers (Shields, the referrer cap) see every
//     request of the players. Only the player document itself is exempt, so
//     neither a filter list nor a strict referrer setting can break the
//     embed: YouTube refuses to play without the embedding page's origin as
//     referrer, and that origin is this app's fixed kOrigin, never a page the
//     user visited.
//   - Page -> browser: the page fetches kOrigin/ambient/e?<json>, answered
//     here without any network; only requests of the main frame count, so a
//     player frame cannot forge events. Browser -> page: ExecuteJavaScript
//     in the main frame.
//
// UI thread unless noted. Covers: AMB-006, AMB-012

#pragma once

#include <functional>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "app/features/ambient/core/youtube_channel.h"
#include "include/cef_client.h"
#include "include/cef_request_context.h"

namespace veyra {

class YoutubeHost : public CefClient,
                    public CefLifeSpanHandler,
                    public CefRequestHandler,
                    public CefLoadHandler,
                    public CefDisplayHandler,
                    public CefPermissionHandler,
                    public CefFocusHandler,
                    public CefJSDialogHandler,
                    public CefDownloadHandler {
 public:
  // The page's origin: what YouTube gets as the embedding site (Referer and
  // the API's origin). The app's identifier in reverse-DNS form; ".browser"
  // is not a top-level domain, so it can never name a real site.
  static constexpr char kOrigin[] = "https://app.veyra.browser";

  class Delegate {
   public:
    // The page is loaded: commands may be sent.
    virtual void OnYoutubeHostReady() = 0;
    // An event of player |slot|.
    virtual void OnYoutubePlayerEvent(int slot, const ambient::YtEvent& event) = 0;
    // The browser is gone without Close() (its renderer died, or it could
    // not be created): every player is lost.
    virtual void OnYoutubeHostLost() = 0;

   protected:
    virtual ~Delegate() = default;
  };

  // Creates the request context, the hidden window and the browser.
  // |shared|: the features' request handlers (may be null). |verbose|: log
  // the players' raw messages (tests).
  static CefRefPtr<YoutubeHost> Create(Delegate* delegate,
                                       CefRefPtr<CefResourceRequestHandler> shared, bool verbose);

  // Relays one command to player |slot| (a positive number chosen by the
  // caller). Before the page is ready commands are queued.
  void Send(int slot, const ambient::YtCommand& command);
  // Mutes the whole browser (while the ambient player is off).
  void SetMuted(bool muted);
  // Players are in use (loading, playing, fading): the page's process keeps
  // normal priority (a silent audio stream; see the page's busy()).
  void SetBusy(bool busy);
  // Awake: Chromium treats the page as visible although no window shows
  // it. Needed while a player loads and starts: Chromium only starts media
  // in a page that has been visible, and gives the processes of a hidden
  // page so little CPU time that loading can take very long on a busy
  // machine. Asleep (the default), a playing page keeps playing audio and
  // renders nothing.
  void SetAwake(bool awake);
  // Detaches the delegate and closes the browser. The object lives on until
  // CEF has destroyed the browser.
  void Close();

  // Fetches the video's small poster image in this browser's context (no
  // cookies) and hands it over as a data URL (empty on failure).
  void FetchThumbnail(const std::string& video_id, std::function<void(std::string)> done);

  bool page_ready() const { return page_ready_; }
  bool closing() const { return closing_; }
  bool muted() const { return muted_; }
  bool awake() const { return awake_; }
  // Tests: the browser's window exists and is not visible.
  bool window_hidden() const;
  // Tests (verbose): every host a request of this browser went to.
  std::vector<std::string> contacted_hosts() const;
  // The browser's id (0 before it exists).
  int browser_id() const { return browser_ ? browser_->GetIdentifier() : 0; }
  CefRefPtr<CefBrowser> browser() const { return browser_; }

  // CefClient
  CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
  CefRefPtr<CefRequestHandler> GetRequestHandler() override { return this; }
  CefRefPtr<CefLoadHandler> GetLoadHandler() override { return this; }
  CefRefPtr<CefDisplayHandler> GetDisplayHandler() override { return this; }
  CefRefPtr<CefPermissionHandler> GetPermissionHandler() override { return this; }
  CefRefPtr<CefFocusHandler> GetFocusHandler() override { return this; }
  CefRefPtr<CefJSDialogHandler> GetJSDialogHandler() override { return this; }
  CefRefPtr<CefDownloadHandler> GetDownloadHandler() override { return this; }

  // CefLifeSpanHandler
  bool OnBeforePopup(CefRefPtr<CefBrowser> browser,
                     CefRefPtr<CefFrame> frame,
                     int popup_id,
                     const CefString& target_url,
                     const CefString& target_frame_name,
                     CefLifeSpanHandler::WindowOpenDisposition target_disposition,
                     bool user_gesture,
                     const CefPopupFeatures& popup_features,
                     CefWindowInfo& window_info,
                     CefRefPtr<CefClient>& client,
                     CefBrowserSettings& settings,
                     CefRefPtr<CefDictionaryValue>& extra_info,
                     bool* no_javascript_access) override {
    return true;  // Never.
  }
  void OnAfterCreated(CefRefPtr<CefBrowser> browser) override;
  bool DoClose(CefRefPtr<CefBrowser> browser) override;
  void OnBeforeClose(CefRefPtr<CefBrowser> browser) override;
  // MEM-007: the task manager asks which process runs the player (app/features/taskmanager/process_report.h).
  bool OnProcessMessageReceived(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, CefProcessId source_process,
                                CefRefPtr<CefProcessMessage> message) override;

  // CefRequestHandler
  bool OnBeforeBrowse(CefRefPtr<CefBrowser> browser,
                      CefRefPtr<CefFrame> frame,
                      CefRefPtr<CefRequest> request,
                      bool user_gesture,
                      bool is_redirect) override;
  bool OnOpenURLFromTab(CefRefPtr<CefBrowser> browser,
                        CefRefPtr<CefFrame> frame,
                        const CefString& target_url,
                        CefRequestHandler::WindowOpenDisposition target_disposition,
                        bool user_gesture) override {
    return true;  // Never opens anything anywhere.
  }
  CefRefPtr<CefResourceRequestHandler> GetResourceRequestHandler(
      CefRefPtr<CefBrowser> browser,
      CefRefPtr<CefFrame> frame,
      CefRefPtr<CefRequest> request,
      bool is_navigation,
      bool is_download,
      const CefString& request_initiator,
      bool& disable_default_handling) override;  // IO thread.
  void OnRenderProcessTerminated(CefRefPtr<CefBrowser> browser,
                                 TerminationStatus status,
                                 int error_code,
                                 const CefString& error_string) override;

  // CefLoadHandler
  void OnLoadEnd(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                 int httpStatusCode) override;
  void OnLoadError(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                   ErrorCode errorCode, const CefString& errorText,
                   const CefString& failedUrl) override;

  // CefDisplayHandler
  bool OnConsoleMessage(CefRefPtr<CefBrowser> browser, cef_log_severity_t level,
                        const CefString& message, const CefString& source, int line) override;

  // CefPermissionHandler: everything is denied.
  bool OnRequestMediaAccessPermission(CefRefPtr<CefBrowser> browser,
                                      CefRefPtr<CefFrame> frame,
                                      const CefString& requesting_origin,
                                      uint32_t requested_permissions,
                                      CefRefPtr<CefMediaAccessCallback> callback) override;
  bool OnShowPermissionPrompt(CefRefPtr<CefBrowser> browser, uint64_t prompt_id,
                              const CefString& requesting_origin,
                              uint32_t requested_permissions,
                              CefRefPtr<CefPermissionPromptCallback> callback) override;

  // CefFocusHandler
  bool OnSetFocus(CefRefPtr<CefBrowser> browser, FocusSource source) override {
    return true;  // Never takes the focus.
  }

  // CefJSDialogHandler: no dialogs.
  bool OnJSDialog(CefRefPtr<CefBrowser> browser, const CefString& origin_url,
                  JSDialogType dialog_type, const CefString& message_text,
                  const CefString& default_prompt_text,
                  CefRefPtr<CefJSDialogCallback> callback, bool& suppress_message) override;
  bool OnBeforeUnloadDialog(CefRefPtr<CefBrowser> browser, const CefString& message_text,
                            bool is_reload, CefRefPtr<CefJSDialogCallback> callback) override;

  // CefDownloadHandler
  bool CanDownload(CefRefPtr<CefBrowser> browser, const CefString& url,
                   const CefString& request_method) override {
    return false;
  }

  // The page reported |json| (UI thread; posted from the IO thread).
  void OnPageMessage(const std::string& json);
  // The request context is initialized: its settings, then the browser.
  void OnContextReady();

 private:
  YoutubeHost(Delegate* delegate, CefRefPtr<CefResourceRequestHandler> shared, bool verbose);
  ~YoutubeHost() override;
  void CreateBrowser();
  void Run(const std::string& script);
  void ApplyAwake();
  // The second half of Close(): closes the browser itself.
  void FinishClose();
  void NoteHost(const std::string& url);
  void Lost();

  Delegate* delegate_;  // Null after Close().
  CefRefPtr<CefResourceRequestHandler> shared_;
  CefRefPtr<CefResourceRequestHandler> own_;      // Serves the page and its events.
  std::function<void()> detach_own_;              // Drops its reference to this.
  CefRefPtr<CefResourceRequestHandler> guarded_;  // |shared_| for the players.
  const bool verbose_;
  CefRefPtr<CefRequestContext> context_;
  CefWindowHandle window_ = {};
  CefRefPtr<CefBrowser> browser_;
  bool creating_ = false;
  bool counted_ = false;  // Announced to the app (BackgroundBrowserOpened).
  bool page_ready_ = false;
  bool closing_ = false;
  bool close_sent_ = false;
  bool muted_ = true;
  bool busy_ = false;
  bool want_awake_ = false;
  bool awake_ = false;
  std::string queued_;  // Script to run once the page is ready.
  mutable std::mutex hosts_mutex_;
  std::set<std::string> hosts_;  // Verbose only.

  IMPLEMENT_REFCOUNTING(YoutubeHost);
};

}  // namespace veyra
