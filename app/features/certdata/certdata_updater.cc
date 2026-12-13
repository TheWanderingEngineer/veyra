#include "app/features/certdata/certdata_updater.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <functional>
#include <optional>
#include <system_error>
#include <utility>

#include "app/core/settings.h"
#include "app/features/certdata/core/install.h"
#include "app/features/update/update_client.h"
#include "app/services/update/sha256.h"
#include "app/services/util/utf8_path.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_command_line.h"
#include "include/cef_component_updater.h"
#include "include/cef_task.h"
#include "include/cef_urlrequest.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"
#include "veyra_build_config.h"  // VEYRA_TEST_HOOKS

namespace veyra {
namespace {

constexpr int64_t kMinute = 60 * 1000;
constexpr int64_t kInterval = 6 * 60 * kMinute;
constexpr int64_t kRetryBase = 30 * kMinute;
// Re-evaluates the settings this often while off (a feed may be set later).
constexpr int64_t kOffRecheck = 10 * kMinute;

int64_t WallNow() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

}  // namespace

// One GET from the feed into memory.
class CertDataUpdater::Fetch : public CefURLRequestClient {
 public:
  using Done = std::function<void(const std::string& body, const std::string& error)>;
  Fetch(int64_t limit, Done done) : limit_(limit), done_(std::move(done)) {}

  void Start(const std::string& url) {
    CefRefPtr<CefRequest> request = CefRequest::Create();
    request->SetURL(url);
    request->SetMethod("GET");
    // As the update client: no cookies or stored credentials, no HTTP cache,
    // no redirects (a redirect would reach a host nobody configured).
    request->SetFlags(UR_FLAG_DISABLE_CACHE | UR_FLAG_NO_RETRY_ON_5XX | UR_FLAG_STOP_ON_REDIRECT);
    request_ = CefURLRequest::Create(request, this, nullptr);
  }
  void Cancel() {
    cancelled_ = true;
    if (request_) request_->Cancel();
  }

  void OnRequestComplete(CefRefPtr<CefURLRequest> request) override {
    CefRefPtr<Fetch> self(this);  // |done_| may drop the updater's reference.
    request_ = nullptr;
    if (cancelled_) return;
    CefRefPtr<CefResponse> response = request->GetResponse();
    const int status = response ? response->GetStatus() : 0;
    std::string error;
    if (too_large_) {
      error = "file larger than announced";
    } else if (request->GetRequestStatus() != UR_SUCCESS) {
      error = "network error " + std::to_string(static_cast<int>(request->GetRequestError()));
    } else if (status != 200) {
      error = "server answered HTTP " + std::to_string(status);
    }
    if (!error.empty()) body_.clear();
    done_(body_, error);
  }
  void OnUploadProgress(CefRefPtr<CefURLRequest>, int64_t, int64_t) override {}
  void OnDownloadProgress(CefRefPtr<CefURLRequest>, int64_t, int64_t) override {}
  void OnDownloadData(CefRefPtr<CefURLRequest> request, const void* data, size_t size) override {
    if (cancelled_ || too_large_) return;
    if (static_cast<int64_t>(body_.size() + size) > limit_) {
      too_large_ = true;
      body_.clear();
      request->Cancel();
      return;
    }
    body_.append(static_cast<const char*>(data), size);
  }
  bool GetAuthCredentials(bool, const CefString&, int, const CefString&, const CefString&,
                          CefRefPtr<CefAuthCallback>) override {
    return false;
  }

