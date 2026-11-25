// --veyra-bookmarksbar-test=<phase>: end-to-end check of the bookmarks bar
// (TB-004; a VeyraWindow member, kept out of veyra_window.cc).
// tests/window/bookmarksbar_e2e.ps1 runs the phases on one fresh profile:
//
//   setup   the bar is off by default; three bookmarks (two pages and a
//           folder with a page) are added to the "Bookmarks bar" folder
//           through the bookmarks feature's bridge commands; the toggle
//           command (the palette's entry) shows the bar: the pref is on, the
//           items are rendered in order, the tab area (and the native tab
//           container) shrinks by the bar's height, the strip above is still
//           the caption and the bar is client area; a click opens a bookmark
//           in the current tab (where the sidebar's star editor renames
//           it, and the star's favorites list shows it), Ctrl+click in a background tab, a middle
//           click (a synthetic WM_MBUTTONUP sent to this window only, through
//           the window procedure hook) too; the folder's menu lists its page
//           and opens it; the right-click menu has its entries and Delete
//           removes the bookmark; 25 more bookmarks overflow behind the
//           chevron, whose menu holds exactly the hidden ones; Ctrl+Shift+B
//           (through the real shortcut path) hides the bar and the tab area
//           gets its height back; shown again, a bookmark added without a
//           folder lands on the bar; quit.
//   verify  after a restart the bar is still shown with the same items
//           (the pref persisted per profile); hides it; quit.
//   demo-<light|dark>[-focus|-focusbar]  poses for screenshots: bookmarks
//           with folders and overflow, the bar shown; "-focus" puts the
//           keyboard focus on the sidebar's active tab row, "-focusbar" on
//           the bar's first item (A11Y-002 focus rings); the window stays
//           open (the script kills it).
//
// "BARTEST ... PASS|FAIL" lines and "BARTEST RESULT PASS|FAIL" in the debug
// log; exit code 0 only on pass. Pages are local files in the test's user
// data directory (no network).
//
// Covers: TB-004, BMK-002, BMK-007 (the sidebar star's favorites list)

#include <cmath>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

#include "app/core/bookmarks_bar_view.h"
#include "app/core/profile_hub.h"
#include "app/core/settings.h"
#include "app/core/veyra_app.h"
#include "app/core/veyra_window.h"
#include "app/services/prefs/prefs.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_command_line.h"
#include "include/cef_string_visitor.h"
#include "include/wrapper/cef_closure_task.h"

namespace veyra {
namespace {

struct BarTestState {
  bool ok = true;
  int base_tab_height = 0;  // Tab area height (DIP) without the bar.
  int tabs_before = 0;
  int active_before = 0;
  int polls = 0;
  std::vector<std::string> urls;  // file:// fixtures A, B, C, D.
};

BarTestState& BarTest() {
  static BarTestState state;
  return state;
}

void Check(const char* what, bool ok, const std::string& detail = {}) {
  LOG(WARNING) << "BARTEST " << what << (ok ? " PASS" : " FAIL")
               << (detail.empty() ? "" : " ") << detail;
  if (!ok) BarTest().ok = false;
}

// Reads what the favorites list script (setup step 31) left on the sidebar's
// <html data-favtest>: "ok", or "bad:" and what it saw (BMK-007).
class FavoritesListVisitor : public CefStringVisitor {
 public:
  void Visit(const CefString& source) override {
    const std::string html = source.ToString();
    const size_t at = html.find("data-favtest=");
    Check("favorites-list", html.find("data-favtest=\"ok\"") != std::string::npos,
          at == std::string::npos ? "<unset>" : html.substr(at, 300));
  }

