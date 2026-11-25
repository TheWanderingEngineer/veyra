// --veyra-memory-test=<base url>: end-to-end check of sleeping tabs (a
// VeyraWindow member, kept out of veyra_window.cc). tests/memory/
// memory_e2e.ps1 serves the test pages on 127.0.0.1 (and localhost, the
// "never sleep" site) and passes their base URL.
//
// Covers: MEM-001, MEM-002, MEM-003, MEM-004, MEM-006, INC-001, TAB-005
//
// With the memory feature in test mode (4 s timeout): background tabs sleep
// after the timeout (plain page, a scrolled tall page, an internal page);
// the active tab, a pinned tab, a never-sleep site, a page playing audible
// media, a page with an edited form field, a page with a beforeunload
// listener the user typed into (a second one without typing sleeps)
// handler and (if the fake camera works) a page using the camera stay
// awake; the tall page wakes up on activation with its title, favicon and
// scroll position; simulated memory pressure puts the least recently used
// eligible tabs to sleep; "Sleep tab" (also on a tab playing media, and on
// the active tab via the tab.sleep command) and "Sleep other tabs" work; a
// private window's tabs sleep and wake the same way (memory_e2e.ps1 checks
// that its page token never reaches the disk). TAB-005: the tab speaker
// shows for audio in a cross-site frame (another renderer process) and in a
// private window, and goes when the tab is put to sleep. Last, a tab woken
// after a page check still gets the hung-page notice (SES-006: no DevTools
// client is left on it).
// "MEMTEST <check> PASS|FAIL|SKIP" lines and "MEMTEST RESULT PASS|FAIL" in
// the debug log; exit code 0 only on pass.
//
// --veyra-memory-test=<base url> --veyra-memory-measure=<n>: opens n heavy
// pages and logs "MEMTEST MEASURE loaded|frozen|slept" markers, holding
// each state ~15 s so tests/memory/measure_sleep.ps1 can sample the
// renderer processes (docs/PERF_REFERENCE.md).

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <string>
#include <vector>

#include "app/core/profile_hub.h"
#include "app/core/veyra_app.h"
#include "app/core/veyra_window.h"
#include "app/platform/memory_pressure.h"
#include "app/platform/tab_host.h"
#include "app/services/prefs/prefs.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_command_line.h"
#include "include/wrapper/cef_closure_task.h"

