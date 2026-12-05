#include "app/features/newtab/live_scheme.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <set>
#include <optional>
#include <string>

#include "app/features/newtab/core/live_catalog.h"
#include "app/features/newtab/live_backgrounds.h"
#include "app/services/update/package.h"
#include "include/cef_parser.h"
#include "include/cef_resource_handler.h"
#include "include/cef_scheme.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra {
namespace {

constexpr char kCsp[] = "default-src 'none'; sandbox";

// Reads one verified cache file, whole or one byte range. The files are local and small reads (Chromium asks
// for 32-64 KB at a time) do not block noticeably, so Read() reads directly.
class LiveFileHandler : public CefResourceHandler {
 public:
  LiveFileHandler(std::string path, std::string mime, std::string range)
      : path_(std::move(path)), mime_(std::move(mime)), range_(std::move(range)) {}
  ~LiveFileHandler() override {
    if (file_) std::fclose(file_);
  }

  bool Open(CefRefPtr<CefRequest>, bool& handle_request, CefRefPtr<CefCallback>) override {
    handle_request = true;
    if (path_.empty()) return true;  // 404
    file_ = update::OpenFileUtf8(path_, "rb");
    if (!file_ || std::fseek(file_, 0, SEEK_END) != 0) return true;
    const long end = std::ftell(file_);
    if (end <= 0) return true;
    size_ = static_cast<uint64_t>(end);
    bool unsatisfiable = false;
    const auto r = range_.empty() ? std::nullopt : newtab::ParseByteRange(range_, size_, &unsatisfiable);
    if (unsatisfiable) {
      status_ = 416;
    } else if (r) {
      status_ = 206;
      first_ = r->first;
      last_ = r->second;
    } else {
      status_ = 200;
      first_ = 0;
      last_ = size_ - 1;
    }
    pos_ = first_;
    if (status_ != 416 && std::fseek(file_, static_cast<long>(first_), SEEK_SET) != 0) status_ = 404;
    return true;
  }

  void GetResponseHeaders(CefRefPtr<CefResponse> response, int64_t& response_length, CefString&) override {
    CefResponse::HeaderMap h;
    h.insert({"Content-Security-Policy", kCsp});
    h.insert({"X-Content-Type-Options", "nosniff"});
    h.insert({"Cache-Control", "no-store"});
    h.insert({"Cross-Origin-Resource-Policy", "same-site"});
    if (status_ == 404) {
      response->SetStatus(404);
      response->SetStatusText("Not Found");
      response->SetMimeType("text/plain");
      response->SetHeaderMap(h);
      response_length = 0;
      return;
    }
    h.insert({"Accept-Ranges", "bytes"});
    response->SetMimeType(mime_);
    if (status_ == 416) {
      response->SetStatus(416);
      response->SetStatusText("Range Not Satisfiable");
      h.insert({"Content-Range", "bytes */" + std::to_string(size_)});
      response->SetHeaderMap(h);
      response_length = 0;
      return;
    }
    if (status_ == 206) {
      response->SetStatus(206);
      response->SetStatusText("Partial Content");
      h.insert({"Content-Range", "bytes " + std::to_string(first_) + "-" + std::to_string(last_) + "/" +
                                     std::to_string(size_)});
    } else {
      response->SetStatus(200);
      response->SetStatusText("OK");
    }
    response->SetHeaderMap(h);
    response_length = static_cast<int64_t>(last_ - first_ + 1);
  }

  bool Read(void* data_out, int bytes_to_read, int& bytes_read, CefRefPtr<CefResourceReadCallback>) override {
    bytes_read = 0;
    if (!file_ || (status_ != 200 && status_ != 206) || pos_ > last_ || bytes_to_read <= 0) return false;
    const uint64_t want = std::min<uint64_t>(static_cast<uint64_t>(bytes_to_read), last_ - pos_ + 1);
    const size_t n = std::fread(data_out, 1, static_cast<size_t>(want), file_);
    if (n == 0) return false;
    pos_ += n;
    bytes_read = static_cast<int>(n);
    return true;
  }

  void Cancel() override {}

 private:
  const std::string path_, mime_, range_;
  std::FILE* file_ = nullptr;
  int status_ = 404;
  uint64_t size_ = 0, first_ = 0, last_ = 0, pos_ = 0;
  IMPLEMENT_REFCOUNTING(LiveFileHandler);
};

class LiveSchemeFactory : public CefSchemeHandlerFactory {
 public:
  CefRefPtr<CefResourceHandler> Create(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> frame, const CefString&,
                                       CefRefPtr<CefRequest> request) override {
    const cef_resource_type_t type = request->GetResourceType();
    const std::string doc = frame ? frame->GetURL().ToString() : std::string();
    // Subresources of the new tab page only (its video and images); never a document.
    const bool allowed = type != RT_MAIN_FRAME && type != RT_SUB_FRAME && doc.rfind("veyra://newtab/", 0) == 0;
    CefURLParts parts;
    std::string name;
    if (allowed && CefParseURL(request->GetURL(), parts)) {
      name = CefString(&parts.path).ToString();
      if (!name.empty() && name.front() == '/') name.erase(0, 1);
    }
    std::string path, mime;
    if (!name.empty() && name.find('/') == std::string::npos) {
      path = LiveBackgrounds::Get().ServablePath(name);  // "" unless verified
      mime = name.size() > 5 && name.compare(name.size() - 5, 5, ".webm") == 0 ? "video/webm" : "image/webp";
    }
    return new LiveFileHandler(path, mime, request->GetHeaderByName("Range").ToString());
  }

 private:
  IMPLEMENT_REFCOUNTING(LiveSchemeFactory);
};

}  // namespace

void RegisterLiveBackgroundScheme(CefRefPtr<CefRequestContext> context) {
  CEF_REQUIRE_UI_THREAD();
  if (!context) context = CefRequestContext::GetGlobalContext();
  if (!context) return;
  static std::set<std::string>* done = new std::set<std::string>();
  if (!done->insert(context->GetCachePath().ToString()).second) return;
  context->RegisterSchemeHandlerFactory("veyra", kLiveBackgroundHost, new LiveSchemeFactory());
}

}  // namespace veyra
