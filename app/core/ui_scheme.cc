#include "app/core/ui_scheme.h"

#include "app/core/internal_pages.h"

#include <algorithm>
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

CefRefPtr<CefResourceHandler> MakeResponse(int status,
                                           const std::string& status_text,
                                           const std::string& mime,
                                           CefRefPtr<CefStreamReader> stream) {
  CefResponse::HeaderMap headers;
  headers.insert({"Content-Security-Policy", kContentSecurityPolicy});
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
  UiSchemeHandlerFactory(std::string root, std::string host)
      : root_(std::move(root)), host_(std::move(host)) {}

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

    const std::string file = root_ + "/" + path;
    CefRefPtr<CefStreamReader> stream = CefStreamReader::CreateForFile(file);
    if (!stream) return NotFound();

    const size_t dot = path.rfind('.');
    const std::string ext =
        dot == std::string::npos ? std::string() : path.substr(dot + 1);
    // Exact types for module scripts and styles (served with nosniff).
    std::string mime;
    if (ext == "js" || ext == "mjs") mime = "text/javascript";
    else if (ext == "css") mime = "text/css";
    else if (ext == "html") mime = "text/html";
    else if (ext == "svg") mime = "image/svg+xml";
    else if (!ext.empty()) mime = CefGetMimeType(ext).ToString();
    if (mime.empty()) mime = "application/octet-stream";
    return MakeResponse(200, "OK", mime, stream);
  }

 private:
  const std::string root_;
  const std::string host_;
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
  registrar->AddCustomScheme(
      kUiScheme, CEF_SCHEME_OPTION_STANDARD | CEF_SCHEME_OPTION_SECURE);
}

void RegisterUiSchemeHandler() {
  CEF_REQUIRE_UI_THREAD();
  const std::string root = UiResourceRoot();
  CefRegisterSchemeHandlerFactory(kUiScheme, kUiHost,
                                  new UiSchemeHandlerFactory(root, kUiHost));
  for (std::string_view host : kInternalPageHosts) {
    CefRegisterSchemeHandlerFactory(
        kUiScheme, std::string(host),
        new UiSchemeHandlerFactory(root, std::string(host)));
  }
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
