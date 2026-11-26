// --veyra-popupclose-test[=unguarded] (Windows): closing a tab while a
// Chromium popup of its page (here a <datalist> dropdown, the same
// autofill::PopupViewViews as form suggestions) is shown or still fading out
// must not crash. Regression test for the 2026-11-26 crash: the popup's
// widget outlived the tab's widget, which CEF frees when the tab's browser
// closes, and its destructor touched it (app/platform/win/
// tab_close_guard_win.h has the whole story). A
// VeyraWindow member, kept out of veyra_window.cc; run by
// tests/window/popupclose_e2e.ps1.
//
// Every cycle opens the page in a new active tab, focuses the field and
// presses Down over the DevTools protocol (the renderer's own input path; no
// OS input), waits for the popup window, then closes the tab one of three
// ways:
//   switch      CloseTab (Ctrl+W, the row's X): the next tab is activated
//               first, so the popup starts fading out, then the browser
//               closes;
//   blur        the page drops the focus (the popup hides), then CloseTab;
//   background  another tab is activated, then this one (now in the
//               background, its popup still fading) is closed.
// Then it checks that the tab is gone and no popup is left. Two rounds of
// the three, then a last cycle closes the whole window (Veyra quits) while
// the popup fades out.
// "=unguarded" instead closes the browser at once after the popup started
// hiding, as Veyra did before the fix: that run is expected to crash
// (the script checks it does, which proves the test reaches the bug).
//
// "POPUPCLOSETEST <check> PASS|FAIL" and "POPUPCLOSETEST RESULT PASS|FAIL"
// lines in the debug log; the window then closes and Veyra quits (exit code
// 0 only on pass).

#include <functional>
#include <iterator>
#include <string>

#include "app/core/veyra_app.h"
#include "app/core/veyra_window.h"
#include "app/platform/tab_host.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_command_line.h"
#include "include/cef_devtools_message_observer.h"
#include "include/cef_parser.h"
#include "include/wrapper/cef_closure_task.h"

namespace veyra {
#if defined(OS_WIN)
namespace {

constexpr char kTestSwitch[] = "veyra-popupclose-test";
constexpr char kPage[] =
    "data:text/html,<title>Datalist</title>"
    "<input%20id=f%20list=l%20autocomplete=off%20style=font-size:20px;margin:40px>"
    "<datalist%20id=l><option%20value=Alpha><option%20value=Beta><option%20value=Gamma>"
    "</datalist>";
constexpr const char* kVariants[] = {"switch", "blur", "background"};
constexpr int kRounds = 2;  // Cycles per variant.

struct PopupCloseState {
  bool started = false;
  bool unguarded = false;
  bool ok = true;
  int cycle = 0;
  int tab_id = 0;
  CefWindowHandle tab_window = nullptr;
  int polls = 0;
};

PopupCloseState& State() {
  static PopupCloseState state;
  return state;
}

void Check(const std::string& what, bool ok, const std::string& detail = {}) {
  LOG(WARNING) << "POPUPCLOSETEST " << what << (ok ? " PASS" : " FAIL")
               << (detail.empty() ? "" : " ") << detail;
  if (!ok) State().ok = false;
}

// One DevTools protocol call on |browser|; |done| runs when it answered.
class DevToolsCall : public CefDevToolsMessageObserver {
 public:
  static void Run(CefRefPtr<CefBrowser> browser, const std::string& method,
                  CefRefPtr<CefDictionaryValue> params, std::function<void()> done) {
    if (!browser) {
      if (done) done();
      return;
    }
    CefRefPtr<DevToolsCall> call = new DevToolsCall(std::move(done));
    call->registration_ = browser->GetHost()->AddDevToolsMessageObserver(call);
    call->id_ = browser->GetHost()->ExecuteDevToolsMethod(0, method, params);
    if (call->id_ == 0) call->Finish();
  }
  void OnDevToolsMethodResult(CefRefPtr<CefBrowser>, int message_id, bool, const void*,
                              size_t) override {
    if (message_id != id_) return;
    // Not from inside the observer call (the registration goes away).
    CefPostTask(TID_UI, base::BindOnce([](CefRefPtr<DevToolsCall> self) { self->Finish(); },
                                       CefRefPtr<DevToolsCall>(this)));
  }

