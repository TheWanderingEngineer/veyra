// Find in page on Alloy-style tabs (PG-002; macOS, KNOWN_GAPS #14): the
// window's part. Every tab has its own find state (app/core/find_in_page.h);
// the window runs the searches in the tab's page (CefBrowserHost::Find, the
// results come back in OnFindResult) and shows the active tab's state in the
// window's find bar (app/core/find_bar.h, a page overlay over the tab area).
//
// Chrome-style tabs (Windows) keep Chromium's own find bar (FindInActiveTab
// runs IDC_FIND); nothing here runs for them.
//
// Covers: PG-002

#include "app/core/veyra_window.h"

#include <cmath>

#include "app/core/devtools_call.h"
#include "app/core/find_bar.h"
#include "app/core/profile_hub.h"
#include "app/core/ui_scheme.h"
#include "app/services/prefs/prefs.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_id_mappers.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra {
namespace {

// The page's selected text, or the selection inside its focused text field,
// for the field of a bar that opens (Chrome prefills it the same way).
constexpr char kSelectionJs[] =
    "(()=>{try{const e=document.activeElement;"
    "if(e&&(e.tagName==='TEXTAREA'||(e.tagName==='INPUT'&&/^(text|search|url|tel|email)$/i.test(e.type)))"
    "&&typeof e.selectionStart==='number'&&e.selectionEnd>e.selectionStart)"
    "return String(e.value).slice(e.selectionStart,e.selectionEnd);"
    "const s=getSelection();return s?String(s):'';}catch(_){return '';}})()";
// A page that does not answer (busy, hung) does not hold the bar back longer.
constexpr int kSelectionWaitMs = 300;

}  // namespace

bool VeyraWindow::OpenFindBar() {
  Tab* tab = ActiveTab();
  if (!tab || !tab->browser || !tab_container_ || closing_ || !window_) return false;
  if (!find_bar_) find_bar_ = FindBar::Create(window_id_, *tab_container_, request_context_, is_private_);
  if (!find_bar_) return false;  // No page overlay on this platform.
  find_in_page::TabFind& find = find_.Ensure(tab->id);
  if (find.open) {
    // Already open: Cmd+F puts the keys back in the field, text selected.
    UpdateFindBar(/*focus=*/true);
    return true;
  }
  const int seq = ++find_open_seq_;
  const int id = tab->id;
  CefRefPtr<VeyraWindow> self(this);
  devtools::Evaluate(tab->browser, kSelectionJs, /*user_gesture=*/false,
                     [self, id, seq](CefRefPtr<CefValue> value, const std::string&) {
                       const std::string selection = value && value->GetType() == VTYPE_STRING
                                                         ? value->GetString().ToString()
                                                         : std::string();
                       self->FinishOpenFindBar(id, seq, selection);
                     });
  CefPostDelayedTask(TID_UI, base::BindOnce(&VeyraWindow::FinishOpenFindBar, self, id, seq, std::string()),
                     kSelectionWaitMs);
  return true;
}

void VeyraWindow::FinishOpenFindBar(int tab_id, int seq, const std::string& selection) {
  if (seq != find_open_seq_ || closing_ || !find_bar_) return;
  ++find_open_seq_;  // The other path (the reply or the time-out) does nothing.
  Tab* tab = ActiveTab();
  if (!tab || tab->id != tab_id || !tab->browser) return;  // Another tab meanwhile.
  find_in_page::TabFind& find = find_.Ensure(tab_id);
  const std::string prefill = find_in_page::PrefillFromSelection(selection);
  if (!prefill.empty() && prefill != find.text) find_in_page::SetText(find, prefill);
  find.open = true;
  // The kept (or selected) text is searched again, so the counter and the
  // highlights are there right away.
  if (auto request = find_in_page::StepRequest(find, /*forward=*/true)) RunFind(tab, *request);
  UpdateFindBar(/*focus=*/true);
}

