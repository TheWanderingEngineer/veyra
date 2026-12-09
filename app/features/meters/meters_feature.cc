// "meters" feature (live usage meters, MEM-008; docs/bridge/meters.md): Veyra's own CPU, memory and network rates
// for the widget in Settings -> Memory and the optional new tab widget. Nothing runs in the background: a page asks
// for meters.sample once a second while it is visible; the answer samples the processes on a file thread (a few
// hundred microseconds) and compares with the previous sample. Network bytes are counted by a resource request
// handler (completed requests of normal windows, OnResourceLoadComplete) and by the downloads feature
// (NetCounters::DownloadProgress).

#include <chrono>
#include <memory>
#include <mutex>
#include <optional>

#include "app/features/feature.h"
#include "app/features/meters/core/meters_math.h"
#include "app/features/meters/process_stats.h"
#include "include/base/cef_callback.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"

namespace veyra {
namespace {

using meters::NetCounters;

int64_t MonoMs() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

// Shared by every profile's feature (one process tree). File thread + UI thread: guarded.
struct SamplerState {
  std::mutex mu;
  std::optional<meters::Sample> prev;
  std::optional<meters::Reading> last;
  int64_t last_ms = 0;
  bool busy = false;
};
SamplerState& State() {
  static SamplerState* s = new SamplerState();
  return *s;
}

// Answers within 400 ms of the last sample reuse it (two pages showing meters at once).
constexpr int64_t kReuseMs = 400;
// A previous sample older than this gives no rates (the page was hidden; a rate over minutes means nothing).
constexpr int64_t kMaxGapMs = 5000;

class CountingHandler : public CefResourceRequestHandler {
 public:
  void OnResourceLoadComplete(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, CefRefPtr<CefRequest> request,
                              CefRefPtr<CefResponse>, URLRequestStatus,
                              int64_t received_content_length) override {
    if (received_content_length > 0) NetCounters::Get().AddDown(static_cast<uint64_t>(received_content_length));
    if (CefRefPtr<CefPostData> post = request ? request->GetPostData() : nullptr) {
      CefPostData::ElementVector elements;
      post->GetElements(elements);
      uint64_t up = 0;
      for (const auto& e : elements) up += e->GetBytesCount();
      if (up) NetCounters::Get().AddUp(up);
    }
  }

 private:
  IMPLEMENT_REFCOUNTING(CountingHandler);
};

CefRefPtr<CefDictionaryValue> ReadingDict(const meters::Reading& r) {
  static const uint64_t total = meters::TotalMemoryBytes();
  static const int cores = meters::LogicalCores();
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  d->SetBool("hasRates", r.has_rates);
  d->SetDouble("cpu", r.cpu_percent);
  d->SetDouble("mem", static_cast<double>(r.mem_bytes));
  d->SetDouble("down", r.down_bps);
  d->SetDouble("up", r.up_bps);
  d->SetInt("processes", r.processes);
  d->SetDouble("totalMem", static_cast<double>(total));
  d->SetInt("cores", cores);
  return d;
}

class MetersFeature : public Feature {
 public:
  std::string_view name() const override { return "meters"; }

  CefRefPtr<CefResourceRequestHandler> GetResourceRequestHandler() override {
    if (!handler_) handler_ = new CountingHandler();
    return handler_;
  }

  bool AllowCommandFromPage(std::string_view page_host, std::string_view cmd) const override {
    // Settings > Memory, the new tab widget and the Dashboard's widget (WRK-005).
    return cmd == "meters.sample" && (page_host == "settings" || page_host == "newtab" || page_host == "dashboard");
  }

  void HandleCommand(const BridgeRequest& request, BridgeCallback callback) override {
    if (request.cmd != "meters.sample") return ReplyError(callback, 404, "unknown command");
    SamplerState& st = State();
    {
      std::lock_guard<std::mutex> lock(st.mu);
      if (st.last && MonoMs() - st.last_ms < kReuseMs) return ReplyDictionary(callback, ReadingDict(*st.last));
      if (st.busy) {
        // Another page's sample is in flight: answer with the last one (or a memory-only reading).
        return ReplyDictionary(callback, ReadingDict(st.last.value_or(meters::Reading{})));
      }
      st.busy = true;
    }
    CefPostTask(TID_FILE_USER_VISIBLE, base::BindOnce(
                                           [](BridgeCallback cb) {
                                             meters::Sample cur;
                                             cur.procs = meters::SampleProcesses();
                                             cur.net_down = NetCounters::Get().down();
                                             cur.net_up = NetCounters::Get().up();
                                             cur.at_ms = MonoMs();
                                             SamplerState& s = State();
                                             meters::Reading r;
                                             {
                                               std::lock_guard<std::mutex> lock(s.mu);
                                               const bool fresh = s.prev && cur.at_ms - s.prev->at_ms <= kMaxGapMs;
                                               r = meters::Compute(fresh ? &*s.prev : nullptr, cur,
                                                                   meters::LogicalCores());
                                               s.prev = std::move(cur);
                                               s.last = r;
                                               s.last_ms = MonoMs();
                                               s.busy = false;
                                             }
                                             CefRefPtr<CefDictionaryValue> d = ReadingDict(r);
                                             PostToUi([cb, d] { ReplyDictionary(cb, d); });
                                           },
                                           callback));
  }

 private:
  CefRefPtr<CountingHandler> handler_;
};

VEYRA_REGISTER_FEATURE(MetersFeature);

}  // namespace
}  // namespace veyra
