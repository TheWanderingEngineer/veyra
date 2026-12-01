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
// tab), menu-video-shown (a video without a source still gets a menu),
// then a playing MediaSource video (blob: source, like YouTube's, under a
// click-through overlay): menu-mse-video-items (Loop, Show Controls,
// Picture in Picture, no address items), Loop / Show Controls / Picture in
// Picture picked from the real menu change the video (menu-video-loop,
// -show-controls, -picture-in-picture) and are ticked in the next menu,
// Picture in Picture picked again leaves it; an image's menu
// (menu-image-items) and its Copy Image puts the image's pixels on the
// pasteboard as PNG + TIFF (menu-image-copy-image, read back with
// NSPasteboard; this replaces what the Mac's clipboard held).
//
// --veyra-mac-input-test=find runs only the find bar checks (PG-002, the
// bar of Alloy-style tabs, app/core/find_bar.h; Veyra active for ~30 s):
// Cmd+F opens the bar with the keys in its field (find-cmd-f-opens-bar,
// find-field-has-keys), typing "veyra" shows 1/5 and nothing reaches the
// page (find-typing-counter, find-typing-not-in-page), Enter / Shift+Enter
// / Cmd+G / Cmd+Shift+G step (2/5, 1/5, 2/5, 1/5), wrapping to the fifth
// match moves the bar off it to the top left and back (find-bar-moves-*),
// a real click on the bar's Next button, Esc closes it and the page gets
// the keys back with the match selected (find-esc-*, find-key-after-esc-
// reaches-page), Cmd+F again shows the tab's text, a new tab has no bar and
// its own empty one, a page without the text shows 0/0 in the warning tint,
// switching tabs shows each tab's bar, the close button gives the keys back
// to the page's input (find-close-keys-back-to-input; after Esc over a
// selected match the page has them, like Chrome), a reload keeps the bar and
// clears the count, a closed tab's state goes.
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
#include <vector>

#include "app/core/basics_selftest.h"
#include "app/core/devtools_call.h"
#include "app/core/find_bar.h"
#include "app/core/settings.h"
#include "app/core/veyra_app.h"
#include "app/platform/page_test.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_command_line.h"
#include "include/cef_image.h"
#include "include/cef_parser.h"
#include "include/wrapper/cef_closure_task.h"

