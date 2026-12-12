// "dashboard" feature (WRK-005; docs/bridge/dashboard.md): the web requests of the Dashboard page
// (veyra://dashboard/), which has no network access of its own (connect-src 'none'). The page asks the browser:
//   dashboard.fetch   a web page, JSON, a feed or a small picture from an address the user configured (or the fixed
//                     weather / currency / crypto services of those widgets);
//   dashboard.open    a web address in a new tab next to the dashboard;
//   dashboard.notify  a line in the window's notice bar when a watched value changed.
//
// Fetch rules (core/dashboard_fetch.h): http(s) only; no cookies or stored credentials are sent or saved
// (UR_FLAG_ALLOW_STORED_CREDENTIALS is never set), no HTTP disk cache, no Referer; redirects are followed by hand
// (at most 5, every hop checked again, none from a public site to a local address); Shields' filter lists apply to
// every hop as for a third-party request at the profile's level; replies are capped (2 MB text, 512 KB pictures)
// and time out after 15 s; text arrives as UTF-8, pictures as data: URLs after a check of their first bytes (no
// SVG). Answers are reused for 60 s (pictures for an hour), so a page cannot refresh faster than once a minute, and
// a dashboard may reach the network at most 30 times a minute (60 for pictures). Identical requests in flight are
// joined. Nothing is stored on disk and nothing about the requests is logged.

#include <algorithm>
#include <cctype>
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "app/core/internal_pages.h"
#include "app/features/dashboard/core/dashboard_fetch.h"
#include "app/features/feature.h"
#include "app/services/prefs/prefs.h"
#include "app/services/shields/filter_lists.h"
#include "app/services/shields/shields_service.h"
#include "include/base/cef_callback.h"
#include "include/cef_parser.h"
#include "include/cef_task.h"
#include "include/cef_urlrequest.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"
#include "veyra_build_config.h"

#if VEYRA_TEST_HOOKS
#include "include/cef_command_line.h"
#endif

namespace veyra {
namespace {

using dashboard::CachedReply;
using dashboard::FetchKind;

int64_t WallMs() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

// Shields sees the dashboard's requests as third-party requests of a page on this neutral site.
constexpr char kShieldsSource[] = "https://dashboard.veyra.invalid/";

std::string AcceptFor(FetchKind kind) {
  switch (kind) {
    case FetchKind::kText:
      return "text/html,application/xhtml+xml,text/plain;q=0.9,*/*;q=0.5";
    case FetchKind::kJson:
      return "application/json,text/plain;q=0.9,*/*;q=0.5";
    case FetchKind::kFeed:
      return "application/rss+xml,application/atom+xml,application/feed+json,application/xml;q=0.9,"
             "text/xml;q=0.9,text/html;q=0.8,*/*;q=0.5";
    case FetchKind::kImage:
      return "image/avif,image/webp,image/png,image/*;q=0.9";
  }
  return "*/*";
}

// True if |url| (checked by CheckFetchUrl, host |host|) names this device or the local network, as Veyra's own
// rules read the host and as Chromium will (CefParseURL: IDNA mapping such as full-width digits, numeric IPv4
// forms, IPv6 spelling). 2026-12-12 security audit S3.
bool IsLocalTarget(const std::string& url, const std::string& host) {
  if (dashboard::IsLocalHost(host)) return true;
  CefURLParts parts;
  if (!CefParseURL(url, parts)) return true;  // Chromium cannot read it: never treated as public.
  return dashboard::IsLocalHost(CefString(&parts.host).ToString());
}

class DashboardFeature;

// One request (all its redirect hops), shared by every page that asked for the same thing meanwhile.
struct Job {
  FetchKind kind = FetchKind::kText;
  std::string key;
  std::string url;          // The current hop.
  bool start_local = false;  // The address the page gave is on this device / the local network.
  int hops = 0;
  bool is_private = false;
  bool done = false;
  std::vector<BridgeCallback> waiters;
  CefRefPtr<CefURLRequest> request;
};

class HopClient : public CefURLRequestClient {
 public:
  using Done = std::function<void(int status, std::string content_type, std::string location, std::string body,
                                  bool too_large, bool network_ok, int network_error)>;
  HopClient(size_t max_bytes, Done done) : max_bytes_(max_bytes), done_(std::move(done)) {}

