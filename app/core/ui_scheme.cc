#include "app/core/ui_scheme.h"

#include "app/core/internal_pages.h"
#include "app/core/private_browsing.h"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <string_view>

#include "include/cef_parser.h"
#include "include/cef_path_util.h"
#include "include/cef_stream.h"
#include "include/wrapper/cef_helpers.h"
#include "include/wrapper/cef_stream_resource_handler.h"

namespace veyra {
namespace {

constexpr char kContentSecurityPolicy[] =
    "default-src 'self'; script-src 'self'; style-src 'self'; "
    "img-src 'self' data:; connect-src 'none'; object-src 'none'; "
    "base-uri 'none'; frame-ancestors 'none'; form-action 'none'";

// THM-013: the finish the pages of a request context are served with, by the
// context's cache path (the in-memory private context: ""). The map is only
// used on the UI thread; each factory keeps the state and reads it on the IO
// thread (under its lock). Never destroyed: factories can outlive statics.
struct FinishState {
  std::mutex lock;
  FinishMarkup markup;
};
using FinishFlag = std::shared_ptr<FinishState>;

FinishFlag FinishFlagFor(CefRefPtr<CefRequestContext> context) {
  CEF_REQUIRE_UI_THREAD();
  static auto* const flags = new std::map<std::string, FinishFlag>();
  if (!context) context = CefRequestContext::GetGlobalContext();
  FinishFlag& flag = (*flags)[context ? context->GetCachePath().ToString() : std::string()];
  if (!flag) flag = std::make_shared<FinishState>();
  return flag;
}

FinishMarkup ReadFinish(const FinishFlag& flag) {
  std::lock_guard<std::mutex> hold(flag->lock);
  return flag->markup;
}

std::string UiResourceRoot() {
  const std::string dir = AppResourceDir();
  return dir.empty() ? std::string() : dir + "/ui";
}

// Only plain relative asset paths are served: no traversal, no encoding,
// no drive letters or backslashes.
bool IsSafeRelativePath(std::string_view path) {
  if (path.empty() || path.size() > 256) return false;
  if (path.find("..") != std::string_view::npos) return false;
  if (path.front() == '/') return false;
  return std::all_of(path.begin(), path.end(), [](char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_' ||
           c == '/';
  });
}

// Veyra Vault (VAULT_SPEC 11.9): the vault page shows images and media from veyra://vault-file (decrypted by the
// browser), the sidebar the Stash thumbnails. Must match the <meta> CSP of ui/vite.config.ts.
constexpr char kVaultPageCsp[] =
    "default-src 'self'; script-src 'self'; style-src 'self'; "
    "img-src 'self' data: veyra://vault-file; media-src veyra://vault-file; connect-src 'none'; "
    "object-src 'none'; base-uri 'none'; frame-ancestors 'none'; form-action 'none'";
constexpr char kSidebarCsp[] =
    "default-src 'self'; script-src 'self'; style-src 'self'; "
    "img-src 'self' data: veyra://vault-file; connect-src 'none'; object-src 'none'; "
    "base-uri 'none'; frame-ancestors 'none'; form-action 'none'";

// The new tab page's live backgrounds (NTP-003): video and poster from veyra://livebg, the local cache
// (app/features/newtab/live_scheme.h); nothing remote. Must match the <meta> CSP of ui/vite.config.ts.
constexpr char kNewTabCsp[] =
    "default-src 'self'; script-src 'self'; style-src 'self'; "
    "img-src 'self' data: veyra://livebg; media-src veyra://livebg; connect-src 'none'; "
    "object-src 'none'; base-uri 'none'; frame-ancestors 'none'; form-action 'none'";

// The reader view (PG-006): the article's images from the web (https only); nothing else remote, no scripts but
// Veyra's own. Must match the <meta> CSP of ui/vite.config.ts.
constexpr char kReaderCsp[] =
    "default-src 'self'; script-src 'self'; style-src 'self'; "
    "img-src 'self' data: https:; connect-src 'none'; "
    "object-src 'none'; base-uri 'none'; frame-ancestors 'none'; form-action 'none'";

// The workspace tab pages (WRK-001..006): the strict policy. One place to widen it for them if a page needs to
// (it must match cspFor in ui/vite.config.ts).
constexpr char kWorkspaceCsp[] =
    "default-src 'self'; script-src 'self'; style-src 'self'; "
    "img-src 'self' data:; connect-src 'none'; object-src 'none'; "
    "base-uri 'none'; frame-ancestors 'none'; form-action 'none'";

const char* CspFor(const std::string& host) {
  if (IsWorkspaceHost(host)) return kWorkspaceCsp;
  if (host == "reader") return kReaderCsp;
  if (host == "vault") return kVaultPageCsp;
  if (host == "newtab") return kNewTabCsp;
  if (host == kUiHost) return kSidebarCsp;
  return kContentSecurityPolicy;
}

CefRefPtr<CefResourceHandler> MakeResponse(int status,
                                           const std::string& status_text,
                                           const std::string& mime,
                                           CefRefPtr<CefStreamReader> stream,
                                           const char* csp = kContentSecurityPolicy) {
  CefResponse::HeaderMap headers;
  headers.insert({"Content-Security-Policy", csp});
  headers.insert({"X-Content-Type-Options", "nosniff"});
  headers.insert({"Cache-Control", "no-store"});
  return new CefStreamResourceHandler(status, status_text, mime, headers,
                                      stream);
}

CefRefPtr<CefResourceHandler> NotFound() {
  static constexpr char kBody[] = "Not found";
  return MakeResponse(
      404, "Not Found", "text/plain",
      CefStreamReader::CreateForData(const_cast<char*>(kBody),
                                     sizeof(kBody) - 1));
}

// Serves an in-memory string (HTML rewritten for private windows).
class StringReadHandler : public CefReadHandler {
 public:
  explicit StringReadHandler(std::string data) : data_(std::move(data)) {}
  size_t Read(void* ptr, size_t size, size_t n) override {
    if (size == 0) return 0;
    const size_t count = std::min(n, (data_.size() - offset_) / size);
    std::copy_n(data_.data() + offset_, count * size, static_cast<char*>(ptr));
    offset_ += count * size;
    return count;
  }
  int Seek(int64_t offset, int whence) override {
    int64_t base = 0;
    if (whence == SEEK_CUR) {
      base = static_cast<int64_t>(offset_);
    } else if (whence == SEEK_END) {
      base = static_cast<int64_t>(data_.size());
    } else if (whence != SEEK_SET) {
      return -1;
    }
    const int64_t target = base + offset;
    if (target < 0 || target > static_cast<int64_t>(data_.size())) return -1;
    offset_ = static_cast<size_t>(target);
    return 0;
  }
  int64_t Tell() override { return static_cast<int64_t>(offset_); }
  int Eof() override { return offset_ >= data_.size() ? 1 : 0; }
  bool MayBlock() override { return false; }

