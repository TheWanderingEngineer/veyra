// --veyra-lasttab-test=<phase>: closing the last tab (or the last unpinned
// tab, only pinned tabs left) closes the window and closing the last window
// quits Veyra (TAB-001, WIN-001), like Chrome. A
// VeyraWindow member, kept out of veyra_window.cc. tests/window/
// lasttab_e2e.ps1 (Windows) and tests/window/lasttab_e2e_mac.sh (macOS) run
// the phases on one user data directory and check that the process exits
// by itself after the last tab closed:
//
//   close        startup mode "restore". A second window: "Close other tabs"
//                keeps it open, closing its last tab with the Close tab
//                command (Ctrl/Cmd+W) closes it and the first window stays.
//                A third window closes when all of its tabs close together
//                (CloseTabs: "Delete group" of a one-group window) and is
//                listed in recently closed as one window with both tabs. A
//                private window closes with its only tab. The macOS setting
//                is answered (Windows: not supported, setting it is refused
//                with 409). Then the first window's tabs are closed one by one
//                (the last with Ctrl/Cmd+W): the window closes, the app quits.
//   restore      the next start: the first window comes back with the tab it
//                had when its last tab was closed (the saved session is not
//                emptied by that close); the tabs closed before it are in
//                recently closed, the closed windows (still listed) and the
//                private window do not come back. With a pinned tab and two
//                unpinned ones, closing one unpinned tab keeps the window;
//                startup mode "new tab page"; closing the last unpinned tab
//                closes the window (only the pinned tab is left) and quits.
//   pinned       the next start ("new tab page", continue where you left off
//                off): the pinned tab is back before the new tab page. Another
//                tab is pinned; a second window with a pinned and an unpinned
//                tab closes when its unpinned tab closes (Ctrl/Cmd+W), the
//                first window is untouched. Closing the new tab page closes
//                the window and quits.
//   pinnedverify the next start: all three pinned tabs are back (the closed
//                second window's one too, kept in the session) before a new
//                tab page; closing it quits.
//   keeprunning  macOS: with "Keep Veyra running when its last window closes"
//                on, closing the last tab closes the window but the app keeps
//                running without one; a new window opens (what a click on the
//                Dock icon does); its last tab closes too, and Quit with no
//                window open (CloseAll, what Cmd+Q runs) quits. Windows: the
//                setting is refused and closing the last tab quits as usual.
//
// "LASTTABTEST <check> PASS|FAIL" lines and "LASTTABTEST RESULT PASS|FAIL"
// in the debug log. RESULT is logged just before the last tab closes; the
// scripts then check that the process exits within seconds. Exit code 0
// only on pass.
//
// Covers: TAB-001 (closing the last tab), WIN-001, TAB-003 (recently closed
// window), STR-002 (restore after the last tab closed), INC-001 (private
// window), PIN-001, PIN-002 (pinned tabs outlive the window)

#include <algorithm>
#include <string>
#include <vector>

#include "app/core/profile_hub.h"
#include "app/core/ui_scheme.h"
#include "app/core/veyra_app.h"
#include "app/core/veyra_window.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_command_line.h"
#include "include/cef_parser.h"
#include "include/wrapper/cef_closure_task.h"

namespace veyra {
namespace {

struct LastTabState {
  bool started = false;
  bool reopening = false;  // keeprunning: the next window is the Dock's.
  std::string phase;
  bool ok = true;
  std::string reply;  // Last bridge reply (JSON) or "error <code>".
};

LastTabState& LastTab() {
  static LastTabState state;
  return state;
}

void Check(const char* what, bool ok, const std::string& detail = {}) {
  LOG(WARNING) << "LASTTABTEST " << what << (ok ? " PASS" : " FAIL")
               << (detail.empty() ? "" : " ") << detail;
  if (!ok) LastTab().ok = false;
}

void LogResult() {
  LOG(WARNING) << "LASTTABTEST RESULT " << (LastTab().ok ? "PASS" : "FAIL");
  SetBrowserExitCode(LastTab().ok ? 0 : 1);
}

std::string Page(const std::string& title) {
  return "data:text/html,<title>" + title + "</title><h1>" + title + "</h1>";
}

// Keeps a bridge reply for the next step.
class ReplyCatcher : public CefMessageRouterBrowserSide::Callback {
 public:
  void Success(const CefString& response) override { LastTab().reply = response.ToString(); }
  void Success(const void*, size_t) override {}
  void Failure(int error_code, const CefString&) override {
    LastTab().reply = "error " + std::to_string(error_code);
  }

