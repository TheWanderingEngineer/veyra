// The find bar of Alloy-style tabs (PG-002; macOS, KNOWN_GAPS #14): Chrome's
// find bar exists only for Chrome-style tabs, so on the Mac Cmd+F did
// nothing. This is Veyra's own: a small card at the top right of the page
// area with the search field, the match counter ("3/12", "0/0" tinted as a
// warning), previous / next and close, showing veyra://findbar/ (Svelte,
// ui/src/pages/findbar/).
//
// Where it is drawn: one Alloy browser per window, created on the first
// Cmd+F as a native child of a platform::PageOverlay, a small view right
// above the tab container (app/platform/tab_host.h explains why not a CEF
// Views overlay or a popup window like the command palette: both are second
// NSWindows that take key status from the browser window). The bar is
// therefore hosted exactly like a tab's page: real clicks and keys reach it
// through the same AppKit routing (KeepPageMouseEventsInTabs, first
// responder), the window stays key, and nothing new runs while it is closed
// (the overlay is hidden; its page stays loaded for the next Cmd+F). It runs
// in the window's request context (a private window's in-memory one), never
// shows web content and stores nothing.
//
// The window (app/core/veyra_window_find.cc) owns the per-tab find state
// (app/core/find_in_page.h), runs the searches (CefBrowserHost::Find) and
// tells this class what to show; the page reports typing, Enter / Shift+
// Enter, the buttons and Esc back (docs/bridge/findbar.md). Every other key
// the page does not use (Cmd+G, Cmd+F, Cmd+W, Cmd+L, ...) goes to the
// window's shortcuts, as from a tab.
//
// UI thread only. Covers: PG-002

#pragma once

#include <memory>
#include <string>

#include "app/core/internal_pages.h"
#include "app/platform/tab_host.h"
#include "include/cef_client.h"
#include "include/cef_request_context.h"
#include "include/wrapper/cef_message_router.h"

namespace veyra {

class FindBar : public CefClient,
                public CefLifeSpanHandler,
                public CefRequestHandler,
                public CefKeyboardHandler,
                public CefDisplayHandler,
                public CefMessageRouterBrowserSide::Handler {
 public:
  // What the page shows.
  struct Contents {
    int tab_id = 0;        // The tab the bar belongs to (the page echoes it).
    std::string text;      // The field's text.
    std::string counter;   // "3/12", "0/0" or "".
    bool warn = false;     // Nothing matches: the counter's warning tint.
    bool focus = false;    // Keys to the field, its text selected.
    std::string theme;     // "system" | "light" | "dark"
    FinishMarkup finish;   // THM-013.
  };

  // Null where the platform has no page overlay (Windows).
  static CefRefPtr<FindBar> Create(int window_id, const platform::TabContainer& tabs,
                                   CefRefPtr<CefRequestContext> context, bool is_private);

  // Shows the bar at |bounds_px| (client pixels) with |contents|. The first
  // time this creates the browser; the bar appears once its page is ready.
  // With |contents.focus| the keys go to the field.
  void Show(const CefRect& bounds_px, const Contents& contents);
  // New contents (the counter) while shown; no focus change.
  void Update(const Contents& contents);
  void Hide();
  void SetBounds(const CefRect& bounds_px);
  // The window is closing: closes the browser. True once it is gone.
  bool TryClose();

  bool shown() const { return shown_; }
  // The bar is on screen (shown and its page ready).
  bool IsVisible() const;
  bool HasKeyboardFocus() const;
  CefRefPtr<CefBrowser> browser() const { return browser_; }
  const CefRect& bounds_px() const { return bounds_px_; }

  // CefClient
  CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
  CefRefPtr<CefRequestHandler> GetRequestHandler() override { return this; }
  CefRefPtr<CefKeyboardHandler> GetKeyboardHandler() override { return this; }
  CefRefPtr<CefDisplayHandler> GetDisplayHandler() override { return this; }
  bool OnProcessMessageReceived(CefRefPtr<CefBrowser> browser,
                                CefRefPtr<CefFrame> frame,
                                CefProcessId source_process,
                                CefRefPtr<CefProcessMessage> message) override;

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

  // CefRequestHandler
  bool OnBeforeBrowse(CefRefPtr<CefBrowser> browser,
                      CefRefPtr<CefFrame> frame,
                      CefRefPtr<CefRequest> request,
                      bool user_gesture,
                      bool is_redirect) override;
  void OnRenderProcessTerminated(CefRefPtr<CefBrowser> browser,
                                 TerminationStatus status,
                                 int error_code,
                                 const CefString& error_string) override;

  // CefKeyboardHandler: Esc closes the bar (even before its page loaded);
  // other keys go to the window's shortcuts.
  bool OnPreKeyEvent(CefRefPtr<CefBrowser> browser,
                     const CefKeyEvent& event,
                     CefEventHandle os_event,
                     bool* is_keyboard_shortcut) override;
  bool OnKeyEvent(CefRefPtr<CefBrowser> browser,
                  const CefKeyEvent& event,
                  CefEventHandle os_event) override;

  // CefDisplayHandler
  bool OnConsoleMessage(CefRefPtr<CefBrowser> browser,
                        cef_log_severity_t level,
                        const CefString& message,
                        const CefString& source,
                        int line) override;

  // CefMessageRouterBrowserSide::Handler
  using CefMessageRouterBrowserSide::Handler::OnQuery;
  bool OnQuery(CefRefPtr<CefBrowser> browser,
               CefRefPtr<CefFrame> frame,
               int64_t query_id,
               const CefString& request,
               bool persistent,
               CefRefPtr<Callback> callback) override;
  void OnQueryCanceled(CefRefPtr<CefBrowser> browser,
                       CefRefPtr<CefFrame> frame,
                       int64_t query_id) override;

 private:
  FindBar(int window_id, std::unique_ptr<platform::PageOverlay> overlay,
          CefRefPtr<CefRequestContext> context, bool is_private);
  void CreateBrowser();
  // Sends |contents_| to the page (if it listens).
  void Push();
  // Shown and ready: the overlay appears; focus if asked.
  void Reveal();
  void ApplyStyle();

  const int window_id_;
  std::unique_ptr<platform::PageOverlay> overlay_;
  CefRefPtr<CefRequestContext> context_;
  const bool is_private_;
  CefRefPtr<CefMessageRouterBrowserSide> router_;
  CefRefPtr<CefBrowser> browser_;
  bool creating_ = false;
  bool closing_ = false;
  // The page subscribed for its contents (events.subscribe): it is loaded.
  CefRefPtr<Callback> subscription_;
  int64_t subscription_id_ = 0;
  bool shown_ = false;
  bool focus_pending_ = false;
  Contents contents_;
  int seq_ = 0;  // Every push; the page ignores older ones.
  CefRect bounds_px_;
  std::string styled_theme_;

  IMPLEMENT_REFCOUNTING(FindBar);
};

}  // namespace veyra
