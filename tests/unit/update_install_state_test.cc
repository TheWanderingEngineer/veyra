// Covers: UPD-001 (apply on restart), UPD-004 (atomic switch with rollback
// on a crash loop, previous version kept), PLT-006 (install layout state).

#include "app/services/update/install_state.h"

#include <set>
#include <string>

#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra::update;

namespace {

struct Fixture {
  std::set<std::string> complete{"0.1.0", "0.2.0", "0.3.0"};
  std::set<std::string> healthy;

  LaunchInputs Inputs(const InstallState& s, std::optional<std::string> pending = std::nullopt,
                      bool running = false) {
    LaunchInputs in;
    in.state = s;
    in.pending = std::move(pending);
    in.browser_running = running;
    in.is_complete = [this](const std::string& v) { return complete.count(v) > 0; };
    in.is_healthy = [this](const std::string& v) { return healthy.count(v) > 0; };
    return in;
  }
};

InstallState Installed(const std::string& v) {
  InstallState s;
  s.current = v;
  return s;
}

}  // namespace

TEST(UpdateInstallState, SerializeRoundTrip) {
  InstallState s;
  s.current = "0.2.0";
  s.previous = "0.1.0";
  s.trial = "0.2.0";
  s.trial_launches = 2;
  s.skipped = {"0.1.5", "0.1.6"};
  const InstallState p = ParseInstallState(SerializeInstallState(s));
  EXPECT_EQ(p.current, "0.2.0");
  EXPECT_EQ(p.previous, "0.1.0");
  EXPECT_EQ(p.trial, "0.2.0");
  EXPECT_EQ(p.trial_launches, 2);
  EXPECT_EQ(p.skipped, s.skipped);
}

TEST(UpdateInstallState, ParseRejectsGarbage) {
  const InstallState p = ParseInstallState(
      "current\t..\\..\\Windows\nprevious\t0.1\ntrial_launches\t-5\nskipped\tx\nskipped\t1.0.0\n"
      "skipped\t1.0.0\nnonsense\nunknown\t1\r\n");
  EXPECT_EQ(p.current, "");
  EXPECT_EQ(p.previous, "");
  EXPECT_EQ(p.trial_launches, 0);
  EXPECT_EQ(p.skipped, std::vector<std::string>{"1.0.0"});
  EXPECT_EQ(ParsePending(SerializePending("0.3.0")), std::optional<std::string>("0.3.0"));
  EXPECT_FALSE(ParsePending("version\t../x\n").has_value());
  EXPECT_FALSE(ParsePending("").has_value());
}

TEST(UpdateInstallState, LaunchesCurrentWithoutPending) {
  Fixture f;
  const LaunchDecision d = DecideLaunch(f.Inputs(Installed("0.1.0")));
  EXPECT_EQ(d.launch, "0.1.0");
  EXPECT_FALSE(d.state_changed);
  EXPECT_FALSE(d.consume_pending);
  EXPECT_EQ(d.keep, std::vector<std::string>{"0.1.0"});
}

TEST(UpdateInstallState, AppliesPendingAndKeepsPrevious) {
  Fixture f;
  const LaunchDecision d = DecideLaunch(f.Inputs(Installed("0.1.0"), "0.2.0"));
  EXPECT_TRUE(d.consume_pending);
  EXPECT_TRUE(d.state_changed);
  EXPECT_EQ(d.launch, "0.2.0");
  EXPECT_EQ(d.state.current, "0.2.0");
  EXPECT_EQ(d.state.previous, "0.1.0");
  EXPECT_EQ(d.state.trial, "0.2.0");
  EXPECT_EQ(d.state.trial_launches, 1);  // This launch counts.
  EXPECT_EQ(d.keep, (std::vector<std::string>{"0.2.0", "0.1.0"}));
}

TEST(UpdateInstallState, NeverAppliesWhileBrowserRuns) {
  Fixture f;
  InstallState s = Installed("0.1.0");
  s.trial = "0.1.0";
  s.trial_launches = 2;
  const LaunchDecision d = DecideLaunch(f.Inputs(s, "0.2.0", /*running=*/true));
  EXPECT_FALSE(d.consume_pending);
  EXPECT_FALSE(d.state_changed);  // No trial launch counted either.
  EXPECT_EQ(d.launch, "0.1.0");
  // The staged folder is kept for the next start.
  EXPECT_EQ(d.keep, (std::vector<std::string>{"0.1.0", "0.2.0"}));
}

