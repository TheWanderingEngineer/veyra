// "taskmanager" feature (MEM-007, docs/bridge/taskmanager.md): veyra://task-manager lists Veyra's processes (the
// browser, GPU, utilities, every tab's renderer, extensions and Veyra's own pages) with memory, CPU and process id,
// and ends a page's process on request.
//
// Nothing runs while the page is closed or hidden: the page asks for taskmanager.snapshot every 2 s while it is
// visible. A snapshot asks every frame which process it runs in (process_report.h; the answers take a few
// milliseconds, at most kWaitMs is waited), samples the process tree on a file thread (meters/process_stats.h) and
// builds the rows (core/task_model.h). Ending a process samples the tree again and checks the pid, its start time
// and its kind first: never the browser, never Veyra's own pages, never a process that is not Veyra's.
//
// Covers: MEM-007

#include <chrono>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <thread>
#include <utility>

#include "app/core/internal_pages.h"
#include "app/core/veyra_window.h"
#include "app/features/feature.h"
#include "app/features/meters/process_stats.h"
#include "app/features/taskmanager/core/task_model.h"
#include "app/features/taskmanager/process_report.h"
#include "include/base/cef_callback.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra {
namespace {

using taskmanager::ProcInfo;
using taskmanager::Task;

constexpr char kPageHost[] = "task-manager";
constexpr char kPageUrl[] = "veyra://task-manager/";
// The longest a snapshot waits for the renderers' answers (a busy renderer answers later: its row then shows without
// its tab for one refresh). Background tabs' renderers run at a low priority and may take longer to answer the first
// time; once a page's process is known, its answer only confirms it, so later snapshots wait less.
constexpr int64_t kWaitMs = 250;
constexpr int64_t kFirstWaitMs = 1500;  // a page whose process is not known yet
// CPU: Windows shows a share of the whole machine (Task Manager), macOS a share of one core (Activity Monitor).
#if defined(_WIN32)
constexpr bool kCpuOfMachine = true;
#else
constexpr bool kCpuOfMachine = false;
#endif

int64_t MonoMs() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

// One process tree for every profile. UI thread only.
struct TmState {
  taskmanager::CpuTracker cpu;
  // The last snapshot's tasks (for endProcess's check) and the callbacks waiting for the snapshot in flight.
  std::vector<Task> tasks;
  std::vector<BridgeCallback> waiting;
  bool busy = false;
  // Snapshot in flight.
  uint64_t replies_needed = 0;  // RepliesReceived() value that means every frame answered
  bool replies_done = false;
  bool sample_done = false;
  int64_t sample_ms = 0;  // when the OS sample (CPU times) was taken: the CPU rate's clock
  int64_t started_ms = 0;
  std::vector<ProcInfo> procs;
  std::vector<VeyraWindow::PageBrowser> pages;
  std::vector<process_report::UiBrowser> ui;
  uint64_t seq = 0;
};
TmState& S() {
  static TmState* s = new TmState();  // never destroyed (no exit-time destructor)
  return *s;
}

std::vector<ProcInfo> ToProcInfo(const std::vector<meters::ProcDetail>& details) {
  std::vector<ProcInfo> out;
  out.reserve(details.size());
  for (const meters::ProcDetail& d : details) {
    ProcInfo p;
    p.pid = d.pid;
    p.ppid = d.ppid;
    p.start_id = d.start_id;
    p.cpu_ns = d.cpu_ns;
    p.mem_bytes = d.mem_bytes;
    p.exe = d.exe;
    p.command_line = d.command_line;
    p.is_browser = d.is_self;
    out.push_back(std::move(p));
  }
  return out;
}

// The tasks the browser knows: each page browser's main frame, and its frames in other processes (other sites).
std::vector<Task> CollectTasks(const std::vector<VeyraWindow::PageBrowser>& pages,
                               const std::vector<process_report::UiBrowser>& ui) {
  std::vector<Task> tasks;
  auto add_frames = [&tasks](CefRefPtr<CefBrowser> browser, Task main) {
    if (!browser) return;
    CefRefPtr<CefFrame> top = browser->GetMainFrame();
    if (!top) return;
    const int id = browser->GetIdentifier();
    main.pid = process_report::PidOf(id, top->GetIdentifier().ToString());
    if (main.pid) tasks.push_back(main);
    std::vector<CefString> frame_ids;
    browser->GetFrameIdentifiers(frame_ids);
    std::set<int64_t> seen{main.pid};
    for (const CefString& fid : frame_ids) {
      const int64_t pid = process_report::PidOf(id, fid.ToString());
      if (!pid || seen.count(pid)) continue;  // same process as the page (or not known yet)
      seen.insert(pid);
      CefRefPtr<CefFrame> f = browser->GetFrameByIdentifier(fid);
      Task sub;
      sub.pid = pid;
      sub.kind = main.kind == "ui" ? "ui" : "subframe";
      sub.url = f ? f->GetURL().ToString() : std::string();
      sub.title = main.kind == "ui" ? main.title : "Subframe: " + taskmanager::SiteOf(sub.url);
      sub.tab_id = main.tab_id;
      sub.window_id = main.window_id;
      sub.is_private = main.is_private;
      tasks.push_back(std::move(sub));
    }
  };
  for (const VeyraWindow::PageBrowser& p : pages) {
    Task t;
    t.kind = p.is_tab ? "tab" : "ui";
    // A private tab without a title shows "Private tab", never its address.
    t.title = !p.is_tab ? "Sidebar" : !p.title.empty() ? p.title : p.is_private ? "Private tab" : p.url;
    t.favicon = p.is_tab ? p.favicon : std::string();
    t.url = p.url;
    t.tab_id = p.tab_id;
    t.window_id = p.window_id;
    t.is_private = p.is_private;
    t.active = p.active;
    add_frames(p.browser, std::move(t));
  }
  for (const process_report::UiBrowser& b : ui) {
    Task t;
    t.kind = "ui";
    t.title = b.label;
    add_frames(b.browser, std::move(t));
  }
  return tasks;
}

CefRefPtr<CefDictionaryValue> RowsValue(const std::vector<taskmanager::Row>& rows,
                                        const std::vector<ProcInfo>& procs) {
  std::map<int64_t, uint64_t> start;
  for (const ProcInfo& p : procs) start[p.pid] = p.start_id;
  CefRefPtr<CefListValue> list = CefListValue::Create();
  uint64_t total_mem = 0;
  double total_cpu = 0;
  for (size_t i = 0; i < rows.size(); ++i) {
    const taskmanager::Row& r = rows[i];
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetDouble("pid", static_cast<double>(r.pid));
    // The start time, as a string (64 bits do not fit a JS number): endProcess sends it back.
    d->SetString("startId", std::to_string(start[r.pid]));
    d->SetString("kind", std::string(taskmanager::KindName(r.kind)));
    d->SetString("label", r.label);
    d->SetDouble("memBytes", static_cast<double>(r.mem_bytes));
    if (r.cpu) {
      d->SetDouble("cpu", *r.cpu);
      total_cpu += *r.cpu;
    } else {
      d->SetNull("cpu");
    }
    d->SetBool("canEnd", r.can_end);
    CefRefPtr<CefListValue> tasks = CefListValue::Create();
    for (size_t j = 0; j < r.tasks.size() && j < 50; ++j) {
      const Task& t = r.tasks[j];
      CefRefPtr<CefDictionaryValue> td = CefDictionaryValue::Create();
      td->SetString("kind", t.kind);
      td->SetString("title", t.title.substr(0, 300));
      // Favicons are small data URLs (TAB-004); anything else is left out.
      td->SetString("favicon", t.favicon.rfind("data:image/", 0) == 0 && t.favicon.size() < 64 * 1024 ? t.favicon : "");
      td->SetInt("tabId", t.tab_id);
      td->SetInt("windowId", t.window_id);
      td->SetBool("private", t.is_private);
      td->SetBool("active", t.active);
      tasks->SetDictionary(j, td);
    }
    d->SetList("tasks", tasks);
    list->SetDictionary(i, d);
    total_mem += r.mem_bytes;
  }
  CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
  out->SetList("rows", list);
  out->SetDouble("totalMem", static_cast<double>(total_mem));
  out->SetDouble("totalCpu", total_cpu);
  out->SetString("cpuScale", kCpuOfMachine ? "machine" : "core");
  out->SetInt("cores", meters::LogicalCores());
  out->SetDouble("systemMem", static_cast<double>(meters::TotalMemoryBytes()));
#if defined(__APPLE__)
  out->SetString("platform", "mac");
#else
  out->SetString("platform", "windows");
#endif
  return out;
}

// Both halves (renderers' answers, the OS sample) are in, or the wait is over: build and reply.
void MaybeFinish(bool timed_out) {
  TmState& s = S();
  if (!s.busy || !s.sample_done) return;
  if (!s.replies_done && !timed_out && process_report::RepliesReceived() < s.replies_needed) return;
  s.replies_done = true;
  process_report::SetReplyListener(nullptr);
  const int64_t now = MonoMs();
  std::map<int64_t, double> cpu;
  // CPU time over the time between samples (not between replies, which wait for slow renderers).
  std::set<int64_t> pids;
  for (const ProcInfo& p : s.procs) {
    pids.insert(p.pid);
    if (auto c = s.cpu.Update(p.pid, p.start_id, p.cpu_ns, s.sample_ms, meters::LogicalCores(), kCpuOfMachine)) {
      cpu[p.pid] = *c;
    }
  }
  s.cpu.Retain(pids);
  s.tasks = CollectTasks(s.pages, s.ui);
  std::vector<int> live;
  for (const auto& p : s.pages) live.push_back(p.browser->GetIdentifier());
  for (const auto& b : s.ui) live.push_back(b.browser->GetIdentifier());
  process_report::Retain(live);
  CefRefPtr<CefDictionaryValue> value = RowsValue(taskmanager::BuildRows(s.procs, s.tasks, cpu), s.procs);
  value->SetDouble("waitMs", static_cast<double>(now - s.started_ms));
  value->SetDouble("snapshots", static_cast<double>(s.seq));  // taken since start (tests: none while closed)
  std::vector<BridgeCallback> waiting = std::move(s.waiting);
  s.waiting.clear();
  s.pages.clear();
  s.ui.clear();
  s.busy = false;
  for (const BridgeCallback& cb : waiting) ReplyDictionary(cb, value->Copy(false));
}

void StartSnapshot(BridgeCallback callback) {
  CEF_REQUIRE_UI_THREAD();
  TmState& s = S();
  s.waiting.push_back(callback);
  if (s.busy) return;  // Two task manager pages: one snapshot for both.
  s.busy = true;
  s.sample_done = false;
  s.replies_done = false;
  s.started_ms = MonoMs();
  const uint64_t seq = ++s.seq;
  s.pages = VeyraWindow::PageBrowsers();
  s.ui = process_report::UiBrowsers();
  uint64_t sent = 0;
  bool unknown = false;
  auto known = [](CefRefPtr<CefBrowser> b) {
    CefRefPtr<CefFrame> main = b->GetMainFrame();
    return main && process_report::PidOf(b->GetIdentifier(), main->GetIdentifier().ToString()) > 0;
  };
  for (const auto& p : s.pages) {
    sent += static_cast<uint64_t>(process_report::Query(p.browser));
    unknown = unknown || !known(p.browser);
  }
  for (const auto& b : s.ui) {
    sent += static_cast<uint64_t>(process_report::Query(b.browser));
    unknown = unknown || !known(b.browser);
  }
  s.replies_needed = process_report::RepliesReceived() + sent;
  process_report::SetReplyListener([] { MaybeFinish(false); });
  CefPostTask(TID_FILE_USER_VISIBLE, base::BindOnce(
                                         [](uint64_t sq) {
                                           std::vector<ProcInfo> procs = ToProcInfo(meters::SampleProcessDetails());
                                           const int64_t at = MonoMs();
                                           PostToUi([sq, at, procs = std::move(procs)]() mutable {
                                             TmState& st = S();
                                             if (!st.busy || st.seq != sq) return;
                                             st.procs = std::move(procs);
                                             st.sample_ms = at;
                                             st.sample_done = true;
                                             MaybeFinish(false);
                                           });
                                         },
                                         seq));
  CefPostDelayedTask(TID_UI, base::BindOnce(
                                 [](uint64_t sq) {
                                   if (S().busy && S().seq == sq) MaybeFinish(true);
                                 },
                                 seq),
                     unknown ? kFirstWaitMs : kWaitMs);
}

void EndProcessChecked(int64_t pid, uint64_t start_id, BridgeCallback callback) {
  CEF_REQUIRE_UI_THREAD();
  if (pid <= 0) return ReplyError(callback, 400, "pid must be a process id");
  std::vector<Task> tasks = S().tasks;
  CefPostTask(TID_FILE_USER_VISIBLE,
              base::BindOnce(
                  [](int64_t p, uint64_t st, std::vector<Task> t, BridgeCallback cb) {
                    // The tree as it is now: the pid must still be the same process of Veyra's, of a kind that may
                    // be ended.
                    const std::vector<ProcInfo> procs = ToProcInfo(meters::SampleProcessDetails());
                    if (!taskmanager::MayEnd(p, st, procs, t)) {
                      PostToUi([cb] { ReplyError(cb, 403, "this process cannot be ended"); });
                      return;
                    }
                    const bool ok = meters::EndProcess(p);
                    PostToUi([cb, ok] {
                      if (!ok) return ReplyError(cb, 500, "the process could not be ended");
                      ReplyOk(cb);
                    });
                  },
                  pid, start_id, std::move(tasks), callback));
}

class TaskManagerFeature : public Feature {
 public:
  std::string_view name() const override { return "taskmanager"; }