 private:
  const int64_t limit_;
  Done done_;
  CefRefPtr<CefURLRequest> request_;
  std::string body_;
  bool too_large_ = false;
  bool cancelled_ = false;
  IMPLEMENT_REFCOUNTING(Fetch);
};

// static
CertDataUpdater& CertDataUpdater::Get() {
  static CertDataUpdater* updater = new CertDataUpdater();  // Never destroyed.
  return *updater;
}

void CertDataUpdater::AddUser() {
  CEF_REQUIRE_UI_THREAD();
  if (users_++ > 0) return;
  root_ = RunUserDataRoot();
  ++generation_;
#if VEYRA_TEST_HOOKS
  CefRefPtr<CefCommandLine> cl = CefCommandLine::GetGlobalCommandLine();
  if (cl->HasSwitch("veyra-certdata-test-first-check")) {
    const long long s = std::atoll(cl->GetSwitchValue("veyra-certdata-test-first-check").ToString().c_str());
    if (s > 0 && s < 24 * 3600) first_delay_ms_ = s * 1000;
  }
#endif
  Schedule(first_delay_ms_);
}

void CertDataUpdater::RemoveUser() {
  CEF_REQUIRE_UI_THREAD();
  if (users_ == 0 || --users_ > 0) return;
  ++generation_;  // Pending timers, fetches and installs become no-ops.
  if (fetch_) {
    fetch_->Cancel();
    fetch_ = nullptr;
  }
  checking_ = false;
  queue_.clear();
}

bool CertDataUpdater::Enabled() {
  if (users_ == 0 || root_.empty()) return false;
  UpdateClient& updates = UpdateClient::Get();
  return !updates.FeedUrl().empty() && updates.AutoCheck();
}

void CertDataUpdater::Schedule(int64_t delay_ms) {
  CefPostDelayedTask(TID_UI, base::BindOnce([](int gen) { CertDataUpdater::Get().Tick(gen); },
                                            generation_),
                     delay_ms);
}

void CertDataUpdater::Tick(int generation) {
  if (generation != generation_ || users_ == 0 || checking_) return;
  if (!Enabled()) {
    Schedule(kOffRecheck);
    return;
  }
  StartCheck();
}

void CertDataUpdater::StartCheck() {
  checking_ = true;
  check_error_.clear();
  queue_.clear();
  base_ = certdata::FolderUrl(UpdateClient::Get().FeedUrl());
  const int gen = generation_;
  fetch_ = new Fetch(static_cast<int64_t>(certdata::kMaxIndexSize),
                     [gen](const std::string& body, const std::string& error) {
                       CertDataUpdater& u = CertDataUpdater::Get();
                       if (gen == u.generation_) u.OnIndex(body, error);
                     });
  fetch_->Start(base_ + "index.json");
}

void CertDataUpdater::OnIndex(const std::string& body, const std::string& error) {
  fetch_ = nullptr;
  if (!error.empty()) {
    Finish("index: " + error);
    return;
  }
  std::string parse_error;
  std::optional<std::vector<certdata::IndexEntry>> entries = certdata::ParseIndex(body, &parse_error);
  if (!entries) {
    Finish("index: " + parse_error);
    return;
  }
  for (certdata::IndexEntry& e : *entries) {
    Result& r = results_[e.spec->id];
    r.offered = e.version;
    r.error.clear();
    const std::optional<std::string> installed = certdata::HighestInstalledVersion(
        PathFromUtf8(root_) / e.spec->dir, e.spec->required_file);
    if (installed && certdata::CompareComponentVersions(e.version, *installed) <= 0) {
      r.state = "current";
    } else {
      queue_.push_back(std::move(e));
    }
  }
  NextDownload();
}

void CertDataUpdater::NextDownload() {
  if (queue_.empty()) {
    Finish(check_error_);
    return;
  }
  current_ = queue_.front();
  queue_.erase(queue_.begin());
  const int gen = generation_;
  fetch_ = new Fetch(current_.size, [gen](const std::string& body, const std::string& error) {
    CertDataUpdater& u = CertDataUpdater::Get();
    if (gen == u.generation_) u.OnFile(body, error);
  });
  fetch_->Start(base_ + current_.file);
}

void CertDataUpdater::OnFile(const std::string& body, const std::string& error) {
  fetch_ = nullptr;
  const std::string id = current_.spec->id;
  std::string why = error;
  if (why.empty() && static_cast<int64_t>(body.size()) != current_.size) {
    why = "file size differs from the index";
  }
  if (why.empty() && update::Sha256Of(body) != current_.sha256) why = "file hash differs from the index";
  if (!why.empty()) {
    OnInstalled(id, current_.version, why);
    return;
  }
  const int gen = generation_;
  CefPostTask(TID_FILE_USER_BLOCKING,
              base::BindOnce(
                  [](int gen, std::string root, const certdata::ComponentSpec* spec,
                     std::string version, std::string crx) {
                    std::string result =
                        certdata::InstallComponent(PathFromUtf8(root), *spec, version, crx);
                    CefPostTask(TID_UI, base::BindOnce(
                                            [](int gen, std::string id, std::string version,
                                               std::string result) {
                                              CertDataUpdater& u = CertDataUpdater::Get();
                                              if (gen == u.generation_) u.OnInstalled(id, version, result);
                                            },
                                            gen, std::string(spec->id), version, std::move(result)));
                  },
                  gen, root_, current_.spec, current_.version, body));
}

void CertDataUpdater::OnInstalled(const std::string& id, const std::string& version,
                                  const std::string& error) {
  Result& r = results_[id];
  const certdata::ComponentSpec* spec = certdata::FindComponent(id);
  const char* name = spec ? spec->name : "component";
  if (error.empty()) {
    r.state = "installed";
    r.error.clear();
    LOG(WARNING) << "certdata: " << name << " " << version
                 << " installed from the update server (used from the next start)";
  } else {
    r.state = "failed";
    r.error = error;
    LOG(ERROR) << "certdata: " << name << " " << version << " refused: " << error;
    if (check_error_.empty()) check_error_ = std::string(name) + ": " + error;
  }
  NextDownload();
}

void CertDataUpdater::Finish(const std::string& error) {
  checking_ = false;
  last_check_ = WallNow();
  last_error_ = error;
  int64_t delay = kInterval;
  if (error.empty()) {
    failures_ = 0;
  } else {
    ++failures_;
    delay = std::min(kInterval, kRetryBase << std::min(failures_ - 1, 4));
    LOG(WARNING) << "certdata: check failed: " << error;
  }
  Schedule(delay);
}

CefRefPtr<CefDictionaryValue> CertDataUpdater::Status() {
  CEF_REQUIRE_UI_THREAD();
  CefRefPtr<CefDictionaryValue> s = CefDictionaryValue::Create();
  s->SetBool("enabled", Enabled());
  s->SetBool("checking", checking_);
  s->SetDouble("lastCheck", static_cast<double>(last_check_));
  s->SetString("lastError", last_error_);
  CefRefPtr<CefComponentUpdater> chromium = CefComponentUpdater::GetComponentUpdater();
  CefRefPtr<CefListValue> list = CefListValue::Create();
  for (const certdata::ComponentSpec& spec : certdata::Components()) {
    CefRefPtr<CefDictionaryValue> c = CefDictionaryValue::Create();
    c->SetString("id", spec.id);
    c->SetString("name", spec.name);
    c->SetString("dir", spec.dir);
    std::optional<std::string> installed;
    if (!root_.empty()) {
      installed = certdata::HighestInstalledVersion(PathFromUtf8(root_) / spec.dir, spec.required_file);
    }
    c->SetString("installed", installed.value_or(""));
    CefRefPtr<CefComponent> active = chromium ? chromium->GetComponentByID(spec.id) : nullptr;
    c->SetString("active", active ? active->GetVersion().ToString() : "");
    const auto it = results_.find(spec.id);
    c->SetString("offered", it == results_.end() ? "" : it->second.offered);
    c->SetString("state", it == results_.end() ? "" : it->second.state);
    c->SetString("error", it == results_.end() ? "" : it->second.error);
    list->SetDictionary(list->GetSize(), c);
  }
  s->SetList("components", list);
  return s;
}

}  // namespace veyra
