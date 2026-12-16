// Sleeping tabs of a VeyraWindow (a VeyraWindow part, kept out of
// veyra_window.cc): putting one tab to sleep, the page check before it, the
// scroll position after waking up, capture state and the manual commands.
// When to sleep is decided by the memory feature (app/features/memory/);
// the CEF-free rules are in app/core/tabs/tab_sleep.h.
//
// Sleeping = discarding (decision in docs/KNOWN_GAPS.md and
// docs/PERF_REFERENCE.md): the tab's browser is closed (force_close: no
// beforeunload prompt; see the page check for when a listener counts), the
// Tab stays with its title, favicon and URL and becomes the same placeholder
// as a lazily restored tab (MEM-006: Tab::lazy without a browser), so
// activating it creates a new browser through EnsureTabCreated(). The old
// browser closes asynchronously; until OnBeforeClose it is kept in
// sleeping_browsers_ so DoClose/OnBeforeClose recognise it and its other
// callbacks are ignored.
//
// Known gap: CEF 158 cannot restore navigation entries into a new browser
// (CefBrowserHost::GetNavigationEntries only reads them), so a woken tab
// starts a new back/forward history with the slept page.
//
// The page check (before sleeping) uses the DevTools protocol through
// CefBrowserHost::ExecuteDevToolsMethod: no DevTools front-end, nothing the
// page can see or patch:
//   Page.getFrameTree -> Page.createIsolatedWorld -> Runtime.evaluate
//   (tabs::ProbeScript() in that isolated world: audible media,
//   picture-in-picture, live MediaStreams, edited form fields, scroll
//   position) ->
//   Runtime.evaluate("window", main world, object only: no page code runs)
//   -> DOMDebugger.getEventListeners (a beforeunload listener, which means
//   unsaved changes if the user typed into the page: Tab::typed, from
//   OnPreKeyEvent).
// A woken page is scrolled back without DevTools: tabs::ScrollRestoreScript()
// through CefFrame::ExecuteJavaScript (main world; it only calls scrollTo with
// two numbers, so a page that patches it can at worst stay unscrolled).
//
// Capture (MEM-002): CefDisplayHandler::OnMediaAccessChange reports camera
// and microphone (and screen capture, which Chromium reports as video) for
// browsers whose media requests CEF handles; for Chrome-style tabs (Chrome's
// own permission UI) CEF 158 sends nothing, so the page check's live-stream
// signal (a media element showing a live MediaStream) is what works there.
// Media playback: CEF 158 has no audible state for Chrome-style browsers,
// hence the page check, plus the reports of the tab audio watch (TAB-005,
// app/core/veyra_window_audio.cc), which include cross-origin frames (Web
// Audio is not seen; docs/KNOWN_GAPS.md).
// DevTools and the hung-page notice: CEF creates its DevTools client on a
// browser's first ExecuteDevToolsMethod and keeps it attached until the
// browser closes (CEF 158 has no detach: CefDevToolsProtocolManager lives
// as long as the browser, and dropping the CefRegistration only removes the
// observer), and while a client is attached Chromium ignores an
// unresponsive renderer (WebContentsImpl::ShouldIgnoreUnresponsiveRenderer),
// so such a tab never gets the "isn't responding" notice (SES-006). So
// DevTools is used only where nothing else works: a tab the check puts to
// sleep closes its browser (and the client with it); a tab the audio watch
// already reports as playing stays awake without a check (timeout and
// pressure sleeps); scroll restore and the tests' scroll check use plain
// JavaScript. Left: a tab the check keeps awake for another reason (edited
// form, live stream, picture-in-picture, beforeunload after typing) keeps
// the client until it closes or sleeps later. The TAB-005 audio watch avoids
// DevTools for the same reason.
//
// Covers: MEM-001, MEM-002, MEM-004

#include <memory>
#include <utility>

#include "app/core/profile_hub.h"
#include "app/core/veyra_window.h"
#include "app/services/prefs/prefs.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_devtools_message_observer.h"
#include "include/cef_parser.h"
#include "include/cef_registration.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"
#include "veyra_build_config.h"