  void OnRequestComplete(CefRefPtr<CefURLRequest> request) override {
    CefRefPtr<CefResponse> response = request->GetResponse();
    const int status = response ? response->GetStatus() : 0;
    std::string type = response ? response->GetMimeType().ToString() : std::string();
    const std::string header_type = response ? response->GetHeaderByName("Content-Type").ToString() : std::string();
    if (!header_type.empty()) type = header_type;
    const std::string location = response ? response->GetHeaderByName("Location").ToString() : std::string();
    if (Done d = std::move(done_)) {
      d(status, std::move(type), location, std::move(body_), too_large_, request->GetRequestStatus() == UR_SUCCESS,
        static_cast<int>(request->GetRequestError()));
    }
  }
  void OnUploadProgress(CefRefPtr<CefURLRequest>, int64_t, int64_t) override {}
  void OnDownloadProgress(CefRefPtr<CefURLRequest>, int64_t, int64_t) override {}
  void OnDownloadData(CefRefPtr<CefURLRequest> request, const void* data, size_t length) override {
    if (too_large_) return;
    if (body_.size() + length > max_bytes_) {
      too_large_ = true;
      body_.clear();
      request->Cancel();
      return;
    }
    body_.append(static_cast<const char*>(data), length);
  }
  bool GetAuthCredentials(bool, const CefString&, int, const CefString&, const CefString&,
                          CefRefPtr<CefAuthCallback>) override {
    return false;  // Never answer a login prompt.
  }

 private:
  size_t max_bytes_;
  std::string body_;
  bool too_large_ = false;
  Done done_;
  IMPLEMENT_REFCOUNTING(HopClient);
};

class DashboardFeature : public Feature {
 public:
  std::string_view name() const override { return "dashboard"; }

  void Start(FeatureHost& host) override {
    host_ = &host;
#if VEYRA_TEST_HOOKS
    // e2e (tests/workspace/dashboard_e2e.ps1): answers are reused for 1 s instead of 60 s, so a change on the
    // fixture server shows within the test.
    if (CefCommandLine::GetGlobalCommandLine()->HasSwitch("veyra-test-dashboard-fast")) reuse_ms_ = 1000;
#endif
  }

  void Shutdown() override {
    *alive_ = false;
    for (auto& [key, job] : jobs_) {
      job->done = true;
      if (job->request) job->request->Cancel();
      for (BridgeCallback& cb : job->waiters) ReplyError(cb, 503, "the browser is closing");
    }
    jobs_.clear();
    cache_.Clear();
    host_ = nullptr;
  }

  bool AllowCommandFromPage(std::string_view page_host, std::string_view cmd) const override {
    return page_host == "dashboard" &&
           (cmd == "dashboard.fetch" || cmd == "dashboard.open" || cmd == "dashboard.notify");
  }

  void HandleCommand(const BridgeRequest& request, BridgeCallback callback) override {
    CEF_REQUIRE_UI_THREAD();
    if (!host_) return ReplyError(callback, 503, "not available");
    // Only the Dashboard page (veyra://dashboard/) uses these; the sidebar (which may call any feature command)
    // and other pages may not fetch through them.
    if (request.page_host != "dashboard") return ReplyError(callback, 403, "only the Dashboard page may use this");
    const CefRefPtr<CefDictionaryValue>& args = request.args;
    if (request.cmd == "dashboard.fetch") return Fetch(request, callback);
    if (request.cmd == "dashboard.open") {
      const dashboard::UrlCheck u = dashboard::CheckFetchUrl(String(args, "url", dashboard::kMaxUrlBytes + 64));
      if (!u.ok) return ReplyError(callback, 400, u.error);
      const bool background = args->GetType("background") == VTYPE_BOOL && args->GetBool("background");
      host_->OpenUrl(u.url, background ? OpenDisposition::kBackgroundTab : OpenDisposition::kForegroundTab,
                     request.tab_id);
      return ReplyOk(callback);
    }
    if (request.cmd == "dashboard.notify") return Notify(request, callback);
    ReplyError(callback, 404, "unknown command");
  }

