#include "app/features/translate/ai_client.h"

#include <utility>

#include "include/base/cef_callback.h"
#include "include/cef_task.h"
#include "include/cef_urlrequest.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra {
namespace {

constexpr size_t kMaxResponseBytes = 2 * 1024 * 1024;

class AiRequestClient : public CefURLRequestClient {
 public:
  explicit AiRequestClient(AiDone done) : done_(std::move(done)) {}

  void Start(CefRefPtr<CefRequest> request) { request_ = CefURLRequest::Create(request, this, nullptr); }

  void Timeout() {
    if (finished_) return;
    timed_out_ = true;
    if (request_) request_->Cancel();
    Finish(0, "the AI provider did not answer in time");
  }

  void OnRequestComplete(CefRefPtr<CefURLRequest> request) override {
    if (finished_) return;
    CefRefPtr<CefResponse> response = request->GetResponse();
    const int status = response ? response->GetStatus() : 0;
    if (request->GetRequestStatus() != UR_SUCCESS || status == 0) {
      Finish(0, "the AI provider could not be reached");
      return;
    }
    if (too_big_) {
      Finish(0, "the AI provider's answer was too large");
      return;
    }
    Finish(status, "");
  }
  void OnUploadProgress(CefRefPtr<CefURLRequest>, int64_t, int64_t) override {}
  void OnDownloadProgress(CefRefPtr<CefURLRequest>, int64_t, int64_t) override {}
  void OnDownloadData(CefRefPtr<CefURLRequest> request, const void* data, size_t size) override {
    if (body_.size() + size > kMaxResponseBytes) {
      too_big_ = true;
      return;
    }
    body_.append(static_cast<const char*>(data), size);
  }
  bool GetAuthCredentials(bool, const CefString&, int, const CefString&, const CefString&,
                          CefRefPtr<CefAuthCallback>) override {
    return false;
  }

 private:
  void Finish(int status, const std::string& error) {
    finished_ = true;
    request_ = nullptr;
    AiDone done = std::move(done_);
    std::string body = std::move(body_);
    if (done) done(status, std::move(body), error);
  }

  AiDone done_;
  CefRefPtr<CefURLRequest> request_;
  std::string body_;
  bool finished_ = false;
  bool timed_out_ = false;
  bool too_big_ = false;
  IMPLEMENT_REFCOUNTING(AiRequestClient);
};

}  // namespace

void AiFetch(const translate::AiRequest& ai, const std::pair<std::string, std::string>& auth, int timeout_ms,
             AiDone done) {
  CEF_REQUIRE_UI_THREAD();
  CefRefPtr<CefRequest> request = CefRequest::Create();
  request->SetURL(ai.url);
  request->SetMethod("POST");
  CefRequest::HeaderMap headers;
  for (const auto& [k, v] : ai.headers) headers.insert({k, v});
  if (!auth.second.empty()) headers.insert({auth.first, auth.second});
  request->SetHeaderMap(headers);
  CefRefPtr<CefPostData> post = CefPostData::Create();
  CefRefPtr<CefPostDataElement> element = CefPostDataElement::Create();
  element->SetToBytes(ai.body.size(), ai.body.data());
  post->AddElement(element);
  request->SetPostData(post);
  // No cookies or stored credentials (only with UR_FLAG_ALLOW_STORED_CREDENTIALS), no cache, no redirects.
  request->SetFlags(UR_FLAG_DISABLE_CACHE | UR_FLAG_NO_RETRY_ON_5XX | UR_FLAG_STOP_ON_REDIRECT);
  CefRefPtr<AiRequestClient> client = new AiRequestClient(std::move(done));
  client->Start(request);
  CefPostDelayedTask(TID_UI, base::BindOnce(&AiRequestClient::Timeout, client), timeout_ms);
}

}  // namespace veyra
