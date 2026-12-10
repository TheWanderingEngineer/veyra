// "memory" feature: decides when background tabs go to sleep (MEM-001),
// which never do (MEM-002) and reacts to OS memory pressure (MEM-003); the
// window code does the sleeping itself (FeatureHost::SleepTab,
// app/core/veyra_window_memory.cc). The rules are CEF-free in
// app/core/tabs/tab_sleep.h (unit tested).
//
// Per profile (PRF-001): its own prefs (memory.sleepAfter,
// memory.sleepPinned, memory.neverSleepSites) and only its own windows'
// tabs. Private windows of the profile behave the same (sleeping writes
// nothing to disk).
//
// Timing without polling (PERF-040): one delayed task for the earliest
// moment a tab becomes due, re-planned on tab events and setting changes,
// coalesced to 10 s steps. Memory pressure comes from
// app/platform/memory_pressure.h (event-driven).
//
// --veyra-memory-test: "auto" means 4 s, no minimum inactivity under pressure,
// 250 ms steps (app/core/memory_selftest.cc).
//
// Bridge (docs/bridge/memory.md), callers: sidebar, veyra://settings:
//   memory.getSettings {}                         -> Settings
//   memory.setSettings {sleepAfter?, sleepPinned?} -> Settings
//   memory.addSite {site} / memory.removeSite {site} -> Settings
// Event memory.changed {Settings} after every change of its prefs.
//
// Covers: MEM-001, MEM-002, MEM-003, PERF-040, PERF-044

#include <algorithm>
#include <chrono>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "app/core/tabs/tab_sleep.h"
#include "app/features/feature.h"
#include "app/platform/memory_pressure.h"
#include "app/services/prefs/prefs.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_command_line.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"
#include "veyra_build_config.h"

namespace veyra {
namespace {

#if VEYRA_TEST_HOOKS
constexpr char kMemoryTestSwitch[] = "veyra-memory-test";
#endif
constexpr int64_t kTestTimeoutMs = 4000;
constexpr int64_t kStepMs = 10 * 1000;
constexpr int64_t kTestStepMs = 250;
// A tab whose page check is running is not asked again before this.
constexpr int64_t kInFlightMs = 10 * 1000;
constexpr size_t kMaxSiteArgBytes = 2048;

int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

// Outcomes after which the tab is not asked again for a while: the page
// check refused it (or did not answer).
bool IsPageRefusal(tabs::SleepOutcome outcome) {
  switch (outcome) {
    case tabs::SleepOutcome::kPlayingMedia:
    case tabs::SleepOutcome::kUnsavedInput:
    case tabs::SleepOutcome::kProbeFailed:
    case tabs::SleepOutcome::kDevTools:
    case tabs::SleepOutcome::kCapturing:
    case tabs::SleepOutcome::kBusyPage:
      return true;
    default:
      return false;
  }
}

class MemoryFeature : public Feature {
 public:
  std::string_view name() const override { return "memory"; }

  void Start(FeatureHost& host) override {
    host_ = &host;
    prefs::Prefs& prefs = host.Prefs();
    prefs.Register(tabs::kSleepAfterPref, std::string(tabs::kDefaultSleepAfter));
    prefs.Register(tabs::kSleepPinnedPref, false);
    prefs.Register(tabs::kNeverSleepSitesPref, std::string());
    // A value written by another build that is not a choice any more.
    if (!tabs::IsValidSleepAfter(prefs.GetString(tabs::kSleepAfterPref))) {
      prefs.Reset(tabs::kSleepAfterPref);
    }
    ram_bytes_ = platform::InstalledMemoryBytes();
#if VEYRA_TEST_HOOKS  // Short timeouts for --veyra-memory-test (test builds only).
    test_mode_ = CefCommandLine::GetGlobalCommandLine()->HasSwitch(kMemoryTestSwitch);
#endif
    prefs_observer_ = prefs.AddObserver([this](const std::string& key) {
      if (key.rfind("memory.", 0) != 0) return;
      host_->Broadcast("memory.changed", SettingsDict());
      Replan();
    });
    pressure_observer_ = platform::AddMemoryPressureObserver(
        [this, alive = std::weak_ptr<bool>(alive_)] {
          if (alive.lock()) OnMemoryPressure();
        });
    LOG(INFO) << "Tab sleeping: installed RAM " << (ram_bytes_ >> 20) << " MB, auto timeout "
              << tabs::AutoSleepMinutes(ram_bytes_) << " min";
  }

  void Shutdown() override {
    alive_.reset();
    ++timer_generation_;
    if (pressure_observer_) platform::RemoveMemoryPressureObserver(pressure_observer_);
    pressure_observer_ = 0;
    if (host_ && prefs_observer_) host_->Prefs().RemoveObserver(prefs_observer_);
    prefs_observer_ = 0;
    host_ = nullptr;
  }

  // ---- Tab events: when did each tab stop being active?

  void OnTabCreated(const TabInfo& info) override {
    inactive_since_[info.tab_id] = NowMs();
    if (info.active) NoteActive(info);
    Replan();
  }

