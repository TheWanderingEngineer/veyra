// --veyra-palette-test: end-to-end check of the command registry, keyboard
// routing, the command palette and tab search (a VeyraWindow member, kept
// out of veyra_window.cc). Also --veyra-open-palette for screenshots.
//
// Covers: ARC-006, KEY-001, KEY-003, KEY-004, TAB-009, WIN-005, SEC-006
//
// From the first window: check that the window and feature commands have no
// shortcut conflicts on Windows and macOS; drive shortcuts through the same
// path as real key events (Ctrl+T, Ctrl+1/9, Ctrl+Tab, F11/Esc, Ctrl+Shift+E);
// open a second window with two tabs; open the palette with Ctrl+Shift+P,
// type "new tab" into the page and press Enter (through the page's own
// keyboard handling and the bridge): a tab opens in the first window and
// becomes the most recent command; open tab search with Ctrl+Shift+A, type
// the second window's background tab title, press Enter: that tab becomes
// active; finally check that a tab cannot load veyra://palette/.
// "PALETTETEST RESULT PASS|FAIL" in the debug log; exit code 0 only on pass.

#include <string>
#include <vector>

#include "app/core/palette_window.h"
#include "app/core/profile_hub.h"
#include "app/core/veyra_app.h"
#include "app/core/veyra_window.h"
#include "app/services/commands/recent_commands.h"
#include "app/services/prefs/prefs.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_command_line.h"
#include "include/wrapper/cef_closure_task.h"

