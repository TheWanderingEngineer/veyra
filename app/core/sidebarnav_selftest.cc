// --veyra-sidebarnav-test=<phase>: end-to-end check of the sidebar's menus
// closing on any outside press, the Back / Forward history menus and the new
// tab page's recently-closed removal (a VeyraWindow member, kept out of
// veyra_window.cc). tests/window/sidebarnav_e2e.ps1 runs the phases on one
// fresh profile:
//
//   setup   the active tab visits four local pages A..D. Back history menu
//           (a contextmenu event on the sidebar's Back button): "Nav C",
//           "Nav B", "Nav A", ..., "Show full history", the first item
//           focused, and the browser process was told a menu is open. A left
//           press posted to the page's own native window (the real message
//           path; never global input) closes it ("sidebar.dismiss", reason
//           press) and still reaches the page (its title changes). Choosing
//           "Nav A" in the menu jumps three steps in one go; the Forward menu
//           then lists B, C, D; Esc closes it and focuses Forward. The main
//           menu closes on a press in the page, on Esc in the page and when
//           the window moves. Two tabs E and F are closed; the new tab page's
//           recently-closed widget (turned on through newtab.setConfig)
//           shows them; E's X is hidden until its row has the focus, removes
//           it from the page and from the session's list; Undo brings it
//           back; removed again; quit.
//   verify  after a restart the saved list still has F and not E; quit.
//   demo-history-<light|dark>, demo-recent-<light|dark>  poses for
//           screenshots (the window stays open).
//
// "NAVTEST ... PASS|FAIL" lines (some come from scripts in the sidebar and
// the new tab page) and "NAVTEST RESULT PASS|FAIL" in the debug log; exit
// code 0 only on pass. Pages are local files in the test's user data
// directory (no network).
//
// Covers: PG-001 (history menus), UI-050 and every sidebar popover (outside
// presses, Esc, window moves), NTP-004 (recently closed removal)

#include <cmath>
#include <fstream>
#include <string>

#include "app/core/internal_pages.h"
#include "app/core/profile_hub.h"
#include "app/core/settings.h"
#include "app/services/prefs/prefs.h"
#include "app/core/veyra_app.h"
#include "app/core/veyra_window.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_command_line.h"
#include "include/wrapper/cef_closure_task.h"

