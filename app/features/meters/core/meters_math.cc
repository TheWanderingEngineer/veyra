#include "app/features/meters/core/meters_math.h"

#include <algorithm>

namespace veyra::meters {

Reading Compute(const Sample* prev, const Sample& cur, int cores) {
  Reading r;
  for (const ProcSample& p : cur.procs) r.mem_bytes += p.mem_bytes;
  r.processes = static_cast<int>(cur.procs.size());
  if (!prev || cur.at_ms <= prev->at_ms) return r;
  const double seconds = static_cast<double>(cur.at_ms - prev->at_ms) / 1000.0;
  std::map<int64_t, uint64_t> before;
  for (const ProcSample& p : prev->procs) before[p.pid] = p.cpu_ns;
  uint64_t used_ns = 0;
  for (const ProcSample& p : cur.procs) {
    auto it = before.find(p.pid);
    // A pid seen for the first time (new process) starts counting now; a smaller value means the pid was reused.
    if (it != before.end() && p.cpu_ns >= it->second) used_ns += p.cpu_ns - it->second;
  }
  const double capacity_ns = seconds * 1e9 * std::max(1, cores);
  r.cpu_percent = std::clamp(100.0 * static_cast<double>(used_ns) / capacity_ns, 0.0, 100.0);
  r.down_bps = cur.net_down >= prev->net_down ? static_cast<double>(cur.net_down - prev->net_down) / seconds : 0;
  r.up_bps = cur.net_up >= prev->net_up ? static_cast<double>(cur.net_up - prev->net_up) / seconds : 0;
  r.has_rates = true;
  return r;
}

NetCounters& NetCounters::Get() {
  static NetCounters* counters = new NetCounters();  // lives until exit (IO-thread users)
  return *counters;
}

void NetCounters::DownloadProgress(uint32_t download_id, uint64_t received) {
  uint64_t& last = downloads_[download_id];
  if (received > last) AddDown(received - last);
  last = std::max(last, received);
  if (downloads_.size() > 256) downloads_.erase(downloads_.begin());
}

void NetCounters::DownloadDone(uint32_t download_id) { downloads_.erase(download_id); }

}  // namespace veyra::meters