 private:
  static std::string String(const CefRefPtr<CefDictionaryValue>& args, const char* key, size_t max) {
    if (args->GetType(key) != VTYPE_STRING) return {};
    std::string v = args->GetString(key).ToString();
    if (v.size() > max) v.clear();
    return v;
  }

  // The dashboard the request comes from (its document id, else its tab).
  std::string DashboardKey(const BridgeRequest& request) const {
    for (const TabInfo& t : host_->AllTabs()) {
      if (t.tab_id != request.tab_id) continue;
      const std::string id = dashboard::DashboardIdFromUrl(t.url);
      if (!id.empty()) return id;
    }
    return "tab:" + std::to_string(request.tab_id);
  }

  shields::Level ShieldsLevel() const {
    if (!host_->Prefs().IsRegistered("shields.level")) return shields::Level::kStandard;
    return shields::ParseLevel(host_->Prefs().GetString("shields.level")).value_or(shields::Level::kStandard);
  }

  void Fetch(const BridgeRequest& request, BridgeCallback callback) {
    const CefRefPtr<CefDictionaryValue>& args = request.args;
    const std::optional<FetchKind> kind = dashboard::ParseFetchKind(String(request.args, "kind", 16));
    if (!kind) return ReplyError(callback, 400, "bad kind");
    const dashboard::UrlCheck u = dashboard::CheckFetchUrl(String(args, "url", dashboard::kMaxUrlBytes + 64));
    if (!u.ok) return ReplyError(callback, 400, u.error);
    const int64_t now = WallMs();
    const int64_t reuse = *kind == FetchKind::kImage ? std::max(reuse_ms_, dashboard::kImageReuseMs) : reuse_ms_;
    // Private windows fetch through their own context: never share replies or jobs with normal windows
    // (security audit 2026-12-12, S12).
    const std::string key = dashboard::ReplyCache::Key(*kind, u.url) + (request.is_private ? " private" : "");
    if (const CachedReply* hit = cache_.Get(key, now, reuse)) return ReplyWith(callback, *hit, true, reuse);
    if (auto it = jobs_.find(key); it != jobs_.end()) {
      it->second->waiters.push_back(callback);
      return;
    }
    const std::string budget_key = DashboardKey(request) + (*kind == FetchKind::kImage ? " image" : "");
    dashboard::RateLimiter& limiter = *kind == FetchKind::kImage ? image_limiter_ : limiter_;
    if (!limiter.Allow(budget_key, now)) {
      const int64_t wait_s = (limiter.RetryAfterMs(budget_key, now) + 999) / 1000;
      return ReplyError(callback, 429,
                        "this dashboard asked too often; trying again in " + std::to_string(wait_s) + " s");
    }
    auto job = std::make_shared<Job>();
    job->kind = *kind;
    job->key = key;
    job->url = u.url;
    job->start_local = IsLocalTarget(u.url, u.host);
    job->is_private = request.is_private;
    job->waiters.push_back(callback);
    jobs_[key] = job;
    std::weak_ptr<Job> weak = job;
    std::weak_ptr<bool> alive = alive_;
    CefPostDelayedTask(TID_UI,
                       base::BindOnce(
                           [](std::weak_ptr<bool> alive, DashboardFeature* self, std::weak_ptr<Job> weak) {
                             std::shared_ptr<Job> j = weak.lock();
                             if (alive.expired() || !*alive.lock() || !j || j->done) return;
                             // Finish marks the job done before it cancels the request: the cancel's own
                             // completion (a network error) is then ignored.
                             self->Finish(j, 504, "the site did not answer within 15 s", nullptr);
                           },
                           alive, this, weak),
                       dashboard::kTimeoutMs);
    StartHop(job);
  }

