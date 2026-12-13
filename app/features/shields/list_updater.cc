#include "app/features/shields/list_updater.h"

#include <algorithm>
#include <chrono>
#include <string>
#include <string_view>

#include "app/features/shields/list_download.h"
#include "app/services/shields/filter_lists.h"
#include "app/services/shields/list_update.h"
#include "app/services/shields/shields_service.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_task.h"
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
  const std::string test_url = user ? std::string() : TestListUrl(id);
  ListDownloadRequest request;  // app/features/shields/list_download.h: no cookies, no HTTP cache.
  request.url = test_url.empty() ? shields::ShieldsService::Get().ListUrl(id) : test_url;
  if (it != state.lists.end()) request.headers = shields::ConditionalHeaders(it->second);
  request.max_bytes = user ? shields::kMaxUserListBytes : shields::kMaxListBytes;
  // User lists: only the address the user gave is fetched (no redirects).
  request.stop_on_redirect = user;
  DownloadList(std::move(request), [id, single, user](ListDownloadResult r) {
    std::string error = std::move(r.error);
    if (r.too_large && user) {
      error = "list too large (the limit is 10 MB)";
    } else if (r.redirected) {
      error = r.location.empty() ? "the address redirects elsewhere"
                                 : "the address redirects to " + r.location + " (add that address instead)";
    }
    ListUpdater::Get().OnFetched(id, single, r.status, r.body, error, r.etag, r.last_modified);
  });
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
