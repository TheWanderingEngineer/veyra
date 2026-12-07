#include "app/features/shields/request_handler.h"

#include <algorithm>
#include <cstring>

#include "app/features/shields/core/popup_guard.h"
#include "app/features/shields/core/site_policy.h"
#include "app/features/shields/core/tracking_params.h"
#include "app/services/shields/shields_service.h"
#include "include/base/cef_logging.h"
#include "include/cef_parser.h"
#include "include/cef_request_context.h"
#include "veyra_build_config.h"

namespace veyra {
namespace {

using shields::Level;

bool StartsWith(const std::string& s, const char* prefix) {
  return s.rfind(prefix, 0) == 0;
}

// Host used for the custom blocklist: ws(s) URLs are treated like http(s).
std::string RequestHost(const std::string& url) {
  if (StartsWith(url, "ws://")) return shields::HostOfUrl("http://" + url.substr(5));
  if (StartsWith(url, "wss://")) return shields::HostOfUrl("https://" + url.substr(6));
  return shields::HostOfUrl(url);
}

// "data:<mime>;base64,<data>" -> mime + bytes.
bool DecodeDataUrl(const std::string& url, std::string* mime, std::string* body) {
  if (!StartsWith(url, "data:")) return false;
  const size_t comma = url.find(',');
  if (comma == std::string::npos) return false;
  std::string meta = url.substr(5, comma - 5);
  const bool base64 = meta.size() >= 7 && meta.compare(meta.size() - 7, 7, ";base64") == 0;
  if (base64) meta.resize(meta.size() - 7);
  *mime = meta.empty() ? "text/plain" : meta;
  const std::string payload = url.substr(comma + 1);
  if (!base64) {
    *body = payload;
    return true;
  }
  if (payload.empty()) {
    body->clear();
    return true;
  }
  CefRefPtr<CefBinaryValue> bin = CefBase64Decode(payload);
  if (!bin) return false;
  body->resize(bin->GetSize());
  if (!body->empty()) bin->GetData(body->data(), body->size(), 0);
  return true;
}

}  // namespace

// ------------------------------------------------------ static resources

StaticResourceHandler::StaticResourceHandler(std::string mime, std::string body,
                                             int status,
                                             CefResponse::HeaderMap extra_headers)
    : mime_(std::move(mime)),
      body_(std::move(body)),
      status_(status),
      headers_(std::move(extra_headers)) {}

bool StaticResourceHandler::Open(CefRefPtr<CefRequest> request, bool& handle_request,
                                 CefRefPtr<CefCallback> callback) {
  handle_request = true;
  return true;
}

void StaticResourceHandler::GetResponseHeaders(CefRefPtr<CefResponse> response,
                                               int64_t& response_length,
                                               CefString& redirect_url) {
  response->SetStatus(status_);
  response->SetStatusText(status_ == 200 ? "OK" : "Not Found");
  response->SetMimeType(mime_);
  CefResponse::HeaderMap headers = headers_;
  // Redirect resources replace cross-origin scripts/XHR: let CORS pass.
  headers.emplace("Access-Control-Allow-Origin", "*");
  headers.emplace("Cache-Control", "no-store");
  response->SetHeaderMap(headers);
  response_length = static_cast<int64_t>(body_.size());
}

bool StaticResourceHandler::Read(void* data_out, int bytes_to_read, int& bytes_read,
                                 CefRefPtr<CefResourceReadCallback> callback) {
  bytes_read = 0;
  if (offset_ >= body_.size()) return false;
  const size_t n = std::min(static_cast<size_t>(bytes_to_read), body_.size() - offset_);
  std::memcpy(data_out, body_.data() + offset_, n);
  offset_ += n;
  bytes_read = static_cast<int>(n);
  return true;
}

// ------------------------------------------------------- request handler

const char* ShieldsRequestType(cef_resource_type_t type) {
  switch (type) {
    case RT_MAIN_FRAME:
    case RT_NAVIGATION_PRELOAD_MAIN_FRAME:
      return "document";
    case RT_SUB_FRAME:
    case RT_NAVIGATION_PRELOAD_SUB_FRAME:
      return "sub_frame";
    case RT_STYLESHEET:
      return "stylesheet";
    case RT_SCRIPT:
    case RT_WORKER:
    case RT_SHARED_WORKER:
    case RT_SERVICE_WORKER:
      return "script";
    case RT_IMAGE:
    case RT_FAVICON:
      return "image";
    case RT_FONT_RESOURCE:
      return "font";
    case RT_OBJECT:
    case RT_PLUGIN_RESOURCE:
      return "object";
    case RT_MEDIA:
      return "media";
    case RT_XHR:
      return "xhr";
    case RT_PING:
      return "ping";
    case RT_CSP_REPORT:
      return "csp_report";
    case RT_PREFETCH:
    case RT_SUB_RESOURCE:
    default:
      return "other";
  }
}

ShieldsRequestHandler::ShieldsRequestHandler(std::shared_ptr<ShieldsState> state,
                                             bool test_mode)
    : state_(std::move(state)), test_mode_(test_mode) {}

bool ShieldsRequestHandler::IsPrivate(CefRefPtr<CefBrowser> browser) {
  const int id = browser->GetIdentifier();
  if (std::optional<bool> known = state_->KnownPrivate(id)) return *known;
  // Before the UI thread has seen the tab (its first navigation): private
  // windows use an in-memory (off-the-record) request context.
  bool is_private = false;
  if (CefRefPtr<CefBrowserHost> host = browser->GetHost()) {
    if (CefRefPtr<CefRequestContext> context = host->GetRequestContext()) {
      is_private = context->GetCachePath().empty();
    }
  }
  state_->SetPrivate(id, is_private);
  return is_private;
}

CefResourceRequestHandler::ReturnValue ShieldsRequestHandler::OnBeforeResourceLoad(
    CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
    CefRefPtr<CefRequest> request, CefRefPtr<CefCallback> callback) {
  if (!browser) return RV_CONTINUE;
  const std::string url = request->GetURL().ToString();
  const bool web = StartsWith(url, "http://") || StartsWith(url, "https://") ||
                   StartsWith(url, "ws://") || StartsWith(url, "wss://");
  if (!web) return RV_CONTINUE;
  const std::shared_ptr<const ShieldsPolicy> policy = state_->policy();
  const bool is_private = IsPrivate(browser);
  const int browser_id = browser->GetIdentifier();
  const cef_resource_type_t type = request->GetResourceType();

  // PRIV-013: Global Privacy Control on every request while enabled.
  if (policy->gpc) request->SetHeaderByName("Sec-GPC", "1", /*overwrite=*/true);

  if (type == RT_MAIN_FRAME) {
    // SEC-023 pop-up guard: a tab-under (the page sends itself to another
    // site right after opening, or trying to open, a new tab) is cancelled;
    // the page stays. Never typed, reloaded, back/forward or form loads.
    {
      int64_t until = 0;
      std::string clicked;
      state_->TabUnderGuard(browser_id, &until, &clicked);
      if (until > 0) {
        const unsigned tt = static_cast<unsigned>(request->GetTransitionType());
        const bool link = (tt & TT_SOURCE_MASK) == TT_LINK && !(tt & TT_FORWARD_BACK_FLAG);
        CefRefPtr<CefFrame> main = browser->GetMainFrame();
        const std::string page = main ? main->GetURL().ToString() : std::string();
        const std::string page_site = shields::SiteKeyForUrl(page);
        if (!page_site.empty() && policy->LevelFor(page_site, is_private) != Level::kOff &&
            !policy->PopupsAllowed(page_site) &&
            shields::IsTabUnder(url, page, clicked, until, shields::PopupClockMs(), link)) {
          if (test_mode_) LOG(WARNING) << "SHIELDSTEST io tab-under blocked " << url;
          LOG(INFO) << "shields: tab-under navigation cancelled";
          state_->IncrementPopups(browser_id);
          return RV_CANCEL;
        }
      }
    }
    // Never blocked (v1). PRIV-012: strip tracking parameters unless Shields
    // are off for the destination site.
    std::string final_url = url;
    const std::string site = shields::SiteKeyForUrl(url);
    const Level main_level = policy->LevelFor(site, is_private);
    if (policy->strip_params && main_level != Level::kOff) {
      if (std::optional<std::string> stripped = shields::StripTrackingParams(url)) {
        request->SetURL(*stripped);
        final_url = *stripped;
      }
    }
    // $removeparam rules apply to documents too (SHLD-008 v2).
    if (main_level != Level::kOff && !site.empty()) {
      std::string rewritten = shields::ShieldsService::Get()
                                  .Check(final_url, final_url, "document", main_level)
                                  .rewritten;
      if (policy->custom) {
        std::string custom_rewrite;
        policy->custom->CheckWithRewrite(rewritten.empty() ? final_url : rewritten,
                                         final_url, "document", &custom_rewrite);
        if (!custom_rewrite.empty()) rewritten = custom_rewrite;
      }
      if (!rewritten.empty() && rewritten != final_url) {
        if (test_mode_) LOG(WARNING) << "SHIELDSTEST io removeparam " << final_url << " -> " << rewritten;
        request->SetURL(rewritten);
        final_url = rewritten;
      }
    }
    state_->ResetCount(browser_id, final_url);
    if (test_mode_) LOG(WARNING) << "SHIELDSTEST io main-frame " << final_url;
    return RV_CONTINUE;
  }

  // The page the request belongs to decides the level (the tab's top-level
  // document; never the requesting frame, so ads in iframes of an allowed
  // site are not blocked either).
  CefRefPtr<CefFrame> main = browser->GetMainFrame();
  const std::string page_url = main ? main->GetURL().ToString() : std::string();
  const std::string site = shields::SiteKeyForUrl(page_url);
  if (site.empty()) return RV_CONTINUE;  // Internal pages, file:, data: ...
  const Level level = policy->LevelFor(site, is_private);
  if (level == Level::kOff) return RV_CONTINUE;

  // SHLD-011: custom blocklist, any party, any level but off.
  if (policy->Sites(is_private).IsBlockedHost(RequestHost(url))) {
    if (test_mode_) LOG(WARNING) << "SHIELDSTEST io blocked (custom) " << url;
    state_->Increment(browser_id);
    return RV_CANCEL;
  }
  // SHLD-007: the profile's own rules block any party (the user wrote them).
  std::string custom_rewrite;
  if (policy->custom) {
    const shields::MatchResult m =
        policy->custom->CheckWithRewrite(url, page_url, ShieldsRequestType(type), &custom_rewrite);
    if (m.block) {
      if (test_mode_) LOG(WARNING) << "SHIELDSTEST io blocked (custom rule) " << url;
      state_->Increment(browser_id);
      if (!m.redirect.empty()) {
        state_->PutRedirect(request->GetIdentifier(), m.redirect);
        return RV_CONTINUE;
      }
      return RV_CANCEL;
    }
  }
  // The user's own @@ exceptions beat the lists.
  if (policy->custom_allow &&
      policy->custom_allow->Check(url, page_url, ShieldsRequestType(type), false).exception) {
    if (!custom_rewrite.empty() && custom_rewrite != url) request->SetURL(custom_rewrite);
    return RV_CONTINUE;
  }
  shields::Decision d = shields::ShieldsService::Get().Check(
      url, page_url, ShieldsRequestType(type), level);
  if (d.rewritten.empty()) d.rewritten = custom_rewrite;
  if (test_mode_) {
    LOG(WARNING) << "SHIELDSTEST io " << (d.block ? "blocked " : "allowed ") << url
                 << " id=" << request->GetIdentifier() << " browser=" << browser_id
                 << (d.redirect.empty() ? "" : " (redirect)")
                 << (d.rewritten.empty() ? "" : " (removeparam)");
  }
  if (!d.block) {
    // $removeparam: load the URL without the removed parameters.
    if (!d.rewritten.empty() && d.rewritten != url) request->SetURL(d.rewritten);
    return RV_CONTINUE;
  }
  state_->Increment(browser_id);
  if (!d.redirect.empty()) {
    state_->PutRedirect(request->GetIdentifier(), d.redirect);
    return RV_CONTINUE;  // GetResourceHandler serves the resource.
  }
  return RV_CANCEL;
}

CefRefPtr<CefResourceHandler> ShieldsRequestHandler::GetResourceHandler(
    CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
    CefRefPtr<CefRequest> request) {
  if (std::optional<std::string> data = state_->TakeRedirect(request->GetIdentifier())) {
    std::string mime;
    std::string body;
    if (test_mode_) LOG(WARNING) << "SHIELDSTEST io serving redirect resource " << request->GetURL().ToString();
    if (DecodeDataUrl(*data, &mime, &body)) {
      return new StaticResourceHandler(mime, std::move(body));
    }
    return new StaticResourceHandler("text/plain", std::string());
  }
#if VEYRA_TEST_HOOKS
  if (test_mode_) return ShieldsTestResource(request);
#endif
  return nullptr;
}

void ShieldsRequestHandler::OnResourceRedirect(CefRefPtr<CefBrowser> browser,
                                               CefRefPtr<CefFrame> frame,
                                               CefRefPtr<CefRequest> request,
                                               CefRefPtr<CefResponse> response,
                                               CefString& new_url) {
  if (browser && request->GetResourceType() == RT_MAIN_FRAME) {
    state_->SetNavigationUrl(browser->GetIdentifier(), new_url.ToString());
  }
}

// ------------------------------------------------------ offline test site
#if VEYRA_TEST_HOOKS  // --veyra-shields-test (test builds only).

namespace {

constexpr char kTestPage[] = R"HTML(<!doctype html>
<meta charset="utf-8"><title>Shields test</title>
<div class="veyra-test-ad" id="ad">test ad</div>
<script>
const r = {};
function done(k, v) { r[k] = v ? 1 : 0; }
</script>
<img src="http://ads.custom-block.test/banner.gif" onload="done('custom', 0)" onerror="done('custom', 1)">
<script src="https://tracker.engine-rule.test/t.js" onload="done('engine', 0)" onerror="done('engine', 1)"></script>
<script src="https://cdn.redirect-rule.test/r.js" onload="done('redirect', 1)" onerror="done('redirect', 0)"></script>
<script src="http://site.shields.test/ads/fp.js" onload="done('firstparty', 1)" onerror="done('firstparty', 0)"></script>
<script src="http://site.shields.test/ok.js" onload="done('allowed', window.veyraOk === 1)" onerror="done('allowed', 0)"></script>
<script>
window.addEventListener('load', () => setTimeout(async () => {
  done('cosmetic', getComputedStyle(document.getElementById('ad')).display === 'none');
  done('gpcjs', navigator.globalPrivacyControl === true);
  try {
    const t = await (await fetch('/echo-gpc')).text();
    done('gpcheader', t === '1');
  } catch (e) { done('gpcheader', 0); }
  try {
    // Cross-origin: the added Sec-GPC header must not trigger a CORS
    // preflight (the test server answers no OPTIONS) or break the request.
    const t = await (await fetch('http://api.cors-check.test/echo-gpc', { mode: 'cors' })).text();
    done('gpccors', t === '1');
  } catch (e) { done('gpccors', 0); }
  done('strip', location.search === '?keep=1');
  document.title = 'SHIELDSTEST ' + Object.entries(r).map(([k, v]) => k + '=' + v).join(' ');
}, 1500));
</script>
)HTML";

}  // namespace