namespace veyra {
namespace {

constexpr char kMemoryTestSwitch[] = "veyra-memory-test";
constexpr char kMeasureSwitch[] = "veyra-memory-measure";
// The feature's test timeout is 4 s (memory_feature.cc); page checks take
// well under a second locally.
constexpr int kSleepWaitMs = 9000;

struct MemoryTestState {
  bool ok = true;
  std::string base;       // http://127.0.0.1:<port>/
  std::string keep_base;  // http://localhost:<port>/
  std::string token;      // Private window page token.
  int ntp = 0, plain = 0, tall = 0, audio = 0, form = 0, unload = 0, unload_idle = 0, keep = 0,
      camera = 0, pinned = 0, internal = 0;
  int a = 0, b = 0, c = 0;
  int tall_loads = 0;
  int polls = 0;
  VeyraWindow* priv = nullptr;
  int priv_bg = 0;
  int frame_audio = 0, priv_audio = 0;  // TAB-005 speaker checks.
  std::vector<int> heavy;
};

MemoryTestState& MemoryTest() {
  static MemoryTestState state;
  return state;
}

void Check(const char* what, bool ok, const std::string& detail = {}) {
  LOG(WARNING) << "MEMTEST " << what << (ok ? " PASS" : " FAIL")
               << (detail.empty() ? "" : " ") << detail;
  if (!ok) MemoryTest().ok = false;
}

void Skip(const char* what, const std::string& why) {
  LOG(WARNING) << "MEMTEST " << what << " SKIP " << why;
}

}  // namespace

void VeyraWindow::RunMemoryTestStep(int step) {
  if (!window_ || closing_) return;
  MemoryTestState& t = MemoryTest();
  prefs::Prefs& prefs = profile_->prefs();
  auto next = [this](int s, int delay_ms) {
    CefPostDelayedTask(TID_UI,
                       base::BindOnce(&VeyraWindow::RunMemoryTestStep,
                                      CefRefPtr<VeyraWindow>(this), s),
                       delay_ms);
  };
  auto finish = [&t]() {
    LOG(WARNING) << "MEMTEST RESULT " << (t.ok ? "PASS" : "FAIL");
    SetBrowserExitCode(t.ok ? 0 : 1);
    CefPostTask(TID_UI, base::BindOnce(&VeyraWindow::CloseAll));
  };
  auto open = [this](const std::string& url) {
    NewTabOptions options;
    options.activate = false;
    return InsertNewTab(url, options);
  };
  auto asleep = [](VeyraWindow* w, int id) { return w && w->IsTabSleeping(id); };
  auto js = [this](int id, const std::string& code) {
    Tab* tab = FindTabById(id);
    if (tab && tab->browser) tab->browser->GetMainFrame()->ExecuteJavaScript(code, tab->url, 0);
  };
  auto title_of = [this](int id) {
    const Tab* tab = FindTabById(id);
    return tab ? tab->title : std::string("<none>");
  };
  // Sleeping tabs in strip order, for failure details.
  auto describe = [this]() {
    std::string out;
    for (int id : TabIdsInOrder()) {
      const Tab* tab = FindTabById(id);
      if (!out.empty()) out += " | ";
      out += (IsTabSleeping(id) ? "~" : "") + tab->title;
    }
    return out;
  };

  if (step == 0) {
    t.base = CefCommandLine::GetGlobalCommandLine()->GetSwitchValue(kMemoryTestSwitch).ToString();
    if (t.base.empty() || t.base.rfind("http://127.0.0.1:", 0) != 0) {
      Check("base-url", false, "expected --veyra-memory-test=http://127.0.0.1:<port>/");
      return finish();
    }
    if (t.base.back() != '/') t.base += '/';
    t.keep_base = "http://localhost:" + t.base.substr(17);
    const int measure =
        std::atoi(CefCommandLine::GetGlobalCommandLine()->GetSwitchValue(kMeasureSwitch).ToString().c_str());
    // Nothing sleeps while the pages are prepared.
    prefs.Set(tabs::kSleepAfterPref, std::string("off"));
    prefs.Set(tabs::kSleepPinnedPref, false);
    if (measure > 0) {
      // Real pages instead of the generated ones: --veyra-memory-measure-urls=a|b|...
      const std::string urls = CefCommandLine::GetGlobalCommandLine()
                                   ->GetSwitchValue("veyra-memory-measure-urls")
                                   .ToString();
      size_t pos = 0;
      for (int i = 0; i < measure && i < 50; ++i) {
        std::string url = t.base + "heavy/" + std::to_string(i);
        if (pos < urls.size()) {
          const size_t end = std::min(urls.find('|', pos), urls.size());
          url = urls.substr(pos, end - pos);
          pos = end + 1;
        }
        t.heavy.push_back(open(url));
        LOG(WARNING) << "MEMTEST MEASURE tab " << t.heavy.back() << " = page " << i;
      }
      return next(200, 25000);
    }
    prefs.Set(tabs::kNeverSleepSitesPref, std::string("localhost"));
    t.ntp = active_tab_id_;
    t.plain = open(t.base + "page/plain");
    t.tall = open(t.base + "tall");
    t.audio = open(t.base + "audio");
    t.form = open(t.base + "form");
    t.unload = open(t.base + "unload");
    t.unload_idle = open(t.base + "unload");
    t.keep = open(t.keep_base + "page/keep");
    t.camera = open(t.base + "camera");
    t.pinned = open(t.base + "page/pinned");
    t.internal = open("veyra://history/");
    return next(1, 6000);
  }

  switch (step) {
    case 1: {
      PinTab(t.pinned, true);
      js(t.tall, "scrollTo(0, 3000);");
      // The user typed into the field (value differs from the markup).
      js(t.form, "document.querySelector('input').value = 'unsaved draft';");
      // A typed character through the browser's keyboard path (OnPreKeyEvent).
      if (Tab* u = FindTabById(t.unload); u && u->browser) {
        CefKeyEvent key;
        key.type = KEYEVENT_CHAR;
        key.windows_key_code = 'a';
        key.character = key.unmodified_character = 'a';
        u->browser->GetHost()->SendKeyEvent(key);
      }
      const Tab* tall = FindTabById(t.tall);
      Check("pages-loaded", tall && tall->title == "MemTall" && title_of(t.audio) == "MemAudio",
            describe());
      next(2, 1500);
      return;
    }
    case 2: {
      const Tab* u = FindTabById(t.unload);
      Check("typing-detected", u && u->typed);
      // Automatic sleeping on (test mode: 4 s).
      prefs.Set(tabs::kSleepAfterPref, std::string("auto"));
      next(3, kSleepWaitMs);
      return;
    }
    case 3: {
      Check("timeout-plain-page-sleeps", asleep(this, t.plain), describe());
      Check("timeout-scrolled-page-sleeps", asleep(this, t.tall), describe());
      Check("timeout-internal-page-sleeps", asleep(this, t.internal), describe());
      const Tab* tall = FindTabById(t.tall);
      Check("placeholder-keeps-title-and-favicon",
            tall && tall->title == "MemTall" &&
                tall->favicon.rfind("data:image/png;base64,", 0) == 0,
            tall ? tall->title + " favicon=" + std::to_string(tall->favicon.size()) : "");
      Check("active-tab-stays-awake", !asleep(this, t.ntp), describe());
      Check("pinned-tab-stays-awake", !asleep(this, t.pinned), describe());
      Check("never-sleep-site-stays-awake", !asleep(this, t.keep), describe());
      Check("audible-media-stays-awake", !asleep(this, t.audio), describe());
      Check("edited-form-stays-awake", !asleep(this, t.form), describe());
      Check("beforeunload-after-typing-stays-awake", !asleep(this, t.unload), describe());
      Check("beforeunload-without-typing-sleeps", asleep(this, t.unload_idle), describe());
      const Tab* camera = FindTabById(t.camera);
      if (title_of(t.camera) == "MemCameraOn") {
        // Informational: CEF's OnMediaAccessChange (not sent for Chrome-style
        // tabs in CEF 158); the page check's live-stream signal decides.
        LOG(WARNING) << "MEMTEST camera-capture-event INFO reported="
                     << (camera && camera->capturing ? "yes" : "no");
        Check("camera-stays-awake", !asleep(this, t.camera), describe());
      } else {
        Skip("camera-stays-awake", "no fake camera stream (page title " + title_of(t.camera) + ")");
      }
      t.tall_loads = tall ? tall->load_starts : 0;
      // No more timeout sleeps from here (the pressure check needs a known
      // set of eligible tabs).
      prefs.Set(tabs::kSleepAfterPref, std::string("120"));
      ActivateTab(t.tall);  // Wake-up (MEM-001).
      next(4, 5000);
      return;
    }
    case 4: {
      const Tab* tall = FindTabById(t.tall);
      Check("wakes-on-activation", tall && tall->browser && !IsTabSleeping(t.tall) &&
                                       tall->load_starts > t.tall_loads && tall->title == "MemTall",
            describe());
      // The scroll position through the page title (plain JavaScript): no
      // DevTools client on the woken tab (it would stay attached and turn off
      // the hung-page notice, veyra_window_memory.cc).
      js(t.tall, "document.title = 'MemScroll ' + Math.round(scrollY);");
      next(40, 1000);
      return;
    }
    case 40: {
      const std::string title = title_of(t.tall);
      const int y = title.rfind("MemScroll ", 0) == 0 ? std::atoi(title.c_str() + 10) : -1;
      Check("scroll-restored", y >= 2900 && y <= 3100, title);
      js(t.tall, "document.title = 'MemTall';");
      next(5, 500);
      return;
    }
    case 5:
      // Memory pressure (MEM-003): three fresh tabs.
      t.a = open(t.base + "page/a");
      t.b = open(t.base + "page/b");
      t.c = open(t.base + "page/c");
      next(6, 4000);
      return;
    case 6:
      // Eligible now: the new tab page (left at step 3) and a, b, c (newer);
      // refused, pinned, kept and capturing tabs are not. Batch: 2 of 4.
      platform::SimulateMemoryPressure();
      next(7, 3000);
      return;
    case 7: {
      Check("pressure-sleeps-least-recently-used",
            asleep(this, t.ntp) && asleep(this, t.a) && !asleep(this, t.b) && !asleep(this, t.c),
            describe());
      Check("pressure-spares-protected-tabs",
            !asleep(this, t.audio) && !asleep(this, t.form) && !asleep(this, t.keep) &&
                !asleep(this, t.pinned) && !asleep(this, t.tall),
            describe());
      // Manual commands (MEM-004).
      Check("sleep-tab-command", SleepTabCommand(t.b));
      // Explicitly asked: audible media does not keep it awake.
      Check("sleep-tab-command-media", SleepTabCommand(t.audio));
      Check("sleep-other-tabs-command", SleepOtherTabs(t.tall) >= 1);
      next(8, 3000);
      return;
    }
    case 8: {
      Check("manual-sleep-tab", asleep(this, t.b), describe());
      Check("manual-sleep-tab-playing-media", asleep(this, t.audio), describe());
      Check("manual-sleep-others", asleep(this, t.c) && !asleep(this, t.tall), describe());
      Check("manual-sleep-others-keeps-protected",
            !asleep(this, t.form) && !asleep(this, t.unload) && !asleep(this, t.keep) &&
                !asleep(this, t.pinned),
            describe());
      // tab.sleep on the active tab: its neighbour takes over, then it sleeps.
      Check("tab-sleep-command-active", RunCommand("tab.sleep"));
      // --veyra-memory-hold: 25 s for a screenshot of the sleeping tabs.
      if (CefCommandLine::GetGlobalCommandLine()->HasSwitch("veyra-memory-hold")) {
        LOG(WARNING) << "MEMTEST hold";
        next(9, 25000);
        return;
      }
      next(9, 3000);
      return;
    }
    case 9: {
      Check("tab-sleep-command-active-slept",
            asleep(this, t.tall) && active_tab_id_ != t.tall && !asleep(this, active_tab_id_),
            describe());
      // Private window (INC-001): same behaviour, nothing on disk.
      t.token = "memtok" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
      LOG(WARNING) << "MEMTEST private-token " << t.token;
      Create({t.base + "page/private-active", t.base + "private/" + t.token}, 0, true,
             profile_->id());
      next(10, 5000);
      return;
    }
    case 10: {
      for (VeyraWindow* w : LiveWindows()) {
        if (w->is_private_ && w->window_ && !w->closing_) t.priv = w;
      }
      std::vector<int> ids = t.priv ? t.priv->TabIdsInOrder() : std::vector<int>();
      t.priv_bg = ids.size() == 2 ? ids[1] : 0;
      Check("private-window-open", t.priv && t.priv_bg);
      prefs.Set(tabs::kSleepAfterPref, std::string("auto"));
      next(11, kSleepWaitMs);
      return;
    }
    case 11: {
      Check("private-background-tab-sleeps", asleep(t.priv, t.priv_bg));
      if (t.priv) t.priv->ActivateTab(t.priv_bg);
      next(12, 4000);
      return;
    }
    case 12: {
      const Tab* tab = t.priv ? t.priv->FindTabById(t.priv_bg) : nullptr;
      Check("private-tab-wakes", tab && tab->browser && tab->title == "MemPrivate",
            tab ? tab->title : "");
      // TAB-005: the speaker for audio in a cross-site frame (localhost in a
      // 127.0.0.1 page: another renderer process) and in a private window.
      // Shown tabs: Chromium defers media of a page that was never visible.
      prefs.Set(tabs::kSleepAfterPref, std::string("off"));
      NewTab(t.base + "audio-frame", true);
      t.frame_audio = TabIdsInOrder().back();
      if (t.priv) {
        t.priv->NewTab(t.base + "audio", true);
        t.priv_audio = t.priv->TabIdsInOrder().back();
      }
      next(13, 4000);
      return;
    }
    case 13: {
      Check("tab-audio-cross-site-frame", IsTabAudible(t.frame_audio), title_of(t.frame_audio));
      Check("tab-audio-private-window", t.priv && t.priv->IsTabAudible(t.priv_audio));
      // A tab put to sleep plays nothing: the speaker goes at once.
      Check("sleep-tab-command-audible", SleepTabCommand(t.frame_audio));
      next(14, 3000);
      return;
    }
    case 14: {
      Check("tab-audio-off-when-asleep",
            asleep(this, t.frame_audio) && !IsTabAudible(t.frame_audio), describe());
      // MEM-002 / SES-006: the page checks leave no DevTools client behind on
      // a woken tab (its scroll is restored without one), so it still gets
      // the hung-page notice. The tall page slept at step 9 after a check.
      ActivateTab(t.tall);
      next(15, 4000);
      return;
    }
    case 15: {
      const Tab* tall = FindTabById(t.tall);
      Check("woken-again", tall && tall->browser && !IsTabSleeping(t.tall), describe());
      js(t.tall, "setTimeout(() => { for (;;) {} }, 300);");
      t.polls = 0;
      next(16, 1500);
      return;
    }
    case 16: {
      const std::string id = "hung:" + std::to_string(t.tall);
      const bool shown = notice_bar_ && notice_bar_->visible() && notice_bar_->id() == id;
      if (!shown && ++t.polls < 45) {
        // Hidden tabs have no hang monitor: keep it in front; input starts it.
        if (active_tab_id_ != t.tall) ActivateTab(t.tall);
        if (Tab* tab = FindTabById(t.tall); tab && tab->browser) {
          CefRefPtr<CefBrowserHost> host = tab->browser->GetHost();
          host->SetFocus(true);
          platform::PostTestInputToTabWindow(host->GetWindowHandle());
          CefKeyEvent key;
          key.windows_key_code = 'X';
          key.native_key_code = 0x2D;  // Scan code of X.
          key.type = KEYEVENT_RAWKEYDOWN;
          host->SendKeyEvent(key);
          key.type = KEYEVENT_KEYUP;
          host->SendKeyEvent(key);
        }
        next(16, 1000);
        return;
      }
      Check("woken-tab-gets-hung-notice", shown, "polls=" + std::to_string(t.polls));
      if (shown) OnNoticeClicked(id, 1);  // Close page: ends the loop.
      prefs.Set(tabs::kSleepAfterPref, std::string("auto"));
      next(17, 2000);
      return;
    }
    case 17:
      finish();
      return;

    // ------------------------------------------------------- measurements
    case 200:
      LOG(WARNING) << "MEMTEST MEASURE loaded " << t.heavy.size();
      next(201, 15000);
      return;
    case 201:
      for (int id : t.heavy) SetTabFrozenForTest(id, true);
      next(202, 20000);
      return;
    case 202:
      LOG(WARNING) << "MEMTEST MEASURE frozen";
      next(203, 15000);
      return;
    case 203:
      for (int id : t.heavy) SetTabFrozenForTest(id, false);
      next(204, 3000);
      return;
    case 204:
      SleepOtherTabs(active_tab_id_);
      next(205, 10000);
      return;
    case 205: {
      int slept = 0;
      for (int id : t.heavy) slept += IsTabSleeping(id) ? 1 : 0;
      LOG(WARNING) << "MEMTEST MEASURE slept " << slept;
      next(206, 15000);
      return;
    }
    case 206:
      prefs.Set(tabs::kSleepAfterPref, std::string("auto"));
      LOG(WARNING) << "MEMTEST MEASURE done";
      finish();
      return;
    default:
      return;
  }
}

}  // namespace veyra
