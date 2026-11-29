#include "app/features/sync/cef_env.h"

#include <chrono>
#include <thread>

#include "app/features/feature.h"
#include "app/services/crypto/crypto.h"
#include "include/base/cef_callback.h"
#include "include/cef_request.h"
#include "include/cef_task.h"
#include "include/cef_urlrequest.h"
#include "include/wrapper/cef_closure_task.h"

#if defined(_WIN32)
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace veyra::sync {

namespace {

constexpr int64_t kMaxResponseBytes = 64ll << 20;

CefRefPtr<CefRequest> MakeRequest(const std::string& url, const std::string& method,
                                  const std::string& bearer, const std::string& accept,
                                  const std::vector<std::pair<std::string, std::string>>& headers,
                                  const Bytes* body, const std::string& content_type = std::string()) {
  CefRefPtr<CefRequest> request = CefRequest::Create();
  request->SetURL(url);
  request->SetMethod(method);
  // No cookies or stored credentials (no UR_FLAG_ALLOW_STORED_CREDENTIALS), no HTTP cache, no
  // redirects (a redirect would send the bearer token elsewhere), no automatic retries.
  request->SetFlags(UR_FLAG_DISABLE_CACHE | UR_FLAG_NO_RETRY_ON_5XX | UR_FLAG_STOP_ON_REDIRECT);
  CefRequest::HeaderMap map;
  map.insert({"Veyra-Sync-Protocol", "1"});
  map.insert({"Accept", accept});
  if (!bearer.empty()) map.insert({"Authorization", "Bearer " + bearer});
  for (const auto& [k, v] : headers) map.insert({k, v});
  if (body) {
    map.insert({"Content-Type", content_type.empty() ? std::string("application/x-protobuf") : content_type});
    CefRefPtr<CefPostData> post = CefPostData::Create();
    CefRefPtr<CefPostDataElement> element = CefPostDataElement::Create();
    if (!body->empty()) element->SetToBytes(body->size(), body->data());
    post->AddElement(element);
    request->SetPostData(post);
  }
  request->SetHeaderMap(map);
  return request;
}

class Fetch : public CefURLRequestClient {
 public:
  Fetch(std::weak_ptr<bool> alive, std::function<void(HttpResponse)> done)
      : alive_(std::move(alive)), done_(std::move(done)) {}

  void Start(CefRefPtr<CefRequest> request) { request_ = CefURLRequest::Create(request, this, nullptr); }
  // Vault chunk transfers: give up after |ms| (the request is cancelled and answers "timed out").
  void Cancel() {
    if (request_) {
      timed_out_ = true;
      request_->Cancel();
    }
  }

  void OnRequestComplete(CefRefPtr<CefURLRequest> request) override {
    request_ = nullptr;
    HttpResponse r;
    if (timed_out_) {
      r.net_error = "timed out";
      auto a = alive_.lock();
      if (a && *a && done_) done_(std::move(r));
      done_ = nullptr;
      return;
    }
    CefRefPtr<CefResponse> response = request->GetResponse();
    if (too_large_) {
      r.net_error = "response too large";
    } else if (request->GetRequestStatus() != UR_SUCCESS || !response || response->GetStatus() == 0) {
      r.net_error = "network error " + std::to_string(static_cast<int>(request->GetRequestError()));
    } else {
      r.status = response->GetStatus();
      r.body = std::move(body_);
      CefResponse::HeaderMap headers;
      response->GetHeaderMap(headers);
      for (const auto& [k, v] : headers) r.headers.emplace_back(k.ToString(), v.ToString());
    }
    auto a = alive_.lock();
    if (a && *a && done_) done_(std::move(r));
    done_ = nullptr;
  }
  void OnUploadProgress(CefRefPtr<CefURLRequest>, int64_t, int64_t) override {}
  void OnDownloadProgress(CefRefPtr<CefURLRequest>, int64_t, int64_t) override {}
  void OnDownloadData(CefRefPtr<CefURLRequest> request, const void* data, size_t size) override {
    if (too_large_) return;
    if (static_cast<int64_t>(body_.size() + size) > kMaxResponseBytes) {
      too_large_ = true;
      body_.clear();
      request->Cancel();
      return;
    }
    const auto* p = static_cast<const uint8_t*>(data);
    body_.insert(body_.end(), p, p + size);
  }
  bool GetAuthCredentials(bool, const CefString&, int, const CefString&, const CefString&,
                          CefRefPtr<CefAuthCallback>) override {
    return false;
  }

 private:
  std::weak_ptr<bool> alive_;
  std::function<void(HttpResponse)> done_;
  CefRefPtr<CefURLRequest> request_;
  Bytes body_;
  bool too_large_ = false;
  bool timed_out_ = false;
  IMPLEMENT_REFCOUNTING(Fetch);
};

class EventsClient : public CefURLRequestClient {
 public:
  EventsClient(std::function<void(int)> on_open, std::function<void(std::string_view)> on_data,
               std::function<void()> on_end)
      : on_open_(std::move(on_open)), on_data_(std::move(on_data)), on_end_(std::move(on_end)) {}

  void Start(CefRefPtr<CefRequest> request) { request_ = CefURLRequest::Create(request, this, nullptr); }
  void Close() {
    closed_ = true;
    on_open_ = nullptr;
    on_data_ = nullptr;
    on_end_ = nullptr;
    if (request_) request_->Cancel();
  }

  void OnRequestComplete(CefRefPtr<CefURLRequest> request) override {
    request_ = nullptr;
    if (closed_) return;
    if (!opened_) {
      CefRefPtr<CefResponse> response = request->GetResponse();
      opened_ = true;
      if (on_open_) on_open_(response ? response->GetStatus() : 0);
    }
    auto end = std::move(on_end_);
    Close();
    if (end) end();
  }
  void OnUploadProgress(CefRefPtr<CefURLRequest>, int64_t, int64_t) override {}
  void OnDownloadProgress(CefRefPtr<CefURLRequest>, int64_t, int64_t) override {}
  void OnDownloadData(CefRefPtr<CefURLRequest> request, const void* data, size_t size) override {
    if (closed_) return;
    if (!opened_) {
      opened_ = true;
      CefRefPtr<CefResponse> response = request->GetResponse();
      status_ = response ? response->GetStatus() : 0;
      if (on_open_) on_open_(status_);
      if (closed_) return;
    }
    if (status_ == 200 && on_data_) on_data_(std::string_view(static_cast<const char*>(data), size));
  }
  bool GetAuthCredentials(bool, const CefString&, int, const CefString&, const CefString&,
                          CefRefPtr<CefAuthCallback>) override {
    return false;
  }

 private:
  std::function<void(int)> on_open_;
  std::function<void(std::string_view)> on_data_;
  std::function<void()> on_end_;
  CefRefPtr<CefURLRequest> request_;
  bool opened_ = false;
  bool closed_ = false;
  int status_ = 0;
  IMPLEMENT_REFCOUNTING(EventsClient);
};

class CefStream : public Transport::Stream {
 public:
  explicit CefStream(CefRefPtr<EventsClient> client) : client_(std::move(client)) {}
  ~CefStream() override { client_->Close(); }

 private:
  CefRefPtr<EventsClient> client_;
};

}  // namespace

// ---------------------------------------------------------------- CefEnv

int64_t CefEnv::NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

void CefEnv::PostDelayed(int64_t delay_ms, std::function<void()> task) {
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::function<void()> t) { t(); }, std::move(task)),
                     delay_ms < 0 ? 0 : delay_ms);
}