  void StartHop(const std::shared_ptr<Job>& job) {
    // Shields: the filter lists, as for a third-party request of a page.
    const shields::Level level = ShieldsLevel();
    if (level != shields::Level::kOff && shields::ShieldsService::Get().initialized()) {
      const shields::Decision d = shields::ShieldsService::Get().Check(
          job->url, kShieldsSource, job->kind == FetchKind::kImage ? "image" : "xmlhttprequest", level);
      if (d.block) return Finish(job, 403, "blocked by Shields (a filter list blocks this address)", nullptr);
      if (!d.rewritten.empty()) job->url = d.rewritten;
    }
    CefRefPtr<CefRequest> req = CefRequest::Create();
    req->SetURL(job->url);
    req->SetMethod("GET");
    CefRequest::HeaderMap headers;
    headers.emplace("Accept", AcceptFor(job->kind));
    req->SetHeaderMap(headers);
    // No cookies / stored credentials (no UR_FLAG_ALLOW_STORED_CREDENTIALS), no disk cache, redirects by hand.
    req->SetFlags(UR_FLAG_DISABLE_CACHE | UR_FLAG_STOP_ON_REDIRECT | UR_FLAG_NO_RETRY_ON_5XX);
    std::weak_ptr<Job> weak = job;
    std::weak_ptr<bool> alive = alive_;
    DashboardFeature* self = this;
    const size_t cap = job->kind == FetchKind::kImage ? dashboard::kMaxImageBytes : dashboard::kMaxTextBytes;
    CefRefPtr<HopClient> client = new HopClient(
        cap, [alive, self, weak](int status, std::string type, std::string location, std::string body,
                                 bool too_large, bool network_ok, int network_error) {
          std::shared_ptr<Job> j = weak.lock();
          if (alive.expired() || !*alive.lock() || !j || j->done) return;
          j->request = nullptr;
          self->OnHop(j, status, type, location, std::move(body), too_large, network_ok, network_error);
        });
    CefRefPtr<CefRequestContext> context =
        job->is_private && host_->PrivateRequestContext() ? host_->PrivateRequestContext() : host_->RequestContext();
    job->request = CefURLRequest::Create(req, client, context);
    if (!job->request) Finish(job, 502, "the request could not start", nullptr);
  }

  void OnHop(const std::shared_ptr<Job>& job, int status, const std::string& type, const std::string& location,
             std::string body, bool too_large, bool network_ok, int network_error) {
    if (too_large) {
      return Finish(job, 413,
                    job->kind == FetchKind::kImage ? "the picture is larger than 512 KB"
                                                   : "the page is larger than 2 MB",
                    nullptr);
    }
    if (status >= 300 && status < 400 && status != 304) {
      if (location.empty()) return Finish(job, 502, "the site redirected without an address", nullptr);
      if (++job->hops > dashboard::kMaxRedirects) return Finish(job, 508, "too many redirects", nullptr);
      const dashboard::UrlCheck next = dashboard::CheckFetchUrl(dashboard::ResolveUrl(job->url, location));
      if (!next.ok) return Finish(job, 403, "the site redirected to an address that is not fetched", nullptr);
      if (!job->start_local && IsLocalTarget(next.url, next.host)) {
        return Finish(job, 403, "the site redirected to a local address", nullptr);
      }
      job->url = next.url;
      return StartHop(job);
    }
    if (!network_ok || status == 0) {
      return Finish(job, 502, "network error " + std::to_string(network_error) + " (offline or site unreachable)",
                    nullptr);
    }
    if (status < 200 || status >= 300) {
      return Finish(job, 502, "the site answered " + std::to_string(status), nullptr);
    }
    const std::string mime = dashboard::MimeType(type);
    if (!dashboard::IsAcceptedType(job->kind, mime)) {
      return Finish(job, 415,
                    job->kind == FetchKind::kImage ? "not a picture" : "not a web page or text (" + mime + ")",
                    nullptr);
    }
    CachedReply reply;
    reply.status = status;
    reply.url = job->url;
    reply.fetched_ms = WallMs();
    if (job->kind == FetchKind::kImage) {
      const std::string sniffed = dashboard::SniffImage(body);
      if (sniffed.empty()) return Finish(job, 415, "not a picture", nullptr);
      reply.content_type = sniffed;
      reply.body = "data:" + sniffed + ";base64," +
                   CefBase64Encode(body.data(), body.size()).ToString();
    } else {
      if (dashboard::LooksBinary(body)) return Finish(job, 415, "not a web page or text", nullptr);
      reply.content_type = mime;
      reply.body = dashboard::ToUtf8(body, dashboard::Charset(type));
    }
    cache_.Put(job->key, reply);
    Finish(job, 0, std::string(), &reply);
  }

