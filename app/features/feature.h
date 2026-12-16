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
//
// Profiles (PRF-001, docs/adr/0011-profiles.md): every loaded profile owns
// its own FeatureRegistry, i.e. its own instance of every feature, started
// when the profile's first window opens and shut down when its last window
// closes (or at quit). A feature instance only ever sees its own profile:
// its FeatureHost's DataDir()/Prefs()/RequestContext() are the profile's,
// tab events and bridge commands come from that profile's windows only, and
// Broadcast/OpenUrl/OpenWindow/AllTabs act on those windows only. Never keep
// process-wide state in a feature (statics, globals): a second profile runs
// a second instance in the same process.

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "app/core/bookmarks_bar.h"
#include "app/core/url_input.h"
#include "app/core/tabs/tab_sleep.h"
#include "app/services/commands/command_registry.h"
#include "include/cef_browser.h"
#include "include/cef_download_handler.h"
#include "include/cef_drag_data.h"
#include "include/cef_frame.h"
#include "include/cef_permission_handler.h"
#include "include/cef_process_message.h"
#include "include/cef_request_context.h"
#include "include/cef_resource_request_handler.h"
#include "include/cef_values.h"
#include "include/wrapper/cef_message_router.h"

namespace veyra {

namespace prefs {
class Prefs;
}

class Feature;

struct TabInfo {
  int window_id = 0;  // Unique per window for the process lifetime.
  int tab_id = 0;     // Unique across all windows for the process lifetime.
  int index = 0;      // Position in its window's tab list.
  std::string url;
  std::string title;  // The page's own title (history records this one).
  // TAB-014: the name the user gave the tab, or empty. Shown instead of
  // |title| wherever Veyra lists tabs (display_title()).
  std::string custom_title;
  bool active = false;  // Active tab of its window.
  bool pinned = false;  // PIN-001.
  int group_id = 0;     // Its tab group (TabGroupInfo::id), 0: none.
  // The tab's favicon as a small PNG data URL, or empty (TAB-004).
  std::string favicon;
  // The tab belongs to a private window (INC-001): features must not store
  // anything about it on disk (history, session, downloads list, ...).
  bool is_private = false;
  // CefBrowser::GetIdentifier() of the tab's browser (0 before it exists).
  // Lets IO-thread code (resource request handlers) map requests to tabs.
  int browser_id = 0;
  // MEM-001: a placeholder without a browser (put to sleep, or restored and
  // not activated yet, MEM-006).
  bool sleeping = false;
  // MEM-002: CEF reported camera / microphone / screen capture
  // (OnMediaAccessChange; silent for Chrome-style tabs in CEF 158, where
  // SleepTab's page check looks for live MediaStreams instead).
  bool capturing = false;
  // TAB-005: the tab plays audible media (the speaker is shown: playing,
  // unmuted media, kept for 2 s after it stops) and whether the user muted it.
  bool audible = false;
  bool muted = false;
  // MEM-009: the user chose "Never sleep this tab": automatic sleeping,
  // memory pressure and "Sleep other tabs" leave it awake (session: kept).
  bool keep_awake = false;
  // Mirrored tab groups (app/features/sharedgroups): the tab's ID in the
  // account's mirrored group, or empty.
  std::string mirror_id;
  // TAB-017: a ghost tab closes by itself after |ghost_minutes| (0: the
  // profile's setting) without use and never leaves the device: features
  // must not sync it, list it on other devices or record it in history.
  // |ghost_last_used_ms|: when it was last used (wall clock ms; session).
  bool ghost = false;
  int ghost_minutes = 0;
  int64_t ghost_last_used_ms = 0;
  // WS-001: the split view pair the tab is in: a window-local number shared by the two tabs (0: none), the first
  // (left / top) pane's share in permille and whether the panes are one above the other (session, schema v13).
  int split = 0;
  int split_ratio = 500;
  bool split_vertical = false;
  // WS-002: the space the tab is in (app/features/spaces/core/space_list.h) and TAB-013: when it was last used
  // (wall ms; the active tab: when it was shown).
  std::string space;
  int64_t last_used_ms = 0;