TEST(UpdateInstallState, IgnoresBadPending) {
  Fixture f;
  InstallState s = Installed("0.2.0");
  s.skipped = {"0.3.0"};
  for (const char* v : {"0.2.0", "0.3.0", "0.9.0"}) {  // current, skipped, incomplete
    const LaunchDecision d = DecideLaunch(f.Inputs(s, std::string(v)));
    EXPECT_TRUE(d.consume_pending) << v;
    EXPECT_EQ(d.state.current, "0.2.0") << v;
    EXPECT_EQ(d.launch, "0.2.0") << v;
  }
}

TEST(UpdateInstallState, CrashLoopRollsBackAndSkips) {
  Fixture f;
  LaunchDecision d = DecideLaunch(f.Inputs(Installed("0.1.0"), "0.3.0"));
  EXPECT_EQ(d.launch, "0.3.0");
  // The new version dies before reporting healthy, again and again.
  for (int launch = 2; launch <= kMaxTrialLaunches; ++launch) {
    d = DecideLaunch(f.Inputs(d.state));
    EXPECT_EQ(d.launch, "0.3.0") << launch;
    EXPECT_EQ(d.state.trial_launches, launch);
  }
  d = DecideLaunch(f.Inputs(d.state));
  EXPECT_EQ(d.launch, "0.1.0");
  EXPECT_EQ(d.state.current, "0.1.0");
  EXPECT_EQ(d.state.previous, "");
  EXPECT_EQ(d.state.trial, "");
  EXPECT_TRUE(d.state.IsSkipped("0.3.0"));
  EXPECT_EQ(d.keep, std::vector<std::string>{"0.1.0"});  // 0.3.0 may be deleted.
  // The bad version is never applied again, even if staged again.
  d = DecideLaunch(f.Inputs(d.state, "0.3.0"));
  EXPECT_EQ(d.launch, "0.1.0");
}

TEST(UpdateInstallState, HealthyMarkEndsProbation) {
  Fixture f;
  LaunchDecision d = DecideLaunch(f.Inputs(Installed("0.1.0"), "0.2.0"));
  f.healthy.insert("0.2.0");
  for (int i = 0; i < 5; ++i) {
    d = DecideLaunch(f.Inputs(d.state));
    EXPECT_EQ(d.launch, "0.2.0");
    EXPECT_EQ(d.state.trial, "");
  }
  EXPECT_EQ(d.state.previous, "0.1.0");  // N-1 stays for manual recovery.
}

TEST(UpdateInstallState, RepairsMissingCurrent) {
  Fixture f;
  InstallState s;
  s.current = "0.2.0";
  s.previous = "0.1.0";
  f.complete.erase("0.2.0");
  LaunchDecision d = DecideLaunch(f.Inputs(s));
  EXPECT_EQ(d.launch, "0.1.0");
  EXPECT_EQ(d.state.current, "0.1.0");
  // Nothing runnable at all.
  f.complete.clear();
  d = DecideLaunch(f.Inputs(s));
  EXPECT_EQ(d.launch, "");
}

TEST(UpdateInstallState, CrashLoopWithoutPreviousKeepsRunning) {
  Fixture f;
  InstallState s = Installed("0.2.0");
  s.trial = "0.2.0";
  s.trial_launches = kMaxTrialLaunches;
  const LaunchDecision d = DecideLaunch(f.Inputs(s));
  EXPECT_EQ(d.launch, "0.2.0");
  EXPECT_EQ(d.state.trial, "");
}

TEST(UpdateInstallState, MutexNameIsStableAndCaseInsensitive) {
  EXPECT_EQ(InstanceMutexName("C:\\Users\\A\\AppData\\Local\\Programs\\Veyra"),
            InstanceMutexName("c:/users/a/appdata/local/programs/veyra\\"));
  EXPECT_NE(InstanceMutexName("C:\\a"), InstanceMutexName("C:\\b"));
  EXPECT_EQ(InstanceMutexName("C:\\a").rfind("Veyra.Install.", 0), 0u);
}