bool VeyraWindow::FindNextInActiveTab(bool forward) {
  Tab* tab = ActiveTab();
  if (!tab || !tab->browser) return false;
  if (!alloy_tabs_) {
    // Chrome-style tabs: Chromium's find bar (from the palette; no shortcut
    // is bound on Windows, Chromium has its own).
    static const int kNext = cef_id_for_command_id_name("IDC_FIND_NEXT");
    static const int kPrevious = cef_id_for_command_id_name("IDC_FIND_PREVIOUS");
    const int command = forward ? kNext : kPrevious;
    CefRefPtr<CefBrowserHost> host = tab->browser->GetHost();
    if (command <= 0 || !host->CanExecuteChromeCommand(command)) return false;
    host->ExecuteChromeCommand(command, CEF_WOD_CURRENT_TAB);
    return true;
  }
  find_in_page::TabFind* find = find_.Get(tab->id);
  // Nothing searched in this tab yet: Cmd+G opens the bar, like Cmd+F.
  if (!find || find->text.empty() || !find_bar_) return OpenFindBar();
  ++find_open_seq_;  // An open waiting for the selection is overtaken.
  find->open = true;
  if (auto request = find_in_page::StepRequest(*find, forward)) RunFind(tab, *request);
  UpdateFindBar(/*focus=*/false);
  return true;
}

void VeyraWindow::RunFind(Tab* tab, const find_in_page::Request& request) {
  if (!tab || !tab->browser || request.text.empty()) return;
  find_in_page::NoteSearch(find_.Ensure(tab->id), request.text);
  // CEF's |findNext| is Chromium's find_match (FindTabHelper::StartFinding):
  // true moves to a match, as Chrome's find bar does for every keystroke and
  // step. false would only count and highlight (no active match: "0/5").
  // Chromium starts a new session by itself when the text changed.
  tab->browser->GetHost()->Find(request.text, request.forward, /*matchCase=*/false, /*findNext=*/true);
}

void VeyraWindow::CloseFindBar(bool focus_page) {
  ++find_open_seq_;  // An open waiting for the selection is cancelled.
  Tab* tab = ActiveTab();
  find_in_page::TabFind* find = tab ? find_.Get(tab->id) : nullptr;
  if (find && find->open) {
    find->open = false;
    // Keeps the active match selected (Chrome's Esc), highlights go.
    if (!find->searched.empty() && tab->browser) tab->browser->GetHost()->StopFinding(false);
    find_in_page::ResetResults(*find);
  }
  // The page takes the keys before the bar's view hides (AppKit would pick
  // the next key view otherwise).
  if (focus_page) FocusActiveTab();
  if (find_bar_) find_bar_->Hide();
}

void VeyraWindow::OnFindBarClosed() {
  if (closing_) {
    CefPostTask(TID_UI, base::BindOnce(&VeyraWindow::RetryWindowClose, CefRefPtr<VeyraWindow>(this)));
  }
}

CefRect VeyraWindow::FindBarBoundsPx(const find_in_page::TabFind& find) {
  if (!tab_area_) return CefRect();
  CefRect area = ClientRectPx(tab_area_);
  int page_x = area.x - TabOverlayPx();
  // WS-001: in a split view, the bar of the focused pane.
  if (const CefRect pane = SplitActivePaneClientPx(); !pane.IsEmpty()) {
    area = pane;
    page_x = pane.x;
  }
  const float scale = DeviceScale();
  window::Rect match;
  if (!find.match.empty()) {
    // The active match comes in the page's DIP (view coordinates).
    auto px = [scale](int v) { return static_cast<int>(std::lround(v * scale)); };
    match = {page_x + px(find.match.x), area.y + px(find.match.y), px(find.match.width),
             px(find.match.height)};
  }
  const window::Rect bar =
      find_in_page::BarBounds({area.x, area.y, area.width, area.height}, scale, match);
  return CefRect(bar.x, bar.y, bar.width, bar.height);
}

namespace {

FindBar::Contents MakeContents(int tab_id, const find_in_page::TabFind& find, bool focus,
                               const std::string& theme, const FinishMarkup& finish) {
  FindBar::Contents c;
  c.tab_id = tab_id;
  c.text = find.text;
  c.counter = find_in_page::CounterText(find);
  c.warn = find_in_page::CounterWarns(find);
  c.focus = focus;
  c.theme = theme;
  c.finish = finish;
  return c;
}

}  // namespace