  const std::string& display_title() const { return custom_title.empty() ? title : custom_title; }
};

// A tab group of one window (GRP-001). Ids are unique across windows for the
// process lifetime; |color| is one of veyra::tabs::kGroupColors or a custom
// "#rrggbb" (veyra::tabs::IsValidGroupColor).
struct TabGroupInfo {
  int id = 0;
  std::string title;
  std::string color;
  bool collapsed = false;
  // Mirrored on all devices (app/features/sharedgroups): the group's ID in
  // the account, or empty.
  std::string mirror_id;
  int window_id = 0;  // Set by FeatureHost::AllGroups only.
};

// One tab of a window to restore (session restore, reopen closed window).
struct RestoredTab {
  std::string url;
  std::string title;    // Shown until the tab loads (MEM-006 placeholder).
  std::string custom_title;  // TAB-014: the tab's name, or empty.
  std::string favicon;  // PNG data URL or empty.
  bool pinned = false;
  int group_id = 0;     // A RestoredWindow::groups id, 0: none.
  std::string mirror_id;  // TabInfo::mirror_id.
  // TAB-017 (TabInfo::ghost): restored still a ghost, idle since
  // |ghost_last_used_ms| (wall ms; the session drops expired ones).
  bool ghost = false;
  int ghost_minutes = 0;
  int64_t ghost_last_used_ms = 0;
  bool muted = false;  // TAB-005: restored muted.
  bool keep_awake = false;  // MEM-009: restored "Never sleep this tab".
  int split = 0;  // WS-001: TabInfo::split* (tabs with the same number come back as a pair).
  int split_ratio = 500;
  bool split_vertical = false;
  std::string space;           // WS-002: TabInfo::space ("" = the window's first space).
  int64_t last_used_ms = 0;    // TAB-013: TabInfo::last_used_ms (0 = unknown).
};

// Where a window is on screen (WIN-004): its normal (restored) bounds in
// screen DIP and whether it is maximized or full screen. A minimized window
// reports the state it will restore to. width/height 0: unknown.
// SES-001: also the window's own look that a restart keeps: its sidebar
// hidden (Ctrl/Cmd+Shift+E) and, for state 2, whether the system put it in
// full screen (macOS green button: the sidebar stays) rather than Veyra's
// own full screen (F11 / Ctrl+Cmd+F: sidebar and strip hidden).
struct WindowPlacement {
  int x = 0;
  int y = 0;
  int width = 0;
  int height = 0;
  int state = 0;  // 0 normal, 1 maximized, 2 full screen.
  bool sidebar_hidden = false;
  bool system_fullscreen = false;

