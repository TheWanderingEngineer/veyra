// --veyra-lasttab-test=<phase>: closing the last tab never closes the window
// or the app (TAB-001 since 0.3.2, the owner: "closing all tabs does NOT
// close the browser"); a new tab page takes its place, and pinned tabs count
// as tabs. Closing the window itself (its close button, Alt+F4,
// Ctrl/Cmd+Shift+W: the window.close command) still closes it, and closing
// the last window quits Veyra (WIN-001). A VeyraWindow member, kept out of
// veyra_window.cc. tests/window/lasttab_e2e.ps1 (Windows) and
// tests/window/lasttab_e2e_mac.sh (macOS) run the phases on one user data
// directory and check that the process exits by itself after the last
// window closed:
//
//   close        startup mode "restore". A second window: "Close other tabs"
//                keeps it, closing its last tab with the Close tab command
//                (Ctrl/Cmd+W) leaves it open with a new tab page, and Ctrl/Cmd+W
//                on that fresh new tab page does nothing; then the window
//                itself is closed (window.close) and the first one stays. A
//                third window keeps a new tab page when all of its tabs close
//                together (CloseTabs: "Delete group" of a one-group window);
//                its tabs are in recently closed. A private window keeps a new
//                tab page after its only tab closed. The macOS setting is
//                answered (Windows: not supported, setting it is refused with
//                409). Then the first window's tabs are closed one by one (the
//                last with Ctrl/Cmd+W): a new tab page is left; the window is
//                closed and the app quits.
//   restore      the next start: one window, no private one; the tabs closed
//                before are in recently closed. A pinned and an unpinned tab:
//                closing every unpinned tab leaves the pinned tab alone in the
//                window (no new tab page: it counts as a tab). Startup mode
//                "new tab page"; the window is closed, the app quits.
//   pinned       the next start: the pinned tab is back before the new tab
//                page. Closing the new tab page leaves the pinned tab; closing
//                the pinned tab (the last tab) opens a new tab page.
//   pinnedverify the next start: no pinned tab is left (it was closed).
//   keeprunning  macOS: with "Keep Veyra running when its last window closes"
//                on, closing the last tab keeps the window (a new tab page);
//                closing the window keeps the app running without one; a new
//                window opens (what a click on the Dock icon does) and closes
//                too, and Quit with no window open (CloseAll, what Cmd+Q runs)
//                quits. Windows: the setting is refused; closing the window
//                quits as usual.
//
// "LASTTABTEST <check> PASS|FAIL" lines and "LASTTABTEST RESULT PASS|FAIL"
// in the debug log. RESULT is logged just before the window closes; the
// scripts then check that the process exits within seconds. Exit code 0
// only on pass.
//
// Covers: TAB-001 (closing the last tab), WIN-001, TAB-003 (recently
// closed), STR-002 (restore), INC-001 (private window), PIN-001, PIN-002
// (pinned tabs come back)

#include <algorithm>
#include <string>
#include <vector>

