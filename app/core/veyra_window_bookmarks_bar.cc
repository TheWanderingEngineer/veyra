// The bookmarks bar of a VeyraWindow (TB-004; kept out of veyra_window.cc).
//
// The bookmarks feature hands the "Bookmarks bar" folder's items to the
// profile (FeatureHost::SetBookmarksBar -> BrowserProfile::bookmarks_bar());
// every window of the profile shows them in a native row
// (app/core/bookmarks_bar_view.h) between the title strip and the tab area
// while the per-profile pref "bookmarks.showBar" is on (Ctrl/Cmd+Shift+B,
// the command palette, the settings page), except in full screen. The tab
// area shrinks by the bar's height; hit testing is unchanged (the bar is
// client area, the strip above it stays the caption).
//
// Favicons come from open tabs of normal windows (in memory only, by host):
// Veyra stores no favicons for bookmarks, so a bookmark shows its site's icon
// once a tab has loaded it, else a globe.
//
// Covers: TB-004, BMK-002

#include <cmath>
#include <map>

#include "app/core/bookmarks_bar_view.h"
#include "app/core/profile_hub.h"
#include "app/core/veyra_window.h"
#include "app/services/prefs/prefs.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra {
namespace {

constexpr size_t kMaxCachedFavicons = 256;
constexpr char kBookmarkManagerUrl[] = "veyra://bookmarks/";

// Host -> favicon (PNG data URL) per profile id. Process memory only.
std::map<std::string, std::string>& FaviconCache(int64_t profile_id) {
  // Never destroyed (plain strings, but keeps exit order simple).
  static auto* const caches = new std::map<int64_t, std::map<std::string, std::string>>();
  return (*caches)[profile_id];
}

void RememberFavicon(int64_t profile_id, const std::string& url, const std::string& favicon) {
  if (favicon.empty()) return;
  const std::string host = bookmarks_bar::HostOf(url);
  if (host.empty()) return;
  std::map<std::string, std::string>& cache = FaviconCache(profile_id);
  if (cache.size() >= kMaxCachedFavicons && !cache.count(host)) cache.erase(cache.begin());
  cache[host] = favicon;
}

// A bridge reply sink for commands the window itself sends to a feature.
class ReplyCallback : public CefMessageRouterBrowserSide::Callback {
 public:
  explicit ReplyCallback(std::function<void(bool, const std::string&)> done)
      : done_(std::move(done)) {}
  void Success(const CefString& response) override { Finish(true, response.ToString()); }
  void Success(const void* data, size_t size) override {
    Finish(true, std::string(static_cast<const char*>(data), size));
  }
  void Failure(int error_code, const CefString& error_message) override {
    Finish(false, std::to_string(error_code) + " " + error_message.ToString());
  }

 private:
  void Finish(bool ok, const std::string& reply) {
    if (!done_) return;
    auto done = std::move(done_);
    done_ = nullptr;
    done(ok, reply);
  }
  std::function<void(bool, const std::string&)> done_;
  IMPLEMENT_REFCOUNTING(ReplyCallback);
};

}  // namespace

void VeyraWindow::BuildBookmarksBar() {
  prefs::Prefs& prefs = profile_->prefs();
  // Owned by the bookmarks feature; registered here too so the window works
  // (and the shortcut toggles) even if the feature is missing.
  if (!prefs.IsRegistered(bookmarks_bar::kShowBarPref)) {
    prefs.Register(bookmarks_bar::kShowBarPref, false);
  }
  const int id = window_id_;
  const int64_t profile_id = profile_->id();
  BookmarksBarView::Callbacks callbacks;
  callbacks.open = [id](const std::string& url, BookmarksBarView::Open where) {
    VeyraWindow* w = VeyraWindow::FromId(id);
    if (!w || !w->window_ || w->closing_) return;
    using Open = BookmarksBarView::Open;
    switch (where) {
      case Open::kCurrentTab:
        if (w->active_tab_id_) {
          w->profile_->host().OpenUrl(url, OpenDisposition::kCurrentTab, w->active_tab_id_);
          w->FocusActiveTab();
        } else {
          w->NewTab(url, true);
        }
        break;
      case Open::kForegroundTab:
      case Open::kBackgroundTab:
        w->NewTab(url, where == Open::kForegroundTab);
        break;
      case Open::kNewWindow:
      case Open::kPrivateWindow: {
        // After the click (or menu) finished, like window.new. A new window
        // from a private window stays private (INC-001).
        const bool is_private = where == Open::kPrivateWindow || w->is_private_;
        CefPostTask(TID_UI, base::BindOnce(
                                [](std::string u, bool p, int64_t profile) {
                                  VeyraWindow::Create({u}, 0, p, profile);
                                },
                                url, is_private, w->profile_->id()));
        break;
      }
    }
  };
  callbacks.edit = [id](const bookmarks_bar::Item& item) {
    // The bookmark manager at the item's folder (veyra://bookmarks/#<id>).
    if (VeyraWindow* w = VeyraWindow::FromId(id); w && w->window_ && !w->closing_) {
      w->NewTab(std::string(kBookmarkManagerUrl) + "#" +
                    std::to_string(item.folder ? item.id : item.parent_id),
                true);
    }
  };
  callbacks.remove = [id](int64_t bookmark_id) {
    VeyraWindow* w = VeyraWindow::FromId(id);
    if (!w) return;
    CefRefPtr<CefListValue> ids = CefListValue::Create();
    ids->SetInt(0, static_cast<int>(bookmark_id));
    CefRefPtr<CefDictionaryValue> args = CefDictionaryValue::Create();
    args->SetList("ids", ids);
    w->RunFeatureCommand("bookmarks.remove", args, [](bool ok, const std::string& reply) {
      if (!ok) LOG(WARNING) << "bookmarks bar: delete failed: " << reply;
    });
  };
  callbacks.favicon = [profile_id](const std::string& url) {
    const std::map<std::string, std::string>& cache = FaviconCache(profile_id);
    const auto it = cache.find(bookmarks_bar::HostOf(url));
    return it == cache.end() ? std::string() : it->second;
  };
  bookmarks_bar_ = BookmarksBarView::Create(std::move(callbacks), is_private_);
  bookmarks_bar_->panel()->SetVisible(false);
  content_->AddChildView(bookmarks_bar_->panel());
  bookmarks_bar_->SetItems(profile_->bookmarks_bar());
  ApplyBookmarksBarVisibility();
}