  bool valid() const { return width > 0 && height > 0; }
  bool operator==(const WindowPlacement&) const = default;
};

struct RestoredWindow {
  std::vector<RestoredTab> tabs;  // In order; pinned tabs first.
  // Groups referenced by |tabs| (ids local to this window; the window code
  // gives them new process-wide ids).
  std::vector<TabGroupInfo> groups;
  int active_index = 0;
  // Where to put the window (invalid: cascade like a new window). Bounds
  // off every current monitor are moved onto one.
  WindowPlacement placement;
};

enum class NavigationKind {
  kTyped,        // Address bar, new tab, restore, bookmarks.
  kLink,         // Link click, form submit, script navigation.
  kReload,
  kBackForward,
  kOther,
};

// A submenu a feature adds to a web page's context menu: the page menu (no
// link, selection or editable field) or a link's menu, e.g. "Send page to
// device" / "Send link to device" (SYNC-012). |run| gets the index of the
// chosen item; it runs after the menu closed.
struct PageMenu {
  std::string label;               // "Send page to &device"
  std::vector<std::string> items;  // At most 20 are shown.
  std::function<void(size_t index)> run;
};

// A plain item a feature adds to a web page's context menu (RL-001 "Add page
// to reading list"), next to the submenu above: the page menu or a link's
// menu. |run| runs after the menu closed. From Feature::PageMenuItems
// (TRN-004/006 translation) |for_selection| items follow the selection's
// search item (only when text is selected), the others go at the end of the
// page menu.
struct PageMenuItem {
  std::string label;
  std::function<void()> run;
  bool for_selection = false;  // PageMenuItems only.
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

// A message for the notice bar of a window (FeatureHost::ShowNotice): one
// line of text, up to two actions and a close button. Running an action or
// closing removes the notice.
struct NoticeAction {
  std::string label;
  std::function<void()> run;  // UI thread.
};
// How the bar looks (SAFE-004): calm (the window's own colors), a warning (amber) or a danger (red, white text).
enum class NoticeStyle { kCalm, kWarning, kDanger };
struct Notice {
  std::string id;
  std::string text;  // One line, or two separated by '\n' (what happened, then what to do).
  std::vector<NoticeAction> actions;  // At most 2 are shown.
  NoticeStyle style = NoticeStyle::kCalm;
};

// What the browser offers to features. Implemented by the window code; one
// host per profile, and everything below is scoped to that profile ("every
// window" means every window of this profile, private windows opened from
// it included).
class FeatureHost {
 public:
  virtual ~FeatureHost() = default;
  // Folder for Veyra's own data files: <profile>/Veyra (created). Chromium
  // owns everything else in the profile; never write outside this folder.
  virtual std::string DataDir() const = 0;
  // The typed settings store of this host's profile (app/services/prefs,
  // <profile>/Veyra/prefs.db). Each profile has its own store.
  virtual prefs::Prefs& Prefs() = 0;
  // The profile's request context (the global context for the Default
  // profile): theme (SetChromeColorScheme), cookies, cache. Private windows
  // use a separate in-memory context that is not this one.
  virtual CefRefPtr<CefRequestContext> RequestContext() const = 0;
  // The address-bar search template of this profile's windows ("{q}" or
  // "%s" is the query; empty = the built-in default). Set by the search
  // feature from the default engine.
  virtual void SetSearchTemplate(const std::string& search_template) = 0;
  // Address-bar keywords (OMN-006, app/core/url_input.h) of one |source|:
  // "engines" (search feature) or "bookmarks" (bookmarks feature). Replaces
  // that source's previous list. Engine keywords win over bookmark keywords
  // when both use the same word. Applied to Enter in every window of the
  // profile (private windows included).
  virtual void SetSearchKeywords(const std::string& source,
                                 std::vector<SearchKeyword> keywords) {}
  // Every keyword of the profile, in matching order (engines first).
  virtual std::vector<SearchKeyword> SearchKeywords() const { return {}; }
  // The contents of the "Bookmarks bar" folder (bookmarks feature; TB-004):
  // every window of the profile (private ones included) shows them in its
  // bookmarks bar while the "bookmarks.showBar" pref is on. Replaces the
  // previous list.
  virtual void SetBookmarksBar(std::vector<bookmarks_bar::Item> items) {}
  // The in-memory request context of private windows, if one is open (null
  // otherwise). For requests made on behalf of a private window (remote
  // search suggestions, INC-005) so nothing reaches the profile's disk.
  virtual CefRefPtr<CefRequestContext> PrivateRequestContext() const {
    return nullptr;
  }
  // Every feature's resource request handler of this profile (Shields, the
  // referrer cap, ...; Feature::GetResourceRequestHandler), chained like the
  // one every tab gets. For a browser a feature creates itself that is not a
  // tab (the ambient player's hidden YouTube host), so the same filtering
  // applies to it. Null if no feature has one. Call after Start (not from
  // it: the other features may not have started yet).
  virtual CefRefPtr<CefResourceRequestHandler> RequestHandlers() { return nullptr; }
  // Sends {event, data} to the sidebar of every window and to every internal
  // page that subscribed. Event names are "<feature>.<what>".
  virtual void Broadcast(const std::string& event,
                         CefRefPtr<CefDictionaryValue> data) = 0;
  // The same for one window only (its sidebar and its internal pages), e.g.
  // "open the Stash popover here". Unknown ids are ignored.
  virtual void SendToWindow(int window_id, const std::string& event,
                            CefRefPtr<CefDictionaryValue> data) {
    Broadcast(event, data);
  }
  // The same for one tab's internal page only (its event subscription), e.g.
  // a workspace page's timer (WRK-006). Unknown ids and pages without a
  // subscription are ignored.
  virtual void SendToTab(int tab_id, const std::string& event,
                         CefRefPtr<CefDictionaryValue> data) {}
  // Opens |url| (already a URL, not address-bar text). With a non-zero
  // |tab_id| it acts relative to that tab's window: kCurrentTab loads it in
  // that tab, the tab dispositions add a tab to that window, kNewWindow opens
  // a window of the same kind, so a URL opened for a private tab stays
  // private (INC-001). Without |tab_id|: relative to the profile's most
  // recently active window (which may be a private window); a new window of
  // the profile if it has none.
  virtual void OpenUrl(const std::string& url, OpenDisposition disposition,
                       int tab_id = 0) = 0;
  // Opens a new window of this profile with these tabs (session restore).
  // |active_index| is clamped. An empty list opens one new tab page.
  // |is_private| opens a private window (in-memory profile, INC-001);
  // session restore never does.
  virtual void OpenWindow(const std::vector<std::string>& urls,
                          int active_index, bool is_private = false) = 0;
  // Opens a normal window of this profile with these tabs, pinned state and
  // groups (session restore, PIN-002, GRP-001). Only the active tab loads
  // now; the others are placeholders (title, favicon) that load when first
  // activated (MEM-006).
  virtual void RestoreWindow(const RestoredWindow& window) {
    std::vector<std::string> urls;
    for (const RestoredTab& t : window.tabs) urls.push_back(t.url);
    OpenWindow(urls, window.active_index);
  }
  // Reopens one closed tab as a foreground tab of the most recently active
  // normal window: pinned if it was, and in a group like |group| (same name
  // and color; created if the window has none). |group| may be null.
  virtual void RestoreTab(const RestoredTab& tab, const TabGroupInfo* group) {
    OpenUrl(tab.url, OpenDisposition::kForegroundTab);
  }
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
  // MEM-001/MEM-002: puts a background tab to sleep (closes its browser and
  // keeps a placeholder that reloads when activated) after checking that it
  // plays no audible media and has no unsaved input; never the active tab of
  // a window, never a tab using the camera/microphone. |done| (may be null)
  // receives the outcome, possibly later. Unknown ids: kUnknownTab.
  virtual void SleepTab(int tab_id, std::function<void(tabs::SleepOutcome)> done) {
    if (done) done(tabs::SleepOutcome::kUnknownTab);
  }
  // REL-004/REL-009: shows |notice| in the notice bar of the profile's most
  // recently active normal window (a calm bar above the page, never a modal
  // dialog). A notice with the same id replaces the shown one. False if the
  // profile has no normal window yet (show it again later).
  virtual bool ShowNotice(const Notice& notice) { return false; }
  // Removes the notice with |id| from every window of the profile.
  virtual void HideNotice(const std::string& id) {}
  // SAFE-004: a notice about one tab of the profile (normal or private window), shown in its window's notice bar
  // while that tab is active. The tab's page leaves full screen first (the bar is hidden in full screen). A notice
  // with the same id replaces the shown one. False if the tab is unknown or closing.
  virtual bool ShowTabNotice(int tab_id, const Notice& notice) { return false; }
  // SAFE-004: the tab whose page has the keyboard focus in the most recently active Veyra window, if that window is
  // one of this profile's (normal or private): the window's active tab, when the browser that last got the focus
  // there (CefFocusHandler::OnGotFocus) is that tab's page and not the sidebar or another part of Veyra's own UI.
  // False otherwise (no window, another profile's window, Veyra's UI focused, a sleeping tab).
  virtual bool FocusedPageTab(TabInfo* out) const { return false; }
  // SAFE-004 "Leave this site": the tab goes back if it can, else shows the new tab page (normal and private tabs).
  virtual void LeavePage(int tab_id) {}
  // REL-011: a native Save dialog over window |window_id| (0 or unknown: the
  // profile's most recently active normal window). |default_path| is the
  // suggested file (UTF-8, full path); |accept| lists extensions (".zip").
  // |done| gets the chosen path, or "" when the user cancelled or there is
  // no window. UI thread.
  virtual void RunSaveDialog(int window_id, const std::string& title,
                             const std::string& default_path,
                             const std::vector<std::string>& accept,
                             std::function<void(std::string)> done) {
    done(std::string());
  }
  // The id (TabInfo::window_id) of the profile's most recently active normal
  // window, 0 if it has none. For things one window should show, e.g. a tab
  // sent from another device (SYNC-012): the event names this window and
  // only its sidebar shows it.
  virtual int ActiveWindowId() const { return 0; }
  // SFX-001: a moment a UI sound may mark, reported by the feature where it
  // happens: "download" (a download finished), "error" (one failed),
  // "bookmark" (one was added). Every feature of the profile hears it
  // (Feature::OnCue); the sounds feature (app/features/sounds/) decides
  // whether anything is heard. |is_private|: it happened in a private window.
  virtual void Cue(std::string_view cue, bool is_private) {}