namespace veyra {
namespace {

// A page that does not answer within this time is not put to sleep.
constexpr int kPageCheckTimeoutMs = 4000;
constexpr char kObjectGroup[] = "veyra-memory";

CefRefPtr<CefDictionaryValue> DictAt(CefRefPtr<CefDictionaryValue> d, const char* key) {
  return d && d->GetType(key) == VTYPE_DICTIONARY ? d->GetDictionary(key) : nullptr;
}

double NumberAt(CefRefPtr<CefDictionaryValue> d, const char* key) {
  if (!d) return 0;
  switch (d->GetType(key)) {
    case VTYPE_INT: return d->GetInt(key);
    case VTYPE_DOUBLE: return d->GetDouble(key);
    default: return 0;
  }
}

bool BoolAt(CefRefPtr<CefDictionaryValue> d, const char* key) {
  return d && d->GetType(key) == VTYPE_BOOL && d->GetBool(key);
}

// Runs the DevTools calls of one page check in order and
// reports once: on success, on the first failed call or on timeout. UI
// thread only (CEF calls the observer there).
class PageCheck : public CefDevToolsMessageObserver {
 public:
  using Done = std::function<void(const tabs::PageProbe&)>;

  static void Start(CefRefPtr<CefBrowser> browser, std::string script, Done done) {
    CefRefPtr<PageCheck> check = new PageCheck(browser, std::move(script), std::move(done));
    check->registration_ = browser->GetHost()->AddDevToolsMessageObserver(check);
    check->Call("Page.getFrameTree", nullptr);
    CefPostDelayedTask(TID_UI, base::BindOnce(&PageCheck::Finish, check, false),
                       kPageCheckTimeoutMs);
  }

  void OnDevToolsMethodResult(CefRefPtr<CefBrowser> browser, int message_id, bool success,
                              const void* result, size_t result_size) override {
    if (finished_ || message_id != pending_id_) return;
    CefRefPtr<CefDictionaryValue> dict;
    if (success && result && result_size) {
      CefRefPtr<CefValue> value = CefParseJSON(result, result_size, JSON_PARSER_RFC);
      if (value && value->GetType() == VTYPE_DICTIONARY) dict = value->GetDictionary();
    }
    if (!dict) return Finish(false);
    switch (step_) {
      case 0: {  // Page.getFrameTree
        CefRefPtr<CefDictionaryValue> frame = DictAt(DictAt(dict, "frameTree"), "frame");
        if (!frame || frame->GetType("id") != VTYPE_STRING) return Finish(false);
        CefRefPtr<CefDictionaryValue> params = CefDictionaryValue::Create();
        params->SetString("frameId", frame->GetString("id"));
        params->SetString("worldName", "veyra");
        params->SetBool("grantUniveralAccess", false);  // (sic: protocol name)
        return Call("Page.createIsolatedWorld", params);
      }
      case 1: {  // Page.createIsolatedWorld
        if (dict->GetType("executionContextId") != VTYPE_INT) return Finish(false);
        CefRefPtr<CefDictionaryValue> params = CefDictionaryValue::Create();
        params->SetString("expression", script_);
        params->SetInt("contextId", dict->GetInt("executionContextId"));
        params->SetBool("returnByValue", true);
        params->SetBool("silent", true);
        return Call("Runtime.evaluate", params);
      }
      case 2: {  // Runtime.evaluate (isolated world)
        if (dict->HasKey("exceptionDetails")) return Finish(false);
        CefRefPtr<CefDictionaryValue> value = DictAt(DictAt(dict, "result"), "value");
        if (!value) return Finish(false);
        probe_.audible = BoolAt(value, "a");
        probe_.picture_in_picture = BoolAt(value, "p");
        probe_.live_stream = BoolAt(value, "c");
        probe_.dirty_form = BoolAt(value, "f");
        probe_.scroll_x = NumberAt(value, "x");
        probe_.scroll_y = NumberAt(value, "y");
        // The main world's window object (no page code runs for this).
        CefRefPtr<CefDictionaryValue> params = CefDictionaryValue::Create();
        params->SetString("expression", "window");
        params->SetString("objectGroup", kObjectGroup);
        params->SetBool("silent", true);
        return Call("Runtime.evaluate", params);
      }
      case 3: {  // Runtime.evaluate("window")
        CefRefPtr<CefDictionaryValue> object = DictAt(dict, "result");
        if (!object || object->GetType("objectId") != VTYPE_STRING) return Finish(false);
        CefRefPtr<CefDictionaryValue> params = CefDictionaryValue::Create();
        params->SetString("objectId", object->GetString("objectId"));
        return Call("DOMDebugger.getEventListeners", params);
      }
      case 4: {  // DOMDebugger.getEventListeners
        if (dict->GetType("listeners") != VTYPE_LIST) return Finish(false);
        CefRefPtr<CefListValue> listeners = dict->GetList("listeners");
        for (size_t i = 0; i < listeners->GetSize(); ++i) {
          CefRefPtr<CefDictionaryValue> l = listeners->GetDictionary(i);
          if (l && l->GetString("type") == "beforeunload") probe_.beforeunload = true;
        }
        CefRefPtr<CefDictionaryValue> params = CefDictionaryValue::Create();
        params->SetString("objectGroup", kObjectGroup);
        browser_->GetHost()->ExecuteDevToolsMethod(0, "Runtime.releaseObjectGroup", params);
        return Finish(true);
      }
      default:
        return Finish(false);
    }
  }