bool VeyraWindow::BookmarksBarShown() const {
  return bookmarks_bar_ && bookmarks_bar_->panel()->IsVisible();
}

void VeyraWindow::ApplyBookmarksBarVisibility() {
  if (!bookmarks_bar_ || !content_) return;
  // WIN-007: focus mode hides it too (veyra_window_tabsplus.cc).
  const bool want = profile_->prefs().GetBool(bookmarks_bar::kShowBarPref) && !fullscreen_ && !focus_mode_ &&
                    !(window_ && window_->IsFullscreen());
  CefRefPtr<CefPanel> panel = bookmarks_bar_->panel();
  if (panel->IsVisible() == want) return;
  if (want) RefreshBookmarksBarIcons();
  panel->SetVisible(want);
  content_->Layout();
  OnTabAreaLayoutChanged();
}

void VeyraWindow::OnBookmarksBarChanged() {
  if (!bookmarks_bar_) return;
  bookmarks_bar_->SetItems(profile_->bookmarks_bar());
  if (BookmarksBarShown()) RefreshBookmarksBarIcons();
}

void VeyraWindow::RefreshBookmarksBarIcons() {
  if (!bookmarks_bar_) return;
  for (const TabInfo& tab : profile_->host().AllTabs()) {
    if (!tab.is_private) RememberFavicon(profile_->id(), tab.url, tab.favicon);
  }
  bookmarks_bar_->RefreshIcons();
}

void VeyraWindow::NoteFaviconForBookmarksBar(const std::string& url, const std::string& favicon) {
  // Private windows never feed the cache (nothing of theirs is kept).
  if (is_private_ || favicon.empty()) return;
  RememberFavicon(profile_->id(), url, favicon);
  for (VeyraWindow* w : LiveWindows()) {
    if (w->profile_ == profile_ && w->BookmarksBarShown()) w->bookmarks_bar_->RefreshIcons();
  }
}

bool VeyraWindow::ToggleBookmarksBar() {
  prefs::Prefs& prefs = profile_->prefs();
  if (!prefs.IsRegistered(bookmarks_bar::kShowBarPref)) return false;
  // The profile's prefs observer (WindowFeatureHost) applies it to every
  // window of the profile.
  prefs.Set(bookmarks_bar::kShowBarPref, !prefs.GetBool(bookmarks_bar::kShowBarPref));
  return true;
}

bool VeyraWindow::OnClientMouseUp(int button, const CefPoint& client_px) {
  if (!bookmarks_bar_ || !window_ || !BookmarksBarShown()) return false;
  const float s = DeviceScale();
  const CefRect client = window_->GetClientAreaBoundsInScreen();
  const CefPoint dip(client.x + static_cast<int>(std::floor(client_px.x / s)),
                     client.y + static_cast<int>(std::floor(client_px.y / s)));
  return bookmarks_bar_->OnMouseUp(button, dip);
}

void VeyraWindow::RunFeatureCommand(const std::string& cmd, CefRefPtr<CefDictionaryValue> args,
                                    std::function<void(bool ok, const std::string& reply)> done) {
  CEF_REQUIRE_UI_THREAD();
  Feature* feature = Features().FindForCommand(cmd);
  if (!feature) {
    if (done) done(false, "404 no feature for " + cmd);
    return;
  }
  BridgeRequest request;
  request.cmd = cmd;
  request.args = args ? args : CefDictionaryValue::Create();
  request.page_host = "ui";  // The window acts with the sidebar's rights.
  request.window_id = window_id_;
  request.is_private = is_private_;
  feature->HandleCommand(request, new ReplyCallback(std::move(done)));
}

}  // namespace veyra
