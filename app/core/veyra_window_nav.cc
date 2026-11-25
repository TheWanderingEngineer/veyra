// Back / Forward history menus of a VeyraWindow (PG-001; kept out of
// veyra_window.cc). The sidebar opens them with a right click or a press and
// hold on its Back / Forward button (ui/src/components/HistoryMenu.svelte):
//
//   nav.history {forward}           -> {entries: [{offset, url, display,
//                                       title, favicon}], sleeping}
//   nav.goToOffset {offset, url}    -> {ok}
//
// The list comes from CefBrowserHost::GetNavigationEntries (synchronous on the
// UI thread). The entry is checked against the URL the menu showed
// (tabs::ResolveNavJump), so a list that went stale while the menu was open
// never jumps somewhere else. Jumping:
//   - one step: GoBack() / GoForward();
//   - several steps: history.go(N) in the main frame, one traversal;
//   - if that starts nothing within a moment (script off, or a page that
//     replaced window.history): the DevTools protocol
//     (Page.navigateToHistoryEntry, Chromium's NavigationController::GoToIndex).
// DevTools is only the last resort: CEF never detaches its DevTools client
// from a tab once attached, and Chromium skips the "page not responding"
// notice for a tab with a debugger attached.
//
// Favicons: CEF's navigation entries carry none, so each tab remembers the
// icons of the pages it showed (a few dozen, in memory only).
//
// Sleeping and lazily restored tabs have no browser and no history (MEM-006,
// docs/KNOWN_GAPS.md #9): the list is empty with "sleeping": true.
//
// Covers: PG-001

#include <cstdlib>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "app/core/error_pages.h"
#include "app/core/tabs/nav_history.h"
#include "app/core/veyra_window.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_task.h"
#include "include/cef_devtools_message_observer.h"
#include "include/cef_parser.h"
#include "include/wrapper/cef_closure_task.h"

namespace veyra {
namespace {

// Favicons remembered per tab for its history menus.
constexpr size_t kMaxNavIcons = 32;

class EntryCollector : public CefNavigationEntryVisitor {
 public:
  bool Visit(CefRefPtr<CefNavigationEntry> entry, bool current, int index, int total) override {
    if (current) current_ = static_cast<int>(entries_.size());
    entries_.push_back({entry ? entry->GetURL().ToString() : std::string(),
                        entry ? entry->GetTitle().ToString() : std::string()});
    return true;
  }
  std::vector<tabs::NavEntry>& entries() { return entries_; }
  int current() const { return current_; }

 private:
  std::vector<tabs::NavEntry> entries_;
  int current_ = -1;
  IMPLEMENT_REFCOUNTING(EntryCollector);
};

// One DevTools protocol call on a tab; |done| gets the result (null on
// failure), on the UI thread, outside the observer callback.
class DevToolsOnce : public CefDevToolsMessageObserver {
 public:
  using Done = std::function<void(CefRefPtr<CefDictionaryValue>)>;
  static void Run(CefRefPtr<CefBrowser> browser, const std::string& method,
                  CefRefPtr<CefDictionaryValue> params, Done done) {
    CefRefPtr<DevToolsOnce> call = new DevToolsOnce(std::move(done));
    call->registration_ = browser->GetHost()->AddDevToolsMessageObserver(call);
    // Our own id, set before the call: methods the browser process answers
    // itself (Page.getNavigationHistory) report their result synchronously,
    // from inside ExecuteDevToolsMethod. High ids stay clear of CEF's own
    // counter (other callers on this tab pass 0).
    static int next_id = 0x5E000000;
    call->id_ = ++next_id;
    if (browser->GetHost()->ExecuteDevToolsMethod(call->id_, method, params) == 0) call->Finish(nullptr);
  }
  void OnDevToolsMethodResult(CefRefPtr<CefBrowser> browser, int message_id, bool success,
                              const void* result, size_t result_size) override {
    if (message_id != id_) return;
    CefRefPtr<CefDictionaryValue> dict;
    if (success && result && result_size > 0) {
      CefRefPtr<CefValue> v = CefParseJSON(result, result_size, JSON_PARSER_RFC);
      if (v && v->GetType() == VTYPE_DICTIONARY) dict = v->GetDictionary();
      if (!dict) dict = CefDictionaryValue::Create();  // Success without a body.
    }
    CefPostTask(TID_UI, base::BindOnce(
                            [](CefRefPtr<DevToolsOnce> self, CefRefPtr<CefDictionaryValue> d) {
                              self->Finish(d);
                            },
                            CefRefPtr<DevToolsOnce>(this), dict));
  }