 private:
  const std::string data_;
  size_t offset_ = 0;
  IMPLEMENT_REFCOUNTING(StringReadHandler);
};

// The CEF-free transition constants in internal_pages.h must match CEF.
static_assert(kTransitionLink == TT_LINK && kTransitionExplicit == TT_EXPLICIT &&
              kTransitionAutoSubframe == TT_AUTO_SUBFRAME &&
              kTransitionManualSubframe == TT_MANUAL_SUBFRAME &&
              kTransitionFormSubmit == TT_FORM_SUBMIT &&
              kTransitionReload == TT_RELOAD &&
              kTransitionSourceMask == TT_SOURCE_MASK &&
              kTransitionForwardBackFlag == TT_FORWARD_BACK_FLAG &&
              kTransitionClientRedirectFlag == TT_CLIENT_REDIRECT_FLAG);

// Serves one veyra://<host>/ origin from the ui bundle. The sidebar host
// ("ui") may load any safe relative path; a tab page host only its own
// <host>.html and the shared assets (InternalPageFile).
class UiSchemeHandlerFactory : public CefSchemeHandlerFactory {
 public:
  UiSchemeHandlerFactory(std::string root, std::string host, bool mark_private,
                         FinishFlag finish)
      : root_(std::move(root)),
        host_(std::move(host)),
        mark_private_(mark_private),
        finish_(std::move(finish)) {}

