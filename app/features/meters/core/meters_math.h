// Live usage meters (MEM-008; docs/bridge/meters.md): Veyra's own CPU, memory and network rates from raw samples.
// CEF-free, unit tested (tests/unit/meters_test.cc).
//
//  - CPU: the CPU time all of Veyra's processes (browser, renderers, GPU, utilities) used between two samples, as a
//    percentage of the whole machine (all logical cores = 100 %). Processes present in only one sample count from
//    their own first sample (a new renderer's start-up time before it is seen is not counted).
//  - Memory: the sum of the processes' private memory (Windows: private working set, macOS: physical footprint).
//  - Network: bytes down / up per second from Veyra's own counters (NetCounters: completed requests and download
//    progress), as a rate between two samples.

#pragma once

#include <atomic>
#include <cstdint>
#include <map>
#include <optional>
#include <vector>

namespace veyra::meters {

struct ProcSample {
  int64_t pid = 0;
  uint64_t cpu_ns = 0;     // user + kernel time since the process started
  uint64_t mem_bytes = 0;  // private memory
};

struct Sample {
  int64_t at_ms = 0;  // monotonic clock
  std::vector<ProcSample> procs;
  uint64_t net_down = 0;  // NetCounters totals
  uint64_t net_up = 0;
};

struct Reading {
  bool has_rates = false;  // false for the first sample (no CPU / network rates yet)
  double cpu_percent = 0;  // 0..100 of the whole machine
  uint64_t mem_bytes = 0;
  double down_bps = 0;     // bytes per second
  double up_bps = 0;
  int processes = 0;
};

// The reading between |prev| (may be null: first sample) and |cur|, on a machine with |cores| logical cores.
Reading Compute(const Sample* prev, const Sample& cur, int cores);

// Veyra's own network byte counters (any thread). Requests report their bytes when they complete; downloads report
// their progress as it happens.
class NetCounters {
 public:
  static NetCounters& Get();
  void AddDown(uint64_t bytes) { down_.fetch_add(bytes, std::memory_order_relaxed); }
  void AddUp(uint64_t bytes) { up_.fetch_add(bytes, std::memory_order_relaxed); }
  uint64_t down() const { return down_.load(std::memory_order_relaxed); }
  uint64_t up() const { return up_.load(std::memory_order_relaxed); }
  // Download progress: |received| is the download's total so far; only the growth since its last report counts.
  void DownloadProgress(uint32_t download_id, uint64_t received);
  void DownloadDone(uint32_t download_id);

 private:
  std::atomic<uint64_t> down_{0};
  std::atomic<uint64_t> up_{0};
  std::map<uint32_t, uint64_t> downloads_;  // UI thread only (CefDownloadHandler)
};

}  // namespace veyra::meters
