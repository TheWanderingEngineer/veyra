// "httpsonly" feature: "Always use secure connections" (SEC-020 HTTPS-Only; security audit 2026-12-12 S8(c)).
// Off by default (Settings > Privacy and security). When on, a tab's plain http:// main-frame navigation to a public
// host is held (Feature::InterceptMainFrameNavigation), its https:// address is asked once (HEAD, no cookies, no
// cache, redirects not followed): any answer -> the tab loads the https:// address; no answer within
// kProbeTimeoutMs or an error -> the tab shows veyra://insecure-site/ (ui/src/pages/insecure-site/). The decisions are
// in core/https_only.h (unit tested); why not Chromium's own HTTPS-First Mode: docs/design/https-only.md.
//
// Bridge (docs/bridge/httpsonly.md), veyra://insecure-site only:
//   httpsonly.allow {url}  "Continue to site": remembers url's host (this kind of window, this session, <= 24 h)
//   httpsonly.leave {}     "Go back" with nothing to go back to: the tab shows the new tab page
// The debug log never names URLs (private windows).

#include <chrono>
#include <cstdlib>
#include <map>
#include <memory>

#include "app/core/internal_pages.h"
#include "app/features/feature.h"
#include "app/features/httpsonly/core/https_only.h"
#include "app/services/prefs/prefs.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_command_line.h"
#include "include/cef_urlrequest.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"
#include "veyra_build_config.h"

namespace veyra {
namespace {

using namespace httpsonly;  // NOLINT: the feature's own core.

#if VEYRA_TEST_HOOKS
// --veyra-https-only-test=<http port>:<https port>: upgrades of URLs on <http port> go to <https port> (the local
// test server of tests/security/https_only_e2e.ps1 serves http and https on two ports).
constexpr char kTestSwitch[] = "veyra-https-only-test";
#endif

int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

void LoadInTab(CefRefPtr<CefBrowser> browser, const std::string& url) {
  // Never from inside OnBeforeBrowse: posted.
  CefPostTask(TID_UI, base::BindOnce(
                          [](CefRefPtr<CefBrowser> b, const std::string& u) {
                            if (!b || !b->IsValid()) return;
                            if (CefRefPtr<CefFrame> f = b->GetMainFrame()) f->LoadURL(u);
                          },
                          browser, url));
}

// The warning page for |http_url| (an over-long URL: the site's root).
std::string WarningFor(const std::string& http_url) {
  if (http_url.size() <= kMaxWarnUrl) return WarningPageUrl(http_url);
  UrlParts p;
  if (!ParseUrl(http_url, &p)) return WarningPageUrl("http://invalid/");
  const bool v6 = p.host.find(':') != std::string::npos;
  return WarningPageUrl("http://" + (v6 ? "[" + p.host + "]" : p.host) +
                        (p.port > 0 ? ":" + std::to_string(p.port) : std::string()) + "/");
}

// One held navigation: the https:// address being asked.
struct Probe {
  int browser_id = 0;
  CefRefPtr<CefBrowser> browser;
  std::string http_url;
  std::string https_url;
  std::string host;
  CefRefPtr<CefURLRequest> request;
  bool done = false;
};

struct State {
  FeatureHost* host = nullptr;
  Allowlist allowed;
  std::map<int, std::shared_ptr<Probe>> probes;  // browser id -> the tab's held navigation
  std::map<int, TabUpgrade> upgrades;            // browser id -> the tab's last upgrade (downgrade detection)
  // Tabs that show (or showed) the warning page: their browser, for "Go back" without history (private tabs
  // included, which FeatureHost::TabBrowser does not give).
  std::map<int, CefRefPtr<CefBrowser>> warned;
  int test_http_port = 0;
  int test_https_port = 0;
};

// Ends a held navigation without loading anything (superseded, tab closed, shutdown). Moving the request out also
// breaks the request -> client -> probe -> request cycle.
void Drop(Probe& probe) {
  probe.done = true;
  CefRefPtr<CefURLRequest> request = std::move(probe.request);
  if (request) request->Cancel();
}

void Finish(const std::weak_ptr<State>& weak_state, const std::shared_ptr<Probe>& probe, bool https_works,
            const char* why) {
  std::shared_ptr<State> state = weak_state.lock();
  if (!state || probe->done) return;
  probe->done = true;
  CefRefPtr<CefURLRequest> request = std::move(probe->request);
  if (request && !https_works) request->Cancel();
  auto it = state->probes.find(probe->browser_id);
  if (it == state->probes.end() || it->second != probe) return;  // Superseded by a newer navigation.
  state->probes.erase(it);
  if (!probe->browser || !probe->browser->IsValid()) return;
  if (https_works) {
    const int64_t now = NowMs();
    TabUpgrade& last = state->upgrades[probe->browser_id];
    const bool in_row = last.host == probe->host && now - last.at_ms <= kLoopWindowMs;
    last = TabUpgrade{probe->host, now, in_row ? last.count + 1 : 1};
    LoadInTab(probe->browser, probe->https_url);
  } else {
    LOG(WARNING) << "httpsonly: no secure connection (" << why << "): showing the warning page";
    state->warned[probe->browser_id] = probe->browser;
    LoadInTab(probe->browser, WarningFor(probe->http_url));
  }
}

class ProbeClient : public CefURLRequestClient {
 public:
  ProbeClient(std::weak_ptr<State> state, std::shared_ptr<Probe> probe)
      : state_(std::move(state)), probe_(std::move(probe)) {}