  void Start(FeatureHost& host) override { host_ = &host; }

  std::vector<commands::CommandSpec> Commands() const override {
    return {{.id = "taskmanager.open",
             .title = "Task manager",
             .category = "Tools",
             .keywords = "processes memory cpu end process kill performance",
             .win_keys = {"Shift+Esc"}}};
  }

  bool RunCommand(std::string_view id, const TabInfo& active) override {
    if (id != "taskmanager.open" || !host_) return false;
    // One task manager: an open one comes to the front.
    for (const TabInfo& t : host_->AllTabs()) {
      if (t.url.rfind(kPageUrl, 0) == 0) {
        host_->ActivateTab(t.tab_id);
        return true;
      }
    }
    host_->OpenUrl(kPageUrl, OpenDisposition::kForegroundTab);
    return true;
  }

  bool AllowCommandFromPage(std::string_view page_host, std::string_view cmd) const override {
    return page_host == kPageHost;
  }

  void HandleCommand(const BridgeRequest& request, BridgeCallback callback) override {
    const std::string& cmd = request.cmd;
    CefRefPtr<CefDictionaryValue> args = request.args;
    if (cmd == "taskmanager.snapshot") return StartSnapshot(callback);
    if (cmd == "taskmanager.endProcess") {
      const int64_t pid = args->GetType("pid") == VTYPE_DOUBLE ? static_cast<int64_t>(args->GetDouble("pid"))
                          : args->GetType("pid") == VTYPE_INT  ? args->GetInt("pid")
                                                               : 0;
      uint64_t start_id = 0;
      if (args->GetType("startId") == VTYPE_STRING) {
        const std::string text = args->GetString("startId").ToString();
        if (text.empty() || text.size() > 20 || text.find_first_not_of("0123456789") != std::string::npos) {
          return ReplyError(callback, 400, "startId must be digits");
        }
        start_id = std::stoull(text);
      }
      return EndProcessChecked(pid, start_id, callback);
    }
    if (cmd == "taskmanager.activate") {
      if (args->GetType("tabId") != VTYPE_INT) return ReplyError(callback, 400, "tabId must be an integer");
      if (!VeyraWindow::ActivateTabAnywhere(args->GetInt("tabId"))) return ReplyError(callback, 404, "unknown tab");
      return ReplyOk(callback);
    }
    ReplyError(callback, 404, "unknown command");
  }

 private:
  FeatureHost* host_ = nullptr;
};

VEYRA_REGISTER_FEATURE(TaskManagerFeature);

}  // namespace
}  // namespace veyra
