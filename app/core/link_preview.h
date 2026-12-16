// Link preview (WS-001): a link opened in a floating card over the page area
// instead of a tab (Shift+click by default; Alt+click or a long press by the
// setting tabs.linkPreview). Two browsers in the window's tab container:
//  - the card's chrome: veyra://preview/ (Alloy style, its own message router,
//    like the find bar) over the whole page area: the page as it was (a
//    picture taken when the preview opened) dimmed, the card's frame,
//    shadow and header (site, title, "Open as tab", "Open in split view",
//    Close), the open and close animations (compositor only; reduced motion
//    respected). A click on the dimmed page or Esc closes the preview;
//  - the page: a real browser of the window's profile (Chrome style like the
//    tabs, Alloy style where the tabs are), placed over the card's page area
//    once the card has opened. Its requests go through the window's resource
//    handler (Shields, SEC-006), downloads and context menus through the
//    window's; pop-ups and links it opens in new tabs become normal tabs.
// Both browsers are created when the preview opens and closed when it closes
// (nothing kept between previews). Bridge: docs/bridge/splitview.md.
//
// Covers: WS-001

#pragma once

#include <atomic>
#include <string>

#include "app/core/internal_pages.h"
#include "include/cef_client.h"
#include "include/wrapper/cef_message_router.h"