  // ---- Mirrored tab groups (app/features/sharedgroups). Normal windows only
  // (private windows never mirror); ids as in TabInfo / TabGroupInfo. None of
  // these activates a tab or takes the focus.
  // Every group of the profile's normal windows, in window then strip order,
  // with TabGroupInfo::window_id set.
  virtual std::vector<TabGroupInfo> AllGroups() const { return {}; }
  // "" clears it (a normal group / tab again). Unknown ids are ignored.
  virtual void SetGroupMirrorId(int group_id, const std::string& mirror_id) {}
  virtual void SetTabMirrorId(int tab_id, const std::string& mirror_id) {}
  // A new group (title, color, mirror_id of |group|) at the end of the
  // profile's most recently active normal window, its tabs sleeping
  // placeholders (MEM-006). Returns the group id, 0 if there is no window.
  virtual int OpenGroup(const TabGroupInfo& group, const std::vector<RestoredTab>& tabs) { return 0; }
  // A sleeping placeholder in group |group_id| at |index| among its tabs.
  // Returns the tab id, 0 if the group is unknown.
  virtual int OpenTabInGroup(int group_id, int index, const RestoredTab& tab) { return 0; }
  // Moves a tab into group |group_id| at |index| among its tabs (a group of
  // another window: the tab is reopened there by URL, asleep).
  virtual bool MoveTabToGroup(int tab_id, int group_id, int index) { return false; }
  // A sleeping tab's placeholder now stands for |tab| (URL, title, favicon;
  // loaded when activated). False if the tab is awake or unknown.
  virtual bool RetargetSleepingTab(int tab_id, const RestoredTab& tab) { return false; }
  virtual bool SetGroupLook(int group_id, const std::string& title, const std::string& color) {
    return false;
  }
  // Takes the tabs out of their groups.
  virtual void UngroupTabs(const std::vector<int>& tab_ids) {}
  // Closes a tab like CloseTab, but a window's last tab first gets a new tab
  // page next to it, so the window stays open.
  virtual void CloseTabKeepWindow(int tab_id) { CloseTab(tab_id); }
  // Closes every window, so the app quits (self-tests finishing: since the
  // last tab keeps its window, TAB-001, closing every tab no longer quits).
  virtual void CloseAllWindows() {}