  void OnTabActivated(const TabInfo& info) override {
    NoteActive(info);
    Replan();
  }

  void OnTabClosed(const TabInfo& info, bool window_closing) override {
    inactive_since_.erase(info.tab_id);
    retry_after_.erase(info.tab_id);
    sleeping_.erase(info.tab_id);
    auto it = active_by_window_.find(info.window_id);
    if (it != active_by_window_.end() && it->second == info.tab_id) active_by_window_.erase(it);
  }

  void OnTabStripChanged(int window_id, const std::vector<TabInfo>& tabs,
                         const std::vector<TabGroupInfo>& groups) override {
    const int64_t now = NowMs();
    for (const TabInfo& t : tabs) {
      if (!inactive_since_.count(t.tab_id)) inactive_since_[t.tab_id] = now;
      // Woken in the background (Reload on a sleeping tab): counts from now.
      if (sleeping_.count(t.tab_id) && !t.sleeping) inactive_since_[t.tab_id] = now;
      if (t.sleeping) {
        sleeping_.insert(t.tab_id);
      } else {
        sleeping_.erase(t.tab_id);
      }
      if (t.active) NoteActive(t);
    }
    Replan();
  }

  void OnWindowClosed(int window_id, bool last_window) override {
    active_by_window_.erase(window_id);
  }

  // ---- Bridge

  bool AllowCommandFromPage(std::string_view page_host, std::string_view cmd) const override {
    return page_host == "settings";
  }

  void HandleCommand(const BridgeRequest& request, BridgeCallback callback) override {
    prefs::Prefs& prefs = host_->Prefs();
    CefRefPtr<CefDictionaryValue> args = request.args;
    if (request.cmd == "memory.getSettings") {
      ReplyDictionary(callback, SettingsDict());
      return;
    }
    if (request.cmd == "memory.setSettings") {
      std::optional<std::string> sleep_after;
      std::optional<bool> sleep_pinned;
      if (args->HasKey("sleepAfter")) {
        if (args->GetType("sleepAfter") != VTYPE_STRING ||
            !tabs::IsValidSleepAfter(args->GetString("sleepAfter").ToString())) {
          ReplyError(callback, 400, "sleepAfter: one of auto, off, 5, 15, 30, 60, 120");
          return;
        }
        sleep_after = args->GetString("sleepAfter").ToString();
      }
      if (args->HasKey("sleepPinned")) {
        if (args->GetType("sleepPinned") != VTYPE_BOOL) {
          ReplyError(callback, 400, "sleepPinned must be a boolean");
          return;
        }
        sleep_pinned = args->GetBool("sleepPinned");
      }
      if (!sleep_after && !sleep_pinned) {
        ReplyError(callback, 400, "expected {sleepAfter?, sleepPinned?}");
        return;
      }
      if (sleep_after) prefs.Set(tabs::kSleepAfterPref, *sleep_after);
      if (sleep_pinned) prefs.Set(tabs::kSleepPinnedPref, *sleep_pinned);
      ReplyDictionary(callback, SettingsDict());
      return;
    }
    if (request.cmd == "memory.addSite" || request.cmd == "memory.removeSite") {
      if (args->GetType("site") != VTYPE_STRING ||
          args->GetString("site").ToString().size() > kMaxSiteArgBytes) {
        ReplyError(callback, 400, "expected {site: string}");
        return;
      }
      const std::string site = tabs::NormalizeSite(args->GetString("site").ToString());
      if (site.empty()) {
        ReplyError(callback, 400, "not a valid site (e.g. example.com)");
        return;
      }
      std::vector<std::string> sites = Sites();
      auto it = std::find(sites.begin(), sites.end(), site);
      if (request.cmd == "memory.addSite") {
        if (it == sites.end()) {
          if (sites.size() >= tabs::kMaxNeverSleepSites) {
            ReplyError(callback, 409, "the list is full");
            return;
          }
          sites.push_back(site);
        }
      } else if (it != sites.end()) {
        sites.erase(it);
      }
      prefs.Set(tabs::kNeverSleepSitesPref, tabs::JoinSiteList(sites));
      ReplyDictionary(callback, SettingsDict());
      return;
    }
    ReplyError(callback, 404, "unknown command");
  }

 private:
  std::vector<std::string> Sites() const {
    return tabs::ParseSiteList(host_->Prefs().GetString(tabs::kNeverSleepSitesPref));
  }

  // The timeout in effect (0: automatic sleeping is off).
  // Test mode shortens "auto" only, so a test can still pick a long timeout.
  int64_t TimeoutMs() const {
    const std::string choice = host_->Prefs().GetString(tabs::kSleepAfterPref);
    const int minutes = tabs::SleepAfterMinutes(choice, ram_bytes_);
    if (minutes == 0) return 0;
    if (test_mode_ && choice == "auto") return kTestTimeoutMs;
    return int64_t{minutes} * 60 * 1000;
  }

  tabs::SleepPolicy Policy() const {
    tabs::SleepPolicy policy;
    policy.timeout_ms = TimeoutMs();
    policy.sleep_pinned = host_->Prefs().GetBool(tabs::kSleepPinnedPref);
    policy.never_sleep_sites = Sites();
    return policy;
  }