 private:
  explicit DevToolsOnce(Done done) : done_(std::move(done)) {}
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
  IMPLEMENT_REFCOUNTING(DevToolsOnce);
};

std::string Json(CefRefPtr<CefDictionaryValue> dict) {
  CefRefPtr<CefValue> v = CefValue::Create();
  v->SetDictionary(dict);
  return CefWriteJSON(v, JSON_WRITER_DEFAULT).ToString();
}

// How long history.go(N) has to start a navigation before the DevTools fallback.
constexpr int64_t kHistoryGoGraceMs = 600;

// Last resort for nav.goToOffset (see the top of this file).
void JumpWithDevTools(CefRefPtr<CefBrowser> browser, int offset, const std::string& url,
                      CefRefPtr<CefMessageRouterBrowserSide::Callback> callback) {
  DevToolsOnce::Run(
      browser, "Page.getNavigationHistory", nullptr,
      [browser, offset, url, callback](CefRefPtr<CefDictionaryValue> history) {
        CefRefPtr<CefListValue> raw =
            history && history->GetType("entries") == VTYPE_LIST ? history->GetList("entries") : nullptr;
        if (!raw || history->GetType("currentIndex") != VTYPE_INT) {
          LOG(WARNING) << "nav.goToOffset: Page.getNavigationHistory failed";
          callback->Failure(500, "no navigation history");
          return;
        }
        std::vector<tabs::NavEntry> entries;
        std::vector<int> ids;
        for (size_t i = 0; i < raw->GetSize(); ++i) {
          CefRefPtr<CefDictionaryValue> e = raw->GetDictionary(i);
          entries.push_back({e && e->GetType("url") == VTYPE_STRING ? e->GetString("url").ToString() : "", ""});
          ids.push_back(e && e->GetType("id") == VTYPE_INT ? e->GetInt("id") : -1);
        }
        const auto target = tabs::ResolveNavJump(entries, history->GetInt("currentIndex"), offset, url);
        if (!target || ids[*target] < 0) {
          // No URLs in the log (private windows).
          LOG(WARNING) << "nav.goToOffset: entry not found (offset " << offset << ", "
                       << entries.size() << " entries, current " << history->GetInt("currentIndex") << ")";
          callback->Failure(409, "that page is no longer in the tab's history");
          return;
        }
        CefRefPtr<CefDictionaryValue> params = CefDictionaryValue::Create();
        params->SetInt("entryId", ids[*target]);
        DevToolsOnce::Run(browser, "Page.navigateToHistoryEntry", params,
                          [callback](CefRefPtr<CefDictionaryValue> result) {
                            if (result) {
                              callback->Success("{\"ok\":true}");
                            } else {
                              LOG(WARNING) << "nav.goToOffset: Page.navigateToHistoryEntry failed";
                              callback->Failure(500, "navigation failed");
                            }
                          });
      });
}

}  // namespace

void VeyraWindow::RememberNavIcon(Tab* tab) {
  if (!tab || tab->url.empty() || tab->favicon.empty()) return;
  auto& icons = tab->nav_icons;
  for (auto it = icons.begin(); it != icons.end(); ++it) {
    if (it->first == tab->url) {
      icons.erase(it);
      break;
    }
  }
  icons.emplace_back(tab->url, tab->favicon);
  if (icons.size() > kMaxNavIcons) icons.erase(icons.begin());
}

bool VeyraWindow::HandleNavHistoryCommand(const std::string& cmd,
                                          CefRefPtr<CefDictionaryValue> args,
                                          CefRefPtr<Callback> callback) {
  Tab* tab = ActiveTab();
  if (cmd == "nav.history") {
    if (args->HasKey("forward") && args->GetType("forward") != VTYPE_BOOL) {
      callback->Failure(400, "forward must be a boolean");
      return true;
    }
    const bool forward = args->GetType("forward") == VTYPE_BOOL && args->GetBool("forward");
    CefRefPtr<CefListValue> list = CefListValue::Create();
    if (tab && tab->browser) {
      CefRefPtr<EntryCollector> collector = new EntryCollector();
      tab->browser->GetHost()->GetNavigationEntries(collector, /*current_only=*/false);
      size_t i = 0;
      for (const tabs::NavStep& s : tabs::NavSteps(collector->entries(), collector->current(), forward)) {
        CefRefPtr<CefDictionaryValue> e = CefDictionaryValue::Create();
        e->SetInt("offset", s.offset);
        e->SetString("url", s.url);
        e->SetString("display", IsErrorPageUrl(s.url) ? ErrorPageDisplayUrl(s.url) : s.url);
        e->SetString("title", s.title.substr(0, 512));
        std::string icon;
        for (const auto& [url, data] : tab->nav_icons) {
          if (url == s.url) icon = data;
        }
        if (icon.empty()) {
          e->SetNull("favicon");
        } else {
          e->SetString("favicon", icon);
        }
        list->SetDictionary(i++, e);
      }
    }
    CefRefPtr<CefDictionaryValue> reply = CefDictionaryValue::Create();
    reply->SetList("entries", list);
    reply->SetBool("sleeping", tab && !tab->browser);
    callback->Success(Json(reply));
    return true;
  }

  // nav.goToOffset
  if (args->GetType("offset") != VTYPE_INT || args->GetInt("offset") == 0 ||
      std::abs(args->GetInt("offset")) > tabs::kNavMaxOffset || args->GetType("url") != VTYPE_STRING ||
      args->GetString("url").length() == 0 || args->GetString("url").length() > tabs::kNavMaxUrl) {
    LOG(WARNING) << "nav.goToOffset: bad arguments";
    callback->Failure(400, "expected {offset: non-zero integer, url: string}");
    return true;
  }
  if (!tab || !tab->browser) {
    callback->Failure(409, "the tab has no history");
    return true;
  }
  const int offset = args->GetInt("offset");
  const std::string url = args->GetString("url").ToString();
  CefRefPtr<CefBrowser> browser = tab->browser;
  CefRefPtr<EntryCollector> before = new EntryCollector();
  browser->GetHost()->GetNavigationEntries(before, /*current_only=*/false);
  if (!tabs::ResolveNavJump(before->entries(), before->current(), offset, url)) {
    callback->Failure(409, "that page is no longer in the tab's history");
    return true;
  }
  if (offset == -1) {
    browser->GoBack();
    callback->Success("{\"ok\":true}");
    return true;
  }
  if (offset == 1) {
    browser->GoForward();
    callback->Success("{\"ok\":true}");
    return true;
  }
  browser->GetMainFrame()->ExecuteJavaScript("history.go(" + std::to_string(offset) + ")", "", 0);
  const int start_index = before->current();
  CefPostDelayedTask(TID_UI,
                     base::BindOnce(
                         [](CefRefPtr<CefBrowser> b, int off, std::string u, int start,
                            CefRefPtr<Callback> cb) {
                           CefRefPtr<EntryCollector> now = new EntryCollector();
                           b->GetHost()->GetNavigationEntries(now, /*current_only=*/false);
                           if (b->IsLoading() || now->current() != start) {
                             cb->Success("{\"ok\":true}");
                             return;
                           }
                           JumpWithDevTools(b, off, u, cb);
                         },
                         browser, offset, url, start_index, callback),
                     kHistoryGoGraceMs);
  return true;
}

}  // namespace veyra