  // ---- Pinned tabs in sync (SYNC-050, app/features/pinsync). Normal
  // windows only; none of these activates a tab or takes the focus.
  // A pinned sleeping placeholder (MEM-006) in the profile's most recently
  // active normal window at |index| among its pinned tabs (clamped). Returns
  // the tab id, 0 if there is no window.
  virtual int OpenPinnedTab(int index, const RestoredTab& tab) { return 0; }
  // Moves a pinned tab to |index| among the pinned tabs of its own window.
  virtual bool MovePinnedTab(int tab_id, int index) { return false; }
  // Pins or unpins a tab of a normal window (PIN-001).
  virtual bool SetTabPinned(int tab_id, bool pinned) { return false; }

  // ---- Agent connector (AGT-004, app/features/agent). In-process bridge calls on behalf of a local MCP
  // client; the agent feature checks its allowlist first (app/features/agent/core/allowlist.h).
  // The feature of this profile that handles |cmd| ("history.search" -> history), or null.
  virtual Feature* FeatureForCommand(std::string_view cmd) const { return nullptr; }
  // Runs a window's own bridge command (tabs.*, groups.*, nav.*, window.*, commands.run) in normal window
  // |window_id| as its sidebar would, replying through |callback|. False (and no reply) if the window is
  // unknown, closing or private. A command the window does not know replies 404.
  virtual bool RunWindowCommand(int window_id, const std::string& cmd, CefRefPtr<CefDictionaryValue> args,
                                BridgeCallback callback) {
    return false;
  }
  // The browser of a tab of a normal window (null for unknown, closing, sleeping or private tabs).
  virtual CefRefPtr<CefBrowser> TabBrowser(int tab_id) const { return nullptr; }
  // A new normal window of this profile showing |url|; with |keep_focus| the window that was active stays in
  // front (the new one opens behind it). Returns the new window's id (0 on failure).
  virtual int OpenBackgroundWindow(const std::string& url, bool keep_focus) { return 0; }
  // A new tab at the end of normal window |window_id| showing |url|, activated or not. Returns its tab id (0 if
  // the window is unknown, closing or private).
  virtual int OpenTabInWindow(int window_id, const std::string& url, bool activate) { return 0; }
  // Creates the browser of a sleeping (placeholder) tab without activating it. False if the tab is unknown,
  // private or closing; true if it is awake already or now waking (its browser comes later).
  virtual bool WakeTab(int tab_id) { return false; }
  // Loads |url| (http(s) / about:blank, checked by the caller) in a tab of a normal window, waking it if it
  // sleeps. False if the tab is unknown, private or closing.
  virtual bool NavigateTab(int tab_id, const std::string& url) { return false; }
  // A short mark shown before the window's title (title strip and taskbar), e.g. "Claude" for the agent's
  // window; "" removes it. Unknown or private windows are ignored.
  virtual void SetWindowBadge(int window_id, const std::string& badge) {}
};

class Feature {
 public:
  virtual ~Feature() = default;

  // Command prefix: a feature named "history" receives every "history.*"
  // bridge command. Lowercase, unique.
  virtual std::string_view name() const = 0;

  // Called once when the profile is loaded (CEF is up), before the
  // profile's first window opens.
  virtual void Start(FeatureHost& host) {}
  // The first feature that returns true opens the profile's startup windows
  // itself (session restore); otherwise Veyra opens one window with a new
  // tab. Asked at app startup for each profile restored, and when a profile
  // without windows is opened (profile switcher).
  virtual bool OpenStartupWindows(FeatureHost& host) { return false; }
  // Called once after the profile's last window closed (always before CEF
  // shuts down). Must finish pending writes (e.g. DbWorker::Shutdown) before
  // returning. The instance is destroyed afterwards; opening the profile
  // again creates and starts new instances.
  virtual void Shutdown() {}

