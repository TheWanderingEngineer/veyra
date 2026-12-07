// --veyra-tabs-test=<phase>: the end-to-end tab strip check (a VeyraWindow
// member, kept out of veyra_window.cc). tests/tabs/tabs_e2e.ps1 runs the
// phases in order on one user data directory:
//
//   setup    pin two tabs, create a group, reorder, favicon, mute, duplicate
//            + close duplicates, move a tab to a new window (same browser,
//            no reload), close others there (pinned tab stays), collapse
//            the group, startup mode "restore", quit. TAB-014: renamed tabs
//            keep their names through pin/unpin, drags into and out of a
//            group, navigation and the move; the window title shows the
//            active tab's name.
//   restore  the session comes back: pinned tabs, the group (name, color,
//            collapsed), both windows; only each window's active tab has a
//            browser (MEM-006) until another tab is activated; the tab names
//            are back, also after sleeping and waking; a reset name shows
//            the page title again; startup mode "newtab", quit.
//   pinned   startup mode "newtab": the pinned tabs of both windows are back
//            in the first window (PIN-002), before an active new tab page,
//            and nothing else is; a renamed pinned tab keeps its name.
//   ui       (own fresh profile) the sidebar driven by synthetic DOM events:
//            tab menu "Pin", group menu rename + collapse, drag a row, Delete,
//            drag a row into the pinned tiles, "Add to new group" + name, a
//            custom group color from the picker, inline rename (F2), tree keys;
//            TAB-014: F2 on a row edits its name in place (Enter keeps it),
//            the menu's "Reset name", a double-click on the title + Esc
//            cancels, F2 on a pinned tile edits the name in its menu;
//            TAB-005: a page playing silent audio after a click shows the
//            speaker, which mutes and unmutes it (also as a pinned tile)
//            without switching tabs, and goes away 2 s after a pause and
//            when the page is left.
//   bgopen   (own fresh profile, --veyra-test-fixtures) links opened in the
//            background (middle click, Ctrl+click, context menu "Open link
//            in new tab", a synced tab's background open) never show,
//            activate or focus the new tab, not even for a moment (sampled
//            every ~5 ms); the sidebar's active marker stays; target=_blank
//            and Ctrl+Shift+click switch to the new tab (TAB-001). A new tab
//            page opened in the background is not loading 3 s later (no
//            hidden load until it is shown), its row has no spinner and does
//            not look asleep, and it loads once activated (NTP-001).
//   demo[-dark]  a sidebar with pinned tabs and colored groups for
//            screenshots; quits after 25 s.
//
// "TABSTEST <check> PASS|FAIL" lines and "TABSTEST RESULT PASS|FAIL" in the
// debug log; the process exits with 0 only on pass.
//
// Covers: TAB-001, TAB-002, TAB-004, TAB-005, TAB-006, TAB-014, PIN-001,
// PIN-002, GRP-001, GRP-002, GRP-003, MEM-006, NTP-001, TST-001

#include <chrono>
#include <cstdint>
#include <string>

#include "app/core/basics_selftest.h"
#include "app/core/internal_pages.h"
#include "app/core/profile_hub.h"
#include "app/core/test_fixtures.h"
#include "app/core/ui_scheme.h"
#include "app/core/veyra_app.h"
#include "app/core/veyra_window.h"
#include "app/platform/tab_host.h"
#include "app/services/prefs/prefs.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_command_ids.h"
#include "include/cef_command_line.h"
#include "include/cef_string_visitor.h"
#include "include/wrapper/cef_closure_task.h"

namespace veyra {
namespace {

// A 16 px PNG, for a page with a data: favicon (no network needed).
constexpr char kIconPng[] =
    "iVBORw0KGgoAAAANSUhEUgAAABAAAAAQCAYAAAAf8/9hAAAAMElEQVR4nGNgYGBgEI+9858czECJZrghVDeAEKCfAc"
    "SKD2cDBi4WBj4l0t8ASrMzAJIillNtOdpCAAAAAElFTkSuQmCC";

std::string Page(const std::string& title, bool icon = false) {
  std::string html = "data:text/html,<title>" + title + "</title>";
  if (icon) {
    html += "<link rel=icon href='data:image/png;base64," + std::string(kIconPng) + "'>";
  }
  return html + "<h1>" + title + "</h1>";
}

struct TabsTestState {
  std::string phase;
  bool ok = true;
  int a = 0, b = 0, c = 0, d = 0, e = 0, ntp = 0;  // Tab ids (setup).
  int group = 0;
  int e_browser = 0;
  int e_loads = 0;
  int p = 0, q = 0;  // Tabs in the second window.
  int clicks = 0;    // Clicks into the audio page (ui).
  // bgopen: the opener tab, what it looked like before an open, the samples.
  int tries = 0;
  int opener = 0;
  std::string opener_title;
  size_t tabs_before = 0;
  int64_t sample_until_ms = 0;
  int after_sampling = 0;
  int samples = 0;
  int violations = 0;
  std::string first_violation;
};

int64_t SteadyMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

TabsTestState& TabsTest() {
  static TabsTestState state;
  return state;
}

void Check(const char* what, bool ok, const std::string& detail = {}) {
  LOG(WARNING) << "TABSTEST " << what << (ok ? " PASS" : " FAIL")
               << (detail.empty() ? "" : " ") << detail;
  if (!ok) TabsTest().ok = false;
}

std::string Join(const std::vector<int>& ids) {
  std::string out;
  for (int id : ids) out += (out.empty() ? "" : ",") + std::to_string(id);
  return out;
}

// Captures a feature's bridge reply.
class TabsTestCallback : public CefMessageRouterBrowserSide::Callback {
 public:
  void Success(const CefString& response) override {
    LOG(WARNING) << "TABSTEST reply " << response.ToString();
  }
  void Success(const void*, size_t) override {}
  void Failure(int error_code, const CefString& error_message) override {
    Check("feature-command", false,
          std::to_string(error_code) + " " + error_message.ToString());
  }

 private:
  IMPLEMENT_REFCOUNTING(TabsTestCallback);
};

// Logs a script error the ui phase left on the sidebar's <html data-test-err>.
class TabsTestErrorVisitor : public CefStringVisitor {
 public:
  void Visit(const CefString& source) override {
    const std::string html = source.ToString();
    const size_t at = html.find("data-test-err=");
    Check("ui-script-errors", at == std::string::npos,
          at == std::string::npos ? "" : html.substr(at, 200));
  }

 private:
  IMPLEMENT_REFCOUNTING(TabsTestErrorVisitor);
};

// Checks the audio button label a ui-phase script left on the sidebar's
// <html data-test-audio> (TAB-005).
class TabsTestAudioVisitor : public CefStringVisitor {
 public:
  explicit TabsTestAudioVisitor(std::string expected) : expected_(std::move(expected)) {}
  void Visit(const CefString& source) override {
    const std::string html = source.ToString();
    const size_t at = html.find("data-test-audio=");
    const std::string found = at == std::string::npos ? "<unset>" : html.substr(at + 17, 8);
    Check(("ui-audio-button-" + expected_).c_str(),
          html.find("data-test-audio=\"" + expected_ + "\"") != std::string::npos, found);
  }

 private:
  const std::string expected_;
  IMPLEMENT_REFCOUNTING(TabsTestAudioVisitor);
};

// Checks where the "New tab" row was after scrolling a long tab list to its
// end, as a ui-phase script left it on <html data-test-sticky> ("in" view /
// "out" of view, then details; VT-001, appearance.stickyNewTab).
class TabsTestStickyVisitor : public CefStringVisitor {
 public:
  TabsTestStickyVisitor(std::string name, std::string expected)
      : name_(std::move(name)), expected_(std::move(expected)) {}
  void Visit(const CefString& source) override {
    const std::string html = source.ToString();
    const size_t at = html.find("data-test-sticky=");
    Check(name_.c_str(), html.find("data-test-sticky=\"" + expected_ + " ") != std::string::npos,
          at == std::string::npos ? "<unset>" : html.substr(at + 18, 40));
  }

