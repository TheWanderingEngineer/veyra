#include "app/features/shields/list_updater.h"

#include <algorithm>
#include <chrono>
#include <string>
#include <string_view>

#include "app/services/shields/filter_lists.h"
#include "app/services/shields/list_update.h"
#include "app/services/shields/shields_service.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_task.h"
#include "include/cef_urlrequest.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"
#include "veyra_build_config.h"

#if VEYRA_TEST_HOOKS
#include "app/core/test_fixtures.h"
#include "include/cef_command_line.h"
#endif

namespace veyra {
namespace {

// REL-004 test hook (test builds only): --veyra-test-shields-list-url=fixtures
// fetches every list from a path the loopback fixture server answers with
// 404 (no internet), so a failing update can be checked end to end
// (app/core/reliability_selftest.cc). Empty: the real list URL.
std::string TestListUrl(std::string_view id) {
#if VEYRA_TEST_HOOKS
  CefRefPtr<CefCommandLine> cl = CefCommandLine::GetGlobalCommandLine();
  if (cl && cl->GetSwitchValue("veyra-test-shields-list-url").ToString() == "fixtures") {
    std::string base = test_fixtures::BaseUrl();
    // Server not up (yet): a closed loopback port, also a failure.
    if (base.empty()) base = "http://127.0.0.1:1";
    return base + "/no-such-list/" + std::string(id);
  }
#endif
  (void)id;
  return std::string();
}

// The timer wakes up at least this often to re-evaluate NextCheckDelay (the
// settings may change; the machine may sleep).
constexpr int64_t kMaxTimerDelay = 10 * shields::kMinute;

int64_t WallNow() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

}  // namespace

// One list download.
class ListUpdater::Fetch : public CefURLRequestClient {
 public:
  explicit Fetch(const char* id) : id_(id) {}

  void OnRequestComplete(CefRefPtr<CefURLRequest> request) override {
    CefRefPtr<CefResponse> response = request->GetResponse();
    const int status = response ? response->GetStatus() : 0;
    std::string error;
    if (too_large_) {
      error = "list too large";
    } else if (request->GetRequestStatus() != UR_SUCCESS) {
      error = "network error " + std::to_string(static_cast<int>(request->GetRequestError()));
    }
    const std::string etag = response ? response->GetHeaderByName("ETag").ToString() : "";
    const std::string last_modified =
        response ? response->GetHeaderByName("Last-Modified").ToString() : "";
    ListUpdater::Get().OnFetched(id_, error.empty() ? status : 0, body_, error, etag,
                                 last_modified);
  }
  void OnUploadProgress(CefRefPtr<CefURLRequest>, int64_t, int64_t) override {}
  void OnDownloadProgress(CefRefPtr<CefURLRequest>, int64_t, int64_t) override {}
  void OnDownloadData(CefRefPtr<CefURLRequest> request, const void* data,
                      size_t data_length) override {
    if (too_large_) return;
    if (body_.size() + data_length > shields::kMaxListBytes) {
      too_large_ = true;
      body_.clear();
      request->Cancel();
      return;
    }
    body_.append(static_cast<const char*>(data), data_length);
  }
  bool GetAuthCredentials(bool, const CefString&, int, const CefString&,
                          const CefString&, CefRefPtr<CefAuthCallback>) override {
    return false;
  }

 private:
  const char* id_;
  std::string body_;
  bool too_large_ = false;
  IMPLEMENT_REFCOUNTING(Fetch);
};

// static
ListUpdater& ListUpdater::Get() {
  static ListUpdater* updater = new ListUpdater();  // Never destroyed.
  return *updater;
}

void ListUpdater::Start(bool allow_auto) {
  CEF_REQUIRE_UI_THREAD();
  if (started_) return;
  started_ = true;
  allow_auto_ = allow_auto;
  startup_ = WallNow();
  Tick(generation_);
}

void ListUpdater::Stop() {
  started_ = false;
  ++generation_;  // Pending timer tasks become no-ops.
}

void ListUpdater::Tick(int generation) {
  if (!started_ || generation != generation_) return;
  // PERF-040: with automatic updates off (--no-update style runs, tests)
  // there is nothing to schedule; "Update now" calls UpdateNow() directly.
  if (!allow_auto_) return;
  int64_t delay = kMaxTimerDelay;
  if (allow_auto_ && !running_) {
    const int64_t next = shields::NextCheckDelay(
        shields::ShieldsService::Get().update_state(), WallNow(), startup_);
    if (next == 0) {
      UpdateNow();
    } else if (next > 0) {
      delay = std::min(delay, next);
    }
  }
  CefPostDelayedTask(TID_UI,
                     base::BindOnce([](int gen) { ListUpdater::Get().Tick(gen); },
                                    generation),
                     delay);
}

void ListUpdater::UpdateNow() {
  CEF_REQUIRE_UI_THREAD();
  if (running_ || !shields::ShieldsService::Get().BeginUpdate()) return;
  running_ = true;
  next_index_ = 0;
  LOG(WARNING) << "shields: updating filter lists";
  FetchNext();
}

void ListUpdater::FetchNext() {
  const auto& specs = shields::BuiltinLists();
  const shields::UpdateState state = shields::ShieldsService::Get().update_state();
  while (next_index_ < specs.size()) {
    const shields::ListSpec& spec = specs[next_index_++];
    auto it = state.lists.find(spec.id);
    if (it != state.lists.end() && !it->second.enabled) continue;
    CefRefPtr<CefRequest> request = CefRequest::Create();
    const std::string test_url = TestListUrl(spec.id);
    request->SetURL(test_url.empty() ? std::string(spec.url) : test_url);
    request->SetMethod("GET");
    CefRequest::HeaderMap headers;
    if (it != state.lists.end()) {
      for (const auto& [name, value] : shields::ConditionalHeaders(it->second)) {
        headers.emplace(name, value);
      }
    }
    request->SetHeaderMap(headers);
    // No cookies / stored credentials (no UR_FLAG_ALLOW_STORED_CREDENTIALS),
    // no HTTP cache (the conditional headers are ours).
    request->SetFlags(UR_FLAG_DISABLE_CACHE | UR_FLAG_NO_RETRY_ON_5XX);
    // id points into the static catalog (string literal).
    CefURLRequest::Create(request, new Fetch(spec.id.data()), nullptr);
    return;
  }
  running_ = false;
  shields::ShieldsService::Get().EndUpdate(WallNow());
  LOG(WARNING) << "shields: filter list update finished";
}

void ListUpdater::OnFetched(const char* id, int status, std::string_view body,
                            std::string_view network_error, std::string_view etag,
                            std::string_view last_modified) {
  CEF_REQUIRE_UI_THREAD();
  if (!started_) {  // Shutting down: drop the result, start nothing new.
    running_ = false;
    return;
  }
  shields::ShieldsService::Get().OnListFetched(
      id, status, std::string(body), std::string(network_error), std::string(etag),
      std::string(last_modified), WallNow());
  FetchNext();
}

}  // namespace veyra
