// Covers: MEM-007 (task manager): process classification from command lines, switch parsing, CPU percent between
// samples (per core and per machine, reused pids, gaps), the rows veyra://task-manager shows and which processes
// "End process" may end.

#include "app/features/taskmanager/core/task_model.h"
#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::taskmanager {
namespace {

constexpr uint64_t kMs = 1'000'000;  // ns

TEST(TaskManager, SwitchParsing) {
  const std::string line =
      R"("C:\Veyra\veyra.exe" --type=utility --utility-sub-type=network.mojom.NetworkService --lang=en-US )"
      R"(--user-data-dir="C:\Users\A B\Data" --no-sandbox)";
  EXPECT_EQ(SwitchValue(line, "type"), "utility");
  EXPECT_EQ(SwitchValue(line, "utility-sub-type"), "network.mojom.NetworkService");
  EXPECT_EQ(SwitchValue(line, "user-data-dir"), "C:\\Users\\A B\\Data");  // quoted, with a space
  EXPECT_EQ(SwitchValue(line, "no-sandbox"), "");                        // no value
  EXPECT_TRUE(HasSwitch(line, "no-sandbox"));
  EXPECT_FALSE(HasSwitch(line, "sandbox"));     // a whole switch, not a part of one
  EXPECT_FALSE(HasSwitch(line, "lang=en"));
  EXPECT_EQ(SwitchValue(line, "missing"), "");
  EXPECT_EQ(SwitchValue("--type", "type"), "");  // no '='
  EXPECT_EQ(SwitchValue("x --sub-type=a --type=gpu-process", "type"), "gpu-process");
}

TEST(TaskManager, Classification) {
  EXPECT_EQ(ClassifyProcess("veyra.exe --type=renderer --renderer-client-id=4", ""), Kind::kRenderer);
  EXPECT_EQ(ClassifyProcess("veyra.exe --type=renderer --extension-process", ""), Kind::kExtension);
  EXPECT_EQ(ClassifyProcess("veyra.exe --type=gpu-process", ""), Kind::kGpu);
  EXPECT_EQ(ClassifyProcess("veyra.exe --type=crashpad-handler", ""), Kind::kCrashpad);
  EXPECT_EQ(ClassifyProcess("x --type=utility --utility-sub-type=network.mojom.NetworkService", ""), Kind::kNetwork);
  EXPECT_EQ(ClassifyProcess("x --type=utility --utility-sub-type=storage.mojom.StorageService", ""), Kind::kStorage);
  EXPECT_EQ(ClassifyProcess("x --type=utility --utility-sub-type=audio.mojom.AudioService", ""), Kind::kAudio);
  EXPECT_EQ(ClassifyProcess("x --type=utility --utility-sub-type=data_decoder.mojom.DataDecoderService", ""),
            Kind::kUtility);
  // macOS: no readable line, the helper's name says it.
  EXPECT_EQ(ClassifyProcess("", "Veyra Helper (Renderer)"), Kind::kRenderer);
  EXPECT_EQ(ClassifyProcess("", "Veyra Helper (GPU)"), Kind::kGpu);
  EXPECT_EQ(ClassifyProcess("", "Veyra Helper"), Kind::kUtility);
  EXPECT_EQ(ClassifyProcess("", "chrome_crashpad_handler"), Kind::kCrashpad);
  EXPECT_EQ(ClassifyProcess("veyra-vpn.exe --config x", "veyra-vpn.exe"), Kind::kHelper);
}

TEST(TaskManager, Labels) {
  EXPECT_EQ(DefaultLabel(Kind::kGpu, "", ""), "GPU process");
  EXPECT_EQ(DefaultLabel(Kind::kNetwork, "", ""), "Utility: Network service");
  EXPECT_EQ(DefaultLabel(Kind::kUtility, "--type=utility --utility-sub-type=data_decoder.mojom.DataDecoderService", ""),
            "Utility: Data decoder service");
  EXPECT_EQ(DefaultLabel(Kind::kUtility, "--type=utility", ""), "Utility process");
  EXPECT_EQ(DefaultLabel(Kind::kRenderer, "", ""), "Spare renderer");
  EXPECT_EQ(DefaultLabel(Kind::kHelper, "", "veyra-vpn.exe"), "VPN engine");
  EXPECT_EQ(DefaultLabel(Kind::kHelper, "", "other.exe"), "other");
  EXPECT_EQ(DefaultLabel(Kind::kHelper, "", ""), "Helper");
  EXPECT_EQ(KindName(Kind::kVeyraUi), "ui");
  EXPECT_EQ(KindName(Kind::kTab), "tab");
}

TEST(TaskManager, WhatMayBeEnded) {
  EXPECT_FALSE(CanEnd(Kind::kBrowser));
  EXPECT_FALSE(CanEnd(Kind::kVeyraUi));
  EXPECT_FALSE(CanEnd(Kind::kCrashpad));
  EXPECT_FALSE(CanEnd(Kind::kHelper));
  for (Kind k : {Kind::kTab, Kind::kSubframe, Kind::kExtension, Kind::kRenderer, Kind::kGpu, Kind::kNetwork,
                 Kind::kUtility}) {
    EXPECT_TRUE(CanEnd(k)) << KindName(k);
  }
}

TEST(TaskManager, CpuPerCoreAndPerMachine) {
  CpuTracker t;
  EXPECT_FALSE(t.Update(10, 1, 1000 * kMs, 0, 8, false).has_value());  // first sample
  // 1.5 s of CPU in 2 s: 75 % of one core; 9.375 % of an 8-core machine.
  std::optional<double> c = t.Update(10, 1, 2500 * kMs, 2000, 8, false);
  ASSERT_TRUE(c.has_value());
  EXPECT_NEAR(*c, 75.0, 1e-9);
  CpuTracker m;
  m.Update(10, 1, 1000 * kMs, 0, 8, true);
  c = m.Update(10, 1, 2500 * kMs, 2000, 8, true);
  ASSERT_TRUE(c.has_value());
  EXPECT_NEAR(*c, 9.375, 1e-9);
  // Several busy threads: above one core per core, capped at all cores.
  c = t.Update(10, 1, 2500 * kMs + 3000 * kMs, 3000, 2, false);
  ASSERT_TRUE(c.has_value());
  EXPECT_NEAR(*c, 200.0, 1e-9);  // 3 s in 1 s = 300 %, capped at 2 cores
}

TEST(TaskManager, CpuReusedPidGapAndRetain) {
  CpuTracker t;
  t.Update(5, 100, 50 * kMs, 1000, 4, false);
  EXPECT_FALSE(t.Update(5, 200, 60 * kMs, 2000, 4, false).has_value());  // another process with the same pid
  EXPECT_TRUE(t.Update(5, 200, 70 * kMs, 3000, 4, false).has_value());
  EXPECT_FALSE(t.Update(5, 200, 80 * kMs, 3000, 4, false).has_value());   // no time passed
  EXPECT_FALSE(t.Update(5, 200, 90 * kMs, 20000, 4, false).has_value());  // the page was hidden 17 s: no average
  EXPECT_FALSE(t.Update(5, 200, 10 * kMs, 21000, 4, false).has_value());  // CPU time went down
  t.Update(6, 1, 0, 21000, 4, false);
  EXPECT_EQ(t.size(), 2u);
  t.Retain({6});
  EXPECT_EQ(t.size(), 1u);
}

ProcInfo Proc(int64_t pid, std::string line, uint64_t mem, bool browser = false) {
  ProcInfo p;
  p.pid = pid;
  p.start_id = static_cast<uint64_t>(pid) * 7;
  p.command_line = std::move(line);
  p.mem_bytes = mem;
  p.is_browser = browser;
  return p;
}

Task MakeTask(int64_t pid, std::string kind, std::string title, int tab = 0) {
  Task t;
  t.pid = pid;
  t.kind = std::move(kind);
  t.title = std::move(title);
  t.tab_id = tab;
  return t;
}

std::vector<ProcInfo> Tree() {
  return {
      Proc(40, "--type=renderer", 300),                    // two tabs + a subframe
      Proc(1, "veyra.exe", 200, true),                     // the browser
      Proc(41, "--type=renderer", 900),                    // a tab
      Proc(2, "--type=gpu-process", 100),
      Proc(3, "--type=utility --utility-sub-type=network.mojom.NetworkService", 50),
      Proc(42, "--type=renderer", 80),                     // the sidebar
      Proc(43, "--type=renderer", 70),                     // nothing known: spare
      Proc(44, "--type=renderer --extension-process", 60),
      Proc(45, "--type=renderer", 10),                     // a veyra:// tab sharing the UI's process
      Proc(4, "--type=crashpad-handler", 5),
  };
}

std::vector<Task> Tasks() {
  return {
      MakeTask(40, "subframe", "https://ads.example"),
      MakeTask(40, "tab", "News", 7),
      MakeTask(40, "tab", "Mail", 8),
      MakeTask(41, "tab", "Video", 9),
      MakeTask(42, "ui", "Sidebar"),
      MakeTask(45, "tab", "Settings", 10),
      MakeTask(45, "ui", "Quick Wheel"),
      MakeTask(99, "tab", "Gone", 11),  // its process is not in the tree: dropped
  };
}

TEST(TaskManager, RowsKindsLabelsAndOrder) {
  const std::vector<Row> rows = BuildRows(Tree(), Tasks(), {{41, 12.5}});
  ASSERT_EQ(rows.size(), 10u);
  // Veyra, GPU, utilities, crash reporter, Veyra's own pages, then pages by memory.
  EXPECT_EQ(rows[0].pid, 1);
  EXPECT_EQ(rows[0].label, "Veyra");
  EXPECT_FALSE(rows[0].can_end);
  EXPECT_EQ(rows[1].kind, Kind::kGpu);
  EXPECT_EQ(rows[2].kind, Kind::kNetwork);
  EXPECT_EQ(rows[3].kind, Kind::kCrashpad);
  EXPECT_EQ(rows[4].kind, Kind::kVeyraUi);
  EXPECT_EQ(rows[4].pid, 42);
  EXPECT_EQ(rows[5].kind, Kind::kVeyraUi);  // shares a tab with Veyra's UI: never ended
  EXPECT_EQ(rows[5].pid, 45);
  EXPECT_FALSE(rows[5].can_end);
  EXPECT_EQ(rows[5].label, "Settings");  // tabs first
  EXPECT_EQ(rows[6].pid, 41);            // 900 bytes
  EXPECT_EQ(rows[6].kind, Kind::kTab);
  ASSERT_TRUE(rows[6].cpu.has_value());
  EXPECT_EQ(*rows[6].cpu, 12.5);
  EXPECT_EQ(rows[7].pid, 40);
  EXPECT_EQ(rows[7].kind, Kind::kTab);
  ASSERT_EQ(rows[7].tasks.size(), 3u);
  EXPECT_EQ(rows[7].tasks[0].title, "News");  // tabs before subframes, in their order
  EXPECT_EQ(rows[7].tasks[1].title, "Mail");
  EXPECT_EQ(rows[7].tasks[2].kind, "subframe");
  EXPECT_EQ(rows[7].label, "News");
  EXPECT_FALSE(rows[7].cpu.has_value());
  EXPECT_EQ(rows[8].kind, Kind::kRenderer);
  EXPECT_EQ(rows[8].label, "Spare renderer");
  EXPECT_EQ(rows[9].kind, Kind::kExtension);
  for (const Row& r : rows) {
    for (const Task& t : r.tasks) EXPECT_NE(t.title, "Gone");
  }
}

TEST(TaskManager, SubframeOnlyRenderer) {
  const std::vector<Row> rows = BuildRows({Proc(50, "--type=renderer", 1)}, {MakeTask(50, "subframe", "")}, {});
  ASSERT_EQ(rows.size(), 1u);
  EXPECT_EQ(rows[0].kind, Kind::kSubframe);
  EXPECT_EQ(rows[0].label, "Subframe");  // no title and no URL
}

TEST(TaskManager, MayEnd) {
  const std::vector<ProcInfo> procs = Tree();
  const std::vector<Task> tasks = Tasks();
  EXPECT_TRUE(MayEnd(41, 0, procs, tasks));
  EXPECT_TRUE(MayEnd(41, 41 * 7, procs, tasks));
  EXPECT_FALSE(MayEnd(41, 12345, procs, tasks));  // reused pid
  EXPECT_FALSE(MayEnd(1, 0, procs, tasks));       // Veyra itself
  EXPECT_FALSE(MayEnd(42, 0, procs, tasks));      // the sidebar
  EXPECT_FALSE(MayEnd(45, 0, procs, tasks));      // shares Veyra's UI
  EXPECT_FALSE(MayEnd(4, 0, procs, tasks));       // crash reporter
  EXPECT_FALSE(MayEnd(777, 0, procs, tasks));     // not Veyra's
  EXPECT_TRUE(MayEnd(2, 0, procs, tasks));        // GPU (Chromium restarts it)
  EXPECT_TRUE(MayEnd(43, 0, procs, tasks));       // spare renderer
}

TEST(TaskManager, SiteOf) {
  EXPECT_EQ(SiteOf("https://ads.example.com/frame?x=1"), "https://ads.example.com");
  EXPECT_EQ(SiteOf("https://a.b#c"), "https://a.b");
  EXPECT_EQ(SiteOf("about:blank"), "about:blank");
}

}  // namespace
}  // namespace veyra::taskmanager
