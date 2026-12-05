// --veyra-linkopen-test (with --veyra-test-fixtures and --veyra-download-dir):
// what a plain click on a link does (TAB-015, app/core/veyra_window_links.cc).
// A VeyraWindow member, kept out of veyra_window.cc; run by
// tests/tabs/linkopen_e2e.ps1 (Windows) and linkopen_e2e_mac.sh (macOS).
//
// The opener page comes from the loopback fixture server (/link/opener: one
// 40 px row per case). Clicks and keys are DevTools Input events into the tab
// (they reach the renderer as real, trusted input with a user activation; no
// OS input). Checks, in order, with the default setting "Open in a new tab":
//   plain click     a new tab right after the opener (before a tab that was
//                   already after it), active, Target page; the opener is
//                   unchanged; closing the new tab returns to the opener;
//   Ctrl+click (macOS: Cmd+click), middle click   background tabs as before
//                   (opener stays);
//   target=_blank   a foreground tab as before;
//   #fragment, GET form, a script navigation after a click (div onclick),
//   an SPA link (preventDefault + pushState), a javascript: link
//                   all stay in the opener tab, no new tab;
//   download link, 204 link   no empty tab is left behind (the tab opened
//                   for them closes, the opener is active again);
//   href rewritten by the page's mousedown handler   the new tab gets the new URL;
//   double click    one new tab only;
//   Enter on a focused link   a new tab;
// then "Open in the same tab": the link navigates in place, Back stays in
// place; "New tab only for other sites": a same-site link stays, a link to
// another site (localhost vs 127.0.0.1) opens a new tab. macOS only, last:
// a plain click posted as an NSEvent to Veyra's own window (the real-mouse
// input path) opens a new tab too.
//
// "LINKTEST <check> PASS|FAIL" lines and "LINKTEST RESULT PASS|FAIL" in the
// debug log; the process exits with 0 only on pass.
//
// Covers: TAB-015, TST-001

#include <algorithm>
#include <string>
#include <vector>

#include "app/core/profile_hub.h"
#include "app/core/test_fixtures.h"
#include "app/core/veyra_app.h"
#include "app/core/veyra_window.h"
#include "app/platform/page_test.h"
#include "app/features/settings/core/settings_schema.h"
#include "app/services/prefs/prefs.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/wrapper/cef_closure_task.h"

