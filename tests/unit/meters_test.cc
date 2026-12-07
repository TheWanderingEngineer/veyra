// Covers: MEM-008 (live usage meters): CPU percentage of the whole machine between two samples (new processes,
// reused process IDs, clamping), memory sums, network rates and the download progress counter.

#include "app/features/meters/core/meters_math.h"
#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::meters {
namespace {

constexpr uint64_t kMs = 1'000'000;  // ns

TEST(Meters, FirstSampleHasMemoryOnly) {
  Sample s;
  s.at_ms = 1000;
  s.procs = {{1, 500 * kMs, 100}, {2, 0, 50}};
  const Reading r = Compute(nullptr, s, 8);
  EXPECT_FALSE(r.has_rates);
  EXPECT_EQ(r.mem_bytes, 150u);
  EXPECT_EQ(r.processes, 2);
  EXPECT_EQ(r.cpu_percent, 0);
}

TEST(Meters, CpuIsAShareOfTheWholeMachine) {
  Sample a, b;
  a.at_ms = 1000;
  b.at_ms = 2000;
  // Over 1 s on 4 cores: process 1 used 1 s of CPU (one core), process 2 0.5 s -> 1.5 / 4 = 37.5 %.
  a.procs = {{1, 10'000 * kMs, 0}, {2, 2'000 * kMs, 0}};
  b.procs = {{1, 11'000 * kMs, 300}, {2, 2'500 * kMs, 200}, {3, 900 * kMs, 100}};  // 3 is new: not counted
  Reading r = Compute(&a, b, 4);
  EXPECT_TRUE(r.has_rates);
  EXPECT_NEAR(r.cpu_percent, 37.5, 1e-9);
  EXPECT_EQ(r.mem_bytes, 600u);
  // A reused pid (its CPU time went down) counts nothing.
  b.procs[1].cpu_ns = 1 * kMs;
  r = Compute(&a, b, 4);
  EXPECT_NEAR(r.cpu_percent, 25.0, 1e-9);
  // Clamped to 100 (clock jitter), and to at least one core.
  b.procs[0].cpu_ns = 100'000 * kMs;
  EXPECT_EQ(Compute(&a, b, 4).cpu_percent, 100.0);
  EXPECT_EQ(Compute(&a, b, 0).cpu_percent, 100.0);
  // Samples out of order give no rates.
  EXPECT_FALSE(Compute(&b, a, 4).has_rates);
}

TEST(Meters, NetworkRates) {
  Sample a, b;
  a.at_ms = 0;
  b.at_ms = 500;
  a.net_down = 1000;
  b.net_down = 51'000;
  a.net_up = 10;
  b.net_up = 510;
  const Reading r = Compute(&a, b, 2);
  EXPECT_DOUBLE_EQ(r.down_bps, 100'000);
  EXPECT_DOUBLE_EQ(r.up_bps, 1000);
  b.net_down = 0;  // counter reset: no negative rate
  EXPECT_EQ(Compute(&a, b, 2).down_bps, 0);
}

TEST(Meters, DownloadProgressCountsGrowthOnly) {
  NetCounters& c = NetCounters::Get();
  const uint64_t before = c.down();
  c.DownloadProgress(7, 1000);
  c.DownloadProgress(7, 1500);
  c.DownloadProgress(7, 1200);  // never backwards
  c.DownloadProgress(8, 300);
  EXPECT_EQ(c.down() - before, 1800u);
  c.DownloadDone(7);
  c.DownloadProgress(7, 100);  // a new download with a reused ID starts from zero
  EXPECT_EQ(c.down() - before, 1900u);
  c.DownloadDone(7);
  c.DownloadDone(8);
}

}  // namespace
}  // namespace veyra::meters