 private:
  const std::string name_;
  const std::string expected_;
  IMPLEMENT_REFCOUNTING(TabsTestStickyVisitor);
};

// Checks an attribute a script left on the sidebar's <html data-test-<attr>>
// against |expected| (bgopen: the history of the active row marker).
class TabsTestAttrVisitor : public CefStringVisitor {
 public:
  TabsTestAttrVisitor(std::string name, std::string attr, std::string expected)
      : name_(std::move(name)), attr_(std::move(attr)), expected_(std::move(expected)) {}
  void Visit(const CefString& source) override {
    const std::string html = source.ToString();
    const std::string key = "data-test-" + attr_ + "=\"";
    const size_t at = html.find(key);
    const size_t end = at == std::string::npos ? at : html.find('"', at + key.size());
    const std::string found = end == std::string::npos ? "<unset>"
                                                       : html.substr(at + key.size(), end - at - key.size());
    Check(name_.c_str(), found == expected_, found + " (want " + expected_ + ")");
  }

 private:
  const std::string name_;
  const std::string attr_;
  const std::string expected_;
  IMPLEMENT_REFCOUNTING(TabsTestAttrVisitor);
};

// A page with silent audio (a generated 1 s WAV, looped: "audible" by the
// browser's definition without making a sound) that plays when clicked.
// No '#' or '%' (data: URL).
constexpr char kAudioPage[] =
    "data:text/html,<title>Audio</title><body style='height:100vh;margin:0'><h1>Audio</h1><script>"
    "const n=8000,b=new Uint8Array(44+n),v=new DataView(b.buffer);"
    "const s=(o,t)=>[...t].forEach((c,i)=>b[o+i]=c.charCodeAt(0));"
    "s(0,'RIFF');v.setUint32(4,36+n,true);s(8,'WAVEfmt ');v.setUint32(16,16,true);"
    "v.setUint16(20,1,true);v.setUint16(22,1,true);v.setUint32(24,8000,true);"
    "v.setUint32(28,8000,true);v.setUint16(32,1,true);"
    "v.setUint16(34,8,true);s(36,'data');v.setUint32(40,n,true);b.fill(128,44);"
    "let x='';for(const c of b)x+=String.fromCharCode(c);"
    "const a=document.createElement('audio');a.src='data:audio/wav;base64,'+btoa(x);a.loop=true;"
    "document.body.append(a);"
    "document.onclick=()=>a.play().then(()=>document.title='Audio playing',"
    "e=>document.title='Audio blocked '+e.name);</script>";

void SetStartupMode(FeatureRegistry& features, const std::string& mode) {
  Feature* session = features.FindForCommand("session.setStartup");
  if (!session) {
    Check("session-feature", false);
    return;
  }
  BridgeRequest req;
  req.cmd = "session.setStartup";
  req.args = CefDictionaryValue::Create();
  req.args->SetString("mode", mode);
  req.page_host = kUiHost;
  session->HandleCommand(req, new TabsTestCallback());
}

}  // namespace

void VeyraWindow::RunTabsTestStep(int step) {
  if (!window_ || closing_) return;
  TabsTestState& t = TabsTest();
  auto next = [this](int s, int delay_ms) {
    CefPostDelayedTask(TID_UI,
                       base::BindOnce(&VeyraWindow::RunTabsTestStep,
                                      CefRefPtr<VeyraWindow>(this), s),
                       delay_ms);
  };
  auto finish = [&t]() {
    LOG(WARNING) << "TABSTEST RESULT " << (t.ok ? "PASS" : "FAIL");
    SetBrowserExitCode(t.ok ? 0 : 1);
    CefPostTask(TID_UI, base::BindOnce(&VeyraWindow::CloseAll));
  };
  // The other open window of this profile (the one the tab moved to).
  auto other_window = [this]() -> VeyraWindow* {
    for (VeyraWindow* w : LiveWindows()) {
      if (w != this && w->window_ && !w->closing_ && w->profile_ == profile_) return w;
    }
    return nullptr;
  };
  auto title_of = [](VeyraWindow* w, int id) {
    const Tab* tab = w ? w->FindTabById(id) : nullptr;
    return tab ? tab->title : std::string("<none>");
  };
  // TAB-014: the tab's custom name ("<none>" for an unknown tab).
  auto name_of = [](VeyraWindow* w, int id) {
    const Tab* tab = w ? w->FindTabById(id) : nullptr;
    return tab ? tab->custom_title : std::string("<none>");
  };
  auto window_title = [](VeyraWindow* w) {
    return w && w->window_ ? w->window_->GetTitle().ToString() : std::string("<none>");
  };
  // Titles in strip order, "*" marks pinned, "[group]" grouped, "~" lazy.
  auto describe = [](VeyraWindow* w) {
    std::string out;
    for (int id : w->TabIdsInOrder()) {
      const Tab* tab = w->FindTabById(id);
      if (!out.empty()) out += " | ";
      out += (tab->pinned ? "*" : "") + std::string(tab->lazy && !tab->browser ? "~" : "") +
             tab->title + (tab->group ? "[g]" : "");
    }
    return out;
  };
  // Only the active tab has a browser (MEM-006).
  auto only_active_created = [](VeyraWindow* w) {
    int created = 0;
    bool active_created = false;
    for (const auto& tab : w->tabs_) {
      if (tab->closing) continue;
      if (tab->browser) ++created;
      if (tab->id == w->active_tab_id_) active_created = tab->browser != nullptr;
    }
    return created == 1 && active_created;
  };
  if (step == 0) {
    t.phase = CefCommandLine::GetGlobalCommandLine()
                  ->GetSwitchValue("veyra-tabs-test")
                  .ToString();
    LOG(WARNING) << "TABSTEST phase " << t.phase;
  }

  // ---------------------------------------------------------------- setup
  if (t.phase == "setup") {
    switch (step) {
      case 0:
        Check("starts-with-one-tab", tabs_.size() == 1);
        t.ntp = tabs_.empty() ? 0 : tabs_.front()->id;
        NewTab(Page("Pin A"), false);
        NewTab(Page("Pin B"), false);
        NewTab(Page("Group C", /*icon=*/true), false);
        NewTab(Page("Group D"), false);
        NewTab(Page("Move E"), true);
        {
          const std::vector<int> ids = TabIdsInOrder();
          if (ids.size() == 6) {
            t.a = ids[1], t.b = ids[2], t.c = ids[3], t.d = ids[4], t.e = ids[5];
          }
        }
        next(1, 4000);
        return;
      case 1: {
        PinTab(t.a, true);
        PinTab(t.b, true);
        Check("pinned-first", TabIdsInOrder() ==
                                  std::vector<int>{t.a, t.b, t.ntp, t.c, t.d, t.e} &&
                                  IsTabPinned(t.a) && IsTabPinned(t.b) && strip_.pinned_count() == 2,
              describe(this));
        // TAB-014: names, sanitized (one line, trimmed); pin + unpin keeps one.
        RenameTab(t.a, "  Named\nA  ");
        Check("rename-sanitized", name_of(this, t.a) == "Named A", name_of(this, t.a));
        RenameTab(t.ntp, "Named NTP");
        PinTab(t.ntp, true);
        PinTab(t.ntp, false);
        Check("rename-survives-pin",
              name_of(this, t.ntp) == "Named NTP" &&
                  TabIdsInOrder() == std::vector<int>{t.a, t.b, t.ntp, t.c, t.d, t.e},
              describe(this));
        t.group = CreateGroup({t.c, t.d}, "Work", "blue");
        const tabs::TabGroup* g = strip_.FindGroup(t.group);
        Check("group-created", g && g->title == "Work" && g->color == "blue" &&
                                   strip_.GroupTabs(t.group) == std::vector<int>{t.c, t.d},
              describe(this));
        // Reorder: E to the first position after the pinned tabs.
        MoveTab(t.e, 2, 0);
        Check("reorder", TabIdsInOrder() ==
                             std::vector<int>{t.a, t.b, t.e, t.ntp, t.c, t.d},
              Join(TabIdsInOrder()));
        // Into the group and out again (drag and drop does this).
        MoveTab(t.ntp, 4, t.group);
        Check("drag-into-group", strip_.Find(t.ntp)->group == t.group &&
                                     strip_.GroupTabs(t.group).size() == 3);
        MoveTab(t.ntp, 3, 0);
        Check("drag-out-of-group", strip_.Find(t.ntp)->group == 0 &&
                                       TabIdsInOrder() ==
                                           std::vector<int>{t.a, t.b, t.e, t.ntp, t.c, t.d},
              Join(TabIdsInOrder()));
        Check("rename-survives-group-moves", name_of(this, t.ntp) == "Named NTP");
        // A renamed tab navigates: the page title changes, the name stays.
        RenameTab(t.d, "Named D");
        if (Tab* d = FindTabById(t.d); d && d->browser)
          d->browser->GetMainFrame()->LoadURL(Page("Group D2"));
        // Mute (TAB-005).
        Tab* e = FindTabById(t.e);
        MuteTab(t.e, true);
        Check("mute", e && e->browser && e->browser->GetHost()->IsAudioMuted() && IsTabMuted(t.e));
        MuteTab(t.e, false);
        Check("unmute", e && e->browser && !e->browser->GetHost()->IsAudioMuted());
        // Duplicate, then close duplicates (the duplicate goes away).
        const int dup = DuplicateTab(t.e);
        Check("duplicate", dup && TabIdsInOrder().size() == 7 &&
                               TabIdsInOrder()[3] == dup && FindTabById(dup)->url == e->url,
              Join(TabIdsInOrder()));
        // State the move must keep: a title set by script, no reload.
        if (e && e->browser) {
          e->browser->GetMainFrame()->ExecuteJavaScript("document.title='Moved E';",
                                                        e->url, 0);
        }
        next(2, 2500);
        return;
      }
      case 2: {
        const Tab* c = FindTabById(t.c);
        Check("favicon", c && c->favicon.rfind("data:image/png;base64,", 0) == 0,
              c ? std::to_string(c->favicon.size()) + " bytes" : "");
        const int closed = CloseDuplicateTabs(t.e);
        Check("close-duplicates-selects-one", closed == 1, std::to_string(closed));
        Tab* e = FindTabById(t.e);
        Check("script-title", e && e->title == "Moved E", e ? e->title : "");
        Check("rename-survives-navigation",
              title_of(this, t.d) == "Group D2" && name_of(this, t.d) == "Named D",
              title_of(this, t.d) + " / " + name_of(this, t.d));
        // The active tab's name is the window's (taskbar) title; features
        // (palette, session) see both.
        ActivateTab(t.e);
        RenameTab(t.e, "Renamed E");
        bool info_ok = false;
        for (const TabInfo& info : profile_->host().AllTabs()) {
          if (info.tab_id == t.e)
            info_ok = info.title == "Moved E" && info.display_title() == "Renamed E";
        }
        Check("rename-window-title", window_title(this).find("Renamed E") != std::string::npos,
              window_title(this));
        Check("rename-tab-info", info_ok);
        t.e_browser = e && e->browser ? e->browser->GetIdentifier() : 0;
        t.e_loads = e ? e->load_starts : -1;
        Check("move-to-new-window", MoveTabsToNewWindow({t.e}));
        Check("moved-out", !FindTabById(t.e) && TabIdsInOrder().size() == 5,
              Join(TabIdsInOrder()));
        next(3, 3000);
        return;
      }
      case 3: {
        VeyraWindow* w = other_window();
        Tab* e = w ? w->FindTabById(t.e) : nullptr;
        const bool same_browser = e && e->browser && e->browser->GetIdentifier() == t.e_browser;
        Check("moved-same-browser", same_browser);
        Check("moved-no-reload", e && e->load_starts == t.e_loads && e->title == "Moved E",
              e ? std::to_string(e->load_starts) + " loads, " + e->title : "");
        const CefWindowHandle hwnd =
            same_browser ? e->browser->GetHost()->GetWindowHandle() : nullptr;
        Check("moved-native-window",
              hwnd && w->tab_container_ && w->tab_container_->Contains(hwnd) &&
                  platform::IsTabWindowVisible(hwnd) && w->active_tab_id_ == t.e);
        Check("rename-survives-move",
              name_of(w, t.e) == "Renamed E" &&
                  window_title(w).find("Renamed E") != std::string::npos,
              name_of(w, t.e) + " / " + window_title(w));
        if (w) {
          w->NewTab(Page("Pin P"), false);
          w->NewTab(Page("Close Q"), false);
          const std::vector<int> ids = w->TabIdsInOrder();
          if (ids.size() == 3) t.p = ids[1], t.q = ids[2];
          w->PinTab(t.p, true);
        }
        next(4, 2500);
        return;
      }
      case 4: {
        VeyraWindow* w = other_window();
        if (w) {
          // A page in the moved tab still reaches the bridge and gets events
          // through its new window (forwarded from this window's router).
          const int closed = w->CloseOtherTabs(t.e);
          Check("close-others-keeps-pinned", closed == 1 && w->IsTabPinned(t.p),
                std::to_string(closed));
        }
        // Collapse the group and give it a custom color (restored collapsed, same color).
        UpdateGroup(t.group, std::nullopt, std::string("#2e8b57"), true);
        const tabs::TabGroup* g = strip_.FindGroup(t.group);
        Check("collapse", g && g->collapsed && g->color == "#2e8b57" && !strip_.IsHidden(active_tab_id_));
        SetStartupMode(Features(), "restore");
        next(5, 2000);
        return;
      }
      case 5: {
        VeyraWindow* w = other_window();
        Check("close-others-result",
              w && w->TabIdsInOrder() == std::vector<int>{t.p, t.e} && !w->FindTabById(t.q),
              w ? describe(w) : "no window");
        LOG(WARNING) << "TABSTEST window A: " << describe(this);
        if (w) LOG(WARNING) << "TABSTEST window B: " << describe(w);
        next(6, 6500);  // The session is written at most every 5 s.
        return;
      }
      default:
        finish();
        return;
    }
  }

  // -------------------------------------------------------------- restore
  if (t.phase == "restore") {
    switch (step) {
      case 0: {
        VeyraWindow* w = other_window();
        LOG(WARNING) << "TABSTEST window A: " << describe(this);
        if (w) LOG(WARNING) << "TABSTEST window B: " << describe(w);
        const std::vector<int> ids = TabIdsInOrder();
        Check("restored-pinned",
              ids.size() == 5 && IsTabPinned(ids[0]) && IsTabPinned(ids[1]) &&
                  title_of(this, ids[0]) == "Pin A" && title_of(this, ids[1]) == "Pin B" &&
                  !IsTabPinned(ids[2]),
              describe(this));
        const std::vector<tabs::TabGroup> groups = strip_.OrderedGroups();
        Check("restored-group", groups.size() == 1 && groups[0].title == "Work" &&
                                    groups[0].color == "#2e8b57" && groups[0].collapsed &&
                                    strip_.GroupTabs(groups[0].id).size() == 2 && ids.size() == 5 &&
                                    title_of(this, ids[3]) == "Group C" &&
                                    title_of(this, ids[4]) == "Group D2");
        // TAB-014: the names came back with the session (pinned, plain,
        // grouped, moved), next to the saved page titles.
        Check("restored-names",
              ids.size() == 5 && name_of(this, ids[0]) == "Named A" &&
                  name_of(this, ids[2]) == "Named NTP" && name_of(this, ids[3]).empty() &&
                  name_of(this, ids[4]) == "Named D",
              ids.size() == 5 ? name_of(this, ids[0]) + "|" + name_of(this, ids[2]) + "|" +
                                    name_of(this, ids[4])
                              : describe(this));
        Check("restored-moved-name",
              w && w->TabIdsInOrder().size() == 2 &&
                  name_of(w, w->TabIdsInOrder()[1]) == "Renamed E" &&
                  window_title(w).find("Renamed E") != std::string::npos,
              w ? window_title(w) : "no window");
        if (ids.size() == 5) t.ntp = ids[2], t.d = ids[4];
        const Tab* c = ids.size() == 5 ? FindTabById(ids[3]) : nullptr;
        Check("restored-favicon-placeholder",
              c && !c->browser && c->favicon.rfind("data:image/png;base64,", 0) == 0);
        Check("restored-second-window",
              w && w->TabIdsInOrder().size() == 2 && w->IsTabPinned(w->TabIdsInOrder()[0]) &&
                  title_of(w, w->TabIdsInOrder()[0]) == "Pin P" &&
                  // Reloaded on restore: the page's own title again.
                  title_of(w, w->TabIdsInOrder()[1]) == "Move E",
              w ? describe(w) : "no window");
        Check("lazy-restore-window-a", only_active_created(this), describe(this));
        Check("lazy-restore-window-b", w && only_active_created(w), w ? describe(w) : "");
        // Activating a placeholder creates and loads it.
        if (!ids.empty()) {
          t.a = ids[0];
          ActivateTab(t.a);
        }
        next(1, 3000);
        return;
      }
      case 1: {
        const Tab* a = FindTabById(t.a);
        Check("lazy-tab-loads-on-activation",
              a && a->browser && !a->lazy && a->title == "Pin A" && a->load_starts > 0,
              a ? a->title : "");
        Check("name-after-load", name_of(this, t.a) == "Named A");
        // Sleep (MEM-004) and wake keep the name.
        ActivateTab(t.ntp);
        Check("sleep-renamed-tab", SleepTabCommand(t.a));
        next(2, 3000);
        return;
      }
      case 2: {
        const Tab* a = FindTabById(t.a);
        Check("name-while-asleep", a && a->lazy && !a->browser && a->custom_title == "Named A",
              a ? describe(this) : "");
        ActivateTab(t.a);
        next(3, 3000);
        return;
      }
      case 3: {
        const Tab* a = FindTabById(t.a);
        Check("name-after-wake",
              a && a->browser && a->custom_title == "Named A" &&
                  window_title(this).find("Named A") != std::string::npos,
              window_title(this));
        // Reset: back to the page title (the window shows it too).
        RenameTab(t.d, "");
        const Tab* d = FindTabById(t.d);
        Check("name-reset", d && d->custom_title.empty() && d->display_title() == "Group D2",
              d ? d->display_title() : "");
        ActivateTab(t.d);
        Check("name-reset-window-title", window_title(this).find("Group D2") != std::string::npos,
              window_title(this));
        SetStartupMode(Features(), "newtab");
        next(4, 6500);
        return;
      }
      default:
        finish();
        return;
    }
  }

  // --------------------------------------------------------------- pinned
  if (t.phase == "pinned") {
    LOG(WARNING) << "TABSTEST window: " << describe(this);
    const std::vector<int> ids = TabIdsInOrder();
    Check("only-one-window", !other_window());
    Check("pinned-reopened",
          ids.size() == 4 && IsTabPinned(ids[0]) && IsTabPinned(ids[1]) && IsTabPinned(ids[2]) &&
              title_of(this, ids[0]) == "Pin A" && title_of(this, ids[1]) == "Pin B" &&
              title_of(this, ids[2]) == "Pin P",
          describe(this));
    const Tab* active = ActiveTab();
    Check("new-tab-page-active",
          active && !IsTabPinned(active->id) && active->url == kNewTabPageUrl);
    Check("pinned-lazy", only_active_created(this));
    Check("pinned-keeps-name",
          ids.size() == 4 && name_of(this, ids[0]) == "Named A" && name_of(this, ids[1]).empty(),
          ids.size() == 4 ? name_of(this, ids[0]) : "");
    Check("no-group-tabs", strip_.OrderedGroups().empty());
    finish();
    return;
  }

  // ------------------------------------------------------------------- ui
  // The sidebar itself, driven by synthetic DOM events (no OS input): the tab
  // context menu, the group menu, drag and drop and the Delete key send their
  // bridge commands, and the native strip reflects them.
  if (t.phase == "ui") {
    // Each script in its own block; errors land on <html data-test-err> (logged at the end).
    auto run = [this](const std::string& js) {
      if (!ui_browser_) return Check("ui-browser", false);
      ui_browser_->GetMainFrame()->ExecuteJavaScript(
          "window.onerror=m=>{document.documentElement.dataset.testErr=m};{try{" + js +
              "}catch(e){document.documentElement.dataset.testErr=String(e)}}",
          "veyra://ui/", 0);
    };
    // Helpers in the sidebar page: the row element of a key, events on it.
    const std::string lib =
        "const R=k=>document.querySelector('[data-key=\"'+k+'\"]');"
        "const B=e=>e.getBoundingClientRect();"
        "const M=(t,k,o)=>R(k).dispatchEvent(new MouseEvent(t,Object.assign({bubbles:true,"
        "cancelable:true,clientX:B(R(k)).left+20,clientY:B(R(k)).top+16},o)));"
        "const P=(t,el,y)=>el.dispatchEvent(new PointerEvent(t,{bubbles:true,cancelable:true,"
        "pointerId:7,button:0,buttons:t==='pointerup'?0:1,clientX:B(el).left+40,clientY:y}));"
        "const I=l=>[...document.querySelectorAll('[role=menuitem]')].find(e=>e.textContent.trim()===l);"
        // W(label, fn): fn(item) once the menu (a lazy chunk) shows that item.
        "const W=(l,f,n=0)=>I(l)?f(I(l)):n<50&&setTimeout(()=>W(l,f,n+1),100);"
        // Q(name, want, not): the open menu must show every label of |want| and none of |not| (TAB-006, PIN-001).
        "const Q=(m,w,x)=>{const L=[...document.querySelectorAll('[role=menuitem]')].map(e=>e.textContent.trim()),"
        "b=x.filter(l=>L.includes(l)),g=w.filter(l=>!L.includes(l));if(b.length||g.length)"
        "document.documentElement.dataset.testErr=m+' menu: extra ['+b+'] missing ['+g+']';};";
    // TAB-005: the audio button of a tab (b), its label's first word noted on
    // <html data-test-audio> ("none" without a button).
    auto audio_button = [](int id) {
      return "const b=R('t" + std::to_string(id) + "').querySelector('[data-act=mute]');"
             "document.documentElement.dataset.testAudio="
             "b?b.getAttribute('aria-label').split(' ')[0]:'none';";
    };
    auto expect_audio_label = [this](const std::string& label) {
      if (ui_browser_) ui_browser_->GetMainFrame()->GetSource(new TabsTestAudioVisitor(label));
    };
    switch (step) {
      case 0:
        NewTab(Page("UI A"), false);
        NewTab(Page("UI B"), false);
        NewTab(Page("UI C"), false);
        NewTab(Page("UI D"), false);
        {
          const std::vector<int> ids = TabIdsInOrder();
          if (ids.size() == 5) {
            t.ntp = ids[0], t.a = ids[1], t.b = ids[2], t.c = ids[3], t.d = ids[4];
          }
          t.group = CreateGroup({t.c, t.d}, "G", "blue");
        }
        next(1, 4000);
        return;
      case 1:  // Right click A, then "Pin" in the tab menu (a regular tab's full menu).
        run(lib + "M('contextmenu','t" + std::to_string(t.a) + "',{button:2});"
            "W('Pin',e=>{Q('tab',['New tab below','Add to new group','Close tabs below','Close other tabs'],"
            "['Unpin']);e.click();});");
        next(2, 3500);
        return;
      case 2:
        Check("ui-menu-pin", IsTabPinned(t.a), describe(this));
        // Group menu: rename through the name field, then collapse.
        run(lib + "M('contextmenu','g" + std::to_string(t.group) + "',{button:2});"
            "W('Collapse group',c=>{Q('group',['Delete group'],['Close group']);"
            "const f=document.querySelector('input[aria-label=\"Group name\"]');"
            "f.value='Renamed';f.dispatchEvent(new Event('change',{bubbles:true}));c.click();});");
        next(3, 3500);
        return;
      case 3: {
        const tabs::TabGroup* g = strip_.FindGroup(t.group);
        Check("ui-group-menu", g && g->title == "Renamed" && g->collapsed,
              g ? g->title : "no group");
        // Drag the new tab page row one slot down (below B, above the
        // collapsed group): pointer events on the row, moves in steps.
        run(lib + "const el=R('t" + std::to_string(t.ntp) + "'),y=B(el).top+16;"
            "P('pointerdown',el,y);"
            "setTimeout(()=>{P('pointermove',el,y+10);P('pointermove',el,y+25);},1000);"
            "setTimeout(()=>P('pointerup',el,y+25),1500);");
        next(4, 3500);
        return;
      }
      case 4:
        Check("ui-drag-reorder",
              TabIdsInOrder() == std::vector<int>{t.a, t.b, t.ntp, t.c, t.d},
              describe(this));
        // Keyboard: Delete on a focused row closes that tab.
        run(lib + "R('t" + std::to_string(t.b) + "').focus();"
            "R('t" + std::to_string(t.b) + "').dispatchEvent(new KeyboardEvent('keydown',"
            "{key:'Delete',bubbles:true,cancelable:true}));");
        next(5, 2000);
        return;
      case 5:
        Check("ui-delete-key", !strip_.Contains(t.b), describe(this));
        // Drag the new tab page row up into the pinned tiles, right of A: pins it.
        run(lib + "const el=R('t" + std::to_string(t.ntp) + "'),a=B(R('t" + std::to_string(t.a) +
            "')),y=B(el).top+16,mv=(t,yy,x)=>el.dispatchEvent(new PointerEvent(t,{bubbles:true,"
            "cancelable:true,pointerId:8,button:0,buttons:t==='pointerup'?0:1,clientX:x,clientY:yy}));"
            "mv('pointerdown',y,40);setTimeout(()=>{mv('pointermove',y-10,60);"
            "mv('pointermove',a.top+16,a.right+10);},1000);"
            "setTimeout(()=>mv('pointerup',a.top+16,a.right+10),1500);");
        next(6, 3500);
        return;
      case 6:
        Check("ui-drag-into-pinned", IsTabPinned(t.ntp) && TabIdsInOrder()[1] == t.ntp,
              describe(this));
        // The pinned tile's own menu (PIN-001): no list-order, group or bulk-close entries. "Unpin", then
        // "Add to new group" on the row: the group editor opens; a name and Enter.
        // The "New tab" row sits between the pinned tiles and the other rows.
        run(lib + "{const n=document.querySelector('.newrow');if(!n||!n.previousElementSibling?.matches('.cell')||"
            "n.nextElementSibling?.matches('.cell'))document.documentElement.dataset.testErr='new tab row misplaced';}"
            "M('contextmenu','t" + std::to_string(t.ntp) + "',{button:2});"
            "W('Unpin',u=>{Q('pinned',['Reload','Duplicate','Mute tab','Move to new window','Sleep tab',"
            "'Copy link','Close'],['New tab below','Add to new group','Close other tabs','Close tabs below',"
            "'Close duplicate tabs','Sleep other tabs']);u.click();"
            "setTimeout(()=>{M('contextmenu','t" + std::to_string(t.ntp) + "',{button:2});"
            "W('Add to new group',e=>{e.click();(function f(n){const i=document.querySelector("
            "'input[aria-label=\"Group name\"]');if(!i)return n<50&&setTimeout(()=>f(n+1),100);"
            "i.value='Fresh';i.dispatchEvent(new KeyboardEvent('keydown',{key:'Enter',bubbles:true}));})(0);});},1500);});");
        next(7, 5500);
        return;
      case 7: {
        const tabs::TabEntry* e = strip_.Find(t.ntp);
        const tabs::TabGroup* g = e ? strip_.FindGroup(e->group) : nullptr;
        Check("ui-add-to-new-group", e && !e->pinned && g && g->title == "Fresh",
              describe(this) + (g ? " group=" + g->title : ""));
        t.group = e ? e->group : 0;
        // GRP-001: a custom color from the group menu's picker (the custom swatch, then a hex value).
        run(lib + "M('contextmenu','g" + std::to_string(t.group) + "',{button:2});"
            "W('Ungroup',()=>{const c=document.querySelector('[role=radio][aria-label=\"Custom color\"]');"
            "if(!c){document.documentElement.dataset.testErr='no custom swatch';return;}c.click();"
            "setTimeout(()=>{const h=document.querySelector('.custom .hex');"
            "if(!h){document.documentElement.dataset.testErr='no hex field';return;}"
            "h.value='#1F9D8A';h.dispatchEvent(new Event('change',{bubbles:true}));"
            "document.body.dispatchEvent(new PointerEvent('pointerdown',{bubbles:true}));},500);});");
        next(30, 3000);
        return;
      }
      case 30: {
        const tabs::TabGroup* g = strip_.FindGroup(t.group);
        Check("ui-group-custom-color", g && g->color == "#1f9d8a", g ? g->color : "no group");
        // Inline rename (F2 on the header), then Left collapses and Right expands (tree keys).
        run(lib + "const h=R('g" + std::to_string(t.group) + "');h.focus();"
            "h.dispatchEvent(new KeyboardEvent('keydown',{key:'F2',bubbles:true,cancelable:true}));"
            "setTimeout(()=>{const i=h.querySelector('input');"
            "if(!i){document.documentElement.dataset.testErr='no inline name field';return;}"
            "i.value='Inline';i.dispatchEvent(new KeyboardEvent('keydown',{key:'Enter',bubbles:true,cancelable:true}));"
            "setTimeout(()=>R('g" + std::to_string(t.group) + "').dispatchEvent(new KeyboardEvent('keydown',"
            "{key:'ArrowLeft',bubbles:true,cancelable:true})),400);},300);");
        next(31, 2500);
        return;
      }
      case 31: {
        const tabs::TabGroup* g = strip_.FindGroup(t.group);
        Check("ui-group-inline-rename", g && g->title == "Inline", g ? g->title : "no group");
        Check("ui-group-key-collapse", g && g->collapsed);
        run(lib + "R('g" + std::to_string(t.group) + "').dispatchEvent(new KeyboardEvent('keydown',"
            "{key:'ArrowRight',bubbles:true,cancelable:true}));");
        next(32, 1500);
        return;
      }
      case 32: {
        const tabs::TabGroup* g = strip_.FindGroup(t.group);
        Check("ui-group-key-expand", g && !g->collapsed);
        // TAB-014: F2 on a row opens the name field there, the page title
        // selected; a new name and Enter.
        run(lib + "const r=R('t" + std::to_string(t.ntp) +
            "');r.focus();"
            "r.dispatchEvent(new KeyboardEvent('keydown',{key:'F2',bubbles:true,cancelable:true}));"
            "(function f(n){const i=r.querySelector('[data-act=edit]');"
            "if(!i)return "
            "n<50?setTimeout(()=>f(n+1),100):document.documentElement.dataset.testErr='no tab name "
            "field';"
            "if(document.activeElement!==i||i.selectionStart!==0||i.selectionEnd!==i.value.length||"
            "!i.value)"
            "document.documentElement.dataset.testErr='name field not focused/selected: '+i.value;"
            "if(r.querySelector('.title').offsetParent)document.documentElement.dataset.testErr='"
            "title shown while editing';"
            "i.value='  Sidebar name  ';"
            "i.dispatchEvent(new "
            "KeyboardEvent('keydown',{key:'Enter',bubbles:true,cancelable:true}));})(0);");
        next(50, 2000);
        return;
      }
      case 50:
        Check("ui-rename-f2", name_of(this, t.ntp) == "Sidebar name", name_of(this, t.ntp));
        // The row shows the name (and says so in its tooltip); the menu's
        // "Reset name" goes back to the page title.
        run(lib + "const r=R('t" + std::to_string(t.ntp) +
            "'),x=r.querySelector('.title');"
            "if(x.textContent!=='Sidebar "
            "name'||!x.offsetParent||r.querySelector('[data-act=edit]'))"
            "document.documentElement.dataset.testErr='row title after rename: '+x.textContent;"
            // Hover cards (TAB-008, on by default) replace the tooltip once
            // the focus loaded the tabs pack: then there is none.
            "if(r.title&&!r.title.includes('Renamed · page: "
            "'))document.documentElement.dataset.testErr='tooltip: '+r.title;"
            "if(document.activeElement!==r)document.documentElement.dataset.testErr='focus not "
            "back on the row';"
            "M('contextmenu','t" +
            std::to_string(t.ntp) +
            "',{button:2});"
            "W('Reset name',e=>{Q('renamed',['Rename tab…','Reset name'],[]);e.click();});");
        next(51, 2500);
        return;
      case 51:
        Check("ui-rename-reset", name_of(this, t.ntp).empty(), name_of(this, t.ntp));
        // A double-click on the title opens the field too; Esc keeps the old
        // (page) title.
        run(lib + "const r=R('t" + std::to_string(t.ntp) +
            "');"
            "r.querySelector('.title').dispatchEvent(new "
            "MouseEvent('dblclick',{bubbles:true,cancelable:true}));"
            "(function f(n){const i=r.querySelector('[data-act=edit]');"
            "if(!i)return "
            "n<50?setTimeout(()=>f(n+1),100):document.documentElement.dataset.testErr='no field on "
            "double-click';"
            "i.value='Not kept';"
            "i.dispatchEvent(new "
            "KeyboardEvent('keydown',{key:'Escape',bubbles:true,cancelable:true}));})(0);");
        next(52, 2000);
        return;
      case 52:
        Check("ui-rename-escape", name_of(this, t.ntp).empty(), name_of(this, t.ntp));
        // A pinned tile has no room: F2 opens its menu on the name field.
        run(lib + "const r=R('t" + std::to_string(t.a) +
            "');r.focus();"
            "if(R('t" +
            std::to_string(t.ntp) +
            "').querySelector('[data-act=edit]'))"
            "document.documentElement.dataset.testErr='field left after Esc';"
            "r.dispatchEvent(new KeyboardEvent('keydown',{key:'F2',bubbles:true,cancelable:true}));"
            "(function f(n){const i=document.querySelector('[role=menu] [data-act=edit]');"
            "if(!i)return "
            "n<50?setTimeout(()=>f(n+1),100):document.documentElement.dataset.testErr='no name "
            "field in the tile menu';"
            "i.value='Tile name';"
            "i.dispatchEvent(new "
            "KeyboardEvent('keydown',{key:'Enter',bubbles:true,cancelable:true}));})(0);");
        next(53, 2500);
        return;
      case 53:
        Check("ui-rename-pinned-tile", name_of(this, t.a) == "Tile name" && IsTabPinned(t.a),
              name_of(this, t.a));
        run(lib +
            "if(document.querySelector('[role=menu]'))document.documentElement.dataset.testErr='"
            "tile menu still open';");
        // TAB-005: a page with (silent) audio that plays once clicked.
        NewTab(kAudioPage, true);
        t.e = TabIdsInOrder().back();
        next(8, 2500);
        return;
      case 8: {
        if (t.clicks == 0) Check("audio-not-audible-before-play", !IsTabAudible(t.e));
        // A click into the page (CEF input to the tab, not OS input): the
        // autoplay policy (MED-005) lets it play with sound after that.
        // Input that arrives before the first paint is dropped: try again.
        Tab* e = FindTabById(t.e);
        if (title_of(this, t.e) == "Audio playing" || ++t.clicks > 5) return next(9, 1500);
        for (const char* type : {"mousePressed", "mouseReleased"}) {
          CefRefPtr<CefDictionaryValue> p = CefDictionaryValue::Create();
          p->SetString("type", type);
          p->SetInt("x", 120);
          p->SetInt("y", 200);
          p->SetString("button", "left");
          p->SetInt("buttons", 1);
          p->SetInt("clickCount", 1);
          if (e && e->browser) {
            e->browser->GetHost()->ExecuteDevToolsMethod(0, "Input.dispatchMouseEvent", p);
          }
        }
        next(8, 1500);
        return;
      }
      case 9: {
        Check("audio-plays", title_of(this, t.e) == "Audio playing", title_of(this, t.e));
        Check("audible", IsTabAudible(t.e));
        // The speaker mutes the tab without switching to it.
        ActivateTab(t.a);
        run(lib + audio_button(t.e) + "b&&b.click();");
        next(10, 1500);
        return;
      }
      case 10: {
        Tab* e = FindTabById(t.e);
        expect_audio_label("Mute");  // The speaker was shown (not muted).
        Check("ui-speaker-mutes", e && e->browser && e->browser->GetHost()->IsAudioMuted() &&
                                      IsTabMuted(t.e) && active_tab_id_ == t.a,
              "active=" + std::to_string(active_tab_id_));
        Check("audible-while-muted", IsTabAudible(t.e));
        run(lib + audio_button(t.e) + "b&&b.click();");
        next(11, 1500);
        return;
      }
      case 11: {
        Tab* e = FindTabById(t.e);
        expect_audio_label("Unmute");  // The muted speaker.
        Check("ui-speaker-unmutes", e && e->browser && !e->browser->GetHost()->IsAudioMuted() &&
                                        !IsTabMuted(t.e) && active_tab_id_ == t.a);
        PinTab(t.e, true);  // A tile has the speaker in its corner.
        next(12, 1000);
        return;
      }
      case 12: {
        run(lib + audio_button(t.e));
        Tab* e = FindTabById(t.e);
        if (e && e->browser) {
          e->browser->GetMainFrame()->ExecuteJavaScript("document.querySelector('audio').pause()",
                                                        e->url, 0);
        }
        next(13, 700);
        return;
      }
      case 13:
        expect_audio_label("Mute");  // On the pinned tile.
        Check("audible-hold-after-pause", IsTabAudible(t.e));
        next(14, 2300);
        return;
      case 14:
        Check("not-audible-after-hold", !IsTabAudible(t.e));
        run(lib + audio_button(t.e));
        next(15, 1000);
        return;
      case 15: {
        expect_audio_label("none");  // The speaker is gone.
        // Playing again, then leaving the page: the speaker goes with it.
        Tab* e = FindTabById(t.e);
        if (e && e->browser) {
          e->browser->GetMainFrame()->ExecuteJavaScript("document.querySelector('audio').play()",
                                                        e->url, 0);
        }
        next(16, 1500);
        return;
      }
      case 16: {
        Check("audible-again", IsTabAudible(t.e));
        Tab* e = FindTabById(t.e);
        if (e && e->browser) e->browser->GetMainFrame()->LoadURL(Page("After audio"));
        next(17, 3500);
        return;
      }
      case 17:
        Check("not-audible-after-navigation", !IsTabAudible(t.e), title_of(this, t.e));
        // VT-001: a long list; scrolled to its end, the "New tab" row stays in view (sticky, the default).
        for (int i = 0; i < 40; ++i) NewTab(Page("Many " + std::to_string(i)), false);
        next(40, 3000);
        return;
      case 40:
      case 42:
        run(lib + "const s=document.querySelector('.scroller'),n=document.querySelector('.newrow');"
            "s.scrollTop=s.scrollHeight;setTimeout(()=>{const a=s.getBoundingClientRect(),"
            "b=n.getBoundingClientRect(),d=document.documentElement.dataset;d.testSticky=(s.scrollTop<=0?"
            "'noscroll':b.top>=a.top-1&&b.bottom<=a.bottom+1?'in':'out')+' top='+s.scrollTop+' snt='+d.snt;},400);");
        next(step + 1, 1200);
        return;
      case 41:
        if (ui_browser_) ui_browser_->GetMainFrame()->GetSource(new TabsTestStickyVisitor("ui-new-tab-sticky", "in"));
        // Off: it scrolls away with the list (the sidebar asks settings.getTheme again).
        profile_->prefs().Set("appearance.stickyNewTab", false);
        next(42, 1500);
        return;
      case 43:
        if (ui_browser_) {
          ui_browser_->GetMainFrame()->GetSource(new TabsTestStickyVisitor("ui-new-tab-not-sticky-when-off", "out"));
        }
        profile_->prefs().Set("appearance.stickyNewTab", true);
        if (ui_browser_) ui_browser_->GetMainFrame()->GetSource(new TabsTestErrorVisitor());
        next(18, 500);
        return;
      default:
        finish();
        return;
    }
  }

  // --------------------------------------------------------------- bgopen
  // Links opened in the background (middle click, Ctrl+click, the context
  // menu's "Open link in new tab", a synced tab's Ctrl/middle click) never
  // show, activate or focus the new tab, not even for a moment; foreground
  // opens (target=_blank, Ctrl+Shift+click) switch to it. Every ~5 ms for
  // 2 s after each background open: the opener is the active tab and the top
  // shown window of the tab area, no other tab is. The pages log their own
  // visibility and focus in their titles (test_fixtures /bg/*); the sidebar's
  // active row marker history goes on <html data-test-act>.
  if (t.phase == "bgopen") {
    Tab* opener = FindTabById(t.opener);
    CefRefPtr<CefBrowser> page = opener ? opener->browser : nullptr;
    const std::string base = test_fixtures::BaseUrl();
    // A click into the opener (CEF input to the tab, as a real click arrives
    // in the renderer); CDP modifiers: Ctrl 2, Shift 8.
    auto click = [&page](int y, const char* button, int modifiers) {
      for (const char* type : {"mouseMoved", "mousePressed", "mouseReleased"}) {
        CefRefPtr<CefDictionaryValue> p = CefDictionaryValue::Create();
        p->SetString("type", type);
        p->SetInt("x", 40);
        p->SetInt("y", y);
        p->SetInt("modifiers", modifiers);
        if (std::string(type) != "mouseMoved") {
          const std::string b = button;
          p->SetString("button", b);
          p->SetInt("buttons", std::string(type) == "mouseReleased" ? 0
                               : b == "middle"                      ? 4
                               : b == "right"                       ? 2
                                                                    : 1);
          p->SetInt("clickCount", 1);
        }
        if (page) page->GetHost()->ExecuteDevToolsMethod(0, "Input.dispatchMouseEvent", p);
      }
    };
    auto tab_with = [this](const std::string& kind) -> Tab* {
      const std::string suffix = "/bg/target?i=" + kind;
      for (const auto& tab : tabs_) {
        const std::string& url = tab->url;
        if (url.size() >= suffix.size() &&
            url.compare(url.size() - suffix.size(), suffix.size(), suffix) == 0) {
          return tab.get();
        }
      }
      return nullptr;
    };
    // Before each open: what the opener looked like, how many tabs there were.
    auto prepare = [&t, &title_of, this]() {
      t.opener_title = title_of(this, t.opener);
      t.tabs_before = tabs_.size();
    };
    auto start_sampling = [&t, &next](int after) {
      t.samples = t.violations = 0;
      t.first_violation.clear();
      t.sample_until_ms = SteadyMs() + 2000;
      t.after_sampling = after;
      next(100, 0);
    };
    auto check_background = [&t, &tab_with, &title_of, this](const std::string& kind) {
      Tab* tab = tab_with(kind);
      const std::string name = "bg-" + kind;
      Check((name + "-opened").c_str(), tab && tabs_.size() == t.tabs_before + 1,
            std::to_string(tabs_.size()) + " tabs");
      Check((name + "-never-shown-or-active").c_str(), t.samples > 50 && t.violations == 0,
            std::to_string(t.violations) + " of " + std::to_string(t.samples) + " samples " +
                t.first_violation);
      // "h": hidden from the start; no "v" (shown) or "f" (focused).
      Check((name + "-page-hidden-unfocused").c_str(), tab && tab->title == "Target-" + kind + " h",
            tab ? tab->title : "<none>");
      // No "h": the opener stayed visible. (Its "f"/"b" also follow the
      // window's activation, which other apps can change: not checked.)
      const std::string now = title_of(this, t.opener);
      Check((name + "-opener-stayed-visible").c_str(),
            now.rfind(t.opener_title, 0) == 0 && now.find('h', t.opener_title.size()) == std::string::npos,
            t.opener_title + " -> " + now);
    };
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
        if (Tab* first = ActiveTab(); first && first->browser) {
          first->url = base + "/bg/opener";
          first->browser->GetMainFrame()->LoadURL(first->url);
        }
        next(1, 3000);
        return;
      case 1:
        Check("bg-opener-loaded", title_of(this, t.opener).rfind("Opener ", 0) == 0,
              title_of(this, t.opener));
        if (ui_browser_) {
          ui_browser_->GetMainFrame()->ExecuteJavaScript(
              "{const r=()=>{const a=[...document.querySelectorAll('.tab.active[data-key]')]"
              ".map(e=>e.dataset.key).join('+'),d=document.documentElement.dataset,"
              "h=d.testAct?d.testAct.split(' '):[];if(h[h.length-1]!==a){h.push(a);d.testAct=h.join(' ')}};"
              "r();new MutationObserver(r).observe(document.body,{subtree:true,childList:true,"
              "attributes:true,attributeFilter:['class']});}",
              "veyra://ui/", 0);
        }
        // The keys are in the opener's text field.
        if (page) page->GetMainFrame()->ExecuteJavaScript("document.getElementById('inp').focus()", "", 0);
        next(2, 800);
        return;
      case 2:
        prepare();
        click(25, "middle", 0);
        start_sampling(3);
        return;
      case 3:
        check_background("mid");
        prepare();
        click(75, "left", 2);
        start_sampling(4);
        return;
      case 4:
        check_background("ctrl");
        // The page's context menu, "Open link in new tab" picked at once.
        BasicsTest().active = true;
        BasicsTest().menu_command = IDC_CONTENT_CONTEXT_OPENLINKNEWTAB;
        prepare();
        click(225, "right", 0);
        start_sampling(5);
        return;
      case 5:
        BasicsTest().active = false;
        BasicsTest().menu_command = -1;
        check_background("menu");
        // What a synced tab's Ctrl/middle click (synctabs) and other features ask for.
        prepare();
        profile_->host().OpenUrl(base + "/bg/target?i=synced", OpenDisposition::kBackgroundTab);
        start_sampling(6);
        return;
      case 6:
        check_background("synced");
        if (ui_browser_) {
          ui_browser_->GetMainFrame()->GetSource(new TabsTestAttrVisitor(
              "bg-sidebar-marker-stayed", "act", "t" + std::to_string(t.opener)));
        }
        click(125, "left", 0);  // target=_blank: a foreground tab.
        next(7, 2000);
        return;
      case 7:
      case 9: {
        const std::string kind = step == 7 ? "blank" : "cshift";
        Tab* tab = tab_with(kind);
        Check(("fg-" + kind + "-activated").c_str(),
              tab && tab->id == active_tab_id_ && tab->browser &&
                  platform::IsTabWindowOnTop(tab->browser->GetHost()->GetWindowHandle()) &&
                  tab->title.rfind("Target-" + kind + " v", 0) == 0,
              tab ? tab->title : "<none>");
        if (step == 9) {
          // A tab opened in the background shows normally once activated.
          if (Tab* mid = tab_with("mid")) ActivateTab(mid->id);
          next(10, 1000);
          return;
        }
        ActivateTab(t.opener);
        next(8, 1000);
        return;
      }
      case 10: {
        Tab* mid = tab_with("mid");
        Check("bg-mid-shows-when-activated",
              mid && mid->id == active_tab_id_ && mid->browser &&
                  platform::IsTabWindowOnTop(mid->browser->GetHost()->GetWindowHandle()) &&
                  mid->title.rfind("Target-mid hv", 0) == 0,
              mid ? mid->title : "<none>");
        // NTP-001: a new tab page opened in the background is not loading a
        // few seconds later (it waits for its first activation: a hidden
        // renderer runs at idle priority, which a busy machine starved for
        // up to a minute) and does not look asleep in the sidebar.
        t.opener = active_tab_id_;
        t.tabs_before = tabs_.size();
        NewTab(kNewTabPageUrl, /*activate=*/false);
        t.ntp = tabs_.size() == t.tabs_before + 1 ? tabs_.back()->id : 0;
        next(11, 3000);
        return;
      }
      case 11: {
        Tab* ntp = FindTabById(t.ntp);
        Check("bg-ntp-opened", ntp && active_tab_id_ == t.opener, std::to_string(t.ntp));
        Check("bg-ntp-not-loading", ntp && !ntp->loading,
              ntp ? (ntp->loading ? "loading" : "idle") : "<none>");
        Check("bg-ntp-no-hidden-load", ntp && !ntp->browser && ntp->lazy,
              ntp && ntp->browser ? "has a browser" : "");
        if (ui_browser_ && ntp) {
          // The row: "S" with a spinner, "z" when it looks asleep.
          ui_browser_->GetMainFrame()->ExecuteJavaScript(
              "{const r=document.querySelector('.tab[data-key=\"t" + std::to_string(ntp->id) +
                  "\"]');document.documentElement.dataset.testNtp=r?(r.querySelector('.spinner')?'S':'-')+"
                  "(r.classList.contains('sleeping')?'z':'-'):'none'}",
              "veyra://ui/", 0);
        }
        next(12, 300);
        return;
      }
      case 12:
        if (ui_browser_) {
          ui_browser_->GetMainFrame()->GetSource(new TabsTestAttrVisitor("bg-ntp-row-idle", "ntp", "--"));
        }
        if (FindTabById(t.ntp)) ActivateTab(t.ntp);
        next(13, 3000);
        return;
      case 13: {
        // Shown, it loads at once like any new tab page.
        Tab* ntp = FindTabById(t.ntp);
        Check("bg-ntp-loads-when-activated",
              ntp && ntp->id == active_tab_id_ && ntp->browser && !ntp->loading &&
                  platform::IsTabWindowOnTop(ntp->browser->GetHost()->GetWindowHandle()) &&
                  IsNewTabPageUrl(ntp->url),
              ntp ? ntp->url + (ntp->loading ? " loading" : "") + (ntp->browser ? "" : " no browser") : "<none>");
        finish();
        return;
      }
      case 8:
        click(175, "left", 2 | 8);  // Ctrl+Shift+click: a foreground tab.
        next(9, 2000);
        return;
      case 100: {
        ++t.samples;
        auto violation = [&t](const std::string& what) {
          if (t.violations++ == 0) t.first_violation = what;
        };
        if (active_tab_id_ != t.opener) violation("active tab " + std::to_string(active_tab_id_));
        for (const auto& tab : tabs_) {
          if (!tab->browser || tab->closing) continue;
          const bool top = platform::IsTabWindowOnTop(tab->browser->GetHost()->GetWindowHandle());
          if (tab->id == t.opener && !top) violation("opener covered");
          if (tab->id != t.opener && top) violation("shown: " + tab->title);
        }
        if (SteadyMs() < t.sample_until_ms) return next(100, 5);
        next(t.after_sampling, 0);
        return;
      }
      default:
        finish();
        return;
    }
  }

