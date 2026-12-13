#include "app/features/settings/site_data_clear.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <utility>

#include "app/services/sitedata/site_storage.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_devtools_message_observer.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra {
namespace {

constexpr size_t kInFlight = 8;
constexpr int64_t kTimeLimitMs = 30000;

class SiteStorageClearer : public CefDevToolsMessageObserver {
 public:
  SiteStorageClearer(CefRefPtr<CefBrowser> browser, std::vector<std::string> keys,
                     std::function<void(int, int)> done)
      : browser_(std::move(browser)), keys_(std::move(keys)), done_(std::move(done)) {}

  void Start() {
    CEF_REQUIRE_UI_THREAD();
    registration_ = browser_->GetHost()->AddDevToolsMessageObserver(this);
    CefPostDelayedTask(TID_UI, base::BindOnce([](CefRefPtr<SiteStorageClearer> self) { self->TimeUp(); },
                                              CefRefPtr<SiteStorageClearer>(this)),
                       kTimeLimitMs);
    Pump();
  }

  void OnDevToolsMethodResult(CefRefPtr<CefBrowser>, int message_id, bool success, const void*, size_t) override {
    CefPostTask(TID_UI, base::BindOnce(
                            [](CefRefPtr<SiteStorageClearer> self, int id, bool ok) { self->Answered(id, ok); },
                            CefRefPtr<SiteStorageClearer>(this), message_id, success));
  }

  // The page closed (or navigated to another process) before every answer came.
  void OnDevToolsAgentDetached(CefRefPtr<CefBrowser>) override {
    CefPostTask(TID_UI, base::BindOnce([](CefRefPtr<SiteStorageClearer> self) { self->Finish(); },
                                       CefRefPtr<SiteStorageClearer>(this)));
  }

 private:
  void Pump() {
    while (!finished_ && next_ < keys_.size() && in_flight_.size() < kInFlight) {
      const std::string& key = keys_[next_++];
      const sitedata::ClearCall call = sitedata::ClearCallFor(key);
      CefRefPtr<CefDictionaryValue> params = CefDictionaryValue::Create();
      params->SetString(call.param, call.value);
      params->SetString("storageTypes", "all");
      const int id = browser_->GetHost()->ExecuteDevToolsMethod(0, call.method, params);
      if (id == 0) {
        ++failed_;
      } else {
        in_flight_.emplace(id, key);
      }
    }
    if (next_ >= keys_.size() && in_flight_.empty()) Finish();
  }

  void Answered(int id, bool ok) {
    auto it = in_flight_.find(id);
    if (finished_ || it == in_flight_.end()) return;
    if (ok) {
      ++cleared_;
    } else {
      ++failed_;
      VLOG(1) << "settings: site data clear failed for one site";
    }
    in_flight_.erase(it);
    Pump();
  }

  void TimeUp() {
    if (finished_) return;
    LOG(WARNING) << "settings: site data clear still running after " << kTimeLimitMs << " ms";
    Finish();
  }

  void Finish() {
    if (finished_) return;
    finished_ = true;
    failed_ += static_cast<int>(in_flight_.size() + (keys_.size() - next_));
    in_flight_.clear();
    registration_ = nullptr;
    if (done_) {
      auto done = std::move(done_);
      done_ = nullptr;
      done(cleared_, failed_);
    }
  }

  CefRefPtr<CefBrowser> browser_;
  std::vector<std::string> keys_;
  std::function<void(int, int)> done_;
  CefRefPtr<CefRegistration> registration_;
  std::map<int, std::string> in_flight_;
  size_t next_ = 0;
  int cleared_ = 0;
  int failed_ = 0;
  bool finished_ = false;
  IMPLEMENT_REFCOUNTING(SiteStorageClearer);
};

}  // namespace

void ClearSiteStorage(CefRefPtr<CefBrowser> browser, std::vector<std::string> keys,
                      std::function<void(int cleared, int failed)> done) {
  CEF_REQUIRE_UI_THREAD();
  if (!browser || keys.empty()) {
    if (done) done(0, browser ? 0 : static_cast<int>(keys.size()));
    return;
  }
  CefRefPtr<SiteStorageClearer> clearer = new SiteStorageClearer(std::move(browser), std::move(keys), std::move(done));
  clearer->Start();
}

}  // namespace veyra
