// --veyra-mac-input-test (macOS): mouse and keyboard through AppKit's real
// event routing. The input is NSEvents posted to this application's own
// event queue for the window (app/platform/page_test.h; never global input),
// so it takes the path a real click or key press takes: -[NSApplication
// sendEvent:], the window's hit testing and first responder, key
// equivalents, the frame's event monitors. CDP input (Input.dispatch*) goes
// straight to the renderer and skips all of that, which is why earlier tests
// passed while real clicks and typing did nothing on macOS. Checks:
//
//   page-button-click, page-link-click   a click on a button / link in a
//       local page fires it;
//   page-input-typing                    after a click into an <input>,
//       typed keys land there;
//   sidebar-address-click / -typing     a click on the sidebar's address
//       field focuses it and typed keys land there, not in the page;
//   address-enter-navigates              Return opens what was typed
//       (veyra://settings);
//   settings-nav-click                   a click on a section link of
//       veyra://settings switches the section;
//   settings-search-typing               typing into the settings search;
//   cmd-l-*                              Cmd+L from the page focuses the
//       address field and the next keys go there;
//   cmd-t-*                              Cmd+T opens a tab with the address
//       field focused;
//   click-page-after-sidebar             a click back into a page takes
//       the keys from the sidebar;
//   page-keeps-keys-after-window-switch  another window takes the key
//       status and gives it back: the page still has the keys (skipped,
//       as INFO, when macOS did not let Veyra become the active app).
//
// --veyra-mac-input-test=menu runs only the context menu checks instead
// (right clicks, Veyra never activated): menu-page-* (Back, Forward,
// Reload, View Page Source, Inspect), menu-link-* (the link items, and
// "Open Link in New Tab" picked from the real NSMenu opens a background
// tab), menu-video-shown (a video without a source still gets a menu).
//
// Values are read back through page JavaScript (DevTools Runtime.evaluate).
// "MACINPUTTEST <check> PASS|FAIL" lines and "MACINPUTTEST RESULT PASS|FAIL"
// in the debug log; exit code 0 only on pass. Veyra asks to become the
// active app first (tests/window/mac_input_e2e_mac.sh; posted events reach
// the window either way). Covers: PLT-002 (input on macOS), KNOWN_GAPS #14.

#include "app/core/veyra_window.h"

#if defined(OS_MAC)

#include <fstream>
#include <functional>
#include <string>

#include "app/core/basics_selftest.h"
#include "app/core/settings.h"
#include "app/core/veyra_app.h"
#include "app/platform/page_test.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_command_line.h"
#include "include/cef_devtools_message_observer.h"
#include "include/cef_parser.h"
#include "include/wrapper/cef_closure_task.h"

namespace veyra {
namespace {

constexpr char kPrefix[] = "MACINPUTTEST";

struct MacInputState {
  bool ok = true;
  std::string fixture;
  std::string settings_hash;  // The section link the test clicks.
  size_t tabs_before = 0;
  int menus_before = 0;  // BasicsTest().menus_seen before a right click.
};

MacInputState& State() {
  static MacInputState state;
  return state;
}

void Check(const std::string& what, bool ok, const std::string& detail = {}) {
  LOG(WARNING) << kPrefix << " " << what << (ok ? " PASS" : " FAIL") << (detail.empty() ? "" : " ")
               << detail;
  if (!ok) State().ok = false;
}

class DevToolsCall : public CefDevToolsMessageObserver {
 public:
  using Done = std::function<void(CefRefPtr<CefDictionaryValue> result)>;
  static void Run(CefRefPtr<CefBrowser> browser, const std::string& method,
                  CefRefPtr<CefDictionaryValue> params, Done done) {
    if (!browser) {
      if (done) done(nullptr);
      return;
    }
    CefRefPtr<DevToolsCall> call = new DevToolsCall(std::move(done));
    call->registration_ = browser->GetHost()->AddDevToolsMessageObserver(call);
    call->id_ = browser->GetHost()->ExecuteDevToolsMethod(0, method, params);
    if (call->id_ == 0) call->Finish(nullptr);
  }
  void OnDevToolsMethodResult(CefRefPtr<CefBrowser> browser, int message_id, bool success,
                              const void* result, size_t result_size) override {
    if (message_id != id_) return;
    CefRefPtr<CefDictionaryValue> dict;
    if (success && result && result_size > 0) {
      CefRefPtr<CefValue> v = CefParseJSON(result, result_size, JSON_PARSER_RFC);
      if (v && v->GetType() == VTYPE_DICTIONARY) dict = v->GetDictionary();
    }
    // Not from inside the observer call (the registration goes away).
    CefPostTask(TID_UI, base::BindOnce(
                            [](CefRefPtr<DevToolsCall> self, CefRefPtr<CefDictionaryValue> d) {
                              self->Finish(d);
                            },
                            CefRefPtr<DevToolsCall>(this), dict));
  }

