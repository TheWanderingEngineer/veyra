// Covers: ONB-003 (links and files handed to Veyra open as tabs), SEC-006 (no
// internal veyra:// pages, javascript: or other schemes from outside), and
// the single-instance hand-over parsing (app/features/defaultbrowser/).

#include "app/features/defaultbrowser/core/launch_args.h"

#include <algorithm>
#include <set>

#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra::launch;

namespace {

// A fake file system: these paths exist.
PathExists Files(std::set<std::string> paths) {
  return [paths](const std::string& p) { return paths.count(p) > 0; };
}

std::string Url(std::string_view arg, const PathExists& exists = Files({}),
                std::string_view cwd = "C:\\Work", std::string* why = nullptr) {
  return UrlForArgument(arg, cwd, exists, why);
}

std::string Why(std::string_view arg, const PathExists& exists = Files({})) {
  std::string why;
  EXPECT_EQ(UrlForArgument(arg, "C:\\Work", exists, &why), "") << arg;
  return why;
}

}  // namespace

TEST(LaunchArgs, WebUrlsPass) {
  EXPECT_EQ(Url("https://example.com/a?b=1&c=2#d"), "https://example.com/a?b=1&c=2#d");
  EXPECT_EQ(Url("http://127.0.0.1:8080/"), "http://127.0.0.1:8080/");
  EXPECT_EQ(Url("HTTPS://Example.com/"), "https://Example.com/");
  EXPECT_EQ(Url("  https://example.com/x  "), "https://example.com/x");
  EXPECT_EQ(Url("https://example.com/a b"), "https://example.com/a%20b");
  EXPECT_EQ(Url("file:///C:/docs/a.pdf"), "file:///C:/docs/a.pdf");
}

TEST(LaunchArgs, HostLikeTextBecomesAUrlNeverASearch) {
  EXPECT_EQ(Url("example.com"), "https://example.com");
  EXPECT_EQ(Url("example.com/path"), "https://example.com/path");
  EXPECT_EQ(Url("localhost:8080"), "http://localhost:8080");
  EXPECT_EQ(Url("hello world"), "");
  EXPECT_EQ(Url("hello"), "");
}

TEST(LaunchArgs, DangerousAndInternalSchemesAreRefused) {
  EXPECT_EQ(Why("veyra://settings"), "scheme veyra");
  EXPECT_EQ(Why("VEYRA://newtab/"), "scheme veyra");
  EXPECT_EQ(Why("javascript:alert(1)"), "scheme javascript");
  EXPECT_EQ(Why("javascript:1"), "scheme javascript");
  EXPECT_EQ(Why("data:text/html,<script>x</script>"), "scheme data");
  EXPECT_EQ(Why("chrome://settings"), "scheme chrome");
  EXPECT_EQ(Why("chrome-extension://abc/page.html"), "scheme chrome-extension");
  EXPECT_EQ(Why("about:blank"), "scheme about");
  EXPECT_EQ(Why("view-source:https://example.com"), "scheme view-source");
  EXPECT_EQ(Why("ftp://example.com/"), "scheme ftp");
  EXPECT_EQ(Why("mailto:a@example.com"), "scheme mailto");
  EXPECT_EQ(Why("vbscript:x"), "scheme vbscript");
  EXPECT_EQ(Why("devtools://devtools/"), "scheme devtools");
  EXPECT_EQ(Why("ms-settings:defaultapps"), "scheme ms-settings");
}

TEST(LaunchArgs, MalformedArgumentsAreRefused) {
  EXPECT_EQ(Why("https:example.com"), "no host");
  EXPECT_EQ(Why("https://"), "no host");
  EXPECT_EQ(Why("https:///path"), "no host");
  EXPECT_EQ(Why("file:C:/x"), "malformed file URL");
  EXPECT_EQ(Why(""), "empty");
  EXPECT_EQ(Why("   "), "empty");
  EXPECT_EQ(Why("https://example.com/\nx"), "control character");
  EXPECT_EQ(Why("https://example.com/" + std::string(kMaxArgumentLength, 'a')), "too long");
}

