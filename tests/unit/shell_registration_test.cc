// Covers: OSW-009 (installer registers capabilities for Default Apps; the
// uninstaller removes exactly what it wrote), ONB-003 (http/https and
// .htm/.html/.pdf/.svg/.webp handlers; no mailto:), ONB-002 (default-browser
// detection from the user's choice), OSW-004/OSW-006 (AppUserModelID),
// OSW-003 (jump list tasks).

#include "app/services/shell/shell_registration.h"

#include <algorithm>
#include <map>
#include <set>

#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra::shell;

namespace {

constexpr char kExe[] = "C:\\Users\\Me\\AppData\\Local\\Programs\\Veyra\\veyra.exe";

std::map<std::string, std::string> AsMap(const std::vector<RegValue>& values) {
  std::map<std::string, std::string> out;
  for (const RegValue& v : values) {
    const std::string id = v.key + "|" + v.name;
    EXPECT_EQ(out.count(id), 0u) << "duplicate " << id;
    out[id] = v.data;
  }
  return out;
}

}  // namespace

TEST(ShellRegistration, RealEntriesForAnInstallPath) {
  const RegistrationPlan plan = BuildRegistration(kExe, "Software");
  const std::map<std::string, std::string> v = AsMap(plan.values);
  const std::string icon = std::string(kExe) + ",0";
  const std::string open = std::string("\"") + kExe + "\" --single-argument %1";
  const std::map<std::string, std::string> expected = {
      {"Software\\Classes\\VeyraHTML|", "Veyra HTML Document"},
      {"Software\\Classes\\VeyraHTML|AppUserModelID", "Veyra.Browser"},
      {"Software\\Classes\\VeyraHTML\\Application|ApplicationName", "Veyra"},
      {"Software\\Classes\\VeyraHTML\\Application|ApplicationIcon", icon},
      {"Software\\Classes\\VeyraHTML\\Application|ApplicationDescription", "Veyra - The web, quietly."},
      {"Software\\Classes\\VeyraHTML\\Application|ApplicationCompany", "Veyra"},
      {"Software\\Classes\\VeyraHTML\\Application|AppUserModelID", "Veyra.Browser"},
      {"Software\\Classes\\VeyraHTML\\DefaultIcon|", icon},
      {"Software\\Classes\\VeyraHTML\\shell\\open\\command|", open},
      {"Software\\Clients\\StartMenuInternet\\Veyra|", "Veyra"},
      {"Software\\Clients\\StartMenuInternet\\Veyra\\Capabilities|ApplicationName", "Veyra"},
      {"Software\\Clients\\StartMenuInternet\\Veyra\\Capabilities|ApplicationIcon", icon},
      {"Software\\Clients\\StartMenuInternet\\Veyra\\Capabilities|ApplicationDescription",
       "Veyra - The web, quietly."},
      {"Software\\Clients\\StartMenuInternet\\Veyra\\Capabilities\\FileAssociations|.htm", "VeyraHTML"},
      {"Software\\Clients\\StartMenuInternet\\Veyra\\Capabilities\\FileAssociations|.html", "VeyraHTML"},
      {"Software\\Clients\\StartMenuInternet\\Veyra\\Capabilities\\FileAssociations|.pdf", "VeyraHTML"},
      {"Software\\Clients\\StartMenuInternet\\Veyra\\Capabilities\\FileAssociations|.shtml", "VeyraHTML"},
      {"Software\\Clients\\StartMenuInternet\\Veyra\\Capabilities\\FileAssociations|.svg", "VeyraHTML"},
      {"Software\\Clients\\StartMenuInternet\\Veyra\\Capabilities\\FileAssociations|.webp", "VeyraHTML"},
      {"Software\\Clients\\StartMenuInternet\\Veyra\\Capabilities\\FileAssociations|.xht", "VeyraHTML"},
      {"Software\\Clients\\StartMenuInternet\\Veyra\\Capabilities\\FileAssociations|.xhtml", "VeyraHTML"},
      {"Software\\Clients\\StartMenuInternet\\Veyra\\Capabilities\\URLAssociations|http", "VeyraHTML"},
      {"Software\\Clients\\StartMenuInternet\\Veyra\\Capabilities\\URLAssociations|https", "VeyraHTML"},
      {"Software\\Clients\\StartMenuInternet\\Veyra\\Capabilities\\StartMenu|StartMenuInternet", "Veyra"},
      {"Software\\Clients\\StartMenuInternet\\Veyra\\DefaultIcon|", icon},
      {"Software\\Clients\\StartMenuInternet\\Veyra\\shell\\open\\command|", std::string("\"") + kExe + "\""},
  };
  EXPECT_EQ(v, expected);
  EXPECT_EQ(plan.owned_keys,
            (std::vector<std::string>{"Software\\Classes\\VeyraHTML", "Software\\Clients\\StartMenuInternet\\Veyra"}));

  const std::map<std::string, std::string> shared = AsMap(plan.shared_values);
  EXPECT_EQ(shared.size(), 1u + FileExtensions().size());
  EXPECT_EQ(shared.at("Software\\RegisteredApplications|Veyra"),
            "Software\\Clients\\StartMenuInternet\\Veyra\\Capabilities");
  for (const std::string& ext : FileExtensions()) {
    EXPECT_EQ(shared.at("Software\\Classes\\" + ext + "\\OpenWithProgids|VeyraHTML"), "");
  }
  // Pruned deepest first, and never a shared parent.
  ASSERT_EQ(plan.prune_if_empty.size(), 2 * FileExtensions().size());
  EXPECT_EQ(plan.prune_if_empty[0], "Software\\Classes\\.htm\\OpenWithProgids");
  EXPECT_EQ(plan.prune_if_empty[1], "Software\\Classes\\.htm");
  for (const std::string& k : plan.prune_if_empty) {
    EXPECT_NE(k, "Software\\Classes");
    EXPECT_NE(k, "Software\\RegisteredApplications");
  }
}