namespace veyra {
namespace {

constexpr char kBetaTitle[] = "PaletteBeta";
constexpr char kGammaTitle[] = "PaletteGamma";
// Distinctive titles: tab search must find the background tab of the
// second window by its title alone.
constexpr char kBetaUrl[] = "data:text/html,<title>PaletteBeta</title><h1>Beta</h1>";
constexpr char kGammaUrl[] = "data:text/html,<title>PaletteGamma</title><h1>Gamma</h1>";

struct PaletteTestState {
  bool ok = true;
  int polls = 0;
  size_t tabs_before = 0;
  // A key sent to a tab right after its load can be dropped (before the
  // first paint): the tab zoom check resends one that never came back.
  int key_attempts = 0;
  int waits = 0;  // 100 ms polls for a page-first key to come back.
};

PaletteTestState& PaletteTest() {
  static PaletteTestState state;
  return state;
}

void Check(const char* what, bool ok, const std::string& detail = {}) {
  LOG(WARNING) << "PALETTETEST " << what << (ok ? " PASS" : " FAIL")
               << (detail.empty() ? "" : " ") << detail;
  if (!ok) PaletteTest().ok = false;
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

// Types |text| into the palette's field and presses Enter after the
// results settled; the page logs what it shows first.
std::string TypeAndEnterJs(const std::string& text) {
  return "(async () => {"
         "  const input = document.getElementById('palette-input');"
         "  if (!input) { console.log('VEYRA_PALETTE_TEST no-input'); return; }"
         // Informational: did the palette get the keyboard focus on its own
         // (Windows may refuse it to a background process)?
         "  console.log('VEYRA_PALETTE_TEST focus window=' + document.hasFocus() +"
         "    ' field=' + (document.activeElement === input));"
         "  input.focus();"
         "  input.value = " + std::string("'") + text + "';"
         "  input.dispatchEvent(new Event('input', {bubbles: true}));"
         "  await new Promise(r => setTimeout(r, 600));"
         "  const rows = document.querySelectorAll('[role=option]');"
         "  const first = rows[0];"
         "  console.log('VEYRA_PALETTE_TEST rows=' + rows.length + ' first=' +"
         "    (first ? first.dataset.key : '') + ' selected=' +"
         "    (document.querySelector('[role=option][aria-selected=true]')?.dataset.key ?? ''));"
         "  input.dispatchEvent(new KeyboardEvent('keydown', {key: 'Enter', bubbles: true,"
         "    cancelable: true}));"
         "})();";
}

std::string Field(const std::string& output, const std::string& name) {
  const size_t at = output.find(name + "=");
  if (at == std::string::npos) return {};
  const size_t start = at + name.size() + 1;
  const size_t end = output.find_first_of(" \n", start);
  return output.substr(start, end == std::string::npos ? std::string::npos : end - start);
}

}  // namespace

void VeyraWindow::RunPaletteTestStep(int step) {
  if (!window_ || closing_) return;
  PaletteTestState& t = PaletteTest();
  auto next = [this](int s, int delay_ms) {
    CefPostDelayedTask(TID_UI,
                       base::BindOnce(&VeyraWindow::RunPaletteTestStep,
                                      CefRefPtr<VeyraWindow>(this), s),
                       delay_ms);
  };
  auto open_tabs = [this]() {
    size_t n = 0;
    for (const auto& tab : tabs_) n += tab->closing ? 0 : 1;
    return n;
  };
  auto find_tab = [this](const std::string& title, TabInfo* out) {
    for (const TabInfo& info : profile_->host().AllTabs()) {
      if (info.title == title) {
        if (out) *out = info;
        return true;
      }
    }
    return false;
  };
  auto press = [this](int key, uint32_t mods) {
    return HandleShortcut(KeyDown(key, mods), /*pre=*/true, nullptr);
  };

  switch (step) {
    case 0: {  // Registry checks and shortcut routing in this window.
      PaletteWindow::SetKeepOpenOnBlurForTests(true);
      const commands::Registry& registry = CommandRegistry();
      std::string conflicts;
      for (const commands::Conflict& c : registry.conflicts()) {
        conflicts += c.first + "/" + c.second + " ";
      }
      Check("no-conflicts-this-platform",
            registry.conflicts().empty() && registry.bad_shortcuts().empty(), conflicts);
      // The same specs on the other platform (macOS bindings are compiled in
      // but not built here).
      commands::Registry mac(commands::Platform::kMac);
      commands::Registry win(commands::Platform::kWindows);
      for (const commands::Command& c : registry.commands()) {
        mac.Add(c.spec, c.owner);
        win.Add(c.spec, c.owner);
      }
      conflicts.clear();
      for (const commands::Conflict& c : mac.conflicts()) conflicts += c.first + "/" + c.second + " ";
      for (const std::string& b : mac.bad_shortcuts()) conflicts += b + " ";
      Check("no-conflicts-mac", mac.conflicts().empty() && mac.bad_shortcuts().empty(), conflicts);
      Check("no-conflicts-win", win.conflicts().empty() && win.bad_shortcuts().empty());
      // KEY-001 table: every action Veyra has is registered.
      std::string missing;
      for (const char* id :
           {"tab.new", "window.new", "window.newPrivate", "tab.close", "window.close",
            "session.reopenClosed", "tab.next", "tab.previous", "tab.select1", "tab.select8",
            "tab.selectLast", "location.focus", "palette.open", "tab.search", "page.find",
            "page.reload", "page.hardReload", "nav.back", "nav.forward", "bookmarks.add",
            "bookmarks.manager", "history.open", "downloads.open", "page.zoomIn",
            "page.zoomOut", "page.zoomReset", "window.fullscreen", "devtools.toggle",
            "settings.open", "page.print", "sidebar.toggle", "settings.themeDark",
            "settings.finishGlossy", "settings.finishMatte"}) {
        if (!registry.Find(id)) missing += std::string(id) + " ";
      }
      Check("default-table-registered", missing.empty(), missing);
      const std::string ctrl_shift_a = registry.ShortcutText(*registry.Find("tab.search"));
      Check("tab-search-hint", ctrl_shift_a == (commands::CurrentPlatform() ==
                                                        commands::Platform::kMac
                                                    ? "⇧⌘A"
                                                    : "Ctrl+Shift+A"),
            ctrl_shift_a);

      // Ctrl+T through the key path.
      t.tabs_before = open_tabs();
      Check("ctrl-t-consumed", press('T', kMod));
      Check("ctrl-t-new-tab", open_tabs() == t.tabs_before + 1);
      // Ctrl+1 / Ctrl+9 / Ctrl+Tab.
      press('1', kMod);
      std::vector<int> ids;
      for (const auto& tab : tabs_) {
        if (!tab->closing) ids.push_back(tab->id);
      }
      Check("ctrl-1-first-tab", !ids.empty() && active_tab_id_ == ids.front());
      press('9', kMod);
      Check("ctrl-9-last-tab", !ids.empty() && active_tab_id_ == ids.back());
      press(commands::vk::kTab, EVENTFLAG_CONTROL_DOWN);
      Check("ctrl-tab-wraps", !ids.empty() && active_tab_id_ == ids.front());
      // A Ctrl+Alt (AltGr) combination is never a shortcut.
      Check("altgr-not-consumed",
            !press('T', EVENTFLAG_CONTROL_DOWN | EVENTFLAG_ALT_DOWN));
      // Page-first keys wait for the page: not consumed before it.
      bool shortcut = false;
      const bool consumed = HandleShortcut(KeyDown('F', kMod), true, &shortcut);
      Check("ctrl-f-page-first", !consumed && shortcut);
      // Sidebar toggle (Ctrl+Shift+E).
      press('E', kMod | EVENTFLAG_SHIFT_DOWN);
      const bool hidden = ui_view_ && !ui_view_->IsVisible();
      press('E', kMod | EVENTFLAG_SHIFT_DOWN);
      Check("sidebar-toggle", hidden && ui_view_ && ui_view_->IsVisible());
      // The second window for tab search.
      VeyraWindow::Create({kBetaUrl, kGammaUrl}, 0, false, profile_->id());
      next(1, 2500);
      return;
    }
    case 1: {  // Full screen (WIN-005): F11 hides the sidebar, Esc leaves.
      press(commands::vk::kF1 + 10, 0);
      const bool in = fullscreen_ && window_->IsFullscreen() && ui_view_ && !ui_view_->IsVisible();
      // Esc is page-first: OnKeyEvent gets it when the page did not use it.
      bool shortcut = false;
      HandleShortcut(KeyDown(commands::vk::kEscape, 0), true, &shortcut);
      const bool out = HandleShortcut(KeyDown(commands::vk::kEscape, 0), false, nullptr);
      Check("fullscreen-f11-esc",
            in && shortcut && out && !fullscreen_ && ui_view_ && ui_view_->IsVisible(),
            std::string("in=") + (in ? "1" : "0") + " out=" + (out ? "1" : "0"));
      // Esc outside full screen stays the page's.
      Check("esc-not-consumed", !HandleShortcut(KeyDown(commands::vk::kEscape, 0), false, nullptr));
      t.polls = 0;
      next(2, 1500);
      return;
    }
    case 2: {  // Second window ready; open the palette with Ctrl+Shift+P.
      // Its pages load in their own time (slower on a busy machine): wait.
      const bool loaded = find_tab(kBetaTitle, nullptr) && find_tab(kGammaTitle, nullptr);
      if (!loaded && ++t.polls < 60) {
        next(2, 250);
        return;
      }
      std::string titles;
      for (const TabInfo& info : profile_->host().AllTabs()) {
        // The browser id (0: no browser yet) and whether it sleeps tell a tab that never loaded from one
        // that loaded something else.
        titles += " [" + std::to_string(info.window_id) + "] " + info.title + " (browser " +
                  std::to_string(info.browser_id) + (info.sleeping ? ", sleeping)" : ")");
      }
      Check("second-window-tabs", loaded, "polls=" + std::to_string(t.polls) + titles);
      window_->Activate();
      t.tabs_before = open_tabs();
      Check("ctrl-shift-p-consumed", press('P', kMod | EVENTFLAG_SHIFT_DOWN));
      Check("palette-open", PaletteWindow::IsOpen() &&
                                PaletteWindow::OpenerWindowId() == window_id_);
      t.polls = 0;
      next(3, 500);
      return;
    }
    case 3: {  // Wait for the page, then run "New tab" from it.
      if (!PaletteWindow::PageReady()) {
        if (++t.polls > 40) {
          Check("palette-page-ready", false);
          next(9, 0);
        } else {
          next(3, 250);
        }
        return;
      }
      Check("palette-page-ready", true);
      PaletteWindow::TakeTestOutput();
      CefRefPtr<CefBrowser> palette = PaletteWindow::CurrentBrowser();
      palette->GetMainFrame()->ExecuteJavaScript(TypeAndEnterJs("new tab"), "veyra://palette/", 0);
      next(4, 2000);
      return;
    }
    case 4: {
      const std::string out = PaletteWindow::TakeTestOutput();
      Check("palette-shows-new-tab-first", Field(out, "first") == "cmd:tab.new", out);
      Check("palette-closed-after-run", !PaletteWindow::IsOpen());
      Check("palette-command-ran", open_tabs() == t.tabs_before + 1,
            std::to_string(open_tabs()) + " tabs, before " + std::to_string(t.tabs_before));
      const commands::RecentCommands recent = commands::RecentCommands::Parse(
          profile_->prefs().GetString(commands::kRecentCommandsPref));
      Check("recent-command-recorded",
            !recent.ids().empty() && recent.ids().front() == "tab.new",
            recent.Serialize());
      // TAB-009: Ctrl+Shift+A opens the palette in tab search mode.
      Check("ctrl-shift-a-consumed", press('A', kMod | EVENTFLAG_SHIFT_DOWN));
      Check("tab-search-open", PaletteWindow::IsOpen());
      t.polls = 0;
      next(5, 500);
      return;
    }
    case 5: {
      if (!PaletteWindow::PageReady()) {
        if (++t.polls > 40) {
          Check("tab-search-ready", false);
          next(9, 0);
        } else {
          next(5, 250);
        }
        return;
      }
      PaletteWindow::TakeTestOutput();
      TabInfo gamma;
      find_tab(kGammaTitle, &gamma);
      Check("gamma-in-background", !gamma.active && gamma.window_id != window_id_);
      palette_test_tab_id_ = gamma.tab_id;
      // Tab search mode starts with "@"; typing keeps the prefix.
      PaletteWindow::CurrentBrowser()->GetMainFrame()->ExecuteJavaScript(
          TypeAndEnterJs("@palettegamma"), "veyra://palette/", 0);
      next(6, 2000);
      return;
    }
    case 6: {
      const std::string out = PaletteWindow::TakeTestOutput();
      Check("tab-search-finds-other-window",
            Field(out, "first") == "tab:" + std::to_string(palette_test_tab_id_), out);
      TabInfo gamma;
      Check("tab-search-activated",
            find_tab(kGammaTitle, &gamma) && gamma.active && gamma.tab_id == palette_test_tab_id_);
      Check("tab-search-closed", !PaletteWindow::IsOpen());
      // SEC-006: a tab cannot show the palette page (even a Veyra-initiated
      // load), so its bridge host never exists outside the overlay.
      if (Tab* tab = ActiveTab(); tab && tab->browser) {
        tab->browser->GetMainFrame()->LoadURL("veyra://palette/");
      }
      next(7, 2000);
      return;
    }
    case 7: {
      Tab* tab = ActiveTab();
      const std::string url =
          tab && tab->browser ? tab->browser->GetMainFrame()->GetURL().ToString() : "";
      Check("palette-blocked-in-tab", url.rfind("veyra://palette", 0) != 0, url);
      // Close the second window.
      TabInfo beta;
      if (find_tab(kBetaTitle, &beta)) {
        if (VeyraWindow* w = FromId(beta.window_id); w && w->window_) w->window_->Close();
      }
      if (tab && tab->browser) {
        tab->browser->GetMainFrame()->LoadURL("data:text/html,<title>Keys</title><p>keys");
      }
      t.waits = 0;
      next(8, 1000);
      return;
    }
    case 8: {  // A page-first shortcut through the real event path of a tab.
      Tab* tab = ActiveTab();
      if (!tab || !tab->browser) {
        Check("page-first-zoom-in-tab", false, "no tab");
        next(9, 0);
        return;
      }
      if ((tab->loading || tab->url.rfind("data:", 0) != 0) && ++t.waits < 20) {
        next(8, 250);  // Wait for the page (keys sent while loading may be lost).
        return;
      }
      CefRefPtr<CefBrowserHost> host = tab->browser->GetHost();
      host->SetFocus(true);
      if (t.key_attempts == 0) t.polls = page_first_runs_;
      CefKeyEvent down = KeyDown(commands::vk::kOemPlus, kMod);
      host->SendKeyEvent(down);
      CefKeyEvent up = down;
      up.type = KEYEVENT_KEYUP;
      host->SendKeyEvent(up);
      t.waits = 0;
      next(10, 100);
      return;
    }
    // Page-first keys come back to OnKeyEvent only after the renderer let them
    // through, and only while the window counts as visible: Chromium hides the
    // pages of a covered window (native occlusion) and then drops unhandled
    // keys (RenderWidgetHostImpl::OnKeyboardEventAck). That was the flake: a
    // test window under another window. The runners pass
    // --disable-backgrounding-occluded-windows; here each key gets time to
    // come back (no fixed sleep), and only a key that never came back is sent
    // again (one sent right after a load can be dropped before the first
    // paint), so a late key and its resend are never both counted.
    case 10: {
      if (page_first_runs_ == t.polls && ++t.waits < 20) {
        next(10, 100);
        return;
      }
      Tab* tab = ActiveTab();
      const double zoom = tab && tab->browser ? tab->browser->GetHost()->GetZoomLevel() : 0.0;
      if (page_first_runs_ == t.polls && zoom <= 0.0 && ++t.key_attempts < 4) {
        LOG(WARNING) << "PALETTETEST page-first-zoom-in-tab resend " << t.key_attempts;
        next(8, 0);
        return;
      }
      // The page did not handle Ctrl+= so OnKeyEvent zoomed.
      Check("page-first-zoom-in-tab", zoom > 0.0 && page_first_runs_ > t.polls,
            "zoom=" + std::to_string(zoom) + " via_on_key_event=" +
                std::to_string(page_first_runs_ - t.polls) + " sends=" +
                std::to_string(t.key_attempts + 1));
      t.key_attempts = 0;
      ZoomActiveTab(0);
      // The same key with the sidebar focused zooms the active tab: sent once,
      // so exactly one page-first run.
      t.polls = page_first_runs_;
      t.waits = 0;
      if (ui_browser_) {
        ui_browser_->GetHost()->SetFocus(true);
        ui_browser_->GetHost()->SendKeyEvent(KeyDown(commands::vk::kOemPlus, kMod));
      }
      next(11, 100);
      return;
    }
    case 11: {
      if (page_first_runs_ == t.polls && ++t.waits < 100) {
        next(11, 100);
        return;
      }
      Tab* tab = ActiveTab();
      const double zoom = tab && tab->browser ? tab->browser->GetHost()->GetZoomLevel() : 0.0;
      Check("page-first-zoom-from-sidebar", zoom > 0.0 && page_first_runs_ == t.polls + 1,
            "zoom=" + std::to_string(zoom) + " runs=" + std::to_string(page_first_runs_ - t.polls) +
                " after_ms=" + std::to_string(t.waits * 100));
      ZoomActiveTab(0);
      next(9, 500);
      return;
    }
    case 9:
    default:
      LOG(WARNING) << "PALETTETEST RESULT " << (t.ok ? "PASS" : "FAIL");
      SetBrowserExitCode(t.ok ? 0 : 1);
      PaletteWindow::CloseCurrent();
      window_->Close();
      return;

    // --veyra-open-palette=<all|tabs|keys>[,dark|light][,private]:
    // opens the palette and keeps it open (screenshots, manual checks).
    case 100: {
      const std::string value =
          CefCommandLine::GetGlobalCommandLine()->GetSwitchValue("veyra-open-palette").ToString();
      if (value.find("dark") != std::string::npos) {
        profile_->prefs().Set("appearance.theme", std::string("dark"));
      } else if (value.find("light") != std::string::npos) {
        profile_->prefs().Set("appearance.theme", std::string("light"));
      }
      PaletteWindow::SetKeepOpenOnBlurForTests(true);
      if (value.find("private") != std::string::npos && !is_private_) {
        VeyraWindow::Create({kBetaUrl}, 0, /*is_private=*/true, profile_->id());
        return;  // The private window runs step 101 itself.
      }
      next(101, 0);
      return;
    }
    case 101: {
      const std::string value =
          CefCommandLine::GetGlobalCommandLine()->GetSwitchValue("veyra-open-palette").ToString();
      const PaletteWindow::Mode mode = value.rfind("tabs", 0) == 0   ? PaletteWindow::Mode::kTabs
                                       : value.rfind("keys", 0) == 0 ? PaletteWindow::Mode::kShortcuts
                                                                     : PaletteWindow::Mode::kAll;
      OpenPalette(static_cast<int>(mode));
      return;
    }
  }
}

}  // namespace veyra