  std::vector<tabs::SleepCandidate> Candidates(int64_t now) {
    std::vector<tabs::SleepCandidate> out;
    for (const TabInfo& info : host_->AllTabs()) {
      tabs::SleepCandidate c;
      c.id = info.tab_id;
      c.active = info.active;
      c.pinned = info.pinned;
      c.sleeping = info.sleeping;
      c.capturing = info.capturing;
      c.keep_awake = info.keep_awake;  // MEM-009.
      c.url = info.url;
      auto since = inactive_since_.find(info.tab_id);
      c.inactive_since_ms = since == inactive_since_.end() ? now : since->second;
      auto retry = retry_after_.find(info.tab_id);
      c.retry_after_ms = retry == retry_after_.end() ? 0 : retry->second;
      out.push_back(std::move(c));
    }
    return out;
  }

  CefRefPtr<CefDictionaryValue> SettingsDict() const {
    CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
    const prefs::Prefs& prefs = host_->Prefs();
    out->SetString("sleepAfter", prefs.GetString(tabs::kSleepAfterPref));
    out->SetInt("autoMinutes", tabs::AutoSleepMinutes(ram_bytes_));
    // Rounded to whole GB for display ("Automatic: 30 minutes for 16 GB").
    out->SetInt("ramGb", static_cast<int>((ram_bytes_ + (512ull << 20)) >> 30));
    out->SetBool("sleepPinned", prefs.GetBool(tabs::kSleepPinnedPref));
    CefRefPtr<CefListValue> sites = CefListValue::Create();
    size_t i = 0;
    for (const std::string& s : Sites()) sites->SetString(i++, s);
    out->SetList("neverSleepSites", sites);
    return out;
  }

  void NoteActive(const TabInfo& info) {
    const int64_t now = NowMs();
    auto it = active_by_window_.find(info.window_id);
    if (it != active_by_window_.end() && it->second != info.tab_id) {
      inactive_since_[it->second] = now;  // The previously active tab.
    }
    active_by_window_[info.window_id] = info.tab_id;
    inactive_since_[info.tab_id] = now;
  }

  // Schedules the next check for the earliest due tab (one pending task).
  void Replan() {
    if (!host_) return;
    const int64_t now = NowMs();
    const std::optional<int64_t> due = tabs::NextSleepDue(Candidates(now), Policy(), now);
    if (!due) return;
    const int64_t step = test_mode_ ? kTestStepMs : kStepMs;
    int64_t delay = std::max<int64_t>(*due - now, step);
    delay = (delay + step - 1) / step * step;  // Coalesce wake-ups.
    const int64_t at = now + delay;
    // An earlier check is already pending: it re-plans when it runs.
    if (timer_at_ && *timer_at_ > now && *timer_at_ <= at) return;
    timer_at_ = at;
    const int generation = ++timer_generation_;
    CefPostDelayedTask(TID_UI,
                       base::BindOnce(
                           [](std::weak_ptr<bool> alive, MemoryFeature* self, int generation) {
                             if (alive.lock()) self->OnTimer(generation);
                           },
                           std::weak_ptr<bool>(alive_), this, generation),
                       delay);
  }

  void OnTimer(int generation) {
    if (generation != timer_generation_ || !host_) return;
    timer_at_.reset();
    const int64_t now = NowMs();
    const std::vector<int> due = tabs::DueForSleep(Candidates(now), Policy(), now);
    for (int id : due) Sleep(id, now);
    Replan();
  }

  void OnMemoryPressure() {
    if (!host_) return;
    const int64_t now = NowMs();
    const std::vector<int> victims = tabs::PressureVictims(
        Candidates(now), Policy(), now, test_mode_ ? 0 : tabs::kPressureMinInactiveMs);
    LOG(WARNING) << "Memory pressure: " << victims.size() << " tab(s) to sleep";
    for (int id : victims) Sleep(id, now);
  }

  void Sleep(int id, int64_t now) {
    retry_after_[id] = now + kInFlightMs;
    host_->SleepTab(id, [this, alive = std::weak_ptr<bool>(alive_), id](tabs::SleepOutcome o) {
      if (!alive.lock()) return;
      if (IsPageRefusal(o)) {
        retry_after_[id] = NowMs() + tabs::kRefusalBackoffMs;
      } else {
        retry_after_.erase(id);
      }
      Replan();
    });
  }

  FeatureHost* host_ = nullptr;
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
  uint64_t ram_bytes_ = 0;
  bool test_mode_ = false;
  int prefs_observer_ = 0;
  int pressure_observer_ = 0;
  std::map<int, int64_t> inactive_since_;  // tab id -> ms
  std::map<int, int64_t> retry_after_;     // tab id -> ms
  std::set<int> sleeping_;
  std::map<int, int> active_by_window_;    // window id -> tab id
  std::optional<int64_t> timer_at_;
  int timer_generation_ = 0;
};

}  // namespace

VEYRA_REGISTER_FEATURE(MemoryFeature);

}  // namespace veyra
