// The notice bar of a VeyraWindow (app/core/notice_bar.h) and the hung-page
// handling that uses it.
//
// SES-006: Chromium's hang monitor reports a tab whose renderer has not
// handled input for 15 seconds (OnRenderProcessUnresponsive). Instead of
// Chrome's modal "Page unresponsive" dialog, the window shows a notice for
// that tab only (visible while the tab is active): "Wait" resets the timer
// (Chromium asks again if the page stays stuck), "Close page" terminates
// the renderer, after which the tab shows the crashed page (SES-004,
// veyra_window_errors.cc) with Reload. The rest of the browser keeps
// working meanwhile. The debug log names the tab id only, never its URL.
//
// App-wide notices (ShowAppNotice, SES-005: the GPU process keeps crashing,
// app/core/gpu_crashes.h) go to the most recently active window of any
// profile.
//
// SAFE-004 (app/features/clipguard): the window remembers which of its
// browsers last got the focus (OnGotFocus), so a copy made in Veyra can be
// told apart: a tab's page or Veyra's own sidebar. Tab notices may be amber
// or red (NoticeStyle); while one is shown its page may not go full screen
// over it (veyra_window_commands.cc OnFullscreenModeChange).
//
// Covers: SES-005, SES-006, REL-004, REL-005, REL-009 (feature notices), SAFE-004

#include <algorithm>

#include "app/core/veyra_window.h"
#include "include/base/cef_logging.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra {
namespace {

constexpr char kHungPrefix[] = "hung:";
constexpr size_t kMaxTitleChars = 60;

std::string HungNoticeText(const std::string& title) {
  if (title.empty()) return "This page isn't responding. Wait for it, or close it.";
  std::string short_title = title.substr(0, kMaxTitleChars);
  if (short_title.size() < title.size()) {
    // Never cut a UTF-8 sequence in half.
    while (!short_title.empty() && (static_cast<unsigned char>(short_title.back()) & 0xC0) == 0x80) {
      short_title.pop_back();
    }
    if (!short_title.empty()) short_title.pop_back();
    short_title += "\xE2\x80\xA6";  // Ellipsis.
  }
  return "\xE2\x80\x9C" + short_title + "\xE2\x80\x9D isn't responding. Wait for it, or close the page.";
}

}  // namespace

void VeyraWindow::ShowNotice(WindowNotice notice) {
  CEF_REQUIRE_UI_THREAD();
  if (closing_) return;
  notices_.erase(std::remove_if(notices_.begin(), notices_.end(),
                                [&](const WindowNotice& n) { return n.id == notice.id; }),
                 notices_.end());
  notices_.push_back(std::move(notice));
  UpdateNoticeBar();
}

// static
bool VeyraWindow::ShowAppNotice(const Notice& notice) {
  CEF_REQUIRE_UI_THREAD();
  VeyraWindow* best = nullptr;
  for (VeyraWindow* w : LiveWindows()) {
    if (!w->window_ || w->closing_) continue;
    if (!best || w->last_active_seq_ > best->last_active_seq_) best = w;
  }
  if (!best) return false;
  for (VeyraWindow* w : LiveWindows()) {
    if (w != best) w->HideNotice(notice.id);
  }
  best->ShowNotice({notice.id, notice.text, notice.actions, 0, notice.style});
  return true;
}

// static
void VeyraWindow::HideAppNotice(const std::string& id) {
  CEF_REQUIRE_UI_THREAD();
  for (VeyraWindow* w : LiveWindows()) w->HideNotice(id);
}

void VeyraWindow::HideNotice(const std::string& id) {
  const size_t before = notices_.size();
  notices_.erase(std::remove_if(notices_.begin(), notices_.end(),
                                [&](const WindowNotice& n) { return n.id == id; }),
                 notices_.end());
  if (notices_.size() != before) UpdateNoticeBar();
}