#include "app/core/internal_pages.h"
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
  // The window's only tab is a new tab page.
  auto only_ntp = [&](VeyraWindow* w) {
    if (!w || !usable(w) || open_tabs(w) != 1) return false;
    const Tab* tab = w->FindTabById(w->active_tab_id_);
    return tab && !tab->closing && !tab->pinned && IsNewTabPageUrl(tab->url);
  };
  // Logs the result, then closes this window the way its close button does:
  // it is the last one, so the app quits (the scripts check the exit).
  auto finish_by_closing_window = [this]() {
    LogResult();
    LOG(WARNING) << "LASTTABTEST closing the last tabs (window close)";
    if (!RunCommand("window.close") && window_) window_->Close();
  };
  // Closes the unpinned tabs one by one, the last one (active) with Ctrl/Cmd+W.
  auto close_unpinned = [this]() {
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
      case 0:
        set_startup("restore");
        NewTab(Page("Keep A"), false);
        NewTab(Page("Keep B"), true);
        next(1, 3000);
        return;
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
          Check("close-others-keeps-window", second->CloseOtherTabs(ids.back()) == 1 &&
                                                 usable(second) && open_tabs(second) == 1);
          second->ActivateTab(ids.back());
          second->RunCommand("tab.close");  // Its last tab, Ctrl/Cmd+W.
        }
        next(3, 2500);
        return;
      }
      case 3: {
        VeyraWindow* second = other(false);
        Check("last-tab-keeps-window", windows(false) == 2 && only_ntp(second),
              second ? titles(second) : "<none>");
        // Ctrl/Cmd+W on that fresh new tab page: nothing happens.
        if (second) second->RunCommand("tab.close");
        next(4, 1500);
        return;
      }
      case 4: {
        VeyraWindow* second = other(false);
        Check("fresh-ntp-close-noop", windows(false) == 2 && only_ntp(second),
              second ? titles(second) : "<none>");
        if (second) second->RunCommand("window.close");  // Closing the window still closes it.
        next(5, 2500);
        return;
      }
      case 5:
        Check("window-close-closes", windows(false) == 1 && usable(this) && open_tabs(this) == 3,
              std::to_string(windows(false)) + " normal windows");
        Create({Page("Third C"), Page("Third D")});
        next(6, 3500);
        return;
      case 6: {
        VeyraWindow* third = other(false);
        Check("third-window-open", third && open_tabs(third) == 2);
        if (third) {
          // All of its tabs at once: "Delete group" of a one-group window.
          third->CreateGroup(third->TabIdsInOrder(), "All", "green");
          third->CloseTabs(third->TabIdsInOrder());
        }
        next(7, 2500);
        return;
      }
      case 7: {
        VeyraWindow* third = other(false);
        Check("delete-group-keeps-window", windows(false) == 2 && only_ntp(third),
              third ? titles(third) : "<none>");
        if (third) third->RunCommand("window.close");
        next(8, 2500);
        return;
      }
      case 8:
        Check("third-window-closed", windows(false) == 1 && open_tabs(this) == 3);
        FeatureCommand(Features(), "session.recentlyClosed");
        next(9, 800);
        return;
      case 9: {
        const std::string closed = Join(ClosedEntries(t.reply));
        Check("recently-closed-third", closed.find("Third") != std::string::npos, closed);
        Create({}, 0, /*is_private=*/true);
        next(10, 3500);
        return;
      }
      case 10: {
        VeyraWindow* priv = other(true);
        Check("private-window-open", priv && open_tabs(priv) == 1);
        if (priv) priv->CloseTab(priv->TabIdsInOrder().front());
        next(11, 2500);
        return;
      }
      case 11: {
        // Its only tab was a fresh new tab page: closing it changes nothing.
        VeyraWindow* priv = other(true);
        Check("private-window-kept", windows(true) == 1 && only_ntp(priv),
              priv ? titles(priv) : "<none>");
        if (priv) priv->RunCommand("window.close");
        next(12, 2500);
        return;
      }
      case 12:
        Check("private-window-closed", windows(true) == 0 && windows(false) == 1 &&
                                           usable(this) && open_tabs(this) == 3);
        t.reply.clear();
        ProfileHub::Get().HandleCommand("profiles.getKeepRunning", CefDictionaryValue::Create(),
                                        profile_, new ReplyCatcher());
        next(13, 300);
        return;
      case 13:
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
        next(14, 300);
        return;
      case 14: {
#if !defined(OS_MAC)
        Check("keep-running-refused", t.reply == "error 409", t.reply);
#endif
        // Every tab of the first window, one by one, the last with Ctrl/Cmd+W.
        const std::vector<int> ids = TabIdsInOrder();
        for (size_t i = 0; i + 1 < ids.size(); ++i) CloseTab(ids[i]);
        ActivateTab(ids.back());
        if (!RunCommand("tab.close")) CloseTab(ids.back());
        next(15, 2500);
        return;
      }
      case 15:
        Check("all-tabs-closed-keeps-window", windows(false) == 1 && only_ntp(this), titles(this));
        next(16, 1500);
        return;
      default:
        finish_by_closing_window();
        return;
    }
  }

  // ---------------------------------------------------------------- restore
  if (t.phase == "restore") {
    switch (step) {
      case 0:
        Check("restored-one-window", windows(false) == 1 && windows(true) == 0,
              std::to_string(windows(false)) + " windows");
        FeatureCommand(Features(), "session.recentlyClosed");
        next(1, 800);
        return;
      case 1: {
        const std::vector<std::string> closed = ClosedEntries(t.reply);
        Check("recently-closed-kept", Listed(closed, "tab:1:Keep A") && Listed(closed, "tab:1:Keep B"),
              Join(closed));
        NewTab(Page("Pin P"), false);
        NewTab(Page("Free Q"), true);
        next(2, 2500);
        return;
      }
      case 2:
        for (int id : TabIdsInOrder()) {
          if (const Tab* tab = FindTabById(id); tab && tab->url == Page("Pin P")) PinTab(id, true);
        }
        close_unpinned();
        next(3, 2500);
        return;
      case 3:
        // The pinned tab is a tab: no new tab page joins it.
        Check("pinned-only-keeps-window", usable(this) && open_tabs(this) == 1 &&
                                              IsTabPinned(active_tab_id_) && pinned_titles() == "*Pin P",
              titles(this));
        set_startup("newtab");
        next(4, 1500);
        return;
      default:
        finish_by_closing_window();
        return;
    }
  }

  // ---------------------------------------------------------------- pinned
  // Startup mode "new tab page" (continue where you left off is off).
  if (t.phase == "pinned") {
    switch (step) {
      case 0:
        Check("pinned-back-with-newtab-start",
              windows(false) == 1 && pinned_titles() == "*Pin P" && open_tabs(this) == 2 &&
                  !IsTabPinned(active_tab_id_),
              titles(this));
        RunCommand("tab.close");  // The new tab page: the pinned tab is left.
        next(1, 2000);
        return;
      case 1:
        Check("ntp-closed-pinned-left", usable(this) && open_tabs(this) == 1 && IsTabPinned(active_tab_id_),
              titles(this));
        RunCommand("tab.close");  // The pinned tab, now the last tab: a new tab page.
        next(2, 2500);
        return;
      case 2:
        Check("last-pinned-closed-ntp", only_ntp(this), titles(this));
        next(3, 1000);
        return;
      default:
        finish_by_closing_window();
        return;
    }
  }

  // ---------------------------------------------------------------- pinnedverify
  if (t.phase == "pinnedverify") {
    if (step == 0) {
      Check("pinned-tab-gone", windows(false) == 1 && pinned_titles().empty() && open_tabs(this) >= 1,
            titles(this));
      next(1, 1500);
      return;
    }
    finish_by_closing_window();
    return;
  }

  // ---------------------------------------------------------------- keeprunning
  if (t.phase == "keeprunning") {
#if defined(OS_MAC)
    switch (step) {
      case 0:
        SetKeepRunning(profile_, true);
        NewTab(Page("Keep R"), true);
        next(1, 1500);
        return;
      case 1:
        Check("keep-running-set", t.reply == "{\"ok\":true}" &&
                                      ProfileHub::Get().KeepRunningWithoutWindows(),
              t.reply);
        // The last tab of the window: it stays with a new tab page.
        close_unpinned();
        next(2, 2000);
        return;
      case 2:
        Check("last-tab-keeps-window", ProfileHub::Get().TotalWindowCount() == 1 && only_ntp(this),
              titles(this));
        LOG(WARNING) << "LASTTABTEST closing the window (keep running)";
        RunCommand("window.close");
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
        // The reopened window (a new tab page). It closes too.
        Check("window-reopened", ProfileHub::Get().TotalWindowCount() == 1 && open_tabs(this) == 1,
              titles(this));
        RunCommand("window.close");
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
    // Windows: there is no such setting; closing the window quits as usual.
    if (step == 0) {
      SetKeepRunning(profile_, true);
      next(1, 500);
      return;
    }
    Check("keep-running-refused", t.reply == "error 409" &&
                                      !ProfileHub::Get().KeepRunningWithoutWindows(),
          t.reply);
    finish_by_closing_window();
    return;
#endif
  }

  Check("known-phase", false, t.phase);
  LogResult();
  CefPostTask(TID_UI, base::BindOnce(&VeyraWindow::CloseAll));
}

}  // namespace veyra