void CefEnv::PostToMain(std::function<void()> task) { PostToUi(std::move(task)); }

void CefEnv::RunInBackground(std::function<void()> work, std::function<void()> reply) {
  // Argon2id takes about a second and 256 MiB: a thread of its own rather than a shared CEF file
  // thread. The reply always comes back on the UI thread.
  std::thread([work = std::move(work), reply = std::move(reply)]() mutable {
    work();
    PostToUi(std::move(reply));
  }).detach();
}

bool CefEnv::KeyPut(std::string_view name, const Bytes& secret) {
  return veyra::crypto::KeystorePut(name, secret);
}
veyra::crypto::KeystoreItem CefEnv::KeyRead(std::string_view name) { return veyra::crypto::KeystoreRead(name); }
bool CefEnv::KeyDelete(std::string_view name) { return veyra::crypto::KeystoreDelete(name); }

std::string CefEnv::Platform() {
#if defined(_WIN32)
#if defined(_M_ARM64)
  return "windows-arm64";
#else
  return "windows-x64";
#endif
#elif defined(__APPLE__)
#if defined(__aarch64__)
  return "macos-arm64";
#else
  return "macos-x64";
#endif
#else
  return "other";
#endif
}

std::string DefaultDeviceName() {
  std::string host;
#if defined(_WIN32)
  wchar_t buf[256];
  DWORD n = 256;
  if (GetComputerNameExW(ComputerNamePhysicalDnsHostname, buf, &n) && n > 0) {
    const int len = WideCharToMultiByte(CP_UTF8, 0, buf, static_cast<int>(n), nullptr, 0, nullptr, nullptr);
    host.resize(static_cast<size_t>(len));
    WideCharToMultiByte(CP_UTF8, 0, buf, static_cast<int>(n), host.data(), len, nullptr, nullptr);
  }
#else
  char buf[256] = {};
  if (gethostname(buf, sizeof buf - 1) == 0) host = buf;
  if (host.size() > 6 && host.substr(host.size() - 6) == ".local") host.resize(host.size() - 6);
#endif
  if (host.size() > 48) host.resize(48);
  return host.empty() ? "Veyra" : "Veyra on " + host;
}