namespace veyra {
namespace {

constexpr char kPrefix[] = "MACINPUTTEST";

struct MacInputState {
  bool ok = true;
  std::string fixture;
  // --veyra-mac-input-test=find.
  std::string find_fixture;
  std::string nomatch_fixture;
  int find_tab = 0;     // The page with five matches.
  int nomatch_tab = 0;  // A page without any.
  std::string keys_before;  // Keys the find page saw before typing into the bar.
  std::string settings_hash;  // The section link the test clicks.
  size_t tabs_before = 0;
  int menus_before = 0;  // BasicsTest().menus_seen before a right click.
  int wait_rounds = 0;
  long pasteboard_count = 0;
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

// Evaluates |js| in |browser| and passes the value on (null if none).
void Eval(CefRefPtr<CefBrowser> browser, const std::string& js,
          std::function<void(CefRefPtr<CefValue>)> done) {
  devtools::Evaluate(browser, js, /*user_gesture=*/false,
                     [done](CefRefPtr<CefValue> value, const std::string&) { done(value); });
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

// The Copy Image fixture: kImageW x kImageH pixels of one color.
constexpr int kImageW = 40;
constexpr int kImageH = 30;
constexpr char kImageRgb[] = "200,40,120";

// Writes mac-menu.png next to the fixture page.
void WriteFixtureImage(const std::string& dir) {
  std::vector<uint8_t> pixels(static_cast<size_t>(kImageW) * kImageH * 4);
  for (size_t i = 0; i < pixels.size(); i += 4) {
    pixels[i] = 120;     // B
    pixels[i + 1] = 40;  // G
    pixels[i + 2] = 200;  // R
    pixels[i + 3] = 255;
  }
  CefRefPtr<CefImage> image = CefImage::CreateImage();
  int w = 0;
  int h = 0;
  CefRefPtr<CefBinaryValue> png;
  if (image->AddBitmap(1.0f, kImageW, kImageH, CEF_COLOR_TYPE_BGRA_8888, CEF_ALPHA_TYPE_OPAQUE, pixels.data(),
                       pixels.size())) {
    png = image->GetAsPNG(1.0f, false, w, h);
  }
  if (!png || png->GetSize() == 0) return;
  std::vector<char> bytes(png->GetSize());
  png->GetData(bytes.data(), bytes.size(), 0);
  std::ofstream(dir + "/mac-menu.png", std::ios::binary).write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

std::string WriteFixture() {
  std::string dir =
      CefCommandLine::GetGlobalCommandLine()->GetSwitchValue(kUserDataDirSwitch).ToString();
  const std::string path = dir + "/mac-input.html";
  WriteFixtureImage(dir);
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
         // A playing video streamed from a blob: source (MediaSource), like
         // YouTube's: a canvas recorded to WebM, appended to a SourceBuffer.
         // A transparent overlay that lets clicks through sits above it.
         "<div style=\"position:relative;width:320px;height:180px\">"
         "<video id=msevid width=320 height=180 muted playsinline style=\"background:#333;display:block\"></video>"
         "<div style=\"position:absolute;inset:0;pointer-events:none\"></div></div>"
         "<p><img id=img src=\"mac-menu.png\" width=80 height=60 alt=\"\"></p>"
         "<div id=blank style=\"height:200px\"></div>"
         "<script>(async()=>{try{"
         "const c=document.createElement('canvas');c.width=160;c.height=90;const g=c.getContext('2d');let n=0;"
         "const draw=()=>{g.fillStyle='hsl('+(n++*9%360)+' 70% 50%)';g.fillRect(0,0,160,90);};"
         "draw();const timer=setInterval(draw,40);"
         "const type=['video/webm;codecs=vp8','video/webm;codecs=vp9']"
         ".find((t)=>MediaRecorder.isTypeSupported(t)&&MediaSource.isTypeSupported(t));"
         "const rec=new MediaRecorder(c.captureStream(25),{mimeType:type});const parts=[];"
         "rec.ondataavailable=(e)=>parts.push(e.data);const stopped=new Promise((r)=>rec.onstop=r);"
         "rec.start();await new Promise((r)=>setTimeout(r,1500));rec.stop();await stopped;clearInterval(timer);"
         "const bytes=await new Blob(parts).arrayBuffer();"
         "const ms=new MediaSource();const v=document.getElementById('msevid');v.src=URL.createObjectURL(ms);"
         "await new Promise((r)=>ms.addEventListener('sourceopen',r,{once:true}));"
         "const sb=ms.addSourceBuffer(type);sb.mode='sequence';sb.appendBuffer(bytes);"
         "await new Promise((r)=>sb.addEventListener('updateend',r,{once:true}));ms.endOfStream();"
         "await v.play().catch(()=>{});"
         "window.mseState='ready '+v.src+' duration='+v.duration+' readyState='+v.readyState;"
         "}catch(e){window.mseState='failed '+e;}})();</script>";
  return "file://" + path;
}

// --veyra-mac-input-test=find: a page with an input above five matches of
// "veyra" (any case; the fifth is last in the document but shown at the top
// right, under the find bar) that logs every key it receives, and a page
// without a match.
void WriteFindFixtures(std::string* find_url, std::string* nomatch_url) {
  const std::string dir =
      CefCommandLine::GetGlobalCommandLine()->GetSwitchValue(kUserDataDirSwitch).ToString();
  std::ofstream(dir + "/mac-find.html", std::ios::binary)
      << "<!doctype html><title>Find</title>"
         "<body style=\"margin:40px;font:16px sans-serif\">"
         "<p><input id=q style=\"width:300px;height:40px\"></p>"
         "<p id=blank style=\"height:60px\"></p>"
         "<p>one veyra</p><p>Veyra two</p><p>three VEYRA</p><p>four veyra</p>"
         "<div style=\"position:absolute;top:20px;right:70px\">five veyra</div>"
         "<script>window.keysSeen='';addEventListener('keydown',(e)=>{"
         "window.keysSeen+=e.key.length===1?e.key:'['+e.key+']';},true);</script>";
  std::ofstream(dir + "/mac-nomatch.html", std::ios::binary)
      << "<!doctype html><title>No match</title><body style=\"margin:40px;font:16px sans-serif\">"
         "<p><input id=q style=\"width:300px;height:40px\"></p><p>Nothing to see here.</p>"
         "<script>window.keysSeen='';addEventListener('keydown',(e)=>{"
         "window.keysSeen+=e.key.length===1?e.key:'['+e.key+']';},true);</script>";
  *find_url = "file://" + dir + "/mac-find.html";
  *nomatch_url = "file://" + dir + "/mac-nomatch.html";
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
  // The find bar of Alloy tabs (--veyra-mac-input-test=find): its state for
  // the log, and its page's field, counter, warning tint and focus read back
  // as "<field>|<counter>|<warn 0/1>|<field has the keys 0/1>".
  auto bar_info = [this]() -> std::string {
    if (!find_bar_) return "no-bar";
    const CefRect& r = find_bar_->bounds_px();
    std::string match = "none";
    if (const find_in_page::TabFind* f = find_.Get(active_tab_id_); f && !f->match.empty()) {
      match = std::to_string(f->match.x) + "," + std::to_string(f->match.y) + "," + std::to_string(f->match.width) +
              "x" + std::to_string(f->match.height);
    }
    return std::string("shown=") + (find_bar_->shown() ? "1" : "0") + " visible=" +
           (find_bar_->IsVisible() ? "1" : "0") + " keys=" + (find_bar_->HasKeyboardFocus() ? "1" : "0") +
           " bounds=" + std::to_string(r.x) + "," + std::to_string(r.y) + "," + std::to_string(r.width) + "x" +
           std::to_string(r.height) + " match(dip)=" + match;
  };
  auto bar_read = [this](std::function<void(std::string)> done) {
    CefRefPtr<CefBrowser> b = find_bar_ ? find_bar_->browser() : nullptr;
    if (!b) return done("no-browser");
    Eval(b,
         "(()=>{const i=document.querySelector('input');const c=document.querySelector('.count');"
         "return (i?i.value.toLowerCase():'?')+'|'+(c?c.textContent:'?')+'|'+(c&&c.classList.contains('warn')?1:0)+'|'+"
         "(document.activeElement===i?1:0);})()",
         [done](CefRefPtr<CefValue> v) { done(Str(v)); });
  };
  // A posted click on |selector| in the find bar's page.
  auto click_bar = [this, top, next](const std::string& selector, const char* what, int s, int delay_ms) {
    CefRefPtr<CefBrowser> b = find_bar_ ? find_bar_->browser() : nullptr;
    if (!b) {
      Check(what, false, "no find bar");
      return next(s, 10);
    }
    Eval(b, CenterOf(selector), [this, top, next, what, s, delay_ms](CefRefPtr<CefValue> v) {
      if (!v || v->GetType() != VTYPE_LIST || !find_bar_) {
        Check(what, false, "element not found: " + Json(v));
        return next(s, 10);
      }
      CefRefPtr<CefListValue> l = v->GetList();
      const double dpr = Num(l, 2) > 0 ? Num(l, 2) : 1;
      const CefRect& r = find_bar_->bounds_px();
      const CefPoint px(r.x + static_cast<int>(Num(l, 0) * dpr), r.y + static_cast<int>(Num(l, 1) * dpr));
      LOG(WARNING) << kPrefix << " info click " << what << " at client px " << px.x << "," << px.y;
      platform::PostClickToOwnWindow(top, px);
      next(s, delay_ms);
    });
  };
  // The page area's horizontal middle (client px): left of it = the bar
  // moved off a match at the top right.
  auto area_middle = [this]() {
    if (!tab_area_) return 0;
    const CefRect a = ClientRectPx(tab_area_);
    return a.x + a.width / 2;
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
      if (CefCommandLine::GetGlobalCommandLine()->GetSwitchValue("veyra-mac-input-test").ToString() == "find") {
        return next(200, 10);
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
    // --veyra-mac-input-test=find: the find bar of Alloy tabs through real
    // key and mouse events (PG-002). Veyra is the active app for ~30 s.
    case 200: {
      const bool key = platform::ActivateOwnWindowForTest(top);
      LOG(WARNING) << kPrefix << " info window-key " << key << " " << platform::DescribeKeyFocusForTest(top);
      WriteFindFixtures(&t.find_fixture, &t.nomatch_fixture);
      if (CefRefPtr<CefBrowser> b = tab_browser()) b->GetMainFrame()->LoadURL(t.find_fixture);
      return next(201, 2500);
    }
    case 201:
      t.find_tab = active_tab_id_;
      return click(false, "#q", "find-page-input-click", 202, 800);
    case 202:
      focus_log("before Cmd+F");
      keys("f", EVENTFLAG_COMMAND_DOWN);
      return next(203, 1500);
    case 203:
      focus_log("after Cmd+F");
      LOG(WARNING) << kPrefix << " info find bar " << bar_info();
      Check("find-cmd-f-opens-bar", find_bar_ && find_bar_->IsVisible() && find_bar_->HasKeyboardFocus(),
            bar_info());
      return bar_read([=](const std::string& bar) {
        Check("find-field-has-keys", bar.size() > 2 && bar.substr(bar.size() - 2) == "|1", bar);
        Eval(tab_browser(), "window.keysSeen", [=](CefRefPtr<CefValue> v) {
          State().keys_before = Str(v);
          keys("veyra");
          next(204, 1500);
        });
      });
    case 204:
      return bar_read([=](const std::string& bar) {
        Check("find-typing-counter", bar == "veyra|1/5|0|1", bar);
        Eval(tab_browser(), "[window.keysSeen,document.getElementById('q').value]", [=](CefRefPtr<CefValue> v) {
          const std::string want = "[" + JsString(State().keys_before) + ",\"\"]";
          Check("find-typing-not-in-page", Json(v) == want, Json(v) + " want=" + want);
          keys("\n");
          next(205, 900);
        });
      });
    case 205:
      return bar_read([=](const std::string& bar) {
        Check("find-enter-next", bar == "veyra|2/5|0|1", bar);
        keys("\n", EVENTFLAG_SHIFT_DOWN);
        next(206, 900);
      });
    case 206:
      return bar_read([=](const std::string& bar) {
        Check("find-shift-enter-previous", bar == "veyra|1/5|0|1", bar);
        keys("g", EVENTFLAG_COMMAND_DOWN);
        next(207, 900);
      });
    case 207:
      return bar_read([=](const std::string& bar) {
        Check("find-cmd-g-next", bar == "veyra|2/5|0|1", bar);
        keys("g", EVENTFLAG_COMMAND_DOWN | EVENTFLAG_SHIFT_DOWN);
        next(208, 900);
      });
    case 208:
      return bar_read([=](const std::string& bar) {
        Check("find-cmd-shift-g-previous", bar == "veyra|1/5|0|1", bar);
        keys("\n", EVENTFLAG_SHIFT_DOWN);  // Wraps to the fifth, under the bar.
        next(209, 1200);
      });
    case 209:
      return bar_read([=, this](const std::string& bar) {
        Check("find-wraps-to-last", bar == "veyra|5/5|0|1", bar);
        Check("find-bar-moves-off-match", find_bar_ && find_bar_->bounds_px().x < area_middle(),
              bar_info() + " middle=" + std::to_string(area_middle()));
        click_bar("button[aria-label=\"Next match\"]", "find-next-button-click", 210, 1200);
      });
    case 210:
      return bar_read([=, this](const std::string& bar) {
        // The button keeps the keys in the field (it never takes the focus).
        Check("find-next-button-click", bar == "veyra|1/5|0|1", bar);
        Check("find-bar-moves-back", find_bar_ && find_bar_->bounds_px().x > area_middle(), bar_info());
        keys("\x1b");
        next(211, 900);
      });
    case 211: {
      focus_log("after Esc");
      const find_in_page::TabFind* f = find_.Get(t.find_tab);
      CefRefPtr<CefBrowser> page = tab_browser();
      Check("find-esc-closes", find_bar_ && !find_bar_->IsVisible() && f && !f->open, bar_info());
      Check("find-esc-keys-to-page",
            page && find_bar_ && !find_bar_->HasKeyboardFocus() &&
                platform::KeyboardFocusIsWithin(page->GetHost()->GetWindowHandle()),
            platform::DescribeKeyFocusForTest(top));
      return Eval(page, "String(getSelection()).toLowerCase()", [=](CefRefPtr<CefValue> v) {
        // StopFinding(false): the active match stays selected, like Chrome.
        Check("find-esc-keeps-selection", Str(v) == "veyra", Json(v));
        keys("x");
        next(212, 900);
      });
    }
    case 212:
      return Eval(tab_browser(),
                  "[window.keysSeen,(document.activeElement||{}).id||'',document.getElementById('q').value]",
                  [=](CefRefPtr<CefValue> v) {
        CefRefPtr<CefListValue> l = v && v->GetType() == VTYPE_LIST ? v->GetList() : nullptr;
        auto item = [&l](size_t i) {
          return l && l->GetType(i) == VTYPE_STRING ? l->GetString(i).ToString() : std::string();
        };
        const std::string seen = item(0);
        // Like Chrome: the active match is selected now, so the page has the
        // keys but the input it took them from does not (checked on the page
        // without a match below: there the input gets them back).
        Check("find-key-after-esc-reaches-page", !seen.empty() && seen.back() == 'x', Json(v));
        LOG(WARNING) << kPrefix << " info after Esc focused element '" << item(1) << "' input '" << item(2) << "'";
        keys("f", EVENTFLAG_COMMAND_DOWN);
        next(213, 1500);
      });
    case 213:
      return bar_read([=, this, &t](const std::string& bar) {
        // Reopened: the tab's text (also the page's selection), searched
        // again, the field focused.
        Check("find-reopen-keeps-text",
              find_bar_ && find_bar_->IsVisible() && bar.rfind("veyra|", 0) == 0 &&
                  bar.find("/5|0|1") != std::string::npos,
              bar);
        NewTabOptions options;
        t.nomatch_tab = InsertNewTab(t.nomatch_fixture, options);
        next(214, 2500);
      });
    case 214:
      Check("find-new-tab-no-bar", find_bar_ && !find_bar_->IsVisible() && active_tab_id_ == t.nomatch_tab,
            bar_info());
      return click(false, "#q", "find-nomatch-input-click", 230, 800);
    case 230:
      keys("f", EVENTFLAG_COMMAND_DOWN);
      return next(215, 1500);
    case 215:
      return bar_read([=](const std::string& bar) {
        Check("find-new-tab-own-state", bar == "||0|1", bar);
        keys("veyra");
        next(216, 1500);
      });
    case 216:
      return bar_read([=, this, &t](const std::string& bar) {
        Check("find-zero-matches-warns", bar == "veyra|0/0|1|1", bar);
        ActivateTab(t.find_tab);
        next(217, 1000);
      });
    case 217:
      return bar_read([=, this, &t](const std::string& bar) {
        Check("find-switch-restores-bar",
              find_bar_ && find_bar_->IsVisible() && bar.rfind("veyra|", 0) == 0 &&
                  bar.find("/5|0|") != std::string::npos,
              bar + " " + bar_info());
        ActivateTab(t.nomatch_tab);
        next(218, 1000);
      });
    case 218:
      return bar_read([=](const std::string& bar) {
        Check("find-switch-back-own-bar", bar.rfind("veyra|0/0|1|", 0) == 0, bar);
        click_bar("button.close", "find-close-button", 219, 1000);
      });
    case 219:
      Check("find-close-button", find_bar_ && !find_bar_->IsVisible() && !find_bar_->HasKeyboardFocus(),
            bar_info());
      focus_log("after the close button");
      keys("x");
      return next(231, 900);
    case 231:
      // No match was selected: the page's input has the keys again.
      return Eval(tab_browser(),
                  "[(document.activeElement||{}).id||'',document.getElementById('q').value,window.keysSeen,"
                  "String(document.hasFocus())]",
                  [=, this, &t](CefRefPtr<CefValue> v) {
                    if (platform::ActivateOwnWindowForTest(top)) {
                      Check("find-close-keys-back-to-input", Json(v).rfind("[\"q\",\"x\",", 0) == 0, Json(v));
                      ActivateTab(t.find_tab);
                      return next(220, 1000);
                    }
                    // While Veyra cannot be the active app (another app in
                    // front, the screen locked) a window that is not key
                    // gives no page the text focus when Veyra moves the keys
                    // itself: the keys reach the page, the text does not.
                    // Control: the same through the window's usual path (the
                    // sidebar takes the keys, FocusActiveTab gives them back,
                    // as after Enter in the address field).
                    LOG(WARNING) << kPrefix << " find-close-keys-back-to-input INFO skipped (app not active) "
                                 << Json(v);
                    click(true, kAddressSelector, "find-control-address-click", 232, 800);
                  });
    case 232:
      FocusActiveTab();
      keys("k");
      return next(233, 900);
    case 233:
      return Eval(tab_browser(), "[document.getElementById('q').value,String(document.hasFocus())]",
                  [=, this, &t](CefRefPtr<CefValue> v) {
                    LOG(WARNING) << kPrefix << " info control FocusActiveTab after the sidebar: page " << Json(v)
                                 << " " << platform::DescribeKeyFocusForTest(top);
                    ActivateTab(t.find_tab);
                    next(220, 1000);
                  });
    case 220:
      Check("find-other-tab-still-open", find_bar_ && find_bar_->IsVisible(), bar_info());
      if (CefRefPtr<CefBrowser> b = tab_browser()) b->Reload();
      return next(221, 2500);
    case 221:
      return bar_read([=, this, &t](const std::string& bar) {
        // A new page keeps the bar and its text; the count is gone (Chrome).
        Check("find-new-page-clears-count", find_bar_ && find_bar_->IsVisible() && bar.rfind("veyra||0|", 0) == 0,
              bar + " " + bar_info());
        CloseTab(t.nomatch_tab);
        next(222, 1500);
      });
    case 222:
      Check("find-closed-tab-drops-state", find_.Get(t.nomatch_tab) == nullptr && find_.Get(t.find_tab) != nullptr,
            "states=" + std::to_string(find_.size()));
      return finish();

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
      // A video without a source: no address items, and still a menu.
      Check("menu-video-shown", handled && !shown.empty(), shown);
      t.wait_rounds = 0;
      return next(110, 10);
    }
    // The blob: (MediaSource) video: Loop, Show Controls and Picture in
    // Picture picked from the real menu, each checked in the page and ticked
    // in the next menu; then Copy Image.
    case 110:
      return Eval(tab_browser(), "window.mseState||''", [=, &t](CefRefPtr<CefValue> v) {
        const std::string state = Str(v);
        if (state.empty() && ++t.wait_rounds < 40) return next(110, 250);
        LOG(WARNING) << kPrefix << " info mse " << state;
        if (state.rfind("ready", 0) != 0) {
          Check("menu-mse-video-ready", false, state.empty() ? "not ready" : state);
          return next(120, 10);
        }
        BasicsTest().media_reports.clear();
        platform::PickMenuItemForTest("Loop");
        click(false, "#msevid", "menu-mse-video-right-click", 111, 1500, true);
      });
    case 111:
    case 112:
    case 113:
    case 114: {
      const BasicsTestHooks& hooks = BasicsTest();
      const std::string shown = platform::TakeShownMenusForTest();
      std::string model = hooks.last_menu;
      for (char& c : model) c = c == '\n' ? ';' : c;
      LOG(WARNING) << kPrefix << " info menu-mse-" << step << " model=" << model;
      LOG(WARNING) << kPrefix << " info menu-mse-" << step << " shown=" << shown;
      const std::string report = hooks.media_reports.empty() ? std::string() : hooks.media_reports.back();
      LOG(WARNING) << kPrefix << " info menu-mse-" << step << " report=" << report;
      auto has = [&shown](const char* label) { return shown.find(label) != std::string::npos; };
      auto ticked = [&model](const char* item) { return model.find(std::string(item) + "| checked") != std::string::npos; };
      const std::string id_js = "document.getElementById('msevid')";
      if (step == 111) {
        Check("menu-mse-video-items",
              has("Loop") && has("Show Controls") && has("Picture in Picture") && has("Inspect") &&
                  !has("Copy Video Address") && !has("Open Video in New Tab") && !has("Back") && !ticked("Loop"),
              shown);
        return Eval(tab_browser(), id_js + ".loop", [=](CefRefPtr<CefValue> v) {
          Check("menu-video-loop", Json(v) == "true", "loop=" + Json(v) + " report=" + report);
          platform::PickMenuItemForTest("Show Controls");
          click(false, "#msevid", "menu-mse-video-right-click-2", 112, 1500, true);
        });
      }
      if (step == 112) {
        Check("menu-video-loop-ticked", ticked("Loop") && !ticked("Show Controls"), model);
        return Eval(tab_browser(), id_js + ".controls", [=](CefRefPtr<CefValue> v) {
          Check("menu-video-show-controls", Json(v) == "true", "controls=" + Json(v) + " report=" + report);
          platform::PickMenuItemForTest("Picture in Picture");
          click(false, "#msevid", "menu-mse-video-right-click-3", 113, 3000, true);
        });
      }
      if (step == 113) {
        Check("menu-video-controls-ticked", ticked("Show Controls") && !ticked("Picture in Picture"), model);
        return Eval(tab_browser(), "(document.pictureInPictureElement||{}).id||''", [=](CefRefPtr<CefValue> v) {
          Check("menu-video-picture-in-picture", Str(v) == "msevid", "element=" + Json(v) + " report=" + report);
          // Picked again (ticked now): leaves Picture in Picture.
          platform::PickMenuItemForTest("Picture in Picture");
          click(false, "#msevid", "menu-mse-video-right-click-4", 114, 3000, true);
        });
      }
      const bool pip_ticked = ticked("Picture in Picture");
      return Eval(tab_browser(), "(document.pictureInPictureElement||{}).id||''", [=](CefRefPtr<CefValue> v) {
        Check("menu-video-picture-in-picture-exit", pip_ticked && Str(v).empty(),
              "element=" + Json(v) + " report=" + report + " model=" + model);
        // Never leave a Picture in Picture window behind.
        Eval(tab_browser(), "document.pictureInPictureElement?document.exitPictureInPicture().then(()=>1):0",
             [=](CefRefPtr<CefValue>) { next(120, 500); });
      });
    }
    case 120:
      // Copy Image from the real menu; the pasteboard is read back only
      // when Veyra wrote it (its change count moved).
      t.pasteboard_count = platform::PasteboardChangeCountForTest();
      BasicsTest().media_reports.clear();
      platform::PickMenuItemForTest("Copy Image");
      return click(false, "#img", "menu-image-right-click", 121, 2500, true);
    case 121: {
      const std::string shown = platform::TakeShownMenusForTest();
      LOG(WARNING) << kPrefix << " info menu-image shown=" << shown;
      auto has = [&shown](const char* label) { return shown.find(label) != std::string::npos; };
      Check("menu-image-items",
            has("Open Image in New Tab") && has("Save Image As") && has("Copy Image|") &&
                has("Copy Image Address") && !has("Back"),
            shown);
      const std::vector<std::string>& reports = BasicsTest().media_reports;
      const bool wrote = platform::PasteboardChangeCountForTest() != t.pasteboard_count;
      const std::string image = wrote ? platform::DescribePasteboardImageForTest() : std::string("unchanged");
      const std::string want = "png=" + std::to_string(kImageW) + "x" + std::to_string(kImageH) +
                               " tiff=1 rgb=" + kImageRgb;
      Check("menu-image-copy-image",
            !reports.empty() && reports.back() == "copy-image=ok" && image == want,
            "pasteboard=" + image + " want=" + want + " report=" + (reports.empty() ? "" : reports.back()));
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