  CefRefPtr<CefResourceHandler> Create(CefRefPtr<CefBrowser> browser,
                                       CefRefPtr<CefFrame> frame,
                                       const CefString& scheme_name,
                                       CefRefPtr<CefRequest> request) override {
    CEF_REQUIRE_IO_THREAD();
    CefURLParts parts;
    if (!CefParseURL(request->GetURL(), parts)) return NotFound();

    std::string path = CefString(&parts.path).ToString();
    if (!path.empty() && path.front() == '/') path.erase(0, 1);
    if (host_ == kUiHost) {
      if (path.empty()) path = "index.html";
    } else {
      path = InternalPageFile(host_, path);
    }
    if (!IsSafeRelativePath(path) || root_.empty()) return NotFound();

    std::string file = root_ + "/" + path;
    // WRK-001: a workspace host whose page this bundle does not have yet (Dashboard before its page lands) shows
    // the themed error page, with its Retry (nav.reload), instead of a bare "Not found".
    if (IsWorkspaceHost(host_) && path == host_ + ".html" && !std::ifstream(file, std::ios::binary)) {
      file = root_ + "/error.html";
    }
    const size_t dot = path.rfind('.');
    const std::string ext =
        dot == std::string::npos ? std::string() : path.substr(dot + 1);
    CefRefPtr<CefStreamReader> stream;
    if (ext == "html") {
      // Private window: the page learns that it is private from its markup.
      // The finish (THM-013): it paints in it from the first frame.
      std::ifstream in(file, std::ios::binary);
      if (!in) return NotFound();
      std::string html((std::istreambuf_iterator<char>(in)),
                       std::istreambuf_iterator<char>());
      if (mark_private_) html = MarkHtmlPrivate(std::move(html));
      html = MarkHtmlFinish(std::move(html), ReadFinish(finish_));
      stream = CefStreamReader::CreateForHandler(new StringReadHandler(std::move(html)));
    } else {
      stream = CefStreamReader::CreateForFile(file);
    }
    if (!stream) return NotFound();

    // Exact types for module scripts and styles (served with nosniff).
    std::string mime;
    if (ext == "js" || ext == "mjs") mime = "text/javascript";
    else if (ext == "css") mime = "text/css";
    else if (ext == "html") mime = "text/html";
    else if (ext == "svg") mime = "image/svg+xml";
    else if (!ext.empty()) mime = CefGetMimeType(ext).ToString();
    if (mime.empty()) mime = "application/octet-stream";
    return MakeResponse(200, "OK", mime, stream, CspFor(host_));
  }

