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
  Fetch(std::string id, bool single, size_t max_bytes, bool user)
      : id_(std::move(id)), single_(single), max_bytes_(max_bytes), user_(user) {}

  void OnRequestComplete(CefRefPtr<CefURLRequest> request) override {
    CefRefPtr<CefResponse> response = request->GetResponse();
    const int status = response ? response->GetStatus() : 0;
    std::string error;
    if (too_large_) {
      error = user_ ? "list too large (the limit is 10 MB)" : "list too large";
    } else if (user_ && status >= 300 && status < 400 && status != 304) {
      // Only the address the user gave is fetched (no redirects).
      std::string to = response ? response->GetHeaderByName("Location").ToString() : "";
      if (to.size() > 300) to = to.substr(0, 300) + "...";
      error = to.empty() ? "the address redirects elsewhere"
                         : "the address redirects to " + to + " (add that address instead)";
    } else if (request->GetRequestStatus() != UR_SUCCESS) {
      error = "network error " + std::to_string(static_cast<int>(request->GetRequestError()));
    }
    const std::string etag = response ? response->GetHeaderByName("ETag").ToString() : "";
    const std::string last_modified =
        response ? response->GetHeaderByName("Last-Modified").ToString() : "";
    ListUpdater::Get().OnFetched(id_, single_, error.empty() ? status : 0, body_, error, etag,
                                 last_modified);
  }
  void OnUploadProgress(CefRefPtr<CefURLRequest>, int64_t, int64_t) override {}
  void OnDownloadProgress(CefRefPtr<CefURLRequest>, int64_t, int64_t) override {}
  void OnDownloadData(CefRefPtr<CefURLRequest> request, const void* data,
                      size_t data_length) override {
    if (too_large_) return;
    if (body_.size() + data_length > max_bytes_) {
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
  const std::string id_;
  const bool single_;
  const size_t max_bytes_;
  const bool user_;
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
  ids_ = shields::ShieldsService::Get().EnabledListIds();
  LOG(WARNING) << "shields: updating filter lists";
  FetchNext();
}

// static
void ListUpdater::StartFetch(const std::string& id, bool single) {
  const shields::UpdateState state = shields::ShieldsService::Get().update_state();
  auto it = state.lists.find(id);
  const bool user = shields::IsUserListId(id);
  CefRefPtr<CefRequest> request = CefRequest::Create();
  const std::string test_url = user ? std::string() : TestListUrl(id);
  request->SetURL(test_url.empty() ? shields::ShieldsService::Get().ListUrl(id) : test_url);
  request->SetMethod("GET");
  CefRequest::HeaderMap headers;
  if (it != state.lists.end()) {
    for (const auto& [name, value] : shields::ConditionalHeaders(it->second)) {
      headers.emplace(name, value);
    }
  }
  request->SetHeaderMap(headers);
  // No cookies / stored credentials (no UR_FLAG_ALLOW_STORED_CREDENTIALS),
  // no HTTP cache (the conditional headers are ours). User lists: no
  // redirects either.
  int flags = UR_FLAG_DISABLE_CACHE | UR_FLAG_NO_RETRY_ON_5XX;
  if (user) flags |= UR_FLAG_STOP_ON_REDIRECT;
  request->SetFlags(flags);
  CefURLRequest::Create(
      request, new Fetch(id, single, user ? shields::kMaxUserListBytes : shields::kMaxListBytes, user),
      nullptr);
}

void ListUpdater::FetchNext() {
  while (next_index_ < ids_.size()) {
    const std::string& id = ids_[next_index_++];
    if (shields::ShieldsService::Get().ListUrl(id).empty()) continue;  // Removed meanwhile.
    StartFetch(id, /*single=*/false);
    return;
  }
  running_ = false;
  shields::ShieldsService::Get().EndUpdate(WallNow());
  LOG(WARNING) << "shields: filter list update finished";
}

void ListUpdater::FetchList(const std::string& id) {
  CEF_REQUIRE_UI_THREAD();
  if (shields::ShieldsService::Get().ListUrl(id).empty()) return;
  shields::ShieldsService::Get().BeginListFetch(id);
  StartFetch(id, /*single=*/true);
}

void ListUpdater::OnFetched(const std::string& id, bool single, int status, std::string_view body,
                            std::string_view network_error, std::string_view etag,
                            std::string_view last_modified) {
  CEF_REQUIRE_UI_THREAD();
  if (!started_) {  // Shutting down: drop the result, start nothing new.
    if (!single) running_ = false;
    return;
  }
  shields::ShieldsService::Get().OnListFetched(
      id, status, std::string(body), std::string(network_error), std::string(etag),
      std::string(last_modified), WallNow());
  if (single) {
    shields::ShieldsService::Get().EndListFetch(id);
    return;
  }
  FetchNext();
}

}  // namespace veyra