namespace veyra {

class VeyraWindow;

class LinkPreview : public CefClient,
                    public CefLifeSpanHandler,
                    public CefRequestHandler,
                    public CefKeyboardHandler,
                    public CefDisplayHandler,
                    public CefLoadHandler,
                    public CefMessageRouterBrowserSide::Handler {
 public:
  enum class Phase { kOpening, kOpen, kClosing, kClosed };

  // What the card's page shows (the window fills it in).
  struct Look {
    std::string theme;  // "system" | "light" | "dark"
    FinishMarkup finish;
    bool is_private = false;
  };

  LinkPreview(VeyraWindow* window, int opener_tab, const std::string& url, const Look& look);

  // Creates the two browsers. False if they cannot be.
  bool Start();
  // The page area's size (container pixels) and scale changed, or the
  // window laid out: the browsers follow.
  void Layout();
  // The picture of the page area under the card (JPEG data URL, may be empty).
  void SetSnapshot(std::string data_url);
  // Closes the preview: the page goes at once, the card animates away
  // (|animate| false: at once), then both browsers close.
  void Close(bool animate);
  // The window closes: closes at once; true when no browser is left.
  bool TryClose();
  // The page's current address (the link, or where it went since).
  const std::string& url() const { return url_; }
  int opener_tab() const { return opener_tab_; }
  Phase phase() const { return phase_; }
  bool IsPreviewBrowser(CefRefPtr<CefBrowser> browser) const;
  CefRefPtr<CefBrowser> page() const { return page_; }
  CefRefPtr<CefBrowser> chrome() const { return chrome_; }
  // Live preview browsers of the whole process (tests: none left after close).
  static int LiveBrowsers();

  // CefClient
  CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
  CefRefPtr<CefRequestHandler> GetRequestHandler() override { return this; }
  CefRefPtr<CefKeyboardHandler> GetKeyboardHandler() override { return this; }
  CefRefPtr<CefDisplayHandler> GetDisplayHandler() override { return this; }
  CefRefPtr<CefLoadHandler> GetLoadHandler() override { return this; }
  CefRefPtr<CefDownloadHandler> GetDownloadHandler() override;
  CefRefPtr<CefContextMenuHandler> GetContextMenuHandler() override;
  CefRefPtr<CefDialogHandler> GetDialogHandler() override;
  bool OnProcessMessageReceived(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                                CefProcessId source_process, CefRefPtr<CefProcessMessage> message) override;

  // CefLifeSpanHandler
  bool OnBeforePopup(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, int popup_id,
                     const CefString& target_url, const CefString& target_frame_name,
                     CefLifeSpanHandler::WindowOpenDisposition target_disposition, bool user_gesture,
                     const CefPopupFeatures& popup_features, CefWindowInfo& window_info,
                     CefRefPtr<CefClient>& client, CefBrowserSettings& settings,
                     CefRefPtr<CefDictionaryValue>& extra_info, bool* no_javascript_access) override;
  void OnAfterCreated(CefRefPtr<CefBrowser> browser) override;
  bool DoClose(CefRefPtr<CefBrowser> browser) override;
  void OnBeforeClose(CefRefPtr<CefBrowser> browser) override;

  // CefRequestHandler
  bool OnBeforeBrowse(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, CefRefPtr<CefRequest> request,
                      bool user_gesture, bool is_redirect) override;
  bool OnOpenURLFromTab(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, const CefString& target_url,
                        CefRequestHandler::WindowOpenDisposition target_disposition, bool user_gesture) override;
  CefRefPtr<CefResourceRequestHandler> GetResourceRequestHandler(
      CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, CefRefPtr<CefRequest> request, bool is_navigation,
      bool is_download, const CefString& request_initiator, bool& disable_default_handling) override;
  void OnRenderProcessTerminated(CefRefPtr<CefBrowser> browser, TerminationStatus status, int error_code,
                                 const CefString& error_string) override;

  // CefKeyboardHandler: Esc and Ctrl/Cmd+W close the preview.
  bool OnPreKeyEvent(CefRefPtr<CefBrowser> browser, const CefKeyEvent& event, CefEventHandle os_event,
                     bool* is_keyboard_shortcut) override;

  // CefDisplayHandler
  void OnAddressChange(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, const CefString& url) override;
  void OnTitleChange(CefRefPtr<CefBrowser> browser, const CefString& title) override;

  // CefLoadHandler
  void OnLoadingStateChange(CefRefPtr<CefBrowser> browser, bool is_loading, bool can_go_back,
                            bool can_go_forward) override;

  // CefMessageRouterBrowserSide::Handler (the card's page)
  using CefMessageRouterBrowserSide::Handler::OnQuery;
  bool OnQuery(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, int64_t query_id,
               const CefString& request, bool persistent, CefRefPtr<Callback> callback) override;
  void OnQueryCanceled(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, int64_t query_id) override;

 private:
  VeyraWindow* Window() const;
  void Push();
  // The card's page has its state and the picture: it shows and animates in.
  void MaybeShowChrome();
  // The card has opened (preview.revealed): the page shows.
  void Reveal();
  void Finish();
  bool IsChrome(CefRefPtr<CefBrowser> browser) const { return chrome_ && browser && chrome_->IsSame(browser); }
  bool IsPage(CefRefPtr<CefBrowser> browser) const { return page_ && browser && page_->IsSame(browser); }

  const int window_id_;
  const int opener_tab_;
  std::string url_;
  std::string title_;
  bool loading_ = true;
  Look look_;
  std::string snapshot_;
  bool snapshot_set_ = false;
  Phase phase_ = Phase::kOpening;
  CefRefPtr<CefMessageRouterBrowserSide> router_;
  CefRefPtr<CefBrowser> chrome_;
  CefRefPtr<CefBrowser> page_;
  bool creating_chrome_ = false;
  std::atomic<int> chrome_id_{0};
  std::atomic<int> page_id_{0};
  int creating_ = 0;  // Pages asked for and not yet created.
  int live_ = 0;      // Browsers created and not yet closed.
  bool chrome_shown_ = false;
  int radius_dip_ = 13;  // The page's bottom corners (preview.revealed).
  CefRefPtr<Callback> subscription_;
  int64_t subscription_id_ = 0;
  int seq_ = 0;
  int close_seq_ = 0;
  // The window's resource handler (Shields; read on the IO thread).
  CefRefPtr<CefRequestHandler> window_requests_;
  IMPLEMENT_REFCOUNTING(LinkPreview);
};

}  // namespace veyra