 private:
  IMPLEMENT_REFCOUNTING(ReplyCatcher);
};

void FeatureCommand(FeatureRegistry& features, const std::string& cmd,
                    CefRefPtr<CefDictionaryValue> args = nullptr) {
  LastTab().reply.clear();
  Feature* feature = features.FindForCommand(cmd);
  if (!feature) {
    LastTab().reply = "error 404";
    return;
  }
  BridgeRequest req;
  req.cmd = cmd;
  req.args = args ? args : CefDictionaryValue::Create();
  req.page_host = kUiHost;
  feature->HandleCommand(req, new ReplyCatcher());
}

void SetKeepRunning(BrowserProfile* caller, bool enabled) {
  LastTab().reply.clear();
  CefRefPtr<CefDictionaryValue> args = CefDictionaryValue::Create();
  args->SetBool("enabled", enabled);
  ProfileHub::Get().HandleCommand("profiles.setKeepRunning", args, caller, new ReplyCatcher());
}

// "<kind>:<tabs>:<title>" of every recently-closed entry (session.recentlyClosed).
std::vector<std::string> ClosedEntries(const std::string& reply) {
  std::vector<std::string> out;
  CefRefPtr<CefValue> v = CefParseJSON(reply, JSON_PARSER_RFC);
  if (!v || v->GetType() != VTYPE_DICTIONARY) return out;
  CefRefPtr<CefListValue> items = v->GetDictionary()->GetList("items");
  for (size_t i = 0; items && i < items->GetSize(); ++i) {
    CefRefPtr<CefDictionaryValue> e = items->GetDictionary(i);
    if (!e) continue;
    out.push_back(e->GetString("kind").ToString() + ":" + std::to_string(e->GetInt("tabs")) + ":" +
                  e->GetString("title").ToString());
  }
  return out;
}

bool Listed(const std::vector<std::string>& entries, const std::string& entry) {
  return std::find(entries.begin(), entries.end(), entry) != entries.end();
}

std::string Join(const std::vector<std::string>& entries) {
  std::string out;
  for (const std::string& e : entries) out += (out.empty() ? "" : ", ") + e;
  return out;
}

// The third window is listed as one window with both tabs (titled after its
// active tab), not as two closed tabs.
bool ThirdWindowListed(const std::vector<std::string>& entries) {
  return Listed(entries, "window:2:Third C") || Listed(entries, "window:2:Third D");
}

}  // namespace

void VeyraWindow::RunLastTabTestStep(int step) {
  LastTabState& t = LastTab();
  if (step == 0) {
    if (t.started && !t.reopening) return;  // Another window of this run.
    if (!t.started) {
      t.started = true;
      t.phase = CefCommandLine::GetGlobalCommandLine()->GetSwitchValue("veyra-lasttab-test").ToString();
      LOG(WARNING) << "LASTTABTEST phase " << t.phase;
    } else {
      t.reopening = false;
      step = 100;  // keeprunning: the window the Dock opened.
    }
  }
  if (!window_ || closing_) return;
  auto next = [this](int s, int delay_ms) {
    CefPostDelayedTask(TID_UI,
                       base::BindOnce(&VeyraWindow::RunLastTabTestStep,
                                      CefRefPtr<VeyraWindow>(this), s),
                       delay_ms);
  };
  auto usable = [](const VeyraWindow* w) { return w->window_ && !w->closing_; };
  auto windows = [&](bool is_private) {
    int n = 0;
    for (const VeyraWindow* w : LiveWindows()) n += usable(w) && w->is_private_ == is_private ? 1 : 0;
    return n;
  };
  // The newest open window other than this one.
  auto other = [&](bool is_private) -> VeyraWindow* {
    VeyraWindow* found = nullptr;
    for (VeyraWindow* w : LiveWindows()) {
      if (w != this && usable(w) && w->is_private_ == is_private) found = w;
    }
    return found;
  };
  auto open_tabs = [](const VeyraWindow* w) {
    int n = 0;
    for (const auto& tab : w->tabs_) n += tab->closing ? 0 : 1;
    return n;
  };
  auto titles = [](VeyraWindow* w) {
    std::string out;
    for (int id : w->TabIdsInOrder()) {
      const Tab* tab = w->FindTabById(id);
      out += (out.empty() ? "" : " | ") + std::string(tab && tab->pinned ? "*" : "") +
             (tab ? (tab->title.empty() ? tab->url.substr(0, 40) : tab->title) : "?");
    }
    return out;
  };
  // Logs the result, then closes this window's tabs one by one, the last one
  // with the Close tab command (Ctrl/Cmd+W): the window closes, and with it
  // the app (the scripts check the exit).
  auto finish_by_closing_tabs = [this]() {
    LogResult();
    LOG(WARNING) << "LASTTABTEST closing the last tabs";
    const std::vector<int> ids = TabIdsInOrder();
    for (size_t i = 0; i + 1 < ids.size(); ++i) CloseTab(ids[i]);
    if (!RunCommand("tab.close")) CloseTab(ids.back());
  };
  // The same with pinned tabs: the unpinned tabs close one by one, the last
  // one with Ctrl/Cmd+W; only pinned tabs remain, so the window closes (and
  // the app quits), the pinned tabs stay in the session.
  auto finish_by_closing_unpinned = [this]() {
    LogResult();
    LOG(WARNING) << "LASTTABTEST closing the last tabs (pinned tabs stay)";
    std::vector<int> unpinned;
    for (int id : TabIdsInOrder()) {
      if (!IsTabPinned(id)) unpinned.push_back(id);
    }
    if (unpinned.empty()) return;
    for (size_t i = 0; i + 1 < unpinned.size(); ++i) CloseTab(unpinned[i]);
    ActivateTab(unpinned.back());
    if (!RunCommand("tab.close")) CloseTab(unpinned.back());
  };
  auto set_startup = [this](const char* mode) {
    CefRefPtr<CefDictionaryValue> args = CefDictionaryValue::Create();
    args->SetString("mode", mode);
    FeatureCommand(Features(), "session.setStartup", args);
  };
  // "*title" for every pinned tab of this window, in order.
  auto pinned_titles = [this]() {
    std::string out;
    for (int id : TabIdsInOrder()) {
      const Tab* tab = FindTabById(id);
      if (tab && tab->pinned) out += (out.empty() ? "*" : " *") + tab->title;
    }
    return out;
  };

  // ---------------------------------------------------------------- close
  if (t.phase == "close") {
    switch (step) {
      case 0: {
        CefRefPtr<CefDictionaryValue> args = CefDictionaryValue::Create();
        args->SetString("mode", "restore");
        FeatureCommand(Features(), "session.setStartup", args);
        NewTab(Page("Keep A"), false);
        NewTab(Page("Keep B"), true);
        next(1, 3000);
        return;
      }
      case 1:
        Check("first-window-tabs", open_tabs(this) == 3, titles(this));
        Create({Page("Second A"), Page("Second B")});
        next(2, 3500);
        return;
      case 2: {
        VeyraWindow* second = other(false);
        Check("second-window-open", second && open_tabs(second) == 2,
              second ? titles(second) : "<none>");
        if (second) {
          const std::vector<int> ids = second->TabIdsInOrder();
          // "Close other tabs" never closes the window.
          Check("close-others-keeps-window", second->CloseOtherTabs(ids.back()) == 1 &&
                                                 usable(second) && open_tabs(second) == 1);
          second->ActivateTab(ids.back());
          second->RunCommand("tab.close");  // Its last tab, Ctrl/Cmd+W.
        }
        next(3, 2500);
        return;
      }
      case 3:
        Check("second-window-closed", windows(false) == 1 && usable(this) && open_tabs(this) == 3,
              std::to_string(windows(false)) + " normal windows");
        Create({Page("Third C"), Page("Third D")});
        next(4, 3500);
        return;
      case 4: {
        VeyraWindow* third = other(false);
        Check("third-window-open", third && open_tabs(third) == 2);
        if (third) {
          // All of its tabs at once: "Delete group" of a one-group window.
          third->CreateGroup(third->TabIdsInOrder(), "All", "green");
          third->CloseTabs(third->TabIdsInOrder());
        }
        next(5, 2500);
        return;
      }
      case 5:
        Check("third-window-closed", windows(false) == 1 && open_tabs(this) == 3);
        FeatureCommand(Features(), "session.recentlyClosed");
        next(6, 800);
        return;
      case 6:
        Check("recently-closed-window", ThirdWindowListed(ClosedEntries(t.reply)),
              Join(ClosedEntries(t.reply)));
        Create({}, 0, /*is_private=*/true);
        next(7, 3500);
        return;
      case 7: {
        VeyraWindow* priv = other(true);
        Check("private-window-open", priv && open_tabs(priv) == 1);
        if (priv) priv->CloseTab(priv->TabIdsInOrder().front());
        next(8, 2500);
        return;
      }
      case 8:
        Check("private-window-closed", windows(true) == 0 && windows(false) == 1 &&
                                           usable(this) && open_tabs(this) == 3);
        t.reply.clear();
        ProfileHub::Get().HandleCommand("profiles.getKeepRunning", CefDictionaryValue::Create(),
                                        profile_, new ReplyCatcher());
        next(9, 300);
        return;
      case 9:
#if defined(OS_MAC)
        Check("keep-running-off-by-default",
              t.reply.find("\"supported\":true") != std::string::npos &&
                  t.reply.find("\"enabled\":false") != std::string::npos,
              t.reply);
#else
        Check("keep-running-not-supported",
              t.reply.find("\"supported\":false") != std::string::npos, t.reply);
        SetKeepRunning(profile_, true);
#endif
        next(10, 300);
        return;
      case 10:
#if !defined(OS_MAC)
        Check("keep-running-refused", t.reply == "error 409", t.reply);
#endif
        next(11, 2000);
        return;
      default:
        finish_by_closing_tabs();
        return;
    }
  }

  // ---------------------------------------------------------------- restore
  if (t.phase == "restore") {
    switch (step) {
      case 0: {
        Check("restored-one-window", windows(false) == 1 && windows(true) == 0,
              std::to_string(windows(false)) + " windows");
        // The tab that was open when the last tab was closed comes back; the
        // ones closed before it, the other windows and the private one do not.
        const bool only_b = tabs_.size() == 1 && tabs_.front()->url == Page("Keep B");
        Check("restored-last-tab", only_b, titles(this));
        FeatureCommand(Features(), "session.recentlyClosed");
        next(1, 800);
        return;
      }
      case 1: {
        const std::vector<std::string> closed = ClosedEntries(t.reply);
        Check("recently-closed-kept", ThirdWindowListed(closed) && Listed(closed, "tab:1:Keep A"),
              Join(closed));
        // Keep B pinned, two unpinned tabs: closing one of them (or the
        // pinned tab's neighbours) keeps the window while an unpinned tab
        // is left.
        PinTab(TabIdsInOrder().front(), true);
        NewTab(Page("Keep C"), false);
        NewTab(Page("Keep D"), true);
        next(2, 2500);
        return;
      }
      case 2:
        CloseTab(TabIdsInOrder().back());  // Keep D.
        next(3, 1500);
        return;
      case 3:
        Check("unpinned-tab-left-keeps-window", usable(this) && open_tabs(this) == 2 &&
                                                    IsTabPinned(TabIdsInOrder().front()),
              titles(this));
        // The next start opens the new tab page, not the session: the pinned
        // tab must still come back (PIN-002).
        set_startup("newtab");
        next(4, 1500);
        return;
      default:
        // Keep C is the last unpinned tab: only the pinned tab remains, so
        // the window closes and the app quits.
        finish_by_closing_unpinned();
        return;
    }
  }

  // ---------------------------------------------------------------- pinned
  // Startup mode "new tab page" (continue where you left off is off).
  if (t.phase == "pinned") {
    switch (step) {
      case 0:
        Check("pinned-back-with-newtab-start",
              windows(false) == 1 && pinned_titles() == "*Keep B" && open_tabs(this) == 2 &&
                  !IsTabPinned(active_tab_id_),
              titles(this));
        NewTab(Page("Pin E"), false);
        next(1, 2500);
        return;
      case 1:
        PinTab(TabIdsInOrder().back(), true);
        // A second window with a pinned tab and an unpinned one.
        Create({Page("Pin F"), Page("Free G")});
        next(2, 3500);
        return;
      case 2: {
        VeyraWindow* second = other(false);
        Check("second-window-open", second && open_tabs(second) == 2,
              second ? titles(second) : "<none>");
        if (second) {
          const std::vector<int> ids = second->TabIdsInOrder();
          second->PinTab(ids.front(), true);
          second->ActivateTab(ids.back());
          // Its last unpinned tab, Ctrl/Cmd+W: only the pinned tab remains,
          // so the window closes (not the last one: recently closed; its
          // pinned tab stays in the session).
          second->RunCommand("tab.close");
        }
        next(3, 2500);
        return;
      }
      case 3:
        Check("pinned-only-window-closed", windows(false) == 1 && usable(this),
              std::to_string(windows(false)) + " windows");
        Check("first-window-untouched", pinned_titles() == "*Keep B *Pin E", titles(this));
        next(4, 1500);
        return;
      default:
        finish_by_closing_unpinned();  // The new tab page: window and app close.
        return;
    }
  }

  // ---------------------------------------------------------------- pinnedverify
  if (t.phase == "pinnedverify") {
    if (step == 0) {
      // Every pinned tab is back, the closed window's one too (carried over
      // in the session), before an active new tab page; nothing else.
      Check("all-pinned-back", windows(false) == 1 && pinned_titles() == "*Keep B *Pin E *Pin F" &&
                                   open_tabs(this) == 4 && !IsTabPinned(active_tab_id_),
            titles(this));
      next(1, 1500);
      return;
    }
    finish_by_closing_unpinned();
    return;
  }

  // ---------------------------------------------------------------- keeprunning
  if (t.phase == "keeprunning") {
#if defined(OS_MAC)
    switch (step) {
      case 0:
        SetKeepRunning(profile_, true);
        next(1, 500);
        return;
      case 1:
        Check("keep-running-set", t.reply == "{\"ok\":true}" &&
                                      ProfileHub::Get().KeepRunningWithoutWindows(),
              t.reply);
        LOG(WARNING) << "LASTTABTEST closing the last tab (keep running)";
        RunCommand("tab.close");
        // No window is left to run the next step: a free task does.
        CefPostDelayedTask(TID_UI, base::BindOnce([] {
                             const int n = ProfileHub::Get().TotalWindowCount();
                             Check("app-runs-without-window", n == 0, std::to_string(n) + " windows");
                             LOG(WARNING) << "LASTTABTEST reopening a window (Dock icon)";
                             LastTab().reopening = true;
                             VeyraWindow::Create();
                           }),
                           4000);
        return;
      case 100:
        // The reopened window (a new tab page). Its last tab closes too.
        Check("window-reopened", ProfileHub::Get().TotalWindowCount() == 1 && open_tabs(this) == 1,
              titles(this));
        RunCommand("tab.close");
        CefPostDelayedTask(TID_UI, base::BindOnce([] {
                             const int n = ProfileHub::Get().TotalWindowCount();
                             Check("still-running-without-window", n == 0, std::to_string(n));
                             LogResult();
                             LOG(WARNING) << "LASTTABTEST quit with no window (Cmd+Q)";
                             VeyraWindow::CloseAll();
                           }),
                           3000);
        return;
      default:
        return;
    }
#else
    // Windows: there is no such setting; closing the last tab quits as usual.
    if (step == 0) {
      SetKeepRunning(profile_, true);
      next(1, 500);
      return;
    }
    Check("keep-running-refused", t.reply == "error 409" &&
                                      !ProfileHub::Get().KeepRunningWithoutWindows(),
          t.reply);
    finish_by_closing_tabs();
    return;
#endif
  }

  Check("known-phase", false, t.phase);
  LogResult();
  CefPostTask(TID_UI, base::BindOnce(&VeyraWindow::CloseAll));
}

}  // namespace veyra
