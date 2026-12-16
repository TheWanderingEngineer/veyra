#include "app/features/taskmanager/process_report.h"

#include <algorithm>
#include <map>
#include <set>
#include <utility>

#if defined(_WIN32)
#include <windows.h>
#else
#include <unistd.h>
#endif

#include "include/wrapper/cef_helpers.h"

namespace veyra::process_report {
namespace {

struct State {
  std::vector<UiBrowser> ui;
  // browser id -> frame id -> pid
  std::map<int, std::map<std::string, int64_t>> pids;
  std::function<void()> listener;
  uint64_t replies = 0;
};
State& S() {
  static State* s = new State();  // UI thread only; never destroyed (no exit-time destructor)
  return *s;
}

constexpr size_t kMaxFrames = 64;

}  // namespace

void RegisterUiBrowser(CefRefPtr<CefBrowser> browser, const std::string& label) {
  CEF_REQUIRE_UI_THREAD();
  if (!browser) return;
  UnregisterUiBrowser(browser);
  S().ui.push_back({browser, label});
}

void UnregisterUiBrowser(CefRefPtr<CefBrowser> browser) {
  CEF_REQUIRE_UI_THREAD();
  if (!browser) return;
  auto& ui = S().ui;
  ui.erase(std::remove_if(ui.begin(), ui.end(), [&](const UiBrowser& b) { return b.browser->IsSame(browser); }),
           ui.end());
  S().pids.erase(browser->GetIdentifier());
}

std::vector<UiBrowser> UiBrowsers() {
  CEF_REQUIRE_UI_THREAD();
  return S().ui;
}

int Query(CefRefPtr<CefBrowser> browser) {
  CEF_REQUIRE_UI_THREAD();
  if (!browser) return 0;
  std::vector<CefString> ids;
  browser->GetFrameIdentifiers(ids);
  int sent = 0;
  for (const CefString& id : ids) {
    if (static_cast<size_t>(sent) >= kMaxFrames) break;
    CefRefPtr<CefFrame> frame = browser->GetFrameByIdentifier(id);
    if (!frame || !frame->IsValid()) continue;
    frame->SendProcessMessage(PID_RENDERER, CefProcessMessage::Create(kQueryMessage));
    ++sent;
  }
  return sent;
}

bool HandleReply(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, CefRefPtr<CefProcessMessage> message) {
  if (!message || message->GetName() != kReplyMessage) return false;
  CEF_REQUIRE_UI_THREAD();
  CefRefPtr<CefListValue> args = message->GetArgumentList();
  if (!browser || !frame || !args || args->GetSize() < 1) return true;
  // The renderer says which process it is; a value that is not a plausible pid is ignored. The browser only uses it
  // to label rows: ending a process re-checks that the pid is one of Veyra's children (task_model.h MayEnd).
  const double pid = args->GetType(0) == VTYPE_DOUBLE ? args->GetDouble(0)
                     : args->GetType(0) == VTYPE_INT  ? static_cast<double>(args->GetInt(0))
                                                      : 0;
  if (pid >= 1 && pid < 4294967296.0) {
    S().pids[browser->GetIdentifier()][frame->GetIdentifier().ToString()] = static_cast<int64_t>(pid);
  }
  ++S().replies;
  if (S().listener) S().listener();
  return true;
}

int64_t PidOf(int browser_id, const std::string& frame_id) {
  auto b = S().pids.find(browser_id);
  if (b == S().pids.end()) return 0;
  auto f = b->second.find(frame_id);
  return f == b->second.end() ? 0 : f->second;
}

void SetReplyListener(std::function<void()> listener) { S().listener = std::move(listener); }

uint64_t RepliesReceived() { return S().replies; }

void Retain(const std::vector<int>& live_browser_ids) {
  const std::set<int> live(live_browser_ids.begin(), live_browser_ids.end());
  auto& pids = S().pids;
  for (auto it = pids.begin(); it != pids.end();) {
    it = live.count(it->first) ? std::next(it) : pids.erase(it);
  }
}

bool HandleQuery(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, CefRefPtr<CefProcessMessage> message) {
  if (!message || message->GetName() != kQueryMessage) return false;
  if (!frame) return true;
#if defined(_WIN32)
  const double pid = static_cast<double>(GetCurrentProcessId());
#else
  const double pid = static_cast<double>(getpid());
#endif
  CefRefPtr<CefProcessMessage> reply = CefProcessMessage::Create(kReplyMessage);
  reply->GetArgumentList()->SetDouble(0, pid);
  frame->SendProcessMessage(PID_BROWSER, reply);
  return true;
}

}  // namespace veyra::process_report