namespace veyra {
namespace {

struct LinkTestState {
  bool ok = true;
  int tries = 0;
  int opener = 0;
  int other = 0;      // A tab after the opener from the start.
  int loads = 0;      // Opener page loads (its title is "Opener-<n>").
  size_t tabs_before = 0;
};

LinkTestState& LinkTest() {
  static LinkTestState state;
  return state;
}

void Check(const std::string& what, bool ok, const std::string& detail = {}) {
  LOG(WARNING) << "LINKTEST " << what << (ok ? " PASS" : " FAIL") << (detail.empty() ? "" : " ") << detail;
  if (!ok) LinkTest().ok = false;
}

bool EndsWith(const std::string& s, const std::string& suffix) {
  return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

}  // namespace

void VeyraWindow::RunLinkOpenTestStep(int step) {
  if (!window_ || closing_) return;
  LinkTestState& t = LinkTest();
  auto next = [this](int s, int delay_ms) {
    CefPostDelayedTask(TID_UI, base::BindOnce(&VeyraWindow::RunLinkOpenTestStep, CefRefPtr<VeyraWindow>(this), s),
                       delay_ms);
  };
  auto finish = [&t, this]() {
    for (const std::string& e : link_test_log_) LOG(WARNING) << "LINKTEST log " << e;
    profile_->prefs().Set(settings::kLinkClickKey, std::string(settings::kDefaultLinkClick));
    LOG(WARNING) << "LINKTEST RESULT " << (t.ok ? "PASS" : "FAIL");
    SetBrowserExitCode(t.ok ? 0 : 1);
    CefPostTask(TID_UI, base::BindOnce(&VeyraWindow::CloseAll));
  };
  Tab* opener = FindTabById(t.opener);
  CefRefPtr<CefBrowser> page = opener ? opener->browser : nullptr;
  const std::string base = test_fixtures::BaseUrl();
  auto devtools = [&page](const char* method, CefRefPtr<CefDictionaryValue> p) {
    if (page) page->GetHost()->ExecuteDevToolsMethod(0, method, p);
  };
  // A click at the middle of row |row| of the opener; CDP modifiers: Ctrl 2.
  auto click = [&devtools](int row, const std::string& button = "left", int modifiers = 0, int count = 1) {
    const int y = 40 * row + 20;
    for (int c = 1; c <= count; ++c) {
      for (const char* type : {"mouseMoved", "mousePressed", "mouseReleased"}) {
        if (c > 1 && std::string(type) == "mouseMoved") continue;
        CefRefPtr<CefDictionaryValue> p = CefDictionaryValue::Create();
        p->SetString("type", type);
        p->SetInt("x", 60);
        p->SetInt("y", y);
        p->SetInt("modifiers", modifiers);
        if (std::string(type) != "mouseMoved") {
          p->SetString("button", button);
          p->SetInt("buttons", std::string(type) == "mouseReleased" ? 0 : button == "middle" ? 4 : 1);
          p->SetInt("clickCount", c);
        }
        devtools("Input.dispatchMouseEvent", p);
      }
    }
  };
  auto enter = [&devtools]() {
    for (const char* type : {"keyDown", "keyUp"}) {
      CefRefPtr<CefDictionaryValue> p = CefDictionaryValue::Create();
      p->SetString("type", type);
      p->SetString("key", "Enter");
      p->SetString("code", "Enter");
      p->SetInt("windowsVirtualKeyCode", 13);
      p->SetInt("nativeVirtualKeyCode", 13);
      if (std::string(type) == "keyDown") p->SetString("text", "\r");
      devtools("Input.dispatchKeyEvent", p);
    }
  };
  auto load_opener = [&t, &base, this]() {
    Tab* o = FindTabById(t.opener);
    if (!o || !o->browser) return;
    o->url = base + "/link/opener?n=" + std::to_string(++t.loads);
    o->browser->GetMainFrame()->LoadURL(o->url);
  };
  auto title_of = [this](int id) {
    const Tab* tab = FindTabById(id);
    return tab ? tab->title : std::string("<none>");
  };
  auto open_count = [this]() {
    size_t n = 0;
    for (const auto& tab : tabs_) n += tab->closing ? 0 : 1;
    return n;
  };
  // The open tab whose URL ends with |suffix| (0: none).
  auto tab_with = [&t, this](const std::string& suffix) {
    for (const auto& tab : tabs_) {
      if (!tab->closing && tab->id != t.opener && EndsWith(tab->url, suffix)) return tab->id;
    }
    return 0;
  };
  auto index_of = [this](int id) {
    const std::vector<int> ids = TabIdsInOrder();
    const auto it = std::find(ids.begin(), ids.end(), id);
    return it == ids.end() ? -1 : static_cast<int>(it - ids.begin());
  };
  auto logged = [this](const std::string& entry) {
    return std::find(link_test_log_.begin(), link_test_log_.end(), entry) != link_test_log_.end();
  };
  auto prepare = [&t, &open_count]() { t.tabs_before = open_count(); };
  auto opener_state = [&t, &title_of, this]() {
    const Tab* o = FindTabById(t.opener);
    return title_of(t.opener) + " " + (o ? o->url : std::string("<gone>")) +
           (active_tab_id_ == t.opener ? " (active)" : " (not active)");
  };
  // The opener as it was: its page, active, no extra tab.
  auto stayed = [&t, &open_count, &opener_state, &title_of, this](const char* name, const std::string& title) {
    Check(name, open_count() == t.tabs_before && active_tab_id_ == t.opener && title_of(t.opener) == title,
          std::to_string(open_count()) + " tabs (" + std::to_string(t.tabs_before) + " before); opener " +
              opener_state());
  };
  // A new active tab with |suffix| right after the opener; the opener kept |title|.
  auto opened_next = [&t, &open_count, &tab_with, &index_of, &opener_state, &title_of, this](
                         const char* name, const std::string& suffix, const std::string& title) {
    const int id = tab_with(suffix);
    Check(name,
          id && open_count() == t.tabs_before + 1 && active_tab_id_ == id &&
              index_of(id) == index_of(t.opener) + 1 && title_of(t.opener) == title,
          "tab " + std::to_string(id) + " at " + std::to_string(index_of(id)) + ", opener at " +
              std::to_string(index_of(t.opener)) + ", active " + std::to_string(active_tab_id_) + ", " +
              std::to_string(open_count()) + " tabs; opener " + opener_state());
    return id;
  };
  const std::string opener_title = "Opener-" + std::to_string(t.loads);

  switch (step) {
    case 0:
      if (base.empty()) {
        if (++t.tries > 50) {
          Check("fixture-server", false);
          return finish();
        }
        return next(0, 200);
      }
      if (window_) window_->Activate();
      t.opener = active_tab_id_;
      NewTab(base + "/page?title=Other&nocache=1", /*activate=*/false);
      t.other = TabIdsInOrder().back();
      load_opener();
      return next(1, 2500);
    case 1:
      Check("opener-loaded", title_of(t.opener) == opener_title && index_of(t.other) == index_of(t.opener) + 1,
            opener_state());
      Check("default-setting", profile_->prefs().GetString(settings::kLinkClickKey) == "new-tab",
            profile_->prefs().GetString(settings::kLinkClickKey));
      prepare();
      click(0);
      return next(2, 1500);
    case 2: {
      const int id = opened_next("plain-click-new-tab-next-active", "/link/target?i=plain", opener_title);
      Check("plain-click-page-loaded", title_of(id) == "Target-plain", title_of(id));
      Check("opener-url-unchanged", opener && EndsWith(opener->url, "/link/opener?n=1"), opener_state());
      if (id) CloseTab(id);
      return next(3, 800);
    }
    case 3:
      // The next tab would be "Other": closing returns to the opener instead.
      Check("close-returns-to-opener", active_tab_id_ == t.opener, opener_state());
      prepare();
      // Ctrl+click; macOS: Cmd+click (Ctrl+click is the context menu there). CDP: Ctrl 2, Meta 4.
#if defined(OS_MAC)
      click(0, "left", 4);
#else
      click(0, "left", 2);
#endif
      return next(4, 1500);
    case 4: {
      const int id = tab_with("/link/target?i=plain");
      Check("modifier-click-background-tab", id && id != active_tab_id_ && open_count() == t.tabs_before + 1 &&
                                             active_tab_id_ == t.opener && title_of(t.opener) == opener_title,
            std::to_string(id) + "; opener " + opener_state());
      Check("modifier-click-tab-below-opener", id && index_of(id) == index_of(t.opener) + 1, opener_state());
      if (id) CloseTab(id);
      prepare();
      click(1, "middle");
      return next(5, 1500);
    }
    case 5: {
      const int id = tab_with("/link/target?i=other");
      Check("middle-click-background-tab", id && id != active_tab_id_ && open_count() == t.tabs_before + 1 &&
                                               active_tab_id_ == t.opener,
            std::to_string(id) + "; opener " + opener_state());
      Check("middle-click-tab-below-opener", id && index_of(id) == index_of(t.opener) + 1, opener_state());
      if (id) CloseTab(id);
      prepare();
      click(2);  // target=_blank
      return next(6, 1500);
    }
    case 6: {
      const int id = tab_with("/link/target?i=blank");
      Check("target-blank-foreground-tab", id && id == active_tab_id_ && open_count() == t.tabs_before + 1 &&
                                               title_of(t.opener) == opener_title,
            std::to_string(id) + "; opener " + opener_state());
      Check("target-blank-tab-below-opener", id && index_of(id) == index_of(t.opener) + 1, opener_state());
      if (id) CloseTab(id);
      ActivateTab(t.opener);
      prepare();
      click(3);  // #frag
      return next(7, 1000);
    }
    case 7:
      stayed("fragment-link-in-place", opener_title);
      Check("fragment-link-url", opener && EndsWith(opener->url, "#frag"), opener_state());
      prepare();
      click(4);  // GET form
      return next(8, 1500);
    case 8:
      stayed("form-submit-in-place", "Target-form");
      Check("form-submit-not-a-link", logged("not-a-link|" + base + "/link/target?i=form"));
      load_opener();
      return next(9, 2000);
    case 9:
      prepare();
      click(6);  // div onclick="location.href=..."
      return next(10, 1500);
    case 10:
      stayed("script-navigation-in-place", "Target-script");
      Check("script-navigation-held-then-continued", logged("held-continue|" + base + "/link/target?i=script"));
      load_opener();
      return next(11, 2000);
    case 11:
      prepare();
      click(7);  // SPA: preventDefault + pushState
      return next(12, 1000);
    case 12:
      stayed("spa-link-in-place", "SPA");
      Check("spa-link-url", opener && EndsWith(opener->url, "/link/target?i=spa-pushed"), opener_state());
      prepare();
      click(8);  // javascript:
      return next(13, 1000);
    case 13:
      stayed("javascript-link-in-place", "JS-link");
      load_opener();
      return next(14, 2000);
    case 14:
      prepare();
      click(5);  // Content-Disposition: attachment
      return next(15, 3000);
    case 15:
      stayed("download-link-no-empty-tab", opener_title);
      Check("download-link-tab-closed", link_test_empty_closed_ == 1, std::to_string(link_test_empty_closed_));
      prepare();
      click(9);  // 204 No Content
      return next(16, 3000);
    case 16:
      stayed("no-content-link-no-empty-tab", opener_title);
      Check("no-content-link-tab-closed", link_test_empty_closed_ == 2, std::to_string(link_test_empty_closed_));
      prepare();
      click(10);  // href rewritten in the page's mousedown handler
      return next(17, 1500);
    case 17: {
      const int id = opened_next("rewritten-href-new-tab", "/link/target?i=rewritten", opener_title);
      if (id) CloseTab(id);
      return next(117, 800);
    }
    case 117:
      prepare();
      click(11);  // href rewritten in the page's click handler (the report comes late: held request)
      return next(118, 1500);
    case 118: {
      const int id = opened_next("click-rewritten-href-new-tab", "/link/target?i=clickrewritten", opener_title);
      if (id) CloseTab(id);
      return next(18, 800);
    }
    case 18:
      load_opener();  // The rewritten link points elsewhere now.
      return next(19, 2000);
    case 19:
      prepare();
      click(0, "left", 0, /*count=*/2);
      return next(20, 2000);
    case 20: {
      const int id = opened_next("double-click-one-new-tab", "/link/target?i=plain", opener_title);
      if (id) CloseTab(id);
      if (page) page->GetMainFrame()->ExecuteJavaScript("document.links[0].focus()", "", 0);
      return next(21, 800);
    }
    case 21:
      prepare();
      enter();
      return next(22, 1500);
    case 22: {
      const int id = opened_next("enter-key-new-tab", "/link/target?i=plain", opener_title);
      if (id) CloseTab(id);
      profile_->prefs().Set(settings::kLinkClickKey, std::string("same-tab"));
      return next(23, 800);
    }
    case 23:
      prepare();
      click(0);
      return next(24, 1500);
    case 24:
      stayed("same-tab-setting-in-place", "Target-plain");
      profile_->prefs().Set(settings::kLinkClickKey, std::string("new-tab"));
      if (page) page->GoBack();
      return next(25, 1500);
    case 25:
      // (Back may come from the back/forward cache without a request, so it
      // is not always seen by OnBeforeBrowse: only the result is checked.)
      stayed("back-in-place", opener_title);
      profile_->prefs().Set(settings::kLinkClickKey, std::string("other-sites"));
      prepare();
      click(0);
      return next(26, 1500);
    case 26:
      stayed("other-sites-same-site-in-place", "Target-plain");
      if (page) page->GoBack();
      return next(27, 1500);
    case 27:
      prepare();
      click(1);  // http://localhost:<port>/... from http://127.0.0.1:<port>/
      return next(28, 2000);
    case 28: {
      const int id = opened_next("other-sites-cross-site-new-tab", "/link/target?i=other", opener_title);
      const Tab* tab = FindTabById(id);
      Check("other-sites-cross-site-url", tab && tab->url.rfind("http://localhost:", 0) == 0,
            tab ? tab->url : std::string("<none>"));
#if defined(OS_MAC)
      // macOS: once more through AppKit's own input path (an NSEvent click
      // posted to Veyra's own window, the path a real mouse takes).
      profile_->prefs().Set(settings::kLinkClickKey, std::string("new-tab"));
      if (id) CloseTab(id);
      return next(29, 1000);
#else
      return finish();
#endif
    }
#if defined(OS_MAC)
    case 29: {
      ActivateTab(t.opener);
      const CefWindowHandle top = window_->GetWindowHandle();
      platform::ActivateOwnWindowForTest(top);
      const CefRect area = ClientRectPx(tab_area_);
      const float s = DeviceScale();
      const CefPoint px(area.x - TabOverlayPx() + static_cast<int>(60 * s), area.y + static_cast<int>(20 * s));
      prepare();
      platform::PostClickToOwnWindow(top, px);
      return next(30, 2500);
    }
    case 30:
      opened_next("os-click-new-tab", "/link/target?i=plain", opener_title);
      return finish();
#endif
    default:
      return finish();
  }
}

}  // namespace veyra