 private:
  IMPLEMENT_REFCOUNTING(FavoritesListVisitor);
};

std::string Join(const std::vector<std::string>& v) {
  std::string out;
  for (const std::string& s : v) out += (out.empty() ? "" : "|") + s;
  return out;
}

// A local page in the test profile (bookmarks accept http(s) and file URLs;
// the tests stay offline).
std::string Fixture(const std::string& name) {
  std::string dir = CefCommandLine::GetGlobalCommandLine()->GetSwitchValue(kUserDataDirSwitch).ToString();
  for (char& c : dir) {
    if (c == '\\') c = '/';
  }
  const std::string path = dir + "/bar-" + name + ".html";
  std::ofstream(path, std::ios::binary) << "<!doctype html><title>Bar " << name << "</title><h1>" << name
                                        << "</h1>";
  return "file:///" + path;
}

CefRefPtr<CefDictionaryValue> AddArgs(int parent, const std::string& title, const std::string& url) {
  CefRefPtr<CefDictionaryValue> a = CefDictionaryValue::Create();
  if (parent) a->SetInt("parentId", parent);
  a->SetString("title", title);
  if (url.empty()) {
    a->SetString("type", "folder");
  } else {
    a->SetString("url", url);
  }
  return a;
}

int IdFromReply(const std::string& json) {
  const size_t at = json.find("\"id\":");
  return at == std::string::npos ? 0 : std::atoi(json.c_str() + at + 5);
}

std::vector<std::string> MenuLabels(CefRefPtr<CefMenuModel> menu) {
  std::vector<std::string> out;
  if (!menu) return out;
  for (size_t i = 0; i < menu->GetCount(); ++i) {
    out.push_back(menu->GetTypeAt(i) == MENUITEMTYPE_SEPARATOR ? "-" : menu->GetLabelAt(i).ToString());
  }
  return out;
}

CefKeyEvent KeyDown(int key, uint32_t modifiers) {
  CefKeyEvent e;
  e.type = KEYEVENT_RAWKEYDOWN;
  e.windows_key_code = key;
  e.modifiers = modifiers;
  return e;
}

#if defined(OS_MAC)
constexpr uint32_t kMod = EVENTFLAG_COMMAND_DOWN;
#else
constexpr uint32_t kMod = EVENTFLAG_CONTROL_DOWN;
#endif

}  // namespace

void VeyraWindow::RunBookmarksBarTestStep(int step) {
  if (!window_ || closing_) return;
  BarTestState& t = BarTest();
  const std::string phase = bookmarks_bar_test_phase_;
  auto next = [this](int s, int delay_ms) {
    CefPostDelayedTask(TID_UI,
                       base::BindOnce(&VeyraWindow::RunBookmarksBarTestStep,
                                      CefRefPtr<VeyraWindow>(this), s),
                       delay_ms);
  };
  auto finish = [this, &t] {
    LOG(WARNING) << "BARTEST RESULT " << (t.ok ? "PASS" : "FAIL");
    SetBrowserExitCode(t.ok ? 0 : 1);
    window_->Close();
  };
  auto open_tabs = [this] {
    int n = 0;
    for (const auto& tab : tabs_) n += tab->closing ? 0 : 1;
    return n;
  };
  auto tab_height = [this] { return tab_area_ ? tab_area_->GetBounds().height : 0; };
  auto active_url = [this] {
    Tab* tab = ActiveTab();
    return tab ? tab->url : std::string();
  };
  auto labels = [this] {
    return bookmarks_bar_ ? bookmarks_bar_->VisibleLabels() : std::vector<std::string>();
  };
  // Client-relative pixels of the center of a screen DIP rectangle.
  auto center_px = [this](const CefRect& r) {
    const CefRect client = window_->GetClientAreaBoundsInScreen();
    const float s = DeviceScale();
    return CefPoint(static_cast<int>(std::lround((r.x + r.width / 2 - client.x) * s)),
                    static_cast<int>(std::lround((r.y + r.height / 2 - client.y) * s)));
  };
  // Adds the bookmarks one after another (each reply starts the next).
  struct Add {
    int parent;  // -1: the folder created just before.
    std::string title;
    std::string url;
  };
  auto add_all = [this](std::vector<Add> adds, int next_step) {
    auto run = std::make_shared<std::function<void(size_t, int)>>();
    *run = [this, adds, next_step, run](size_t i, int folder) {
      if (i == adds.size()) {
        CefPostDelayedTask(TID_UI,
                           base::BindOnce(&VeyraWindow::RunBookmarksBarTestStep,
                                          CefRefPtr<VeyraWindow>(this), next_step),
                           800);
        return;
      }
      const Add& a = adds[i];
      RunFeatureCommand("bookmarks.add", AddArgs(a.parent < 0 ? folder : a.parent, a.title, a.url),
                        [run, i, folder, url = a.url](bool ok, const std::string& reply) {
                          if (!ok) LOG(WARNING) << "BARTEST add failed: " << reply;
                          (*run)(i + 1, url.empty() && ok ? IdFromReply(reply) : folder);
                        });
    };
    (*run)(0, 0);
  };

  if (phase.rfind("demo", 0) == 0) {
    if (step == 0) {
      profile_->prefs().Set("appearance.theme",
                            std::string(phase.find("light") != std::string::npos ? "light" : "dark"));
      std::vector<Add> adds = {{1, "Veyra docs", Fixture("docs")},
                               {1, "News", ""},
                               {-1, "Morning paper", Fixture("paper")},
                               {-1, "Weekly digest", Fixture("digest")},
                               {1, "Recipes for a quiet weekend", Fixture("recipes")},
                               {1, "Projects", ""},
                               {-1, "Roadmap", Fixture("roadmap")}};
      for (const char* n : {"Calendar", "Mail", "Maps", "Music", "Photos", "Notes", "Weather",
                            "Translate", "Finance", "Travel"}) {
        adds.push_back({1, n, Fixture(n)});
      }
      add_all(adds, 1);
    } else if (step == 1) {
      profile_->prefs().Set(bookmarks_bar::kShowBarPref, true);
      Check("demo-shown", BookmarksBarShown(), "labels=" + Join(labels()));
      next(2, 1500);
    } else if (step == 2) {
      if (phase.find("-focusbar") != std::string::npos) {
        bookmarks_bar_->FocusItemForTest(0);
      } else if (phase.find("-focus") != std::string::npos && ui_browser_) {
        // A window launched by a script may not get the OS foreground; focus
        // emulation lets the sidebar paint its focus ring anyway. Programmatic
        // focus without any pointer input matches :focus-visible.
        const std::string emulate =
            R"({"id":1,"method":"Emulation.setFocusEmulationEnabled","params":{"enabled":true}})";
        ui_browser_->GetHost()->SendDevToolsMessage(emulate.data(), emulate.size());
        ui_browser_->GetHost()->SetFocus(true);
        ui_browser_->GetMainFrame()->ExecuteJavaScript(
            "document.querySelector('[role=treeitem][aria-selected=true]')?.focus()", "", 0);
      }
    }
    return;  // Stays open for screenshots.
  }

  if (phase == "verify") {
    switch (step) {
      case 0:
        if (bookmarks_bar_ && bookmarks_bar_->ItemCount() == 0 && ++t.polls < 20) {
          next(0, 250);  // The feature hands the items over asynchronously.
          return;
        }
        Check("persisted-pref", profile_->prefs().GetBool(bookmarks_bar::kShowBarPref));
        Check("persisted-shown", BookmarksBarShown());
        Check("persisted-items", !labels().empty() && labels().front() == "Bar B",
              "labels=" + Join(labels()));
        RunCommand("bookmarksBar.toggle");
        Check("verify-hidden", !BookmarksBarShown() &&
                                   !profile_->prefs().GetBool(bookmarks_bar::kShowBarPref));
        finish();
        return;
    }
    return;
  }

  // phase "setup"
  switch (step) {
    case 0: {
      Check("default-off", !profile_->prefs().GetBool(bookmarks_bar::kShowBarPref) &&
                               profile_->prefs().IsRegistered(bookmarks_bar::kShowBarPref) &&
                               !BookmarksBarShown());
      t.base_tab_height = tab_height();
      Check("hint-when-empty", bookmarks_bar_ && bookmarks_bar_->ItemCount() == 0 &&
                                   bookmarks_bar_->HintVisible());
      t.urls = {Fixture("A"), Fixture("B"), Fixture("C"), Fixture("D")};
      add_all({{1, "Bar A", t.urls[0]}, {1, "Bar B", t.urls[1]}, {1, "Bar Folder", ""},
               {-1, "Bar C", t.urls[2]}},
              1);
      return;
    }
    case 1: {
      // The palette lists window commands from the same registry.
      Check("palette-command", CommandRegistry().Find("bookmarksBar.toggle") != nullptr);
      RunCommand("bookmarksBar.toggle");
      next(2, 600);
      return;
    }
    case 2: {
      Check("toggle-on", profile_->prefs().GetBool(bookmarks_bar::kShowBarPref) && BookmarksBarShown());
      Check("items-rendered", labels() == std::vector<std::string>({"Bar A", "Bar B", "Bar Folder"}) &&
                                  !bookmarks_bar_->HintVisible() && !bookmarks_bar_->ChevronVisible(),
            "labels=" + Join(labels()));
      const int h = tab_height();
      Check("tab-area-shrinks", h == t.base_tab_height - bookmarks_bar::kBarHeight,
            "height=" + std::to_string(h) + " base=" + std::to_string(t.base_tab_height));
      const CefRect area = ClientRectPx(tab_area_);
      const CefSize container = tab_container_ ? tab_container_->size() : CefSize();
      Check("tab-container-follows", container.height == area.height && container.width == area.width,
            "container=" + std::to_string(container.width) + "x" + std::to_string(container.height) +
                " area=" + std::to_string(area.width) + "x" + std::to_string(area.height));
      // Hit testing: the strip is still the caption, the bar is client area.
      const CefRect strip = ClientRectPx(title_strip_);
      const CefRect bar = ClientRectPx(bookmarks_bar_->panel());
      const window::FrameHit strip_hit =
          FrameHitTest(CefPoint(strip.x + strip.width / 3, strip.y + strip.height / 2));
      const window::FrameHit item_hit = FrameHitTest(center_px(bookmarks_bar_->ItemBoundsInScreen(0)));
      const window::FrameHit empty_hit =
          FrameHitTest(CefPoint(bar.x + bar.width - 40, bar.y + bar.height / 2));
      Check("hit-test", strip_hit == window::FrameHit::kCaption &&
                            item_hit == window::FrameHit::kClient &&
                            empty_hit == window::FrameHit::kClient,
            "strip=" + std::to_string(static_cast<int>(strip_hit)) +
                " item=" + std::to_string(static_cast<int>(item_hit)) +
                " empty=" + std::to_string(static_cast<int>(empty_hit)));
      Check("bar-below-strip", bar.y == strip.y + strip.height && area.y == bar.y + bar.height,
            "strip.y=" + std::to_string(strip.y) + " bar.y=" + std::to_string(bar.y) +
                " area.y=" + std::to_string(area.y));
      // Plain click: the current tab.
      t.tabs_before = open_tabs();
      t.active_before = active_tab_id_;
      bookmarks_bar_->ClickItemForTest(0, 0);
      next(3, 1500);
      return;
    }
    case 3: {
      Check("click-current-tab", open_tabs() == t.tabs_before && active_tab_id_ == t.active_before &&
                                     active_url() == t.urls[0],
            "url=" + active_url());
      // The sidebar's star (BMK-001) on the bookmarked page: its lazily
      // loaded editor renames the bookmark, which the bar then shows.
      if (ui_browser_) {
        ui_browser_->GetMainFrame()->ExecuteJavaScript(
            "(async()=>{const S=ms=>new Promise(r=>setTimeout(r,ms));const L=m=>console.log('BARTEST star '+m);"
            "for(let i=0;i<50&&!document.querySelector('.bm-star button[aria-pressed=true]');i++)await S(100);"
            "const B=document.querySelector('.bm-star button');"
            "L('button pressed='+B?.getAttribute('aria-pressed')+' disabled='+B?.disabled);B?.click();"
            "for(let i=0;i<50&&!document.querySelector('.bm-star [role=dialog] input');i++)await S(100);"
            "const I=document.querySelector('.bm-star [role=dialog] input');L('editor='+!!I);if(!I)return;"
            "I.value='Bar A edited';I.dispatchEvent(new Event('input',{bubbles:true}));"
            "I.dispatchEvent(new KeyboardEvent('keydown',{key:'Enter',bubbles:true,cancelable:true}));"
            "await S(300);L('editor-after-enter='+!!document.querySelector('.bm-star [role=dialog]'));})();",
            "veyra://ui/", 0);
      }
      next(31, 5000);
      return;
    }
    case 31: {
      Check("star-editor-renames", !labels().empty() && labels().front() == "Bar A edited",
            "labels=" + Join(labels()));
      {
        CefRefPtr<CefDictionaryValue> args = CefDictionaryValue::Create();
        args->SetString("url", t.urls[0]);
        RunFeatureCommand("bookmarks.lookup", args, [](bool ok, const std::string& reply) {
          LOG(WARNING) << "BARTEST lookup-after-star " << ok << " " << reply.substr(0, 300);
        });
      }
      // The star's favorites list (BMK-007), opened by a right click: the bar's
      // favorites under their caption, search, the favorites bar switch, Esc
      // clears the search, then closes.
      if (ui_browser_) {
        ui_browser_->GetMainFrame()->ExecuteJavaScript(
            "(async()=>{const S=ms=>new Promise(r=>setTimeout(r,ms));const D=document.documentElement.dataset;"
            "const Q=s=>[...document.querySelectorAll('.bm-star '+s)].map(e=>e.textContent.trim());"
            "const K=(t,k)=>t.dispatchEvent(new KeyboardEvent('keydown',{key:k,bubbles:true,cancelable:true}));"
            "try{document.querySelector('.bm-star button').dispatchEvent(new MouseEvent('contextmenu',"
            "{bubbles:true,cancelable:true,button:2}));"
            "for(let i=0;i<50&&!document.querySelector('.bm-star .row');i++)await S(100);"
            "const caps=Q('.caption'),names=Q('.row .name');"
            "const sw=document.querySelector('.bm-star .switch');"
            "const q=document.querySelector('.bm-star input[type=search]');const focused=document.activeElement===q;"
            "q.value='edited';q.dispatchEvent(new Event('input',{bubbles:true}));await S(800);"
            "const found=Q('.row .name');K(q,'Escape');await S(300);const cleared=q.value==='';"
            "K(q,'Escape');await S(300);const closed=!document.querySelector('.bm-star [aria-label=Favorites]');"
            "const ok=caps[0]==='Favorites bar'&&names.join('|').startsWith('Bar A edited|Bar B|Bar Folder')&&"
            "sw&&sw.checked&&focused&&found.join('|')==='Bar A edited'&&cleared&&closed;"
            "D.favtest=ok?'ok':'bad:'+[caps,names,!!sw&&sw.checked,focused,found,cleared,closed].join(' / ');"
            "}catch(e){D.favtest='bad:'+e}})();",
            "veyra://ui/", 0);
      }
      next(32, 4000);
      return;
    }
    case 32: {
      if (ui_browser_) ui_browser_->GetMainFrame()->GetSource(new FavoritesListVisitor());
      // Ctrl+click: a background tab.
      bookmarks_bar_->ClickItemForTest(1, kMod);
      next(4, 800);
      return;
    }
    case 4: {
      Check("ctrl-click-background-tab", open_tabs() == t.tabs_before + 1 && active_tab_id_ == t.active_before,
            "tabs=" + std::to_string(open_tabs()));
      // Middle click through the window procedure (synthetic, this window only).
      if (frame_) {
        frame_->ClientMouseUpForTest(center_px(bookmarks_bar_->ItemBoundsInScreen(1)), 1);
      } else {
        OnClientMouseUp(1, center_px(bookmarks_bar_->ItemBoundsInScreen(1)));
      }
      next(5, 800);
      return;
    }
    case 5: {
      Check("middle-click-background-tab",
            open_tabs() == t.tabs_before + 2 && active_tab_id_ == t.active_before,
            "tabs=" + std::to_string(open_tabs()));
      CefRefPtr<CefMenuModel> menu = bookmarks_bar_->MenuForTest(2, /*context=*/false);
      Check("folder-menu", MenuLabels(menu) == std::vector<std::string>({"Bar C"}),
            "labels=" + Join(MenuLabels(menu)));
      if (menu && menu->GetCount() == 1) bookmarks_bar_->ExecuteForTest(menu->GetCommandIdAt(0), 0);
      next(6, 1500);
      return;
    }
    case 6: {
      Check("folder-item-opens", active_url() == t.urls[2], "url=" + active_url());
      CefRefPtr<CefMenuModel> menu = bookmarks_bar_->MenuForTest(0, /*context=*/true);
      const std::vector<std::string> want = {"Open in new tab", "Open in new window",
                                             "Open in private window", "-", "Edit...", "Delete"};
      Check("context-menu", MenuLabels(menu) == want, "labels=" + Join(MenuLabels(menu)));
      // Outside the items a right click goes on to Chromium as before (on an
      // item it opens this menu; not shown here: it would wait for the user).
      Check("right-click-elsewhere-passes", !OnClientMouseUp(2, CefPoint(5, 5)));
      if (menu && menu->GetCount() == want.size()) {
        bookmarks_bar_->ExecuteForTest(menu->GetCommandIdAt(want.size() - 1), 0);  // Delete
      }
      next(7, 1200);
      return;
    }
    case 7: {
      Check("delete-removes", labels() == std::vector<std::string>({"Bar B", "Bar Folder"}),
            "labels=" + Join(labels()));
      std::vector<Add> adds;
      for (int i = 0; i < 25; ++i) adds.push_back({1, "Overflow item " + std::to_string(i + 1), t.urls[3]});
      add_all(adds, 8);
      return;
    }
    case 8: {
      const size_t visible = labels().size();
      const size_t total = bookmarks_bar_->ItemCount();
      const std::vector<std::string> rest = MenuLabels(bookmarks_bar_->MenuForTest(total, false));
      Check("overflow-chevron", total == 27 && bookmarks_bar_->ChevronVisible() && visible < total &&
                                    visible > 0 && rest.size() == total - visible &&
                                    rest.back() == "Overflow item 25",
            "visible=" + std::to_string(visible) + " total=" + std::to_string(total) +
                " menu=" + std::to_string(rest.size()));
      // Ctrl+Shift+B through the shortcut path.
      HandleShortcut(KeyDown('B', kMod | EVENTFLAG_SHIFT_DOWN), /*pre=*/true, nullptr);
      next(9, 600);
      return;
    }
    case 9: {
      Check("shortcut-hides", !BookmarksBarShown() &&
                                  !profile_->prefs().GetBool(bookmarks_bar::kShowBarPref) &&
                                  tab_height() == t.base_tab_height,
            "height=" + std::to_string(tab_height()));
      RunCommand("bookmarksBar.toggle");
      // Without a folder, a new bookmark goes to the bar while it is shown.
      CefRefPtr<CefDictionaryValue> args = AddArgs(0, "Bar D", t.urls[3] + "?d");
      RunFeatureCommand("bookmarks.add", args, [](bool, const std::string&) {});
      next(10, 1200);
      return;
    }
    case 10: {
      Check("default-folder-is-bar", BookmarksBarShown() && bookmarks_bar_->ItemCount() == 28,
            "items=" + std::to_string(bookmarks_bar_->ItemCount()));
      finish();
      return;
    }
  }
}

}  // namespace veyra