  void Finish(const std::shared_ptr<Job>& job, int code, const std::string& error, const CachedReply* reply) {
    if (job->done) return;
    job->done = true;
    if (job->request) {
      job->request->Cancel();
      job->request = nullptr;
    }
    const int64_t reuse = job->kind == FetchKind::kImage ? std::max(reuse_ms_, dashboard::kImageReuseMs) : reuse_ms_;
    for (BridgeCallback& cb : job->waiters) {
      if (reply) {
        ReplyWith(cb, *reply, false, reuse);
      } else {
        ReplyError(cb, code, error);
      }
    }
    job->waiters.clear();
    jobs_.erase(job->key);
  }

  static void ReplyWith(BridgeCallback callback, const CachedReply& r, bool cached, int64_t reuse) {
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetInt("status", r.status);
    d->SetString("url", r.url);
    d->SetString("type", r.content_type);
    d->SetString("body", r.body);
    d->SetDouble("fetchedMs", static_cast<double>(r.fetched_ms));
    d->SetDouble("nextMs", static_cast<double>(r.fetched_ms + reuse));
    d->SetBool("cached", cached);
    ReplyDictionary(callback, d);
  }

  // A line in the notice bar ("Dashboard · Price: 18.99 (was 21.50)") with "Show", which brings the dashboard's
  // tab to the front. At most 12 an hour per dashboard; never from private windows.
  void Notify(const BridgeRequest& request, BridgeCallback callback) {
    if (request.is_private) return ReplyError(callback, 403, "no notifications from private windows");
    const std::string title = dashboard::OneLine(String(request.args, "title", 1024), 80);
    const std::string text = dashboard::OneLine(String(request.args, "text", 4096), 200);
    if (title.empty() && text.empty()) return ReplyError(callback, 400, "nothing to say");
    const std::string key = DashboardKey(request);
    const int64_t now = WallMs();
    if (!notify_limiter_.Allow(key, now)) return ReplyError(callback, 429, "too many notifications");
    std::string widget = String(request.args, "widget", 32);
    for (char& c : widget) {
      if (!std::isalnum(static_cast<unsigned char>(c))) c = '_';
    }
    Notice notice;
    notice.id = "dashboard." + key + "." + widget;
    notice.text = "Dashboard \xC2\xB7 " + (title.empty() ? text : (text.empty() ? title : title + ": " + text));
    const int tab_id = request.tab_id;
    std::weak_ptr<bool> alive = alive_;
    DashboardFeature* self = this;
    notice.actions.push_back({"Show", [alive, self, tab_id] {
                                if (!alive.expired() && *alive.lock() && self->host_) self->host_->ActivateTab(tab_id);
                              }});
    if (!host_->ShowNotice(notice)) return ReplyError(callback, 409, "no window to show it in");
    ReplyOk(callback);
  }

  FeatureHost* host_ = nullptr;
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
  int64_t reuse_ms_ = dashboard::kMinRefreshMs;
  dashboard::ReplyCache cache_;
  dashboard::RateLimiter limiter_{dashboard::kMaxFetchesPerMinute, 60 * 1000};
  dashboard::RateLimiter image_limiter_{dashboard::kMaxImageFetchesPerMinute, 60 * 1000};
  dashboard::RateLimiter notify_limiter_{12, 60 * 60 * 1000};
  std::map<std::string, std::shared_ptr<Job>> jobs_;
};

}  // namespace

VEYRA_REGISTER_FEATURE(DashboardFeature);

}  // namespace veyra