TEST(ShellRegistration, NoMailtoOrOtherProtocols) {
  EXPECT_EQ(UrlSchemes(), (std::vector<std::string>{"http", "https"}));
  for (const RegValue& v : BuildRegistration(kExe, "Software").values) {
    EXPECT_EQ(v.name.find("mailto"), std::string::npos);
    EXPECT_EQ(v.key.find("mailto"), std::string::npos);
  }
}

TEST(ShellRegistration, TestRootPrefixesEveryKey) {
  const std::string root = "Software\\VeyraTest\\Shell\\E2E";
  const RegistrationPlan plan = BuildRegistration(kExe, root);
  auto under = [&](const std::string& k) { return k.rfind(root + "\\", 0) == 0; };
  for (const RegValue& v : plan.values) EXPECT_TRUE(under(v.key)) << v.key;
  for (const RegValue& v : plan.shared_values) EXPECT_TRUE(under(v.key)) << v.key;
  for (const std::string& k : plan.owned_keys) EXPECT_TRUE(under(k)) << k;
  for (const std::string& k : plan.prune_if_empty) EXPECT_TRUE(under(k)) << k;
  // RegisteredApplications points at the test capabilities, not the real ones.
  const auto shared = AsMap(plan.shared_values);
  EXPECT_EQ(shared.at(root + "\\RegisteredApplications|Veyra"),
            root + "\\Clients\\StartMenuInternet\\Veyra\\Capabilities");
  EXPECT_EQ(ProgIdCommandKey(root), root + "\\Classes\\VeyraHTML\\shell\\open\\command");
}

TEST(ShellRegistration, SoftwareRootValidation) {
  EXPECT_TRUE(IsValidSoftwareRoot("Software"));
  EXPECT_TRUE(IsValidSoftwareRoot("software"));
  EXPECT_TRUE(IsValidSoftwareRoot("Software\\VeyraTest\\Shell\\E2E-1_a.b"));
  EXPECT_FALSE(IsValidSoftwareRoot(""));
  EXPECT_FALSE(IsValidSoftwareRoot("System\\CurrentControlSet"));
  EXPECT_FALSE(IsValidSoftwareRoot("\\Software"));
  EXPECT_FALSE(IsValidSoftwareRoot("Software\\"));
  EXPECT_FALSE(IsValidSoftwareRoot("Software\\\\X"));
  EXPECT_FALSE(IsValidSoftwareRoot("Software\\..\\X"));
  EXPECT_FALSE(IsValidSoftwareRoot("Software/X"));
  EXPECT_FALSE(IsValidSoftwareRoot("Software\\X\"Y"));
  EXPECT_FALSE(IsValidSoftwareRoot("Software\\" + std::string(250, 'a')));
  EXPECT_TRUE(IsValidAssocRoot(kRealAssocRoot));
}

