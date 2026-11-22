// Covers: UPD-001 (restart relaunches through the launcher with the same
// user data directory: arguments survive quoting), PLT-006 (paths with
// spaces under %LOCALAPPDATA%).

#include "app/services/update/win_args.h"

#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra::update;

TEST(UpdateWinArgs, Quoting) {
  EXPECT_EQ(QuoteWindowsArg("plain"), "plain");
  EXPECT_EQ(QuoteWindowsArg(""), "\"\"");
  EXPECT_EQ(QuoteWindowsArg("a b"), "\"a b\"");
  EXPECT_EQ(QuoteWindowsArg("--veyra-user-data-dir=C:\\Temp\\My Dir\\"),
            "\"--veyra-user-data-dir=C:\\Temp\\My Dir\\\\\"");
  EXPECT_EQ(QuoteWindowsArg("say \"hi\""), "\"say \\\"hi\\\"\"");
  EXPECT_EQ(QuoteWindowsArg("a\\\"b"), "\"a\\\\\\\"b\"");
  EXPECT_EQ(QuoteWindowsArg("C:\\no\\space"), "C:\\no\\space");
  EXPECT_EQ(BuildWindowsCommandLine("C:\\Program Files\\x.exe", {"a", "b c"}),
            "\"C:\\Program Files\\x.exe\" a \"b c\"");
}

TEST(UpdateWinArgs, Switches) {
  const std::vector<std::string> args{"--veyra-relaunch-after=42", "--veyra-user-data-dir=C:\\x",
                                      "https://example.com", "--veyra-launcher-quiet",
                                      "--veyra-relaunch-afterx=1"};
  EXPECT_TRUE(HasSwitch(args, "veyra-launcher-quiet"));
  EXPECT_FALSE(HasSwitch(args, "veyra-launcher"));
  EXPECT_EQ(SwitchValue(args, "veyra-relaunch-after"), "42");
  EXPECT_EQ(SwitchValue(args, "veyra-user-data-dir"), "C:\\x");
  EXPECT_EQ(SwitchValue(args, "missing"), "");
  const auto rest = WithoutSwitches(args, {"veyra-relaunch-after", "veyra-launcher-quiet"});
  EXPECT_EQ(rest, (std::vector<std::string>{"--veyra-user-data-dir=C:\\x", "https://example.com",
                                            "--veyra-relaunch-afterx=1"}));
}