  void OnRequestComplete(CefRefPtr<CefURLRequest> request) override {
    // Any HTTP answer (a redirect too, which is not followed) means the site speaks https.
    CefRefPtr<CefResponse> response = request->GetResponse();
    const int status = response ? response->GetStatus() : 0;
    // The request is complete: never Cancel() it from its own completion (that crashed CEF on macOS).
    probe_->request = nullptr;
    Finish(state_, probe_, status > 0, status > 0 ? "ok" : "error");
  }
  void OnUploadProgress(CefRefPtr<CefURLRequest>, int64_t, int64_t) override {}
  void OnDownloadProgress(CefRefPtr<CefURLRequest>, int64_t, int64_t) override {}
  void OnDownloadData(CefRefPtr<CefURLRequest>, const void*, size_t) override {}
  bool GetAuthCredentials(bool, const CefString&, int, const CefString&, const CefString&,
                          CefRefPtr<CefAuthCallback>) override {
    return false;  // A 401 / 407 is an answer too (OnRequestComplete).
  }

 private:
  std::weak_ptr<State> state_;
  std::shared_ptr<Probe> probe_;
  IMPLEMENT_REFCOUNTING(ProbeClient);
};

class HttpsOnlyFeature : public Feature {
 public:
  std::string_view name() const override { return "httpsonly"; }

  void Start(FeatureHost& host) override {
    state_ = std::make_shared<State>();
    state_->host = &host;
    host.Prefs().Register(kPrefKey, false);
#if VEYRA_TEST_HOOKS
    CefRefPtr<CefCommandLine> cl = CefCommandLine::GetGlobalCommandLine();
    if (cl && cl->HasSwitch(kTestSwitch)) {
      const std::string v = cl->GetSwitchValue(kTestSwitch).ToString();
      const size_t colon = v.find(':');
      if (colon != std::string::npos) {
        state_->test_http_port = std::atoi(v.substr(0, colon).c_str());
        state_->test_https_port = std::atoi(v.substr(colon + 1).c_str());
      }
      LOG(WARNING) << "httpsonly: test ports " << state_->test_http_port << " -> " << state_->test_https_port;
    }
#endif
  }

  void Shutdown() override {
    if (!state_) return;
    for (auto& [id, probe] : state_->probes) Drop(*probe);
    state_.reset();
  }

  bool InterceptMainFrameNavigation(const TabInfo& tab, CefRefPtr<CefBrowser> browser, CefRefPtr<CefRequest> request,
                                    bool is_redirect) override {
    if (!state_ || !browser || !request) return false;
    const int id = browser->GetIdentifier();
    // Any navigation of the tab supersedes the one held before (the user went elsewhere meanwhile).
    if (auto it = state_->probes.find(id); it != state_->probes.end()) {
      std::shared_ptr<Probe> old = it->second;
      state_->probes.erase(it);
      Drop(*old);
    }
    if (!state_->host->Prefs().GetBool(kPrefKey)) return false;
    Navigation nav;
    nav.url = request->GetURL().ToString();
    nav.method = request->GetMethod().ToString();
    nav.is_redirect = is_redirect;
    nav.client_redirect = (static_cast<uint32_t>(request->GetTransitionType()) & TT_CLIENT_REDIRECT_FLAG) != 0;
    nav.is_private = tab.is_private;
    const int64_t now = NowMs();
    auto up = state_->upgrades.find(id);
    const Action action = Decide(nav, state_->allowed, up == state_->upgrades.end() ? TabUpgrade{} : up->second, now);
    if (action == Action::kAllow) return false;
    if (action == Action::kWarn) {
      LOG(WARNING) << "httpsonly: " << (nav.method == "GET" ? "downgrade to http" : "form sent over http")
                   << ": showing the warning page";
      state_->warned[id] = browser;
      LoadInTab(browser, WarningFor(nav.url));
      return true;
    }
    auto probe = std::make_shared<Probe>();
    probe->browser_id = id;
    probe->browser = browser;
    probe->http_url = nav.url;
    probe->https_url = UpgradeUrl(nav.url, state_->test_http_port, state_->test_https_port);
    UrlParts parts;
    ParseUrl(nav.url, &parts);
    probe->host = parts.host;
    state_->probes[id] = probe;
    StartProbe(probe, browser->GetHost()->GetRequestContext());
    return true;
  }

