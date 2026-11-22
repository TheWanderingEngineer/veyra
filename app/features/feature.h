// Feature plug-in interface. Each browser feature (history, bookmarks,
// sessions, new tab page, ...) lives in app/features/<name>/ and registers
// itself with VEYRA_REGISTER_FEATURE; the window code forwards tab events and
// bridge commands to it. Features never edit veyra_window.cc.
//
// Layout of a feature folder:
//   app/features/<name>/core/*.{h,cc}   CEF-free logic + storage (compiled
//                                       into the app AND the unit tests)
//   app/features/<name>/*.{h,cc}        CEF glue: the Feature subclass
//   tests/unit/<name>_*_test.cc         unit tests for core/
//   ui/<page>.html + ui/src/pages/<page>/   internal tab page, if any
//   docs/bridge/<name>.md               the feature's bridge commands/events
// CMake and Vite pick these files up by globbing: nothing shared to edit.
//
// Threading: every method below runs on the CEF UI thread. Storage work goes
// to a db::DbWorker; results come back with PostToUi().

#pragma once

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "include/cef_download_handler.h"
#include "include/cef_frame.h"
#include "include/cef_resource_request_handler.h"
#include "include/cef_values.h"
#include "include/wrapper/cef_message_router.h"

namespace veyra {

namespace prefs {
class Prefs;
}

struct TabInfo {
  int window_id = 0;  // Unique per window for the process lifetime.
  int tab_id = 0;     // Unique across all windows for the process lifetime.
  int index = 0;      // Position in its window's tab list.
  std::string url;
  std::string title;
  bool active = false;  // Active tab of its window.
  bool pinned = false;  // Reserved (TAB-00x pinned tabs).
  // The tab belongs to a private window (INC-001): features must not store
  // anything about it on disk (history, session, downloads list, ...).
  bool is_private = false;
  // CefBrowser::GetIdentifier() of the tab's browser (0 before it exists).
  // Lets IO-thread code (resource request handlers) map requests to tabs.
  int browser_id = 0;
};

enum class NavigationKind {
  kTyped,        // Address bar, new tab, restore, bookmarks.
  kLink,         // Link click, form submit, script navigation.
  kReload,
  kBackForward,
  kOther,
};

// One bridge call routed to a feature.
struct BridgeRequest {
  std::string cmd;                         // e.g. "history.search"
  CefRefPtr<CefDictionaryValue> args;      // Never null (may be empty).
  // "ui" for the sidebar, else the internal page host ("newtab", ...).
  std::string page_host;
  int window_id = 0;
  int tab_id = 0;  // Calling tab for internal pages; 0 for the sidebar.
  // The caller (sidebar or page) belongs to a private window (INC-001).
  // Features must not reveal or change the normal profile's browsing data
  // (session restore, recently closed, ...) for such callers.
  bool is_private = false;
};

using BridgeCallback = CefRefPtr<CefMessageRouterBrowserSide::Callback>;

// Reply helpers. Exactly one reply per request. JSON goes back to the page.
void ReplyOk(BridgeCallback callback);  // {"ok":true}
void ReplyValue(BridgeCallback callback, CefRefPtr<CefValue> value);
void ReplyDictionary(BridgeCallback callback, CefRefPtr<CefDictionaryValue> value);
void ReplyList(BridgeCallback callback, CefRefPtr<CefListValue> value);
void ReplyError(BridgeCallback callback, int code, const std::string& message);

// Runs |task| on the CEF UI thread (from any thread, e.g. a DbWorker).
void PostToUi(std::function<void()> task);

enum class OpenDisposition { kForegroundTab, kBackgroundTab, kCurrentTab, kNewWindow };

// What the browser offers to features. Implemented by the window code.
class FeatureHost {
 public:
  virtual ~FeatureHost() = default;
  // Folder for Veyra's own data files: <profile>/Veyra (created). Chromium
  // owns everything else in the profile; never write outside this folder.
  virtual std::string DataDir() const = 0;
  // The typed settings store of this host's profile (app/services/prefs).
  // Features must use this, never prefs::Prefs::Get(): with profiles each
  // profile has its own store.
  virtual prefs::Prefs& Prefs() = 0;
  // Sends {event, data} to the sidebar of every window and to every internal
  // page that subscribed. Event names are "<feature>.<what>".
  virtual void Broadcast(const std::string& event,
                         CefRefPtr<CefDictionaryValue> data) = 0;
  // Opens |url| (already a URL, not address-bar text). With a non-zero
  // |tab_id| it acts relative to that tab's window: kCurrentTab loads it in
  // that tab, the tab dispositions add a tab to that window, kNewWindow opens
  // a window of the same kind, so a URL opened for a private tab stays
  // private (INC-001). Without |tab_id|: relative to the most recently active
  // window (which may be a private window).
  virtual void OpenUrl(const std::string& url, OpenDisposition disposition,
                       int tab_id = 0) = 0;
  // Opens a new window with these tabs (session restore). |active_index| is
  // clamped. An empty list opens one new tab page. |is_private| opens a
  // private window (in-memory profile, INC-001); session restore never does.
  virtual void OpenWindow(const std::vector<std::string>& urls,
                          int active_index, bool is_private = false) = 0;
  // Every open tab of every window, in window then tab order.
  virtual std::vector<TabInfo> AllTabs() const = 0;
  // Closes one tab (runs unload handlers). Closing a window's last tab
  // closes the window. Unknown ids are ignored.
  virtual void CloseTab(int tab_id) = 0;
  // Brings a tab to the front: activates it in its window and focuses that
  // window. Unknown ids are ignored.
  virtual void ActivateTab(int tab_id) = 0;
  // The tab whose browser has this CefBrowser::GetIdentifier(). False if the
  // browser is not a Veyra tab (the sidebar, a popup, an extension page).
  virtual bool FindTabByBrowserId(int browser_id, TabInfo* out) const = 0;
};

class Feature {
 public:
  virtual ~Feature() = default;