void VeyraWindow::UpdateFindBar(bool focus) {
  if (!find_bar_) return;
  Tab* tab = ActiveTab();
  const find_in_page::TabFind* find = tab ? find_.Get(tab->id) : nullptr;
  const CefRect bounds = find ? FindBarBoundsPx(*find) : CefRect();
  // No bar in page full screen (WIN-005), for a tab without a page, or
  // while the page area is too small for it.
  if (!find || !find->open || !tab->browser || tab->closing || page_fullscreen_tab_ || closing_ ||
      bounds.IsEmpty()) {
    if (find_bar_->shown()) find_bar_->Hide();
    return;
  }
  find_bar_->Show(bounds, MakeContents(tab->id, *find, focus, profile_->prefs().GetString("appearance.theme"),
                                       GetUiFinish(profile_->context())));
}

void VeyraWindow::PushFindResults(Tab* tab) {
  if (!find_bar_ || !tab || tab->id != active_tab_id_) return;
  const find_in_page::TabFind* find = find_.Get(tab->id);
  if (!find || !find->open || !find_bar_->shown()) return;
  const CefRect bounds = FindBarBoundsPx(*find);
  if (!bounds.IsEmpty()) find_bar_->SetBounds(bounds);  // Off the active match.
  find_bar_->Update(MakeContents(tab->id, *find, /*focus=*/false,
                                 profile_->prefs().GetString("appearance.theme"),
                                 GetUiFinish(profile_->context())));
}

void VeyraWindow::NoteFindNewPage(Tab* tab) {
  if (!tab) return;
  find_in_page::TabFind* find = find_.Get(tab->id);
  if (!find || find->searched.empty()) return;
  // Chrome keeps the bar open with its text and clears the count; Enter
  // searches the new page.
  find_in_page::ResetResults(*find);
  PushFindResults(tab);
}

void VeyraWindow::OnFindResult(CefRefPtr<CefBrowser> browser,
                               int identifier,
                               int count,
                               const CefRect& selection_rect,
                               int active_match_ordinal,
                               bool final_update) {
  Tab* tab = FindTabByBrowser(browser);
  if (!tab) return;
  find_in_page::TabFind* find = find_.Get(tab->id);
  if (!find) return;  // Chromium's own find bar (Chrome-style tabs).
  const window::Rect match{selection_rect.x, selection_rect.y, selection_rect.width, selection_rect.height};
  if (!find_in_page::ApplyResult(*find, identifier, count, active_match_ordinal, match)) return;
  VLOG(1) << "find result tab " << tab->id << " id=" << identifier << " " << find_in_page::CounterText(*find)
          << (final_update ? " final" : "");
  PushFindResults(tab);
}

std::string VeyraWindow::OnFindBarCommand(const std::string& cmd, CefRefPtr<CefDictionaryValue> args) {
  if (cmd == "findbar.close") {
    CloseFindBar(/*focus_page=*/true);
    return {};
  }
  if (cmd != "findbar.find") return "unknown command";
  if (args->GetType("tab") != VTYPE_INT || args->GetType("text") != VTYPE_STRING) {
    return "expected {tab, text, forward?, step?}";
  }
  Tab* tab = ActiveTab();
  // A late message from a bar that showed another tab: ignored.
  if (!tab || tab->id != args->GetInt("tab") || !tab->browser) return {};
  find_in_page::TabFind* find = find_.Get(tab->id);
  if (!find || !find->open) return {};
  const bool forward = args->GetType("forward") != VTYPE_BOOL || args->GetBool("forward");
  const bool step = args->GetType("step") == VTYPE_BOOL && args->GetBool("step");
  const std::string text = find_in_page::CleanText(args->GetString("text").ToString());
  if (text != find->text) {
    // Typing: a new search for the new text from the top (or nothing).
    if (find_in_page::SetText(*find, text)) {
      RunFind(tab, {find->text, forward});
    } else {
      tab->browser->GetHost()->StopFinding(true);  // Empty field: highlights go.
    }
  } else if (step) {
    // Enter / Shift+Enter, the arrow buttons.
    if (auto request = find_in_page::StepRequest(*find, forward)) RunFind(tab, *request);
  } else {
    return {};
  }
  PushFindResults(tab);
  return {};
}

bool VeyraWindow::OnFindBarKey(const CefKeyEvent& event, bool pre, bool* is_keyboard_shortcut) {
  if (closing_ || !window_) return false;
  return HandleShortcut(event, pre, is_keyboard_shortcut);
}

}  // namespace veyra