void VeyraWindow::UpdateNoticeBar() {
  if (!notice_bar_ || !content_) return;
  const WindowNotice* pick = nullptr;
  // None while a page is in full screen (it covers the whole screen); the
  // notice comes back when it leaves.
  for (auto it = notices_.rbegin(); it != notices_.rend() && !page_fullscreen_tab_; ++it) {
    if (it->tab_id == 0 || it->tab_id == active_tab_id_) {
      pick = &*it;
      break;
    }
  }
  if (!pick) {
    if (!notice_bar_->visible()) return;
    notice_bar_->Hide();
  } else {
    std::vector<std::string> labels;
    for (const NoticeAction& a : pick->actions) labels.push_back(a.label);
    if (notice_bar_->visible() && notice_bar_->id() == pick->id &&
        notice_bar_->text() == pick->text && notice_bar_->actions() == labels &&
        notice_bar_->style() == pick->style) {
      return;
    }
    notice_bar_->Show(pick->id, pick->text, labels, pick->style);
  }
  // The tab area grows or shrinks by the bar's height; the page follows.
  content_->Layout();
  OnTabAreaLayoutChanged();
}

void VeyraWindow::OnNoticeClicked(const std::string& id, int action) {
  auto it = std::find_if(notices_.begin(), notices_.end(),
                         [&](const WindowNotice& n) { return n.id == id; });
  if (it == notices_.end()) return;
  WindowNotice notice = *it;
  notices_.erase(it);
  UpdateNoticeBar();
  if (notice.id.rfind(kHungPrefix, 0) == 0) {
    // -1 (closed with the x) means "keep waiting" too.
    ResolveHungTab(notice.tab_id, action == 1);
    return;
  }
  if (action >= 0 && action < static_cast<int>(notice.actions.size()) &&
      notice.actions[action].run) {
    notice.actions[action].run();
  }
}

bool VeyraWindow::HasWarningNoticeFor(int tab_id) const {
  return tab_id && std::any_of(notices_.begin(), notices_.end(), [&](const WindowNotice& n) {
           return n.tab_id == tab_id && n.style != NoticeStyle::kCalm;
         });
}

void VeyraWindow::OnGotFocus(CefRefPtr<CefBrowser> browser) {
  // A tab moved to another window (TAB-002): that window's focus.
  if (VeyraWindow* owner = MovedTabOwner(browser)) return owner->OnGotFocus(browser);
  last_focused_browser_id_ = browser ? browser->GetIdentifier() : 0;
  OnSplitPaneFocused(browser);  // WS-001: a click into the other pane focuses it.
}

void VeyraWindow::ResolveHungTab(int tab_id, bool close_page) {
  Tab* tab = FindTabById(tab_id);
  if (!tab || !tab->hang_callback) return;
  CefRefPtr<CefUnresponsiveProcessCallback> callback = tab->hang_callback;
  tab->hang_callback = nullptr;
  LOG(WARNING) << "Tab " << tab_id << " unresponsive: "
               << (close_page ? "closing the page" : "waiting");
  if (close_page) {
    callback->Terminate();  // OnRenderProcessTerminated shows the crashed page.
  } else {
    callback->Wait();
  }
}

bool VeyraWindow::OnRenderProcessUnresponsive(
    CefRefPtr<CefBrowser> browser,
    CefRefPtr<CefUnresponsiveProcessCallback> callback) {
  if (VeyraWindow* owner = MovedTabOwner(browser)) {
    return owner->OnRenderProcessUnresponsive(browser, callback);
  }
  // The sidebar and other UI pages: keep waiting quietly (they have no
  // heavy scripts; Chromium's own dialog would only get in the way).
  if (IsUiBrowser(browser)) return true;
  Tab* tab = FindTabByBrowser(browser);
  if (!tab || tab->closing) return false;
  tab->hang_callback = callback;
  LOG(WARNING) << "Tab " << tab->id << " unresponsive: offering Wait / Close page";
  WindowNotice notice;
  notice.id = kHungPrefix + std::to_string(tab->id);
  notice.text = HungNoticeText(tab->title);
  notice.actions = {{"Wait", nullptr}, {"Close page", nullptr}};
  notice.tab_id = tab->id;
  ShowNotice(std::move(notice));
  return true;
}

void VeyraWindow::OnRenderProcessResponsive(CefRefPtr<CefBrowser> browser) {
  if (VeyraWindow* owner = MovedTabOwner(browser)) {
    return owner->OnRenderProcessResponsive(browser);
  }
  Tab* tab = FindTabByBrowser(browser);
  if (!tab) return;
  if (tab->hang_callback) LOG(WARNING) << "Tab " << tab->id << " is responsive again";
  tab->hang_callback = nullptr;
  HideNotice(kHungPrefix + std::to_string(tab->id));
}

}  // namespace veyra