  // Tab events (all windows). |info| is the state after the change.
  virtual void OnTabCreated(const TabInfo& info) {}
  // |window_closing|: the whole window is closing (not a single-tab close).
  virtual void OnTabClosed(const TabInfo& info, bool window_closing) {}
  // A tab of a window that stays open starts closing (the close button,
  // Ctrl+W, "close other tabs"), before its neighbour is activated: the
  // moment the user closed it. OnTabClosed follows once its browser is gone
  // (unload handlers may delay that). Tabs that close by themselves
  // (window.close()) only send OnTabClosed.
  virtual void OnTabClosing(const TabInfo& info) {}
  virtual void OnTabActivated(const TabInfo& info) {}
  // A main-frame navigation committed; info.url is the new URL.
  virtual void OnTabNavigated(const TabInfo& info, NavigationKind kind) {}
  virtual void OnTabTitleChanged(const TabInfo& info) {}
  // TabInfo::audible or TabInfo::muted changed (TAB-005; e.g. ambient sound
  // ducking, AMB-008). A closing tab sends OnTabClosed instead.
  virtual void OnTabAudioChanged(const TabInfo& info) {}
  // The window's tab strip changed: order, pinned state, groups (name, color,
  // collapsed) or a favicon (TAB-001, PIN-001, GRP-001). |tabs| are all its
  // tabs in order (closing ones excluded), |groups| its groups in order. A tab
  // moved here from another window (TAB-002) appears in this window's list
  // with the same tab_id and is not closed and created again.
  virtual void OnTabStripChanged(int window_id, const std::vector<TabInfo>& tabs,
                                 const std::vector<TabGroupInfo>& groups) {}
  // A frame of a tab (main frame or subframe) committed a navigation and is
  // about to load its document (CefLoadHandler::OnLoadStart). For the main
  // frame this follows OnTabNavigated. Used for document-start work such as
  // Shields' cosmetic filtering (frame->ExecuteJavaScript).
  virtual void OnFrameLoadStart(const TabInfo& info, CefRefPtr<CefFrame> frame) {}
  // A process message from the renderer of a tab's frame (main frame or
  // subframe) whose name starts with "veyra." (renderer-side feature code,
  // e.g. the password manager's form watch, passwords/password_renderer.h).
  // Untrusted input: take origins from |frame| (its committed URL as the
  // browser knows it), never from the message. Return true if handled.
  virtual bool OnFrameMessage(const TabInfo& info, CefRefPtr<CefFrame> frame,
                              CefRefPtr<CefProcessMessage> message) {
    return false;
  }
  // A tab's browser is about to be created (CefBrowserHost::CreateBrowser,
  // every tab of the profile's normal and private windows): add values to
  // |extra_info|, keys starting with the feature's name. CEF hands them to
  // every renderer process of the tab before its first document runs
  // (CefRenderProcessHandler::OnBrowserCreated) and keeps a copy per tab, so
  // keep it small. It is fixed at creation: later changes must reach running
  // renderers another way (process messages). Shields: SHLD-006.
  virtual void AddTabExtraInfo(bool is_private, CefRefPtr<CefDictionaryValue> extra_info) {}
  // False while the data AddTabExtraInfo hands out is still loading: the
  // window waits with creating tab browsers (VeyraWindow::
  // StartNextTabCreation, at most 2 s per window), since a tab
  // created now would miss it for its whole life. Shields: the standard
  // engine (a fresh profile compiles it at its first start, ~0.3 s on an M2).
  virtual bool ReadyForTabCreation() const { return true; }
  // The main frame of a tab finished loading a document (CefLoadHandler::
  // OnLoadEnd; not for Veyra's error pages). |frame| is that main frame,
  // e.g. for CefFrame::GetSource (the reading list's reader check, PG-006).
  virtual void OnTabLoaded(const TabInfo& info, CefRefPtr<CefFrame> frame, int http_status) {}
  // |last_window|: it was the profile's last window (the app quits, or the
  // profile is closed while others stay open): Shutdown() follows, and the
  // window belongs to the profile's saved session, not to "closed" windows.
  virtual void OnWindowClosed(int window_id, bool last_window) {}
  // TAB-001 / PIN-002: sent before a normal window closes because its last
  // unpinned tab was closed while pinned tabs remain. Those pinned tabs must
  // outlive the window (the session keeps them for the next start).
  virtual void OnWindowClosingKeepsPinnedTabs(int window_id) {}
  // TAB-016: an undo reopened tabs that were closed in |window_id| (their
  // addresses): they are open again, so a recently-closed list drops them.
  virtual void OnClosedTabsReopened(int window_id, const std::vector<std::string>& urls) {}
  // A normal (not private) window was created, moved, resized, maximized,
  // restored or entered/left full screen (WIN-004). Sent once when the
  // window opens and then on every change (a drag sends many).
  virtual void OnWindowPlacementChanged(int window_id,
                                        const WindowPlacement& placement) {}
  // The whole app is about to quit (e.g. macOS Quit closes every window at
  // once): windows closing after this are part of the session, not "closed".
  virtual void OnQuitRequested() {}
  // The OS is ending the session (Windows log off / shut down / restart,
  // WM_ENDSESSION): the process is terminated right after this returns, with
  // the windows still open and Shutdown() never called. Write what must
  // survive now, synchronously (e.g. the session, SES-001), and mark the run
  // as ended cleanly. UI thread; OnQuitRequested() came first.
  virtual void OnSessionEnding() {}
  // A feature of this profile called FeatureHost::Cue (SFX-001). Must not
  // call Cue itself.
  virtual void OnCue(std::string_view cue, bool is_private) {}
  // A window's sidebar finished loading and listens for events now (its
  // "ui.ready"). Events a sidebar needs once at start go out here.
  virtual void OnSidebarReady(int window_id) {}
  // Something is dragged into a browser of a window (CefDragHandler::
  // OnDragEnter): the sidebar (|sidebar|) or a tab's page (|browser_id|, see
  // TabInfo::browser_id). Veyra Vault keeps the drag data (file paths, page
  // contents, links) to upload a drop by path (VAULT_SPEC 11.6). Read only;
  // the drop itself proceeds as usual.
  virtual void OnDragEnter(int window_id, int browser_id, bool sidebar, CefRefPtr<CefDragData> drag_data) {}