 private:
  explicit DevToolsCall(std::function<void()> done) : done_(std::move(done)) {}
  void Finish() {
    registration_ = nullptr;
    if (!done_) return;
    std::function<void()> done = std::move(done_);
    done_ = nullptr;
    done();
  }
  std::function<void()> done_;
  int id_ = 0;
  CefRefPtr<CefRegistration> registration_;
  IMPLEMENT_REFCOUNTING(DevToolsCall);
};

void Evaluate(CefRefPtr<CefBrowser> browser, const std::string& js, std::function<void()> done) {
  CefRefPtr<CefDictionaryValue> p = CefDictionaryValue::Create();
  p->SetString("expression", js);
  DevToolsCall::Run(browser, "Runtime.evaluate", p, std::move(done));
}

// Focus emulation (the window need not be the foreground one), the field
// focused, then Down: Chromium asks the browser to show the datalist popup.
void RequestPopup(CefRefPtr<CefBrowser> browser, std::function<void()> done) {
  CefRefPtr<CefDictionaryValue> focus = CefDictionaryValue::Create();
  focus->SetBool("enabled", true);
  DevToolsCall::Run(browser, "Emulation.setFocusEmulationEnabled", focus, [browser, done]() {
    Evaluate(browser, "document.getElementById('f').focus()", [browser, done]() {
      CefRefPtr<CefDictionaryValue> down = CefDictionaryValue::Create();
      down->SetString("type", "rawKeyDown");
      down->SetString("key", "ArrowDown");
      down->SetString("code", "ArrowDown");
      down->SetInt("windowsVirtualKeyCode", 40);
      DevToolsCall::Run(browser, "Input.dispatchKeyEvent", down, [browser, done]() {
        CefRefPtr<CefDictionaryValue> up = CefDictionaryValue::Create();
        up->SetString("type", "keyUp");
        up->SetString("key", "ArrowDown");
        up->SetString("code", "ArrowDown");
        up->SetInt("windowsVirtualKeyCode", 40);
        DevToolsCall::Run(browser, "Input.dispatchKeyEvent", up, done);
      });
    });
  });
}

}  // namespace
#endif  // defined(OS_WIN)

void VeyraWindow::RunPopupCloseTestStep(int step) {
#if defined(OS_WIN)
  PopupCloseState& t = State();
  if (step == 0) {
    if (t.started) return;  // Another window of this run.
    t.started = true;
    t.unguarded =
        CefCommandLine::GetGlobalCommandLine()->GetSwitchValue(kTestSwitch).ToString() ==
        "unguarded";
    LOG(WARNING) << "POPUPCLOSETEST mode " << (t.unguarded ? "unguarded" : "guarded");
    step = 1;
  }
  if (!window_ || closing_) return;
  auto next = [this](int s, int delay_ms) {
    CefPostDelayedTask(TID_UI,
                       base::BindOnce(&VeyraWindow::RunPopupCloseTestStep,
                                      CefRefPtr<VeyraWindow>(this), s),
                       delay_ms);
  };
  // The guarded run ends with one more cycle that closes the whole window
  // (and with it Veyra) while the popup fades out.
  const int tab_cycles = static_cast<int>(std::size(kVariants)) * kRounds;
  const int total = t.unguarded ? 3 : tab_cycles + 1;
  const std::string variant = t.unguarded             ? "unguarded"
                              : t.cycle >= tab_cycles ? "window"
                                                      : kVariants[t.cycle % std::size(kVariants)];
  const std::string label = "cycle " + std::to_string(t.cycle + 1) + " (" + variant + ")";
  // Popups owned by this window, counted through a tab that stays open.
  auto window_popups = [this, &t]() {
    for (const auto& tab : tabs_) {
      if (tab->id != t.tab_id && !tab->closing && tab->browser) {
        return platform::PagePopupsOpen(tab->browser->GetHost()->GetWindowHandle()) ? 1 : 0;
      }
    }
    return -1;  // No other tab to count through.
  };

  switch (step) {
    case 1: {  // A new cycle: the page in a new active tab.
      if (t.cycle >= total) {  // Only an unguarded run that did not crash gets here.
        Check("unguarded run crashed", false);
        LOG(WARNING) << "POPUPCLOSETEST RESULT FAIL";
        SetBrowserExitCode(1);
        VeyraWindow::CloseAll();
        return;
      }
      NewTab(kPage, /*activate=*/true);
      t.tab_id = active_tab_id_;
      t.tab_window = nullptr;
      t.polls = 0;
      next(2, 300);
      return;
    }
    case 2: {  // Loaded: ask for the popup.
      Tab* tab = FindTabById(t.tab_id);
      if (!tab || !tab->browser || !tab->main_frame_loaded) {
        if (++t.polls > 75) {
          Check(label + " page loaded", false);
          ++t.cycle;
          next(1, 100);
        } else {
          next(2, 200);
        }
        return;
      }
      t.tab_window = tab->browser->GetHost()->GetWindowHandle();
      t.polls = 0;
      RequestPopup(tab->browser, [next]() { next(3, 100); });
      return;
    }
    case 3: {  // The popup is shown: close the tab.
      Tab* tab = FindTabById(t.tab_id);
      if (!tab || !tab->browser) {
        Check(label + " tab still open", false);
        ++t.cycle;
        next(1, 100);
        return;
      }
      const int popups = platform::PagePopupsOpen(t.tab_window) ? 1 : 0;
      if (popups == 0 && ++t.polls <= 80) {
        next(3, 50);
        return;
      }
      Check(label + " popup shown", popups > 0, "popups=" + std::to_string(popups));
      CefRefPtr<CefBrowser> browser = tab->browser;
      const int id = t.tab_id;
      LOG(WARNING) << "POPUPCLOSETEST " << label << ": closing the tab";
      if (variant == "switch") {
        CloseTab(id);
      } else if (variant == "blur") {
        Evaluate(browser, "document.getElementById('f').blur()",
                 [self = CefRefPtr<VeyraWindow>(this), id]() { self->CloseTab(id); });
      } else if (variant == "window") {
        // RESULT now: the script also needs exit code 0, i.e. no crash while
        // the window (top-level, tab windows, popup) is torn down.
        Check("no crash after " + std::to_string(tab_cycles) + " tab closes", true);
        LOG(WARNING) << "POPUPCLOSETEST RESULT " << (t.ok ? "PASS" : "FAIL");
        SetBrowserExitCode(t.ok ? 0 : 1);
        Evaluate(browser, "document.getElementById('f').blur()", []() { VeyraWindow::CloseAll(); });
        return;
      } else if (variant == "background") {
        // The tab that was active before this cycle's tab (never closed).
        int other = 0;
        for (const auto& o : tabs_) {
          if (o->id != id && !o->closing) other = o->id;
        }
        ActivateTab(other);
        CloseTab(id);
      } else {  // unguarded: what Veyra did before the fix.
        Evaluate(browser, "document.getElementById('f').blur()",
                 [self = CefRefPtr<VeyraWindow>(this), id, browser]() {
                   if (Tab* gone = self->FindTabById(id)) gone->closing = true;
                   browser->GetHost()->CloseBrowser(/*force_close=*/false);
                 });
      }
      t.polls = 0;
      next(4, 100);
      return;
    }
    case 4: {  // The tab is gone and no popup is left.
      const bool tab_gone = FindTabById(t.tab_id) == nullptr;
      const int popups = window_popups();
      if ((!tab_gone || popups > 0) && ++t.polls <= 120) {
        next(4, 50);
        return;
      }
      Check(label + " tab closed, popup gone", tab_gone && popups == 0,
            "tab_gone=" + std::to_string(tab_gone) + " popups=" + std::to_string(popups) +
                " after " + std::to_string(100 + t.polls * 50) + " ms");
      ++t.cycle;
      // Some time for anything the close posted (a crash shows up here).
      next(1, 1000);
      return;
    }
    default:
      return;
  }
#else
  if (step == 0) {
    LOG(WARNING) << "POPUPCLOSETEST RESULT PASS (Windows only; macOS tabs are Alloy style)";
    SetBrowserExitCode(0);
    VeyraWindow::CloseAll();
  }
#endif
}

}  // namespace veyra