 private:
  const std::string root_;
  const std::string host_;
  const bool mark_private_;
  const FinishFlag finish_;
  IMPLEMENT_REFCOUNTING(UiSchemeHandlerFactory);
};

}  // namespace

std::string AppResourceDir() {
  CefString dir;
#if defined(OS_MAC)
  // <App>.app/Contents/MacOS -> <App>.app/Contents/Resources
  if (!CefGetPath(PK_DIR_EXE, dir)) return {};
  return dir.ToString() + "/../Resources";
#else
  // veyra.dll lives next to veyra.exe (bootstrap) and the resources folder.
  if (!CefGetPath(PK_DIR_MODULE, dir)) return {};
  return dir.ToString() + "/resources";
#endif
}

void RegisterUiScheme(CefRawPtr<CefSchemeRegistrar> registrar) {
  // Not DISPLAY_ISOLATED: the error pages (UI-040) are reached by
  // location.replace() from Chromium's own error document, which a
  // display-isolated scheme refuses. Web pages loading veyra:// subresources
  // are refused by BlockForeignInternalLoad instead (2026-11-25 audit, F2).
  // CORS_ENABLED: the vault page draws veyra://vault-file images into a canvas (<img crossorigin>, VAULT_SPEC
  // 11.7); a cross-origin read still needs the server's Access-Control-Allow-Origin, which only the vault-file
  // handler sends (to veyra://vault and veyra://ui). The ui/ pages send none, so nothing else becomes readable.
  registrar->AddCustomScheme(
      kUiScheme, CEF_SCHEME_OPTION_STANDARD | CEF_SCHEME_OPTION_SECURE | CEF_SCHEME_OPTION_CORS_ENABLED);
}

namespace {

// Cancels the request (the page sees a network error, as for a missing file).
class CancelRequestHandler : public CefResourceRequestHandler {
 public:
  ReturnValue OnBeforeResourceLoad(CefRefPtr<CefBrowser> browser,
                                   CefRefPtr<CefFrame> frame,
                                   CefRefPtr<CefRequest> request,
                                   CefRefPtr<CefCallback> callback) override {
    return RV_CANCEL;
  }

 private:
  IMPLEMENT_REFCOUNTING(CancelRequestHandler);
};

}  // namespace

CefRefPtr<CefResourceRequestHandler> BlockForeignInternalLoad(CefRefPtr<CefRequest> request,
                                                              bool is_navigation,
                                                              const CefString& request_initiator) {
  if (!request) return nullptr;
  // Documents are navigations whatever |is_navigation| says (CEF reports a
  // back/forward to veyra://error with is_navigation false and initiator
  // "null"); OnBeforeBrowse decides those.
  const cef_resource_type_t type = request->GetResourceType();
  const bool document = is_navigation || type == RT_MAIN_FRAME || type == RT_SUB_FRAME;
  if (!IsForeignInternalSubresource(request->GetURL().ToString(), document,
                                    request_initiator.ToString())) {
    return nullptr;
  }
  static CefRefPtr<CefResourceRequestHandler> cancel = new CancelRequestHandler();
  return cancel;
}

void RegisterUiSchemeHandler(CefRefPtr<CefRequestContext> context,
                             bool mark_private) {
  CEF_REQUIRE_UI_THREAD();
  const std::string root = UiResourceRoot();
  // Registrations are per request context: the global context's factories
  // do not serve a private window's in-memory context or another profile's.
  if (!context) context = CefRequestContext::GetGlobalContext();
  if (!context) return;
  const FinishFlag finish = FinishFlagFor(context);
  context->RegisterSchemeHandlerFactory(
      kUiScheme, kUiHost,
      new UiSchemeHandlerFactory(root, kUiHost, mark_private, finish));
  for (std::string_view host : kInternalPageHosts) {
    context->RegisterSchemeHandlerFactory(
        kUiScheme, std::string(host),
        new UiSchemeHandlerFactory(root, std::string(host), mark_private, finish));
  }
}

void SetUiFinish(CefRefPtr<CefRequestContext> context, FinishMarkup finish) {
  const FinishFlag flag = FinishFlagFor(context);
  std::lock_guard<std::mutex> hold(flag->lock);
  flag->markup = std::move(finish);
}

FinishMarkup GetUiFinish(CefRefPtr<CefRequestContext> context) {
  return ReadFinish(FinishFlagFor(context));
}

bool IsBridgeUrl(const std::string& url) {
  return IsUiUrl(url) || !InternalPageHost(url).empty();
}

bool IsUiUrl(const std::string& url) {
  static constexpr std::string_view kPrefix = "veyra://ui/";
  return url.size() >= kPrefix.size() &&
         std::string_view(url).substr(0, kPrefix.size()) == kPrefix;
}

CefMessageRouterConfig UiBridgeConfig() {
  CefMessageRouterConfig config;  // window.cefQuery / window.cefQueryCancel
  return config;
}

}  // namespace veyra