  // Commands this feature adds to the command registry (ARC-006,
  // app/services/commands/command_registry.h): each is listed in the command
  // palette (KEY-003) and bound to its default shortcuts (KEY-001). Ids start
  // with the feature's name ("history.open"). Asked once per window, when
  // the window builds its registry; window commands win a shortcut conflict.
  virtual std::vector<commands::CommandSpec> Commands() const { return {}; }
  // Runs one of Commands() for the window whose active tab is |active|
  // (tab_id 0 if the window has none; window_id is always set; is_private
  // tells a private window). Called from a shortcut, the command palette or
  // the main menu. Return false for an unknown id.
  virtual bool RunCommand(std::string_view id, const TabInfo& active) {
    return false;
  }
  // A short state for the browser's own UI, answered from memory on the UI
  // thread (no I/O): the Quick Wheel asks the workspace feature "pomodoro"
  // for its Focus / Skip slots. "" when unknown.
  virtual std::string BrowserUiState(std::string_view what) const { return {}; }

  // A context menu of |tab| is opening, for the page or (|link_url| not
  // empty, an openable http(s)/ftp/file link) for a link: fill |menu| and
  // return true to add a submenu (the first feature that does wins). Asked
  // every time; answer from memory (no I/O). Never asked for private
  // windows' tabs.
  virtual bool PageContextMenu(const TabInfo& tab, const std::string& link_url, PageMenu* menu) {
    return false;
  }

  // The same menus: plain items every feature may add (in feature-name
  // order; at most 10 in all are shown). Never asked for private windows'
  // tabs. Answer from memory (no I/O).
  virtual void PageContextItems(const TabInfo& tab, const std::string& link_url,
                                std::vector<PageMenuItem>* items) {}

  // Selection and page items for a context menu of |tab| (PageMenuItem with
  // for_selection; TRN-004/006). |selection| is the selected text ("" for
  // none). Asked every time, private windows included (unlike the two
  // above); answer from memory (no I/O). At most 10 items are shown in all.
  virtual void PageMenuItems(const TabInfo& tab, const std::string& selection,
                             std::vector<PageMenuItem>* items) {}

  // Legacy: a Ctrl/Cmd or Alt key combination that no registered command
  // (window or feature, see Commands()) handled, in any window (sidebar or
  // tab focused). |key| is the Windows virtual-key code on every platform.
  // Return true to consume the key. Prefer Commands(): those show up in the
  // palette with their shortcut.
  virtual bool OnShortcut(const TabInfo& active, int key, bool primary,
                          bool shift, bool alt) {
    return false;
  }

