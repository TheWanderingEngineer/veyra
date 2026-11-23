#include "app/core/gpu_crashes.h"

#include <atomic>
#include <chrono>
#include <map>
#include <string>
#include <utility>

#include "app/core/settings.h"
#include "app/core/veyra_window.h"
#include "app/features/reliability/core/gpu_crashes.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra::gpu {
namespace {

constexpr char kDisableGpuSwitch[] = "disable-gpu";
// Chromium's recent GPU crash count, on the main GPU process only.
constexpr char kRecentCrashCountSwitch[] = "gpu-recent-crash-count";

// Set once on the main thread before CEF starts, read on the UI thread.
bool g_active = true;
bool g_setting = true;
// IO thread (and the UI thread for render processes): GPU launches so far.
std::atomic<int> g_gpu_launches{0};

reliability::GpuCrashTracker& Tracker() {
  static reliability::GpuCrashTracker tracker;
  return tracker;
}

std::map<int, std::function<void()>>& Observers() {
  static std::map<int, std::function<void()>> observers;
  return observers;
}
int g_next_observer = 1;

void NotifyObservers() {
  const auto copy = Observers();  // An observer may remove itself.
  for (const auto& [id, observer] : copy) observer();
}

int64_t WallNowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

void ShowOffer() {
  Notice notice;
  notice.id = kOfferNoticeId;
  notice.text =
      "Veyra's graphics process keeps crashing. Turning off hardware acceleration may help.";
  notice.actions.push_back({"Turn off hardware acceleration", [] {
                              SetHardwareAccelerationSetting(false, [](bool ok) {
                                Notice saved;
                                saved.id = kSavedNoticeId;
                                saved.text =
                                    ok ? "Hardware acceleration turns off when you restart Veyra."
                                       : "Couldn't save the setting. Try again in Settings \xE2\x80\x93 System.";
                                VeyraWindow::ShowAppNotice(saved);
                              });
                            }});
  if (!VeyraWindow::ShowAppNotice(notice)) {
    LOG(WARNING) << "gpu: no window to offer turning hardware acceleration off";
  }
}

// |chromium_count|: Chromium's own recent crash count for the new process.
void OnGpuCrash(std::string chromium_count) {
  CEF_REQUIRE_UI_THREAD();
  const bool offer = Tracker().OnCrash(WallNowMs(), g_active);
  LOG(WARNING) << "gpu: the GPU process was restarted (crash " << Tracker().total()
               << " this run, " << Tracker().recent() << " recent, Chromium: "
               << chromium_count.substr(0, 8) << ")"
               << (offer ? "; offering to turn hardware acceleration off" : "");
  if (offer) ShowOffer();
  NotifyObservers();
}

}  // namespace

void ApplyStartupSwitches(CefRefPtr<CefCommandLine> command_line) {
  g_setting = reliability::ReadHardwareAccelerationEnabled(RunUserDataRoot());
  if (!g_setting && !command_line->HasSwitch(kDisableGpuSwitch)) {
    command_line->AppendSwitch(kDisableGpuSwitch);
  }
  g_active = !command_line->HasSwitch(kDisableGpuSwitch);
  if (!g_active) LOG(WARNING) << "gpu: hardware acceleration is off for this run";
}

void OnChildProcessLaunch(CefRefPtr<CefCommandLine> command_line) {
  const reliability::ChildLaunch kind = reliability::ClassifyChildLaunch(
      command_line->GetSwitchValue("type").ToString(), command_line->HasSwitch(kRecentCrashCountSwitch));
  if (kind != reliability::ChildLaunch::kGpuMain) return;
  if (g_gpu_launches.fetch_add(1) == 0) return;  // The first start.
  CefPostTask(TID_UI, base::BindOnce(&OnGpuCrash,
                                     command_line->GetSwitchValue(kRecentCrashCountSwitch).ToString()));
}

bool HardwareAccelerationActive() { return g_active; }

bool HardwareAccelerationSetting() { return g_setting; }

void SetHardwareAccelerationSetting(bool enabled, std::function<void(bool ok)> done) {
  CEF_REQUIRE_UI_THREAD();
  const std::string root = RunUserDataRoot();
  CefPostTask(TID_FILE_USER_BLOCKING,
              base::BindOnce(
                  [](std::string root, bool enabled, std::function<void(bool)> done) {
                    const bool ok = reliability::WriteHardwareAccelerationEnabled(root, enabled);
                    CefPostTask(TID_UI, base::BindOnce(
                                            [](bool ok, bool enabled, std::function<void(bool)> done) {
                                              if (ok) {
                                                g_setting = enabled;
                                                LOG(WARNING) << "gpu: hardware acceleration "
                                                             << (enabled ? "on" : "off")
                                                             << " from the next start";
                                                VeyraWindow::HideAppNotice(kOfferNoticeId);
                                                NotifyObservers();
                                              }
                                              if (done) done(ok);
                                            },
                                            ok, enabled, std::move(done)));
                  },
                  root, enabled, std::move(done)));
}

int CrashesThisRun() { return Tracker().total(); }

int AddObserver(std::function<void()> observer) {
  const int id = g_next_observer++;
  Observers()[id] = std::move(observer);
  return id;
}

void RemoveObserver(int id) { Observers().erase(id); }

}  // namespace veyra::gpu
