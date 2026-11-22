#include "app/features/search/suggest_fetcher.h"

#include <utility>

#include "app/features/search/core/suggest.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_task.h"
#include "include/cef_urlrequest.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra::search {

struct SuggestFetcher::Pending {
  std::string url;
  std::string query;
  CefRefPtr<CefRequestContext> context;
  Done done;
  CefRefPtr<CefURLRequest> request;
  bool finished = false;

  // Runs |done| once. |cancel_request|: stop the request still in flight.
  void Finish(std::vector<std::string> items, const char* status, bool cancel_request) {
    if (finished) return;
    finished = true;
    CefRefPtr<CefURLRequest> r = std::move(request);
    if (r && cancel_request) r->Cancel();
    Done d = std::move(done);
    if (d) d(std::move(items), status);
  }
};

namespace {

class Client : public CefURLRequestClient {
 public:
  explicit Client(std::weak_ptr<SuggestFetcher::Pending> pending)
      : pending_(std::move(pending)) {}

  void OnRequestComplete(CefRefPtr<CefURLRequest> request) override {
    std::shared_ptr<SuggestFetcher::Pending> p = pending_.lock();
    if (!p || p->finished) return;
    CefRefPtr<CefResponse> response = request->GetResponse();
    const int code = response ? response->GetStatus() : 0;
    if (too_large_ || request->GetRequestStatus() != UR_SUCCESS || code != 200) {
      p->Finish({}, "error", /*cancel_request=*/false);
      return;
    }
    p->Finish(ParseSuggestResponse(body_, p->query), "ok", false);
  }
  void OnUploadProgress(CefRefPtr<CefURLRequest>, int64_t, int64_t) override {}
  void OnDownloadProgress(CefRefPtr<CefURLRequest>, int64_t, int64_t) override {}
  void OnDownloadData(CefRefPtr<CefURLRequest> request, const void* data,
                      size_t data_length) override {
    if (too_large_) return;
    if (body_.size() + data_length > kMaxSuggestBodyBytes) {
      too_large_ = true;
      body_.clear();
      request->Cancel();
      return;
    }
    body_.append(static_cast<const char*>(data), data_length);
  }
  bool GetAuthCredentials(bool, const CefString&, int, const CefString&, const CefString&,
                          CefRefPtr<CefAuthCallback>) override {
    return false;  // Never answer an auth challenge for a suggestion request.
  }

 private:
  std::weak_ptr<SuggestFetcher::Pending> pending_;
  std::string body_;
  bool too_large_ = false;
  IMPLEMENT_REFCOUNTING(Client);
};

}  // namespace

SuggestFetcher::SuggestFetcher() = default;

SuggestFetcher::~SuggestFetcher() {
  *alive_ = false;
  CancelAll();
}

void SuggestFetcher::Request(int window_id, std::string url, std::string query,
                             CefRefPtr<CefRequestContext> context, Done done) {
  CEF_REQUIRE_UI_THREAD();
  Cancel(window_id);
  auto p = std::make_shared<Pending>();
  p->url = std::move(url);
  p->query = std::move(query);
  p->context = std::move(context);
  p->done = std::move(done);
  pending_[window_id] = p;
  // Debounce: only the last keystroke of a burst is sent.
  std::weak_ptr<Pending> weak = p;
  CefPostDelayedTask(TID_UI,
                     base::BindOnce(
                         [](std::weak_ptr<bool> alive, SuggestFetcher* self,
                            std::weak_ptr<Pending> weak) {
                           if (alive.expired() || !*alive.lock()) return;
                           self->Start(std::move(weak));
                         },
                         std::weak_ptr<bool>(alive_), this, weak),
                     kSuggestDebounceMs);
}

void SuggestFetcher::Start(std::weak_ptr<Pending> weak) {
  std::shared_ptr<Pending> p = weak.lock();
  if (!p || p->finished) return;
  CefRefPtr<CefRequest> request = CefRequest::Create();
  request->SetURL(p->url);
  request->SetMethod("GET");
  CefRequest::HeaderMap headers;
  headers.emplace("Accept", "application/json, application/x-suggestions+json");
  request->SetHeaderMap(headers);
  // No cookies or stored credentials (UR_FLAG_ALLOW_STORED_CREDENTIALS not
  // set): the engine cannot tie suggestions to its cookies. No HTTP cache
  // (typed text never lands on disk), no redirects to other hosts.
  request->SetFlags(UR_FLAG_DISABLE_CACHE | UR_FLAG_NO_RETRY_ON_5XX | UR_FLAG_STOP_ON_REDIRECT);
  p->request = CefURLRequest::Create(request, new Client(weak), p->context);
  if (!p->request) {
    p->Finish({}, "error", false);
    return;
  }
  CefPostDelayedTask(TID_UI,
                     base::BindOnce(
                         [](std::weak_ptr<Pending> weak) {
                           if (std::shared_ptr<Pending> p = weak.lock()) {
                             p->Finish({}, "timeout", /*cancel_request=*/true);
                           }
                         },
                         weak),
                     kSuggestTimeoutMs);
}

void SuggestFetcher::Cancel(int window_id) {
  auto it = pending_.find(window_id);
  if (it == pending_.end()) return;
  std::shared_ptr<Pending> p = std::move(it->second);
  pending_.erase(it);
  p->Finish({}, "cancelled", /*cancel_request=*/true);
}

void SuggestFetcher::CancelAll() {
  std::map<int, std::shared_ptr<Pending>> all;
  all.swap(pending_);
  for (auto& [id, p] : all) p->Finish({}, "cancelled", true);
}

}  // namespace veyra::search