TEST(ShellRegistration, CommandTargetsOnlyItsOwnInstall) {
  const std::string cmd = OpenCommand(kExe);
  EXPECT_TRUE(CommandTargets(cmd, kExe));
  EXPECT_TRUE(CommandTargets(cmd, "c:\\users\\me\\appdata\\local\\programs\\veyra\\VEYRA.EXE"));
  EXPECT_TRUE(CommandTargets(std::string("\"") + kExe + "\"", kExe));
  EXPECT_FALSE(CommandTargets(cmd, "D:\\Other\\Veyra\\veyra.exe"));
  EXPECT_FALSE(CommandTargets(cmd, "C:\\Users\\Me\\AppData\\Local\\Programs\\Veyra"));
  EXPECT_FALSE(CommandTargets("\"C:\\Users\\Me\\AppData\\Local\\Programs\\Veyra\\veyra.exe.bak\" %1", kExe));
  EXPECT_FALSE(CommandTargets("", kExe));
  EXPECT_FALSE(CommandTargets(cmd, ""));
}

TEST(ShellRegistration, UserChoiceKeysPreferTheLatestKey) {
  EXPECT_EQ(UserChoiceKeys("Software\\VeyraTest\\Assoc", "https"),
            (std::vector<std::string>{"Software\\VeyraTest\\Assoc\\https\\UserChoiceLatest",
                                      "Software\\VeyraTest\\Assoc\\https\\UserChoice"}));
}

TEST(ShellRegistration, DetectDefault) {
  EXPECT_EQ(DetectDefault("VeyraHTML", "VeyraHTML"), DefaultState::kDefault);
  EXPECT_EQ(DetectDefault("veyrahtml", "VEYRAHTML"), DefaultState::kDefault);
  EXPECT_EQ(DetectDefault("VeyraHTML", "ChromeHTML"), DefaultState::kPartial);
  EXPECT_EQ(DetectDefault("", "VeyraHTML"), DefaultState::kPartial);
  EXPECT_EQ(DetectDefault("MSEdgeHTM", "MSEdgeHTM"), DefaultState::kNotDefault);
  EXPECT_EQ(DetectDefault("", ""), DefaultState::kNotDefault);
  EXPECT_EQ(DetectDefault("VeyraHTMLX", "VeyraHTM"), DefaultState::kNotDefault);
  EXPECT_STREQ(DefaultStateName(DefaultState::kDefault), "default");
  EXPECT_STREQ(DefaultStateName(DefaultState::kPartial), "partial");
  EXPECT_STREQ(DefaultStateName(DefaultState::kNotDefault), "other");
}

TEST(ShellRegistration, AppUserModelId) {
  EXPECT_EQ(AppUserModelIdFor(""), "Veyra.Browser");
  const std::string a = AppUserModelIdFor("D:\\VeyraCache\\test-a");
  EXPECT_EQ(a.rfind("Veyra.Browser.Data", 0), 0u);
  EXPECT_EQ(a.size(), std::string("Veyra.Browser.Data").size() + 8);
  EXPECT_LE(a.size(), 128u);
  // Same folder spelled differently: same id; another folder: another id.
  EXPECT_EQ(a, AppUserModelIdFor("d:/veyracache/TEST-A"));
  EXPECT_NE(a, AppUserModelIdFor("D:\\VeyraCache\\test-b"));
}

TEST(ShellRegistration, JumpListTasks) {
  const std::vector<JumpTask> tasks = JumpListTasks();
  ASSERT_EQ(tasks.size(), 2u);
  EXPECT_EQ(tasks[0].title, "New window");
  EXPECT_EQ(tasks[0].args, "--veyra-new-window");
  EXPECT_EQ(tasks[1].title, "New private window");
  EXPECT_EQ(tasks[1].args, "--veyra-private-window");
}