TEST(LaunchArgs, ExistingFilesBecomeFileUrls) {
  const PathExists fs = Files({"C:\\docs\\a.pdf", "C:\\docs\\My Page #1.html", "C:\\Work\\rel.html",
                               "\\\\server\\share\\x.htm", "C:\\docs\\caf\xc3\xa9.html"});
  EXPECT_EQ(Url("C:\\docs\\a.pdf", fs), "file:///C:/docs/a.pdf");
  EXPECT_EQ(Url("C:/docs/a.pdf", fs), "");  // Not in the fake set with '/'.
  EXPECT_EQ(Url("C:\\docs\\My Page #1.html", fs), "file:///C:/docs/My%20Page%20%231.html");
#if defined(_WIN32)
  EXPECT_EQ(Url("rel.html", fs), "file:///C:/Work/rel.html");
#else
  // Relative paths are joined with the platform's separator.
  EXPECT_EQ(Url("rel.html", Files({"/Users/me/Work/rel.html"}), "/Users/me/Work"),
            "file:///Users/me/Work/rel.html");
#endif
  EXPECT_EQ(Url("\\\\server\\share\\x.htm", fs), "file://server/share/x.htm");
  EXPECT_EQ(Url("C:\\docs\\caf\xc3\xa9.html", fs), "file:///C:/docs/caf%C3%A9.html");
  EXPECT_EQ(Why("C:\\docs\\missing.pdf", fs), "file not found");
  EXPECT_EQ(Why("missing", fs), "not a URL or an existing file");
}

TEST(LaunchArgs, FilePathToUrl) {
  EXPECT_EQ(FilePathToUrl("C:\\a\\b.html"), "file:///C:/a/b.html");
  EXPECT_EQ(FilePathToUrl("C:\\100%\\?.html"), "file:///C:/100%25/%3F.html");
  EXPECT_EQ(FilePathToUrl("\\\\srv\\s\\f"), "file://srv/s/f");
  EXPECT_EQ(FilePathToUrl("/home/me/a b.html"), "file:///home/me/a%20b.html");
  EXPECT_TRUE(IsAbsolutePath("C:\\x"));
  EXPECT_TRUE(IsAbsolutePath("c:/x"));
  EXPECT_TRUE(IsAbsolutePath("\\\\srv\\share"));
  EXPECT_FALSE(IsAbsolutePath("x\\y"));
  EXPECT_FALSE(IsAbsolutePath("C:"));
  EXPECT_FALSE(IsAbsolutePath("C:x"));
}

TEST(LaunchArgs, ParseLaunchKeepsOrderAndSwitches) {
  LaunchInput in;
  in.arguments = {"https://a.example/", "veyra://settings", "C:\\docs\\a.pdf", "javascript:x",
                  "b.example"};
  in.current_directory = "C:\\Work";
  in.profile = " Work ";
  in.private_window = true;
  const LaunchRequest r = ParseLaunch(in, Files({"C:\\docs\\a.pdf"}));
  EXPECT_EQ(r.urls, (std::vector<std::string>{"https://a.example/", "file:///C:/docs/a.pdf",
                                              "https://b.example"}));
  EXPECT_EQ(r.refused, (std::vector<std::string>{"scheme veyra", "scheme javascript"}));
  EXPECT_EQ(r.profile, "Work");
  EXPECT_TRUE(r.private_window);
  EXPECT_FALSE(r.new_window);
}

TEST(LaunchArgs, ParseLaunchLimits) {
  LaunchInput in;
  for (size_t i = 0; i < kMaxUrls + 3; ++i) in.arguments.push_back("https://example.com/" + std::to_string(i));
  in.profile = std::string(kMaxProfileLength + 1, 'p');
  in.new_window = true;
  const LaunchRequest r = ParseLaunch(in, Files({}));
  EXPECT_EQ(r.urls.size(), kMaxUrls);
  EXPECT_EQ(r.profile, "");
  EXPECT_EQ(std::count(r.refused.begin(), r.refused.end(), "too many URLs"), 3);
  EXPECT_EQ(std::count(r.refused.begin(), r.refused.end(), "profile name"), 1);
  EXPECT_TRUE(r.new_window);
}

TEST(LaunchArgs, ShellLaunchesIgnoreSwitches) {
  // "--single-argument --veyra-private-window" reaches a running instance as
  // the switch: a launch from the Default Apps open command obeys none.
  LaunchInput in;
  in.arguments = {"https://a.example/"};
  in.profile = "Work";
  in.private_window = true;
  in.new_window = true;
  in.from_shell = true;
  const LaunchRequest r = ParseLaunch(in, Files({}));
  EXPECT_EQ(r.urls, (std::vector<std::string>{"https://a.example/"}));
  EXPECT_TRUE(r.from_shell);
  EXPECT_FALSE(r.private_window);
  EXPECT_FALSE(r.new_window);
  EXPECT_EQ(r.profile, "");
  EXPECT_TRUE(r.refused.empty());
  // A "link" that is a switch, when it does arrive as the argument.
  EXPECT_EQ(Why("--veyra-new-window"), "not a URL or an existing file");
}

TEST(LaunchArgs, NoArgumentsIsAnEmptyRequest) {
  const LaunchRequest r = ParseLaunch(LaunchInput{}, Files({}));
  EXPECT_TRUE(r.urls.empty());
  EXPECT_TRUE(r.refused.empty());
  EXPECT_TRUE(r.profile.empty());
}