  // MEM-001/MEM-002: may |tab| (a background tab about to sleep) not sleep
  // now? True keeps it awake (SleepOutcome::kBusyPage), e.g. a workspace page
  // with a running timer or a save in flight (WRK-001/006). Asked for every
  // sleep, the user's own included; answer from memory.
  virtual bool KeepTabAwake(const TabInfo& tab) const { return false; }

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
  // A "Save link / image / video as" menu item was picked in the page of
  // |browser_id| for |url| (empty when Chromium saves the image's own
  // pixels); the download it starts follows shortly (DL-002: it always asks
  // where to save). UI thread; called on every feature of the window's
  // profile.
  virtual void OnSaveAsCommand(int browser_id, const std::string& url) {}
  // A frame of a tab (|browser_id|) starts a navigation (OnBeforeBrowse, not
  // cancelled by the window; |is_redirect| for each server redirect).
  // |user_gesture| is Chromium's bit for it; |transition| the
  // cef_transition_type_t. DL-010 uses it to tell downloads the user asked
  // for from drive-by downloads. Return true to cancel the navigation (SAFE-001: a subframe on a dangerous-site
  // list; main frames are held through InterceptMainFrameNavigation instead): the features after it (name order)
  // are then not told. UI thread; answer from memory.
  virtual bool OnNavigationStarting(int browser_id, bool main_frame, const std::string& url, bool user_gesture,
                                    uint32_t transition, bool is_redirect) {
    return false;
  }
  // SEC-020: a main-frame navigation of |tab| is about to start (OnBeforeBrowse, after Veyra's own rules let it
  // through; |is_redirect| for each server redirect). Return true to cancel it; the feature then loads what the tab
  // shows instead itself (posted, through |browser|'s main frame), e.g. app/features/httpsonly: the https:// address
  // first, or its warning page. The first feature that returns true wins, asked in InterceptOrder() order (then
  // name order). UI thread; answer from memory.
  virtual bool InterceptMainFrameNavigation(const TabInfo& tab, CefRefPtr<CefBrowser> browser,
                                            CefRefPtr<CefRequest> request, bool is_redirect) {
    return false;
  }
  // Lower is asked first by InterceptMainFrameNavigation. SAFE-001: the dangerous-site warning (-100) wins over
  // HTTPS-only's upgrade or warning page (0): a listed http:// site shows the dangerous-site warning.
  virtual int InterceptOrder() const { return 0; }
  // A page of tab |tab| asks for a permission (CefPermissionHandler::
  // OnShowPermissionPrompt: |permissions| is a cef_permission_request_types_t
  // mask). Return true to answer it (now or later, exactly once, through
  // |callback|); the first feature that does wins. Otherwise the window's
  // default applies. DL-010: the "download multiple files" prompt. UI thread.
  virtual bool OnPermissionPrompt(const TabInfo& tab, const std::string& requesting_origin, uint32_t permissions,
                                  CefRefPtr<CefPermissionPromptCallback> callback) {
    return false;
  }

  // SEC-023 pop-up guard (Shields): a web page in |opener| asks for a new tab
  // or window for |url| (window.open, a target=_blank link or form, a
  // middle / modifier click; |frame| is the frame that asked). True blocks
  // it; |*open_instead| (optional) is opened in its place. UI thread; the
  // first feature that blocks wins.
  virtual bool BlockPopup(const TabInfo& opener, CefRefPtr<CefFrame> frame, const std::string& url,
                          bool user_gesture, std::string* open_instead) {
    return false;
  }

  // A handler returned here sees every resource request of every tab
  // (Shields, SHLD-001; privacy, PRIV-014/SEC-024): main frame, subframes and
  // subresources. Asked once per window when it is created; every non-null
  // answer is chained in feature-name order (CombineResourceRequestHandlers
  // below), so a handler must answer OnBeforeResourceLoad synchronously and
  // must not assume it is the only one. The handler's methods run on the IO
  // thread, NOT the UI thread:
  // it must be thread-safe and must not call back into features directly
  // (use PostToUi). Requests of the sidebar never reach it. Map a request to
  // its tab with TabInfo::browser_id (kept from the tab events).
  virtual CefRefPtr<CefResourceRequestHandler> GetResourceRequestHandler() {
    return nullptr;
  }
};

// The feature instances of one profile (UI thread only). The factories are
// process-wide (VEYRA_REGISTER_FEATURE); each loaded profile owns one
// registry (app/core/profile_hub.h) holding its own instance of each.
class FeatureRegistry {
 public:
  using Factory = std::unique_ptr<Feature> (*)();

  // Static registration hook (see VEYRA_REGISTER_FEATURE).
  static bool AddFactory(Factory factory);

  FeatureRegistry() = default;
  FeatureRegistry(const FeatureRegistry&) = delete;
  FeatureRegistry& operator=(const FeatureRegistry&) = delete;

  // Instantiates every registered feature (sorted by name) and starts them.
  void StartAll(FeatureHost& host);
  bool OpenStartupWindows(FeatureHost& host);
  // Shuts every feature down (reverse order) and destroys them.
  void ShutdownAll();
  bool started() const { return started_; }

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

// One handler for a window from every feature's GetResourceRequestHandler()
// (null entries ignored; null if none): each request goes through all of
// them in the given order. OnBeforeResourceLoad stops at the first handler
// that does not return RV_CONTINUE; GetResourceHandler, GetCookieAccessFilter
// and GetResourceResponseFilter take the first non-null answer;
// OnProtocolExecution passes the same flag through every handler.
CefRefPtr<CefResourceRequestHandler> CombineResourceRequestHandlers(
    std::vector<CefRefPtr<CefResourceRequestHandler>> handlers);

// Process-wide hooks for the private windows' in-memory request context (shared by every profile, INC-001): each
// runs on the UI thread right after a new private context is initialized, before its first page loads (the VPN's
// proxy for private windows, app/features/vpn). The window code calls RunPrivateContextHooks. Remove with the id.
int AddPrivateContextHook(std::function<void(CefRefPtr<CefRequestContext>)> hook);
void RemovePrivateContextHook(int id);
void RunPrivateContextHooks(CefRefPtr<CefRequestContext> context);

}  // namespace veyra