  void OnTabClosed(const TabInfo& info, bool window_closing) override {
    if (!state_) return;
    const int id = info.browser_id;
    if (auto it = state_->probes.find(id); it != state_->probes.end()) {
      Drop(*it->second);
      state_->probes.erase(it);
    }
    state_->upgrades.erase(id);
    state_->warned.erase(id);
    if (!info.is_private) return;
    // The last private window closed: its "Continue to site" choices go with it.
    for (const TabInfo& t : state_->host->AllTabs()) {
      if (t.is_private && t.tab_id != info.tab_id) return;
    }
    state_->allowed.ClearPrivate();
  }

  bool AllowCommandFromPage(std::string_view page_host, std::string_view cmd) const override {
    return page_host == kWarningPageHost && (cmd == "httpsonly.allow" || cmd == "httpsonly.leave");
  }

  void HandleCommand(const BridgeRequest& request, BridgeCallback callback) override {
    if (!state_) {
      ReplyError(callback, 503, "not running");
      return;
    }
    if (request.cmd == "httpsonly.allow") {
      const std::string url = request.args->GetString("url").ToString();
      UrlParts p;
      if (url.size() > kMaxWarnUrl || !ParseUrl(url, &p) || p.scheme != "http") {
        ReplyError(callback, 400, "url: expected an http:// URL");
        return;
      }
      state_->allowed.Allow(p.host, request.is_private, NowMs());
      LOG(WARNING) << "httpsonly: continuing to a site without a secure connection ("
                   << (request.is_private ? "private window" : "this session") << ")";
      ReplyOk(callback);
    } else if (request.cmd == "httpsonly.leave") {
      CefRefPtr<CefBrowser> browser;
      for (const TabInfo& t : state_->host->AllTabs()) {
        if (t.tab_id != request.tab_id) continue;
        if (auto it = state_->warned.find(t.browser_id); it != state_->warned.end()) browser = it->second;
      }
      if (!browser) {
        ReplyError(callback, 404, "no such tab");
        return;
      }
      LoadInTab(browser, kNewTabPageUrl);
      ReplyOk(callback);
    } else {
      ReplyError(callback, 404, "unknown command");
    }
  }

 private:
  void StartProbe(const std::shared_ptr<Probe>& probe, CefRefPtr<CefRequestContext> context) {
    std::weak_ptr<State> weak = state_;
    if (probe->https_url.empty()) {
      CefPostTask(TID_UI, base::BindOnce([](std::weak_ptr<State> w, std::shared_ptr<Probe> p) { Finish(w, p, false, "no https address"); },
                                         weak, probe));
      return;
    }
    CefRefPtr<CefRequest> req = CefRequest::Create();
    req->SetURL(probe->https_url);
    req->SetMethod("HEAD");
    // No cookies or stored credentials (UR_FLAG_ALLOW_STORED_CREDENTIALS not set), no cache, redirects not
    // followed: only "does this host answer over https?".
    req->SetFlags(UR_FLAG_DISABLE_CACHE | UR_FLAG_NO_RETRY_ON_5XX | UR_FLAG_STOP_ON_REDIRECT);
    probe->request = CefURLRequest::Create(req, new ProbeClient(weak, probe), context);
    if (!probe->request) {
      CefPostTask(TID_UI, base::BindOnce([](std::weak_ptr<State> w, std::shared_ptr<Probe> p) { Finish(w, p, false, "request refused"); },
                                         weak, probe));
      return;
    }
    CefPostDelayedTask(TID_UI,
                       base::BindOnce([](std::weak_ptr<State> w, std::shared_ptr<Probe> p) { Finish(w, p, false, "timeout"); },
                                      weak, probe),
                       kProbeTimeoutMs);
  }

  std::shared_ptr<State> state_;
};

}  // namespace

VEYRA_REGISTER_FEATURE(HttpsOnlyFeature);

}  // namespace veyra