// ---------------------------------------------------------------- CefTransport

CefTransport::CefTransport() : alive_(std::make_shared<bool>(true)) {}

CefTransport::~CefTransport() { *alive_ = false; }

void CefTransport::Send(const std::string& base_url, const HttpRequest& req,
                        std::function<void(HttpResponse)> done) {
  CefRefPtr<CefRequest> request =
      MakeRequest(base_url + req.path, req.method, req.bearer, "application/x-protobuf", req.headers,
                  req.has_body ? &req.body : nullptr, req.content_type);
  CefRefPtr<Fetch> fetch = new Fetch(alive_, std::move(done));
  fetch->Start(request);
  if (req.timeout_ms > 0) {
    CefPostDelayedTask(TID_UI, base::BindOnce([](CefRefPtr<Fetch> f) { f->Cancel(); }, fetch), req.timeout_ms);
  }
}

std::unique_ptr<Transport::Stream> CefTransport::OpenEvents(
    const std::string& base_url, const std::string& bearer, std::function<void(int)> on_open,
    std::function<void(std::string_view)> on_data, std::function<void()> on_end) {
  return OpenEventsAt(base_url, "/v1/events", bearer, std::move(on_open), std::move(on_data), std::move(on_end));
}

std::unique_ptr<Transport::Stream> CefTransport::OpenEventsAt(
    const std::string& base_url, const std::string& path, const std::string& bearer,
    std::function<void(int)> on_open, std::function<void(std::string_view)> on_data,
    std::function<void()> on_end) {
  CefRefPtr<CefRequest> request =
      MakeRequest(base_url + path, "GET", bearer, "text/event-stream", {}, nullptr);
  CefRefPtr<EventsClient> client =
      new EventsClient(std::move(on_open), std::move(on_data), std::move(on_end));
  client->Start(request);
  return std::make_unique<CefStream>(client);
}

}  // namespace veyra::sync