 private:
  explicit DevToolsCall(Done done) : done_(std::move(done)) {}
  void Finish(CefRefPtr<CefDictionaryValue> result) {
    registration_ = nullptr;
    if (!done_) return;
    Done done = std::move(done_);
    done_ = nullptr;
    done(result);
  }
  Done done_;
  int id_ = 0;
  CefRefPtr<CefRegistration> registration_;
  IMPLEMENT_REFCOUNTING(DevToolsCall);
};

// Evaluates |js| in |browser| and passes the value on (null if none).
void Eval(CefRefPtr<CefBrowser> browser, const std::string& js,
          std::function<void(CefRefPtr<CefValue>)> done) {
  CefRefPtr<CefDictionaryValue> p = CefDictionaryValue::Create();
  p->SetString("expression", js);
  p->SetBool("returnByValue", true);
  p->SetBool("awaitPromise", true);
  DevToolsCall::Run(browser, "Runtime.evaluate", p, [done](CefRefPtr<CefDictionaryValue> r) {
    CefRefPtr<CefValue> value;
    if (r && r->GetType("result") == VTYPE_DICTIONARY) {
      CefRefPtr<CefDictionaryValue> res = r->GetDictionary("result");
      if (res->HasKey("value")) value = res->GetValue("value");
    }
    done(value);
  });
}

std::string Str(CefRefPtr<CefValue> v) {
  return v && v->GetType() == VTYPE_STRING ? v->GetString().ToString() : std::string();
}

std::string Json(CefRefPtr<CefValue> v) {
  return v ? CefWriteJSON(v, JSON_WRITER_DEFAULT).ToString() : std::string("null");
}

double Num(CefRefPtr<CefListValue> list, size_t i) {
  if (!list || i >= list->GetSize()) return 0;
  return list->GetType(i) == VTYPE_INT ? list->GetInt(i) : list->GetDouble(i);
}

std::string JsString(const std::string& s) {
  CefRefPtr<CefValue> v = CefValue::Create();
  v->SetString(s);
  return Json(v);
}

// JavaScript: the center of the element |selector| (scrolled into view) as
// [x, y, devicePixelRatio] in CSS pixels of the document, or null.
std::string CenterOf(const std::string& selector) {
  return "(()=>{const e=document.querySelector(" + JsString(selector) +
         ");if(!e)return null;e.scrollIntoView({block:'center'});"
         "const r=e.getBoundingClientRect();"
         "return [r.left+r.width/2,r.top+r.height/2,devicePixelRatio];})()";
}

// The sidebar's address field (AddressBar.svelte).
constexpr char kAddressSelector[] =
    "input[aria-label=\"Address and search bar\"],input[placeholder=\"Search or enter address\"]";

// The sidebar's address field as a JavaScript expression.
std::string AddressJs() {
  return "document.querySelector(" + JsString(kAddressSelector) + ")";
}

std::string WriteFixture() {
  std::string dir =
      CefCommandLine::GetGlobalCommandLine()->GetSwitchValue(kUserDataDirSwitch).ToString();
  const std::string path = dir + "/mac-input.html";
  std::ofstream(path, std::ios::binary)
      << "<!doctype html><title>Mac input</title>"
         "<body style=\"margin:40px;font:16px sans-serif\">"
         "<p><button id=btn onclick=\"window.clicks=(window.clicks|0)+1\" "
         "style=\"width:200px;height:60px\">Button</button></p>"
         "<p><a id=lnk href=\"#hit\" style=\"display:inline-block;padding:20px\">Link</a></p>"
         "<p><input id=q style=\"width:300px;height:40px\"></p>"
         "<p><a id=ext href=\"https://example.com/veyra-menu-test\" style=\"display:inline-block;padding:20px\">"
         "External link</a></p>"
         "<p><video id=vid width=320 height=120 muted style=\"background:#333\"></video></p>"
         "<div id=blank style=\"height:200px\"></div>";
  return "file://" + path;
}

}  // namespace

void VeyraWindow::RunMacInputTestStep(int step) {
  if (!window_ || closing_) return;
  MacInputState& t = State();
  const CefWindowHandle top = window_->GetWindowHandle();
  auto next = [this](int s, int delay_ms) {
    CefPostDelayedTask(TID_UI,
                       base::BindOnce(&VeyraWindow::RunMacInputTestStep, CefRefPtr<VeyraWindow>(this), s),
                       delay_ms);
  };
  auto tab_browser = [this]() -> CefRefPtr<CefBrowser> {
    Tab* tab = ActiveTab();
    return tab && tab->browser ? tab->browser : nullptr;
  };
  auto focus_log = [top](const char* when) {
    LOG(WARNING) << kPrefix << " info focus " << when << " " << platform::DescribeKeyFocusForTest(top);
  };
  // Clicks the center of |selector| in the active page (|sidebar|: in the
  // sidebar), then runs step |s| after |delay_ms|.
  auto click = [this, top, next, tab_browser](bool sidebar, const std::string& selector, const char* what,
                                              int s, int delay_ms, bool right = false) {
    CefRefPtr<CefBrowser> b = sidebar ? ui_browser_ : tab_browser();
    if (!b) {
      Check(what, false, "no browser");
      return next(s, 10);
    }
    Eval(b, CenterOf(selector), [this, top, next, sidebar, what, s, delay_ms, right](CefRefPtr<CefValue> v) {
      if (!v || v->GetType() != VTYPE_LIST || !tab_area_ || !ui_view_) {
        Check(what, false, "element not found: " + Json(v));
        return next(s, 10);
      }
      CefRefPtr<CefListValue> l = v->GetList();
      const double dpr = Num(l, 2) > 0 ? Num(l, 2) : 1;
      const CefRect origin = ClientRectPx(sidebar ? CefRefPtr<CefView>(ui_view_) : CefRefPtr<CefView>(tab_area_));
      const int overlay = sidebar ? 0 : TabOverlayPx();
      const CefPoint px(origin.x - overlay + static_cast<int>(Num(l, 0) * dpr),
                        origin.y + static_cast<int>(Num(l, 1) * dpr));
      LOG(WARNING) << kPrefix << " info click " << what << " at client px " << px.x << "," << px.y;
      if (right) {
        platform::PostRightClickToOwnWindow(top, px);
      } else {
        platform::PostClickToOwnWindow(top, px);
      }
      next(s, delay_ms);
    });
  };
  auto keys = [top](const std::string& text, uint32_t modifiers = 0) {
    platform::ActivateOwnWindowForTest(top);
    platform::PostKeysToOwnWindow(top, text, modifiers);
  };
  auto open_tabs = [this] {
    size_t n = 0;
    for (const auto& tab : tabs_) n += tab->closing ? 0 : 1;
    return n;
  };
  auto finish = [this, &t] {
    LOG(WARNING) << kPrefix << " RESULT " << (t.ok ? "PASS" : "FAIL");
    SetBrowserExitCode(t.ok ? 0 : 1);
    window_->Close();
  };

  switch (step) {
    case 0: {
      if (CefCommandLine::GetGlobalCommandLine()->GetSwitchValue("veyra-mac-input-test").ToString() == "menu") {
        return next(100, 10);
      }
      // macOS may refuse to activate an app that is not frontmost; the
      // posted events still reach the window then, but the key window
      // check near the end is skipped.
      const bool key = platform::ActivateOwnWindowForTest(top);
      LOG(WARNING) << kPrefix << " info window-key " << key << " " << platform::DescribeKeyFocusForTest(top);
      t.fixture = WriteFixture();
      if (CefRefPtr<CefBrowser> b = tab_browser()) b->GetMainFrame()->LoadURL(t.fixture);
      return next(1, 2500);
    }
    case 1:
      focus_log("loaded");
      return click(false, "#btn", "page-button-click", 2, 800);
    case 2:
      return Eval(tab_browser(), "window.clicks|0", [=](CefRefPtr<CefValue> v) {
        Check("page-button-click", Json(v) == "1", "clicks=" + Json(v));
        click(false, "#lnk", "page-link-click", 3, 800);
      });
    case 3:
      return Eval(tab_browser(), "location.hash", [=](CefRefPtr<CefValue> v) {
        Check("page-link-click", Str(v) == "#hit", "hash=" + Json(v));
        click(false, "#q", "page-input-click", 4, 800);
      });
    case 4:
      focus_log("after page input click");
      keys("abc");
      return next(5, 800);
    case 5:
      return Eval(tab_browser(), "[document.getElementById('q').value,document.activeElement&&document.activeElement.id]",
                  [=](CefRefPtr<CefValue> v) {
                    Check("page-input-typing", Json(v) == "[\"abc\",\"q\"]", Json(v));
                    click(true, kAddressSelector, "sidebar-address-click", 6, 1000);
                  });
    case 6:
      focus_log("after address click");
      return Eval(ui_browser_, "(()=>{const a=" + AddressJs() + ";const f=document.activeElement===a;"
                               "if(a)a.select();return f;})()",
                  [=](CefRefPtr<CefValue> v) {
                    Check("sidebar-address-click", Json(v) == "true", "address_focused=" + Json(v));
                    keys("veyra://settings");
                    next(7, 1000);
                  });
    case 7:
      return Eval(ui_browser_, AddressJs() + ".value", [=](CefRefPtr<CefValue> v) {
        Check("sidebar-address-typing", Str(v).find("veyra://settings") != std::string::npos, "value=" + Json(v));
        Eval(tab_browser(), "document.getElementById('q').value", [=](CefRefPtr<CefValue> q) {
          Check("sidebar-typing-not-in-page", Str(q) == "abc", "page=" + Json(q));
          keys("\n");
          next(8, 3000);
        });
      });
    case 8: {
      CefRefPtr<CefBrowser> b = tab_browser();
      const std::string url = b ? b->GetMainFrame()->GetURL().ToString() : std::string();
      Check("address-enter-navigates", url.rfind("veyra://settings", 0) == 0, "url=" + url);
      return Eval(b, std::string("(()=>{const l=[...document.querySelectorAll('nav[aria-label=\"Settings "
                                 "sections\"] a.item')];const a=l[2];if(!a)return null;"
                                 "a.id='veyra-test-link';return a.getAttribute('href');})()"),
                  [=](CefRefPtr<CefValue> v) {
                    State().settings_hash = Str(v);
                    if (State().settings_hash.empty()) {
                      Check("settings-nav-click", false, "no section link");
                      return next(9, 10);
                    }
                    click(false, "#veyra-test-link", "settings-nav-click", 9, 1200);
                  });
    }
    case 9:
      return Eval(tab_browser(), "location.hash", [=](CefRefPtr<CefValue> v) {
        Check("settings-nav-click", !State().settings_hash.empty() && Str(v) == State().settings_hash,
              "hash=" + Json(v) + " want=" + State().settings_hash);
        click(false, "input[type=search]", "settings-search-click", 10, 800);
      });
    case 10:
      focus_log("after settings search click");
      keys("zoom");
      return next(11, 1000);
    case 11:
      return Eval(tab_browser(), "(document.querySelector('input[type=search]')||{}).value",
                  [=](CefRefPtr<CefValue> v) {
                    Check("settings-search-typing", Str(v) == "zoom", "value=" + Json(v));
                    keys("l", EVENTFLAG_COMMAND_DOWN);
                    next(12, 1000);
                  });
    case 12:
      focus_log("after Cmd+L");
      return Eval(ui_browser_, "document.activeElement===" + AddressJs(), [=](CefRefPtr<CefValue> v) {
        Check("cmd-l-focuses-address", Json(v) == "true", "address_focused=" + Json(v));
        keys("xyz");
        next(13, 800);
      });
    case 13:
      return Eval(ui_browser_, AddressJs() + ".value", [=](CefRefPtr<CefValue> v) {
        Check("cmd-l-typing", Str(v).find("xyz") != std::string::npos, "value=" + Json(v));
        Eval(tab_browser(), "(document.querySelector('input[type=search]')||{}).value", [=](CefRefPtr<CefValue> s) {
          Check("cmd-l-typing-not-in-page", Str(s) == "zoom", "page=" + Json(s));
          State().tabs_before = open_tabs();
          keys("t", EVENTFLAG_COMMAND_DOWN);
          next(14, 2500);
        });
      });
    case 14: {
      const size_t now = open_tabs();
      Check("cmd-t-new-tab", now == State().tabs_before + 1,
            "tabs=" + std::to_string(State().tabs_before) + "->" + std::to_string(now));
      focus_log("after Cmd+T");
      keys("hello");
      return next(15, 900);
    }
    case 15:
      return Eval(ui_browser_, "[document.activeElement===" + AddressJs() + "," + AddressJs() + ".value]",
                  [=](CefRefPtr<CefValue> v) {
                    const std::string j = Json(v);
                    Check("cmd-t-address-typing", j.rfind("[true,", 0) == 0 && j.find("hello") != std::string::npos,
                          j);
                    if (CefRefPtr<CefBrowser> b = tab_browser()) b->GetMainFrame()->LoadURL(State().fixture);
                    next(16, 2500);
                  });
    case 16:
      return click(false, "#q", "page-input-click-2", 17, 800);
    case 17:
      focus_log("after second page click");
      keys("def");
      return next(18, 900);
    case 18:
      return Eval(tab_browser(), "document.getElementById('q').value", [=, this](CefRefPtr<CefValue> v) {
        Eval(ui_browser_, AddressJs() + ".value", [=](CefRefPtr<CefValue> a) {
          Check("click-page-after-sidebar", Str(v) == "def" && Str(a).find("def") == std::string::npos,
                "page=" + Json(v) + " address=" + Json(a));
          next(19, 10);
        });
      });
    case 19:
      // Another window takes the key status and gives it back (Views
      // stores and restores its focus then): the page keeps the keys.
      if (!platform::BeginOtherKeyWindowForTest()) {
        LOG(WARNING) << kPrefix << " page-keeps-keys-after-window-switch INFO skipped (app not active) "
                     << platform::DescribeKeyFocusForTest(top);
        return next(23, 10);
      }
      focus_log("other window key");
      return next(20, 1000);
    case 20:
      platform::EndOtherKeyWindowForTest(top);
      return next(21, 1000);
    case 21:
      focus_log("key again");
      keys("ghi");
      return next(22, 900);
    case 22:
      return Eval(tab_browser(), "document.getElementById('q').value", [=](CefRefPtr<CefValue> v) {
        Check("page-keeps-keys-after-window-switch", Str(v) == "defghi", "page=" + Json(v));
        next(23, 10);
      });
    // --veyra-mac-input-test=menu: context menus from real right clicks
    // (posted right-mouse NSEvents; Veyra is not activated, so the front
    // app keeps the focus). Each menu is recorded twice: the model Veyra
    // adjusted (OnBeforeContextMenu, BasicsTest hooks) and the NSMenu
    // AppKit really showed (closed again by the watcher).
    case 100: {
      BasicsTestHooks& hooks = BasicsTest();
      hooks.active = true;
      hooks.menu_command = 0;  // Shown natively.
      platform::WatchMenusForTest(true);
      t.fixture = WriteFixture();
      if (CefRefPtr<CefBrowser> b = tab_browser()) b->GetMainFrame()->LoadURL(t.fixture);
      return next(101, 2500);
    }
    case 101:
      t.menus_before = BasicsTest().menus_seen;
      return click(false, "#blank", "menu-page-right-click", 104, 1500, true);
    case 103:
      // The link menu's "Open Link in New Tab" is clicked (a background
      // tab with the link opens).
      t.tabs_before = open_tabs();
      BasicsTest().routed.clear();
      platform::PickMenuItemForTest("Open Link in New Tab");
      return click(false, "#ext", "menu-link-right-click", 102, 2000, true);
    case 102:
    case 104:
    case 106: {
      const char* what = step == 102 ? "link" : step == 104 ? "page" : "video";
      const BasicsTestHooks& hooks = BasicsTest();
      const std::string shown = platform::TakeShownMenusForTest();
      std::string model = hooks.last_menu;
      for (char& c : model) c = c == '\n' ? ';' : c;
      LOG(WARNING) << kPrefix << " info menu-" << what << " handler=" << (hooks.menus_seen - t.menus_before)
                   << " flags=" << hooks.last_menu_flags << " model=" << model;
      LOG(WARNING) << kPrefix << " info menu-" << what << " shown=" << shown;
      auto has = [&shown](const char* label) { return shown.find(label) != std::string::npos; };
      const bool handled = hooks.menus_seen > t.menus_before;
      t.menus_before = hooks.menus_seen;
      if (step == 102) {
        Check("menu-link-handler", handled, "OnBeforeContextMenu calls");
        Check("menu-link-shown", !shown.empty(), shown.empty() ? "no menu on screen" : "on screen");
        Check("menu-link-items",
              has("Open Link in New Tab") && has("Open Link in New Window") &&
                  has("Open Link in Private Window") && has("Copy Link Address") && has("Inspect") &&
                  !has("Back"),
              shown);
        const std::vector<std::string>& routed = BasicsTest().routed;
        const std::string first = routed.empty() ? std::string() : routed.front();
        Check("menu-link-open-in-new-tab",
              open_tabs() == t.tabs_before + 1 && first == "background-tab|https://example.com/veyra-menu-test",
              "tabs=" + std::to_string(t.tabs_before) + "->" + std::to_string(open_tabs()) + " routed=" + first);
        return click(false, "#vid", "menu-video-right-click", 106, 1500, true);
      }
      if (step == 104) {
        Check("menu-page-handler", handled, "OnBeforeContextMenu calls");
        Check("menu-page-shown", !shown.empty(), shown.empty() ? "no menu on screen" : "on screen");
        Check("menu-page-items",
              has("Back") && has("Forward") && has("Reload") && has("View Page Source") && has("Inspect") &&
                  !has("View Frame Source"),
              shown);
        return next(103, 10);
      }
      // A video without a source (YouTube's are blob: streams): no
      // address items, and still a menu.
      Check("menu-video-shown", handled && !shown.empty(), shown);
      platform::WatchMenusForTest(false);
      BasicsTest().active = false;
      return finish();
    }
    default:
      return finish();
  }
}

}  // namespace veyra

#endif  // defined(OS_MAC)