 private:
  PageCheck(CefRefPtr<CefBrowser> browser, std::string script, Done done)
      : browser_(browser), script_(std::move(script)), done_(std::move(done)) {}

  void Call(const char* method, CefRefPtr<CefDictionaryValue> params) {
    if (pending_id_ != 0) ++step_;
    pending_id_ = browser_->GetHost()->ExecuteDevToolsMethod(0, method, params);
    if (pending_id_ == 0) Finish(false);
  }

  void Finish(bool ok) {
    if (finished_) return;
    finished_ = true;
    registration_ = nullptr;  // Unregisters (breaks the reference cycle).
    // The pending timeout task keeps this object alive, not the browser.
    browser_ = nullptr;
    probe_.ok = ok;
    Done done = std::move(done_);
    if (done) done(probe_);
  }

  CefRefPtr<CefBrowser> browser_;
  const std::string script_;
  Done done_;
  CefRefPtr<CefRegistration> registration_;
  int pending_id_ = 0;
  int step_ = 0;
  bool finished_ = false;
  tabs::PageProbe probe_;
  IMPLEMENT_REFCOUNTING(PageCheck);
};

void LogOutcome(int id, tabs::SleepOutcome outcome) {
  // No URL (REL-007): the tab id and the outcome only. Rare (at most a few
  // tabs per timeout or pressure signal), so at the default level.
  LOG(WARNING) << "Tab " << id << " sleep: " << tabs::SleepOutcomeName(outcome);
}

}  // namespace

bool VeyraWindow::IsSleepingBrowser(CefRefPtr<CefBrowser> browser) const {
  return browser && sleeping_browsers_.count(browser->GetIdentifier()) > 0;
}

bool VeyraWindow::HasTabBrowser(CefRefPtr<CefBrowser> browser) {
  return FindTabByBrowser(browser) || IsSleepingBrowser(browser);
}

bool VeyraWindow::IsTabSleeping(int id) const {
  for (const auto& tab : tabs_) {
    if (tab->id == id) return tab->lazy && !tab->browser;
  }
  return false;
}

void VeyraWindow::SleepTab(int id, bool manual_single, SleepDone done) {
  auto finish = [&](tabs::SleepOutcome outcome) {
    LogOutcome(id, outcome);
    if (done) done(outcome);
  };
  Tab* tab = FindTabById(id);
  if (!tab || tab->closing || closing_ || !InAnyStrip(id)) {  // WS-002: other spaces' tabs sleep too.
    return finish(tabs::SleepOutcome::kUnknownTab);
  }
  // WS-001: the pane shown next to the active tab counts as the active tab.
  if (id == active_tab_id_ || id == SplitPartnerShown()) return finish(tabs::SleepOutcome::kActive);
  if (!tab->browser || tab->lazy || tab->probing || id == creating_tab_id_) {
    return finish(tabs::SleepOutcome::kNotLoaded);
  }
  if (!tabs::IsSleepableUrl(tab->url)) return finish(tabs::SleepOutcome::kUnsupportedPage);
  // MEM-009: only the user's own "Sleep tab" on this very tab puts it to sleep.
  if (tab->keep_awake && !manual_single) return finish(tabs::SleepOutcome::kKeptAwake);
  if (tab->capturing) return finish(tabs::SleepOutcome::kCapturing);
  if (tab->browser->GetHost()->HasDevTools()) return finish(tabs::SleepOutcome::kDevTools);
  // WRK-001/006: a page that asked to stay awake (a running timer, a save in flight).
  {
    const TabInfo info = MakeTabInfo(*tab);
    bool busy = false;
    Features().ForEach([&](Feature& f) { busy = busy || f.KeepTabAwake(info); });
    if (busy) return finish(tabs::SleepOutcome::kBusyPage);
  }
  // Playing media keeps it awake anyway (timeout and pressure sleeps): no
  // page check, so no DevTools client stays on the tab (see top).
  if (!manual_single && tab->audio_reports.playing()) {
    return finish(tabs::SleepOutcome::kPlayingMedia);
  }
  // Internal pages (and Veyra's error page standing in for a failed URL) run
  // no page script worth checking: they sleep right away, without scroll.
  if (!tabs::NeedsPageProbe(tab->url) || ShowsErrorPage(tab->browser)) {
    DiscardTab(tab, tabs::PageProbe());
    return finish(tabs::SleepOutcome::kSlept);
  }
  tab->probing = true;
  CefRefPtr<CefBrowser> browser = tab->browser;
  CefRefPtr<VeyraWindow> self(this);
  PageCheck::Start(browser, tabs::ProbeScript(),
                   [self, id, browser, manual_single, done](const tabs::PageProbe& probe) {
                     self->FinishSleep(id, browser, manual_single, probe, done);
                   });
}

void VeyraWindow::FinishSleep(int id, CefRefPtr<CefBrowser> browser, bool manual_single,
                              const tabs::PageProbe& probe, SleepDone done) {
  auto finish = [&](tabs::SleepOutcome outcome) {
    LogOutcome(id, outcome);
    if (done) done(outcome);
  };
  Tab* tab = FindTabById(id);
  if (tab) tab->probing = false;
  // The tab may have moved to another window meanwhile (TAB-002).
  if (!tab) {
    for (VeyraWindow* w : LiveWindows()) {
      if (w != this && w->FindTabById(id)) {
        return w->FinishSleep(id, browser, manual_single, probe, done);
      }
    }
  }
  if (!tab || tab->closing || closing_ || !InAnyStrip(id) || !tab->browser ||
      !tab->browser->IsSame(browser)) {
    return finish(tabs::SleepOutcome::kNotLoaded);
  }
  // Things that may have changed during the check.
  if (id == active_tab_id_ || id == SplitPartnerShown()) return finish(tabs::SleepOutcome::kActive);  // WS-001.
  if (tab->capturing) return finish(tabs::SleepOutcome::kCapturing);
  tabs::PageProbe checked = probe;
  checked.typed = tab->typed;
  // The tab audio watch (TAB-005) also hears cross-origin frames (other
  // renderer processes) and playing elements that left the document.
  checked.audible = checked.audible || tab->audio_reports.playing();
  const tabs::SleepOutcome outcome = tabs::DecideAfterProbe(checked, manual_single);
  if (outcome != tabs::SleepOutcome::kSlept && checked.ok) {
    // Which signal kept it awake (no URL, REL-007).
    LOG(WARNING) << "Tab " << id << " page check: audible=" << checked.audible
                 << " pip=" << checked.picture_in_picture << " stream=" << checked.live_stream
                 << " form=" << checked.dirty_form << " beforeunload=" << checked.beforeunload
                 << " typed=" << checked.typed;
  }
  if (outcome == tabs::SleepOutcome::kSlept) DiscardTab(tab, checked);
  finish(outcome);
}

void VeyraWindow::DiscardTab(Tab* tab, const tabs::PageProbe& probe) {
  CefRefPtr<CefBrowser> browser = tab->browser;
  tab->restore_scroll = probe.ok && tabs::CanRestoreScroll(tab->url) &&
                        (probe.scroll_x > 0 || probe.scroll_y > 0);
  tab->scroll_x = probe.scroll_x;
  tab->scroll_y = probe.scroll_y;
  tab->sleep_url = tab->url;
  // The placeholder: same state as a lazily restored tab (MEM-006).
  tab->browser = nullptr;
  tab->lazy = true;
  tab->loading = false;
  tab->can_go_back = false;  // Known gap: history is not kept (see top).
  tab->can_go_forward = false;
  tab->main_frame_loaded = false;
  tab->error_frame = nullptr;
  tab->error_page_allowed.clear();
  ++tab->error_seq;    // Pending error-page work is stale.
  ++tab->favicon_seq;  // So is a pending favicon download (the icon stays).
  ++tab->sleep_count;
  // An internal page's event subscription dies with its browser.
  page_subscriptions_.erase(tab->id);
  // And its audio (TAB-005).
  tab->audio_reports.Clear();
  tab->audible.Reset();  // The strip change below pushes the state.
  sleeping_browsers_[browser->GetIdentifier()] = browser;
  if (tab_container_) {
    platform::SetTabWindowVisible(browser->GetHost()->GetWindowHandle(), false, CefSize());
  }
  // Forced: no beforeunload prompt for a tab nobody looks at (a listener on
  // a page the user typed into was refused by the page check).
  browser->GetHost()->CloseBrowser(/*force_close=*/true);
  NotifyStripChanged();  // Sidebar (dimmed) and features (TabInfo::sleeping).
}

void VeyraWindow::RestoreScrollAfterWake(Tab* tab, CefRefPtr<CefFrame> frame) {
  tab->restore_scroll = false;  // One attempt per wake-up.
  if (!tab->browser || frame->GetURL().ToString() != tab->sleep_url) return;
  // Not through DevTools (a client would stay attached, see top).
  frame->ExecuteJavaScript(tabs::ScrollRestoreScript(tab->scroll_x, tab->scroll_y),
                           frame->GetURL(), 0);
}

#if VEYRA_TEST_HOOKS
void VeyraWindow::SetTabFrozenForTest(int id, bool frozen) {
  Tab* tab = FindTabById(id);
  if (!tab || !tab->browser) return;
  CefRefPtr<CefDictionaryValue> params = CefDictionaryValue::Create();
  params->SetString("state", frozen ? "frozen" : "active");
  tab->browser->GetHost()->ExecuteDevToolsMethod(0, "Page.setWebLifecycleState", params);
}
#endif

void VeyraWindow::NoteKeyInput(CefRefPtr<CefBrowser> browser, const CefKeyEvent& event) {
  // Characters, and the editing keys that change text without one
  // (Backspace, Delete, Ctrl/Cmd+V or X). Shortcuts alone do not count.
  constexpr int kBack = 0x08, kDelete = 0x2E, kV = 0x56, kX = 0x58;
  const bool primary = (event.modifiers & (EVENTFLAG_CONTROL_DOWN | EVENTFLAG_COMMAND_DOWN)) != 0;
  // Ctrl+letter shortcuts arrive as control characters (< 0x20): skipped.
  const bool edit = (event.type == KEYEVENT_CHAR && event.character >= 0x20) ||
                    (event.type == KEYEVENT_RAWKEYDOWN &&
                     (event.windows_key_code == kBack || event.windows_key_code == kDelete ||
                      (primary && (event.windows_key_code == kV || event.windows_key_code == kX))));
  if (!edit) return;
  if (Tab* tab = FindTabByBrowser(browser)) tab->typed = true;
}

void VeyraWindow::OnMediaAccessChange(CefRefPtr<CefBrowser> browser, bool has_video_access,
                                      bool has_audio_access) {
  if (VeyraWindow* owner = MovedTabOwner(browser)) {
    return owner->OnMediaAccessChange(browser, has_video_access, has_audio_access);
  }
  Tab* tab = FindTabByBrowser(browser);
  if (!tab) return;
  const bool capturing = has_video_access || has_audio_access;
  if (tab->capturing == capturing) return;
  tab->capturing = capturing;
  LOG(WARNING) << "Tab " << tab->id << " capture " << (capturing ? "started" : "stopped");
  // The memory feature re-plans (a tab that stopped capturing may sleep).
  NotifyStripChanged();
}

// ---------------------------------------------------------------------------
// Manual commands (MEM-004): tab menu, tab.sleep / tab.sleepOthers.

bool VeyraWindow::SleepTabCommand(int id) {
  Tab* tab = FindTabById(id);
  if (!tab || tab->closing || !strip_.Contains(id) || !tab->browser || tab->lazy) return false;
  if (id == active_tab_id_) {
    // The active tab never sleeps: the tab used before it takes over first.
    const int next = CloseSuccessor(id, {});
    if (!next) return false;
    ActivateTab(next);
  }
  SleepTab(id, /*manual_single=*/true);
  return true;
}

int VeyraWindow::SleepOtherTabs(int id) {
  if (!strip_.Contains(id)) return 0;
  if (id != active_tab_id_) ActivateTab(id);
  // Pinned tabs stay (like "Close other tabs", PIN-001), and so do the sites
  // the user never wants asleep (MEM-002).
  const std::vector<std::string> sites =
      tabs::ParseSiteList(profile_->prefs().GetString(tabs::kNeverSleepSitesPref));
  std::vector<int> ids;
  for (const tabs::TabEntry& e : strip_.tabs()) {
    if (e.id == id || e.pinned) continue;
    const Tab* t = FindTabById(e.id);
    if (!t || !t->browser || t->lazy || t->keep_awake || tabs::SiteListMatches(t->url, sites)) continue;
    ids.push_back(e.id);
  }
  for (int other : ids) SleepTab(other, /*manual_single=*/false);
  return static_cast<int>(ids.size());
}

bool VeyraWindow::SetTabKeepAwake(int id, bool keep) {
  Tab* tab = FindTabById(id);
  if (!tab || tab->closing || !strip_.Contains(id)) return false;
  if (tab->keep_awake == keep) return true;
  tab->keep_awake = keep;
  // No URL (REL-007).
  LOG(INFO) << "Tab " << id << " keep awake " << (keep ? "on" : "off");
  NotifyStripChanged();  // The sidebar (menu, mark), the memory feature and the session.
  return true;
}

}  // namespace veyra
