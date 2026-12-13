#include "app/features/shields/list_download.h"

#include <string_view>

#include "include/cef_request.h"
#include "include/cef_urlrequest.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra {
namespace {

class Download : public CefURLRequestClient {
 public:
  Download(size_t max_bytes, bool stop_on_redirect, std::function<void(ListDownloadResult)> done)
      : max_bytes_(max_bytes), stop_on_redirect_(stop_on_redirect), done_(std::move(done)) {}

  void OnRequestComplete(CefRefPtr<CefURLRequest> request) override {
    CefRefPtr<CefResponse> response = request->GetResponse();
    ListDownloadResult r;
    const int status = response ? response->GetStatus() : 0;
    if (too_large_) {
      r.too_large = true;
      r.error = "list too large";
    } else if (stop_on_redirect_ && status >= 300 && status < 400 && status != 304) {
      r.redirected = true;
      r.location = response ? response->GetHeaderByName("Location").ToString() : "";
      if (r.location.size() > 300) r.location = r.location.substr(0, 300) + "...";
      r.error = r.location.empty() ? "the address redirects elsewhere" : "the address redirects to " + r.location;
    } else if (request->GetRequestStatus() != UR_SUCCESS) {
      r.error = "network error " + std::to_string(static_cast<int>(request->GetRequestError()));
    }
    r.status = r.error.empty() ? status : 0;
    if (r.error.empty()) r.body = std::move(body_);
    r.etag = response ? response->GetHeaderByName("ETag").ToString() : "";
    r.last_modified = response ? response->GetHeaderByName("Last-Modified").ToString() : "";
    if (done_) {
      auto done = std::move(done_);
      done_ = nullptr;
      done(std::move(r));
    }
  }
  void OnUploadProgress(CefRefPtr<CefURLRequest>, int64_t, int64_t) override {}
  void OnDownloadProgress(CefRefPtr<CefURLRequest>, int64_t, int64_t) override {}
  void OnDownloadData(CefRefPtr<CefURLRequest> request, const void* data, size_t data_length) override {
    if (too_large_) return;
    if (body_.size() + data_length > max_bytes_) {
      too_large_ = true;
      body_.clear();
      body_.shrink_to_fit();
      request->Cancel();
      return;
    }
    body_.append(static_cast<const char*>(data), data_length);
  }
  bool GetAuthCredentials(bool, const CefString&, int, const CefString&, const CefString&,
                          CefRefPtr<CefAuthCallback>) override {
    return false;
  }

 private:
  const size_t max_bytes_;
  const bool stop_on_redirect_;
  std::function<void(ListDownloadResult)> done_;
  std::string body_;
  bool too_large_ = false;
  IMPLEMENT_REFCOUNTING(Download);
};

}  // namespace

void DownloadList(ListDownloadRequest request, std::function<void(ListDownloadResult)> done) {
  CEF_REQUIRE_UI_THREAD();
  CefRefPtr<CefRequest> r = CefRequest::Create();
  r->SetURL(request.url);
  r->SetMethod("GET");
  CefRequest::HeaderMap headers;
  for (const auto& [name, value] : request.headers) headers.emplace(name, value);
  r->SetHeaderMap(headers);
  // No cookies / stored credentials (no UR_FLAG_ALLOW_STORED_CREDENTIALS), no HTTP cache (the conditional
  // headers are the caller's), no retry on server errors; optionally no redirects.
  int flags = UR_FLAG_DISABLE_CACHE | UR_FLAG_NO_RETRY_ON_5XX;
  if (request.stop_on_redirect) flags |= UR_FLAG_STOP_ON_REDIRECT;
  r->SetFlags(flags);
  CefURLRequest::Create(r, new Download(request.max_bytes, request.stop_on_redirect, std::move(done)), nullptr);
}

}  // namespace veyra
