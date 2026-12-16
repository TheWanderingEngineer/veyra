// Task manager (MEM-007, docs/bridge/taskmanager.md): the CEF-free part. Classifies Veyra's processes from their
// command lines, computes CPU from CPU-time deltas, and builds the rows veyra://task-manager shows: one row per
// process with the tasks it runs (tabs, subframes of other sites, Veyra's own pages), its memory, CPU and process id,
// and whether "End process" may end it. Unit tested in tests/unit/taskmanager_test.cc.

#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace veyra::taskmanager {

// What a process is. Renderers become kTab / kSubframe / kVeyraUi once a task is known to run in them.
enum class Kind {
  kBrowser,      // Veyra itself (never ended)
  kGpu,
  kNetwork,      // utility: network service
  kStorage,      // utility: storage service
  kAudio,        // utility: audio service
  kUtility,      // other utility processes (data decoder, video capture, ...)
  kRenderer,     // a renderer with no known task (Chromium's spare renderer, a page being created)
  kTab,          // a renderer running one or more tabs' main frames
  kSubframe,     // a renderer running only frames of other sites inside tabs
  kExtension,    // an extension's renderer (--extension-process)
  kVeyraUi,      // a renderer of Veyra's own pages (sidebar, Quick Wheel, find bar, palette, helpers)
  kCrashpad,     // the crash reporter
  kHelper,       // another program Veyra started (the VPN engine, ...)
};

std::string_view KindName(Kind kind);  // "browser", "gpu", ... (the bridge's `kind`)

// Process type from a child's command line (the whole line, or "" if it could not be read) and its executable's
// file name (macOS helpers are named "Veyra Helper (Renderer)", "(GPU)", ...: a fallback when the line is empty).
Kind ClassifyProcess(std::string_view command_line, std::string_view exe_name);

// The value of "--<name>=" in a command line ("" if absent). Quotes around the value are dropped.
std::string SwitchValue(std::string_view command_line, std::string_view name);
bool HasSwitch(std::string_view command_line, std::string_view name);

// The label of a process without tasks ("GPU process", "Utility: Network service", "Spare renderer", ...).
std::string DefaultLabel(Kind kind, std::string_view command_line, std::string_view exe_name);

// "End process" is offered for pages (tabs, subframes, extensions, a spare renderer), the GPU process and utility
// services; never for Veyra itself, Veyra's own pages, the crash reporter or Veyra's other programs.
bool CanEnd(Kind kind);

// One process as sampled by the OS layer.
struct ProcInfo {
  int64_t pid = 0;
  int64_t ppid = 0;
  uint64_t start_id = 0;   // creation time (any unit): a reused pid has another one
  uint64_t cpu_ns = 0;     // user + kernel CPU time since it started
  uint64_t mem_bytes = 0;  // private footprint (Windows PrivateUsage, macOS phys_footprint)
  std::string exe;         // file name of the executable
  std::string command_line;
  bool is_browser = false;
};

// One task the browser knows: a frame of a tab or of one of Veyra's own pages, and the process it runs in.
struct Task {
  int64_t pid = 0;
  std::string kind;   // "tab", "subframe", "ui"
  std::string title;  // tab title, a subframe's site, or the UI page's name
  std::string favicon;  // data: URL or ""
  std::string url;
  int tab_id = 0;     // tabs and subframes
  int window_id = 0;
  bool is_private = false;
  bool active = false;  // the active tab of its window
};

struct Row {
  int64_t pid = 0;
  Kind kind = Kind::kRenderer;
  std::string label;
  std::vector<Task> tasks;  // tabs first, then subframes and UI pages
  uint64_t mem_bytes = 0;
  std::optional<double> cpu;  // percent (see CpuTracker); none for the first sample of a process
  bool can_end = false;
};

// CPU between two samples, per process. Percent of one core (Activity Monitor's % CPU, Chromium's task manager) or of
// the whole machine (Windows Task Manager): |of_machine| divides by |cores|.
class CpuTracker {
 public:
  // The percent since this process's previous sample, or none (first sample, a reused pid, no time passed, or the
  // previous sample older than |max_gap_ms|).
  std::optional<double> Update(int64_t pid, uint64_t start_id, uint64_t cpu_ns, int64_t now_ms, int cores,
                               bool of_machine, int64_t max_gap_ms = 10000);
  // Forgets processes that are gone.
  void Retain(const std::set<int64_t>& pids);
  size_t size() const { return prev_.size(); }

 private:
  struct Prev {
    uint64_t start_id = 0;
    uint64_t cpu_ns = 0;
    int64_t at_ms = 0;
  };
  std::map<int64_t, Prev> prev_;
};

// Builds the rows: every process of |procs| (Veyra's tree), its tasks from |tasks| (tasks whose pid is not in |procs|
// are dropped), labels and kinds, CPU from |cpu| (pid -> percent). Rows come in a stable default order: Veyra,
// GPU, utilities, then pages by memory.
std::vector<Row> BuildRows(const std::vector<ProcInfo>& procs, const std::vector<Task>& tasks,
                           const std::map<int64_t, double>& cpu);

// Whether an "End process" request for |pid| may proceed: it must be one of |procs| (Veyra's tree as sampled now,
// with the same start id the page saw when |start_id| is non-zero) and its row must allow it.
bool MayEnd(int64_t pid, uint64_t start_id, const std::vector<ProcInfo>& procs, const std::vector<Task>& tasks);

// A subframe's title: its site ("https://example.com"), from a frame URL.
std::string SiteOf(std::string_view url);

}  // namespace veyra::taskmanager