  // ----------------------------------------------------------------- demo
  if (t.phase == "demo" || t.phase == "demo-dark") {
    if (step == 0) {
      if (t.phase == "demo-dark") profile_->prefs().Set("appearance.theme", std::string("dark"));
      if (t.phase == "demo") profile_->prefs().Set("appearance.theme", std::string("light"));
      const int ntp = tabs_.empty() ? 0 : tabs_.front()->id;
      const char* pinned[] = {"https://www.wikipedia.org/", "https://github.com/",
                              "https://developer.mozilla.org/"};
      for (const char* url : pinned) NewTab(url, false);
      std::vector<int> ids = TabIdsInOrder();
      for (size_t i = 1; i < ids.size(); ++i) PinTab(ids[i], true);
      NewTab("https://en.wikipedia.org/wiki/Chromium_(web_browser)", false);
      NewTab("https://bitbucket.org/chromiumembedded/cef", false);
      const std::vector<int> all = TabIdsInOrder();
      CreateGroup({all[all.size() - 2], all[all.size() - 1]}, "Research", "green");
      NewTab("https://example.com/", false);
      NewTab("https://www.rust-lang.org/", false);
      NewTab("https://docs.python.org/3/", false);
      const std::vector<int> more = TabIdsInOrder();
      const int later = CreateGroup({more[more.size() - 2], more[more.size() - 1]}, "Later", "orange");
      NewTab("https://news.ycombinator.com/", true);
      MuteTab(TabIdsInOrder().back(), true);
      UpdateGroup(later, std::nullopt, std::nullopt, true);
      (void)ntp;
      next(1, 25000);
      return;
    }
    finish();
    return;
  }

  Check("phase", false, "unknown phase '" + t.phase + "'");
  finish();
}

}  // namespace veyra