  // Command prefix: a feature named "history" receives every "history.*"
  // bridge command. Lowercase, unique.
  virtual std::string_view name() const = 0;

  // Called once after CEF is up, before the first window opens.
  virtual void Start(FeatureHost& host) {}
  // The first feature that returns true opens the startup windows itself
  // (session restore); otherwise Veyra opens one window with a new tab.
  virtual bool OpenStartupWindows(FeatureHost& host) { return false; }
  // Called once after the last window closed, before CEF shuts down. Must
  // finish pending writes (e.g. DbWorker::Shutdown) before returning.
  virtual void Shutdown() {}

  // Tab events (all windows). |info| is the state after the change.
  virtual void OnTabCreated(const TabInfo& info) {}
  // |window_closing|: the whole window is closing (not a single-tab close).
  virtual void OnTabClosed(const TabInfo& info, bool window_closing) {}
  virtual void OnTabActivated(const TabInfo& info) {}
  // A main-frame navigation committed; info.url is the new URL.
  virtual void OnTabNavigated(const TabInfo& info, NavigationKind kind) {}
  virtual void OnTabTitleChanged(const TabInfo& info) {}
  // A frame of a tab (main frame or subframe) committed a navigation and is
  // about to load its document (CefLoadHandler::OnLoadStart). For the main
  // frame this follows OnTabNavigated. Used for document-start work such as
  // Shields' cosmetic filtering (frame->ExecuteJavaScript).
  virtual void OnFrameLoadStart(const TabInfo& info, CefRefPtr<CefFrame> frame) {}
  // |last_window|: the app is quitting (the window was the last one).
  virtual void OnWindowClosed(int window_id, bool last_window) {}
  // The whole app is about to quit (e.g. macOS Quit closes every window at
  // once): windows closing after this are part of the session, not "closed".
  virtual void OnQuitRequested() {}

  // A Ctrl/Cmd or Alt key combination that no core shortcut handled, in any
  // window (sidebar or tab focused). |active| is that window's active tab
  // (tab_id 0 if none). |key| is the Windows virtual-key code ('H', 'D', ...)
  // on every platform. Return true to consume the key. Core shortcuts (KEY-001:
  // Ctrl+T/W/L/R/N/Tab, Ctrl+Shift+N, Alt+D, Alt+Left/Right, F5/F6/F12,
  // Ctrl+Shift+I) win. |active|.is_private tells a private window.
  virtual bool OnShortcut(const TabInfo& active, int key, bool primary,
                          bool shift, bool alt) {
    return false;
  }

  // May internal page |page_host| call |cmd| (one of this feature's own
  // commands)? The sidebar may call every command; pages only what is
  // allowed here. Default: nothing.
  virtual bool AllowCommandFromPage(std::string_view page_host,
                                    std::string_view cmd) const {
    return false;
  }
  // Handles one "<name>.*" command. Must reply exactly once (may be later,
  // e.g. after a database query).
  virtual void HandleCommand(const BridgeRequest& request,
                             BridgeCallback callback) {
    ReplyError(callback, 404, "unknown command");
  }

  // The feature that returns a handler here receives every tab's downloads
  // (DL-001). Asked once per window when it is created; the first non-null
  // answer wins. Without one, downloads go to the default folder silently.
  virtual CefRefPtr<CefDownloadHandler> GetDownloadHandler() { return nullptr; }

  // The feature that returns a handler here sees every resource request of
  // every tab (Shields, SHLD-001): main frame, subframes and subresources.
  // Asked once per window when it is created; the first non-null answer
  // wins. The handler's methods run on the IO thread, NOT the UI thread:
  // it must be thread-safe and must not call back into features directly
  // (use PostToUi). Requests of the sidebar never reach it. Map a request to
  // its tab with TabInfo::browser_id (kept from the tab events).
  virtual CefRefPtr<CefResourceRequestHandler> GetResourceRequestHandler() {
    return nullptr;
  }
};

// Registry of all features (UI thread only).
class FeatureRegistry {
 public:
  using Factory = std::unique_ptr<Feature> (*)();

  static FeatureRegistry& Get();
  // Static registration hook (see VEYRA_REGISTER_FEATURE).
  static bool AddFactory(Factory factory);

  // Instantiates every registered feature (sorted by name) and starts them.
  void StartAll(FeatureHost& host);
  bool OpenStartupWindows(FeatureHost& host);
  void ShutdownAll();

  // Feature whose name is the prefix of |cmd| ("history.search" -> history).
  Feature* FindForCommand(std::string_view cmd) const;
  const std::vector<std::unique_ptr<Feature>>& features() const { return features_; }

  template <typename Fn>
  void ForEach(Fn&& fn) const {
    for (const auto& f : features_) fn(*f);
  }

 private:
  static std::vector<Factory>& Factories();
  std::vector<std::unique_ptr<Feature>> features_;
  bool started_ = false;
};

#define VEYRA_FEATURE_CONCAT_INNER(a, b) a##b
#define VEYRA_FEATURE_CONCAT(a, b) VEYRA_FEATURE_CONCAT_INNER(a, b)
// Use once in the feature's .cc file: VEYRA_REGISTER_FEATURE(HistoryFeature);
#define VEYRA_REGISTER_FEATURE(Class)                                       \
  static const bool VEYRA_FEATURE_CONCAT(kVeyraFeatureRegistered_, Class) = \
      ::veyra::FeatureRegistry::AddFactory(                                 \
          []() -> std::unique_ptr<::veyra::Feature> {                       \
            return std::make_unique<Class>();                               \
          })

}  // namespace veyra