namespace veyra {
namespace {

constexpr char kPrefix[] = "NAVTEST";

// macOS: the test's press (an NSEvent posted to the application's own
// queue) goes through the press watcher and AppKit routes it to the tab's
// RenderWidgetHostViewCocoa, but Chromium's content views do not act on
// such synthetic mouse events (a posted click on a sidebar button does
// nothing either), so the page cannot report it there.
#if defined(OS_MAC)
constexpr bool kTestPressReachesPage = false;
#else
constexpr bool kTestPressReachesPage = true;
#endif
const char* PressedTitle() { return kTestPressReachesPage ? "Nav D clicked" : "Nav D"; }

struct NavTestState {
  bool ok = true;
  int dismissals = 0;  // sidebar_dismissals_ before the step's press.
  int ntp_tab = 0;
};

NavTestState& NavTest() {
  static NavTestState state;
  return state;
}

void Check(const std::string& what, bool ok, const std::string& detail = {}) {
  LOG(WARNING) << kPrefix << " " << what << (ok ? " PASS" : " FAIL")
               << (detail.empty() ? "" : " ") << detail;
  if (!ok) NavTest().ok = false;
}

std::string FixtureDir() {
  std::string dir = CefCommandLine::GetGlobalCommandLine()->GetSwitchValue(kUserDataDirSwitch).ToString();
  for (char& c : dir) {
    if (c == '\\') c = '/';
  }
  return dir;
}

// A local page "Nav <name>" whose title records a mouse press.
std::string Fixture(const std::string& name) {
  const std::string path = FixtureDir() + "/nav-" + name + ".html";
  std::ofstream(path, std::ios::binary)
      << "<!doctype html><title>Nav " << name << "</title>"
      << "<body style=\"margin:0;height:100vh\" "
         "onmousedown=\"document.title='Nav "
      << name << " clicked'\"><h1>" << name << "</h1>";
  return "file:///" + path;
}

bool EndsWith(const std::string& s, const std::string& end) {
  return s.size() >= end.size() && s.compare(s.size() - end.size(), end.size(), end) == 0;
}

// The sidebar script helpers: C(name, ok, detail) logs a check line.
std::string Lib() {
  return std::string("const S=ms=>new Promise(r=>setTimeout(r,ms));"
                     "const C=(n,ok,d)=>console.log('") +
         kPrefix +
         " '+n+(ok?' PASS':' FAIL')+(d===undefined?'':' '+String(d).replace(/\\s+/g,'_')));"
         "const Q=s=>document.querySelector(s);"
         // An item's label is its last child (the favicon comes first).
         "const T=e=>e?(e.lastElementChild||e).textContent.trim():'';"
         "const rows=()=>[...document.querySelectorAll('#history-menu [role=menuitem]')];"
         "const items=()=>rows().map(T);"
         "const btn=l=>Q('.nav button[aria-label='+l+']');"
         "const ctx=b=>b.dispatchEvent(new MouseEvent('contextmenu',{bubbles:true,cancelable:true,button:2}));";
}

}  // namespace

bool VeyraWindow::OnSidebarNavConsole(CefRefPtr<CefBrowser> browser, const std::string& text) {
  if (!sidebarnav_test_ || !browser || text.rfind(std::string(kPrefix) + " ", 0) != 0) return false;
  // Veyra's own documents only: the sidebar and the new tab page.
  const bool sidebar = ui_browser_ && browser->IsSame(ui_browser_);
  if (!sidebar && browser->GetMainFrame()->GetURL().ToString().rfind(kNewTabPageUrl, 0) != 0) {
    return false;
  }
  LOG(WARNING) << text;
  if (text.find(" FAIL") != std::string::npos) NavTest().ok = false;
  return true;
}

void VeyraWindow::RunSidebarNavTestStep(int step) {
  if (!window_ || closing_) return;
  NavTestState& t = NavTest();
  const std::string phase =
      CefCommandLine::GetGlobalCommandLine()->GetSwitchValue("veyra-sidebarnav-test").ToString();
  auto next = [this](int s, int delay_ms) {
    CefPostDelayedTask(TID_UI,
                       base::BindOnce(&VeyraWindow::RunSidebarNavTestStep,
                                      CefRefPtr<VeyraWindow>(this), s),
                       delay_ms);
  };
  auto finish = [this, &t] {
    LOG(WARNING) << kPrefix << " RESULT " << (t.ok ? "PASS" : "FAIL");
    SetBrowserExitCode(t.ok ? 0 : 1);
    window_->Close();
  };
  auto ui_js = [this](const std::string& body) {
    if (!ui_browser_) return;
    ui_browser_->GetMainFrame()->ExecuteJavaScript(
        "(async()=>{" + Lib() + "try{" + body + "}catch(e){C('script',false,e)}})();", "veyra://ui/", 0);
  };
  // A script in the new tab page: row(urlEnd) is the recently-closed entry
  // whose page URL ends so (rows still leaving are not counted).
  auto ntp_js = [this, &t](const std::string& body) {
    Tab* ntp = FindTabById(t.ntp_tab);
    if (!ntp || !ntp->browser) return Check("ntp-script", false);
    ntp->browser->GetMainFrame()->ExecuteJavaScript(
        "(async()=>{" + Lib() +
            "const live=()=>[...document.querySelectorAll('.nt-recent li:not([inert])')];"
            "const row=u=>live().find(l=>(l.querySelector('.open')?.title||'').endsWith(u));"
            "const titles=()=>live().map(l=>l.querySelector('.title')?.textContent.trim());"
            "try{" + body + "}catch(e){C('ntp-script',false,e)}})();",
        kNewTabPageUrl, 0);
  };
  // A left press and release posted to the active page's own window, at the
  // middle of the tab area (screen pixels).
  auto press_page = [this, &t] {
    t.dismissals = sidebar_dismissals_;
    Tab* tab = ActiveTab();
    if (!frame_ || !tab || !tab->browser) return Check("press-target", false);
    const CefRect r = ClientRectPx(tab_area_);
    const CefPoint origin = frame_->ClientOriginPx();
    frame_->PostPressForTest(tab->browser->GetHost()->GetWindowHandle(),
                             CefPoint(origin.x + r.x + r.width / 2, origin.y + r.y + r.height / 2));
  };
  auto dismissed = [this, &t](const char* what, const char* reason) {
    Check(what, sidebar_dismissals_ == t.dismissals + 1 && last_dismiss_reason_ == reason && !sidebar_popup_open_,
          "dismissals=" + std::to_string(sidebar_dismissals_ - t.dismissals) + " reason=" + last_dismiss_reason_);
  };
  auto load = [this](const std::string& url) {
    Tab* tab = ActiveTab();
    if (tab && tab->browser) tab->browser->GetMainFrame()->LoadURL(url);
  };
  auto closed_list = [this](std::function<void(const std::string&)> done) {
    RunFeatureCommand("session.recentlyClosed", CefDictionaryValue::Create(),
                      [done](bool ok, const std::string& reply) { done(ok ? reply : "error:" + reply); });
  };

  if (phase == "verify") {
    if (step == 0) {
      closed_list([next](const std::string& reply) {
        Check("verify-kept", reply.find("nav-F.html") != std::string::npos, reply.substr(0, 300));
        Check("verify-removed-stays-removed", reply.find("nav-E.html") == std::string::npos);
        next(1, 100);
      });
    } else {
      finish();
    }
    return;
  }

  // Screenshot poses (the window stays open; the script closes it):
  // demo-history-<light|dark> the Back menu open over four pages;
  // demo-recent-<light|dark> the new tab page's recently-closed list with
  // the X of its first entry focused.
  const bool demo_history = phase.rfind("demo-history", 0) == 0;
  const bool demo_recent = phase.rfind("demo-recent", 0) == 0;
  if ((demo_history || demo_recent) && step == 0) {
    profile_->prefs().Set("appearance.theme",
                          std::string(phase.find("light") != std::string::npos ? "light" : "dark"));
    if (demo_recent) return next(15, 500);
  }
  if (demo_history && step == 4) {
    ui_js("ctx(btn('Back'));");
    return;
  }

  switch (step) {
    case 0:
      load(Fixture("A"));
      next(1, 1500);
      break;
    case 1:
      load(Fixture("B"));
      next(2, 1500);
      break;
    case 2:
      load(Fixture("C"));
      next(3, 1500);
      break;
    case 3:
      load(Fixture("D"));
      next(4, 2000);
      break;
    case 4: {
      Tab* tab = ActiveTab();
      Check("pages-loaded", tab && EndsWith(tab->url, "nav-D.html") && tab->can_go_back,
            tab ? tab->url : "");
      ui_js("ctx(btn('Back'));await S(1000);const r=items();"
            "C('back-menu',r[0]==='Nav C'&&r[1]==='Nav B'&&r[2]==='Nav A'&&r.at(-1)==='Show full history',"
            "JSON.stringify(r));"
            "C('back-menu-focus',T(document.activeElement)==='Nav C',T(document.activeElement));");
      next(5, 1800);
      break;
    }
    case 5:
      Check("menu-reported-open", sidebar_popup_open_);
      press_page();
      next(6, 1000);
      break;
    case 6:
      dismissed("page-press-dismisses", "press");
      ui_js("C('history-menu-closed-by-page-press',!Q('#history-menu'));");
      next(7, 600);
      break;
    case 7: {
      Tab* tab = ActiveTab();
      Check(kTestPressReachesPage ? "page-press-reaches-page" : "page-press-title-unchecked-mac",
            tab && tab->title == PressedTitle(), tab ? tab->title : "");
      ui_js("ctx(btn('Back'));await S(1000);"
            "const b=rows().find(e=>T(e)==='Nav A');C('pick-nav-a',!!b);b&&b.click();");
      next(8, 2500);
      break;
    }
    case 8: {
      Tab* tab = ActiveTab();
      Check("jump-three-back", tab && EndsWith(tab->url, "nav-A.html") && tab->can_go_forward,
            tab ? tab->url : "");
      ui_js("ctx(btn('Forward'));await S(1000);const r=items();"
            "C('forward-menu',r[0]==='Nav B'&&r[1]==='Nav C'&&r[2]==='" + std::string(PressedTitle()) + "'&&r[3]==='Show full history',"
            "JSON.stringify(r));"
            "document.activeElement.dispatchEvent(new KeyboardEvent('keydown',"
            "{key:'Escape',bubbles:true,cancelable:true}));await S(400);"
            "C('escape-closes-and-refocuses',!Q('#history-menu')&&document.activeElement===btn('Forward'));");
      next(9, 2200);
      break;
    }
    case 9:
      Check("menu-reported-closed", !sidebar_popup_open_);
      ui_js("Q('.main-menu button').click();await S(900);C('main-menu-open',!!Q('#main-menu'));");
      next(10, 1500);
      break;
    case 10:
      Check("main-menu-reported-open", sidebar_popup_open_);
      press_page();
      next(11, 1000);
      break;
    case 11:
      dismissed("main-menu-page-press", "press");
      ui_js("C('main-menu-closed-by-page-press',!Q('#main-menu'));"
            "Q('.main-menu button').click();await S(900);C('main-menu-open-again',!!Q('#main-menu'));");
      next(12, 1500);
      break;
    case 12: {
      // Esc while the page has the keys (the real key routing: OnPreKeyEvent).
      t.dismissals = sidebar_dismissals_;
      Tab* tab = ActiveTab();
      CefKeyEvent esc;
      esc.type = KEYEVENT_RAWKEYDOWN;
      esc.windows_key_code = 0x1B;
      bool shortcut = false;
      const bool handled = tab && tab->browser && OnPreKeyEvent(tab->browser, esc, nullptr, &shortcut);
      Check("page-escape-consumed", handled);
      dismissed("page-escape-dismisses", "escape");
      next(13, 800);
      break;
    }
    case 13:
      ui_js("C('main-menu-closed-by-page-escape',!Q('#main-menu'));"
            "Q('.main-menu button').click();await S(900);C('main-menu-open-third',!!Q('#main-menu'));");
      next(14, 1500);
      break;
    case 14:
      // Another window took the focus (the desktop's own activation changes
      // are ignored during this test: they come at random).
      t.dismissals = sidebar_dismissals_;
      nav_test_deactivating_ = true;
      OnWindowActivationChanged(window_, false);
      nav_test_deactivating_ = false;
      dismissed("deactivation-dismisses", "deactivate");
      next(30, 600);
      break;
    case 30:
      ui_js("C('main-menu-closed-by-deactivation',!Q('#main-menu'));"
            "Q('.main-menu button').click();await S(900);C('main-menu-open-fourth',!!Q('#main-menu'));");
      next(31, 1500);
      break;
    case 31: {
      t.dismissals = sidebar_dismissals_;
      CefRect b = window_->GetBounds();
      b.x += 24;
      window_->SetBounds(b);
      next(15, 1000);
      break;
    }
    case 15:
      if (!demo_recent) {
        dismissed("window-move-dismisses", "bounds");
        ui_js("C('main-menu-closed-by-move',!Q('#main-menu'));");
      }
      // Recently closed: two tabs to close.
      NewTab(Fixture("E"), /*activate=*/true);
      NewTab(Fixture("F"), /*activate=*/true);
      next(16, 2500);
      break;
    case 16: {
      std::vector<int> ids;
      for (const auto& tab : tabs_) {
        if (EndsWith(tab->url, "nav-E.html") || EndsWith(tab->url, "nav-F.html")) ids.push_back(tab->id);
      }
      Check("two-tabs-to-close", ids.size() == 2);
      for (int id : ids) CloseTab(id);
      CefRefPtr<CefDictionaryValue> patch = CefDictionaryValue::Create();
      patch->SetBool("recentlyClosed", true);
      RunFeatureCommand("newtab.setConfig", patch, [](bool ok, const std::string& reply) {
        Check("widget-on", ok, ok ? "" : reply);
      });
      next(17, 1500);
      break;
    }
    case 17:
      NewTab(kNewTabPageUrl, /*activate=*/true);
      t.ntp_tab = active_tab_id_;
      next(18, 3000);
      break;
    case 18: {
      Tab* ntp = FindTabById(t.ntp_tab);
      if (!ntp || !ntp->browser) {
        Check("ntp-open", false);
        return finish();
      }
      if (demo_recent) {
        ntp_js("row('nav-E.html')?.querySelector('.forget')?.focus();");
        return;
      }
      // Checks in the page itself (console lines from veyra://newtab count).
      ntp_js(
          "const before=titles();"
          "C('ntp-lists-closed-tabs',!!row('nav-E.html')&&!!row('nav-F.html'),JSON.stringify(before));"
          "const li=row('nav-E.html');if(!li)return;"
          "const x=li.querySelector('.forget');const hidden=getComputedStyle(x).opacity;"
          "x.focus();await S(300);const shown=getComputedStyle(x).opacity;"
          "C('x-hidden-until-focus',hidden==='0'&&shown==='1',hidden+'/'+shown);"
          "x.click();await S(80);"
          "C('x-leaves-at-once',!row('nav-E.html'));"
          "await S(1500);"
          "C('x-removes-from-page',!row('nav-E.html')&&!!row('nav-F.html'),JSON.stringify(titles()));"
          "const f=document.activeElement;"
          "C('focus-stays-in-list',!!f&&!!f.closest('.nt-recent'),f&&f.className);");
      next(19, 3000);
      break;
    }
    case 19:
      closed_list([next, ntp_js](const std::string& reply) {
        Check("x-removes-from-session", reply.find("nav-E.html") == std::string::npos &&
                                            reply.find("nav-F.html") != std::string::npos,
              reply.substr(0, 300));
        // Undo from the toast.
        ntp_js("const u=[...document.querySelectorAll('button')].find(b=>b.textContent.trim()==='Undo');"
               "C('undo-offered',!!u);if(u)u.click();await S(1500);"
               "C('undo-brings-it-back-on-page',!!row('nav-E.html'),JSON.stringify(titles()));");
        next(20, 2500);
      });
      break;
    case 20:
      closed_list([next, ntp_js](const std::string& reply) {
        Check("undo-brings-it-back-in-session", reply.find("nav-E.html") != std::string::npos);
        // Removed for good this time (the verify phase checks it after a restart).
        ntp_js("row('nav-E.html')?.querySelector('.forget')?.click();");
        next(21, 2000);
      });
      break;
    case 21:
      closed_list([next](const std::string& reply) {
        Check("removed-again", reply.find("nav-E.html") == std::string::npos &&
                                   reply.find("nav-F.html") != std::string::npos);
        // The session is saved at most every 5 s; quitting writes it too.
        next(22, 6000);
      });
      break;
    default:
      finish();
      break;
  }
}

}  // namespace veyra