CefRefPtr<CefResourceHandler> ShieldsTestResource(CefRefPtr<CefRequest> request) {
  const std::string url = request->GetURL().ToString();
  if (url == "http://api.cors-check.test/echo-gpc") {
    if (request->GetMethod().ToString() != "GET") {
      LOG(WARNING) << "SHIELDSTEST unexpected " << request->GetMethod().ToString() << " " << url;
      return new StaticResourceHandler("text/plain", "", 404);
    }
    return new StaticResourceHandler("text/plain",
                                     request->GetHeaderByName("Sec-GPC").ToString());
  }
  if (!StartsWith(url, kShieldsTestOrigin)) return nullptr;
  std::string path = url.substr(std::strlen(kShieldsTestOrigin));
  path = path.substr(0, path.find_first_of("?#"));
  if (path.empty() || path == "/") return new StaticResourceHandler("text/html", kTestPage);
  if (path == "/ok.js") {
    return new StaticResourceHandler("application/javascript", "window.veyraOk = 1;\n");
  }
  if (path == "/ads/fp.js") {
    return new StaticResourceHandler("application/javascript", "/* first-party */\n");
  }
  if (path == "/echo-gpc") {
    return new StaticResourceHandler("text/plain",
                                     request->GetHeaderByName("Sec-GPC").ToString());
  }
  return new StaticResourceHandler("text/plain", "", 404);
}
#endif  // VEYRA_TEST_HOOKS

}  // namespace veyra
