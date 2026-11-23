// Covers: OMN-001, OMN-005, OMN-015, SEC-020

#include "app/core/url_input.h"

#include "tests/gtest/include/gtest/gtest.h"

using veyra::EncodeQueryComponent;
using veyra::ResolveNavigationInput;

namespace {
constexpr char kSearch[] = "https://search.brave.com/search?q=";
}

// Covers: UPD-008 (veyra://about shows the version information)
TEST(UrlInput, VeyraAboutIsTheSettingsAboutSection) {
  EXPECT_EQ(ResolveNavigationInput("veyra://about"), "veyra://settings/#about");
  EXPECT_EQ(ResolveNavigationInput("VEYRA://About/"), "veyra://settings/#about");
  EXPECT_EQ(ResolveNavigationInput("veyra://aboutx"), "veyra://aboutx");
}

// Covers: LIC-002 (Chromium's branded pages are replaced by Veyra's own)
TEST(UrlInput, ChromePagesWithAVeyraEquivalentOpenVeyrasPage) {
  EXPECT_EQ(ResolveNavigationInput("chrome://settings"), "veyra://settings/");
  EXPECT_EQ(ResolveNavigationInput("chrome://settings/privacy"), "veyra://settings/");
  EXPECT_EQ(ResolveNavigationInput("CHROME://Settings/"), "veyra://settings/");
  EXPECT_EQ(ResolveNavigationInput("chrome://settings/help"), "veyra://settings/#about");
  EXPECT_EQ(ResolveNavigationInput("chrome://help/"), "veyra://settings/#about");
  EXPECT_EQ(ResolveNavigationInput("chrome://history/?q=x"), "veyra://history/");
  EXPECT_EQ(ResolveNavigationInput("chrome://bookmarks"), "veyra://bookmarks/");
  EXPECT_EQ(ResolveNavigationInput("chrome://downloads/"), "veyra://downloads/");
  EXPECT_EQ(ResolveNavigationInput("chrome://newtab"), "veyra://newtab/");
  EXPECT_EQ(ResolveNavigationInput("chrome://new-tab-page/"), "veyra://newtab/");
  // No Veyra equivalent: Chromium's page.
  EXPECT_EQ(ResolveNavigationInput("chrome://extensions/"), "chrome://extensions/");
  EXPECT_EQ(ResolveNavigationInput("chrome://version"), "chrome://version");
  EXPECT_EQ(ResolveNavigationInput("chrome://settingsx"), "chrome://settingsx");
}

TEST(UrlInput, EmptyAndWhitespace) {
  EXPECT_EQ(ResolveNavigationInput(""), "");
  EXPECT_EQ(ResolveNavigationInput("   \t "), "");
}

TEST(UrlInput, ExplicitUrlsUnchanged) {
  EXPECT_EQ(ResolveNavigationInput("https://example.com/a?b=c"),
            "https://example.com/a?b=c");
  EXPECT_EQ(ResolveNavigationInput("  http://example.com  "),
            "http://example.com");
  EXPECT_EQ(ResolveNavigationInput("veyra://ui/index.html"),
            "veyra://ui/index.html");
  EXPECT_EQ(ResolveNavigationInput("about:blank"), "about:blank");
  EXPECT_EQ(ResolveNavigationInput(
                "chrome-extension://nngceckbapebfimnlniiiahkandclblb/popup/index.html"),
            "chrome-extension://nngceckbapebfimnlniiiahkandclblb/popup/index.html");
}

TEST(UrlInput, UnknownSchemesAreSearched) {
  EXPECT_EQ(ResolveNavigationInput("javascript://alert(1)"),
            std::string(kSearch) + "javascript%3A%2F%2Falert%281%29");
}

TEST(UrlInput, PublicHostsGetHttps) {
  EXPECT_EQ(ResolveNavigationInput("example.com"), "https://example.com");
  EXPECT_EQ(ResolveNavigationInput("github.com/TheWanderingEngineer"),
            "https://github.com/TheWanderingEngineer");
  EXPECT_EQ(ResolveNavigationInput("sub.example.co.uk:8443/x"),
            "https://sub.example.co.uk:8443/x");
}

TEST(UrlInput, LocalHostsAreNavigationsOverHttp) {
  EXPECT_EQ(ResolveNavigationInput("localhost:5173"), "http://localhost:5173");
  EXPECT_EQ(ResolveNavigationInput("localhost"), "http://localhost");
  EXPECT_EQ(ResolveNavigationInput("192.168.1.10:8080/admin"),
            "http://192.168.1.10:8080/admin");
  EXPECT_EQ(ResolveNavigationInput("minipc.local"), "http://minipc.local");
  EXPECT_EQ(ResolveNavigationInput("app.test/login"), "http://app.test/login");
  EXPECT_EQ(ResolveNavigationInput("[::1]:3000"), "http://[::1]:3000");
}

TEST(UrlInput, QueriesAreSearched) {
  EXPECT_EQ(ResolveNavigationInput("rust borrow checker"),
            std::string(kSearch) + "rust+borrow+checker");
  EXPECT_EQ(ResolveNavigationInput("cats"), std::string(kSearch) + "cats");
  EXPECT_EQ(ResolveNavigationInput("999.1.1.1"),
            std::string(kSearch) + "999.1.1.1");
  EXPECT_EQ(ResolveNavigationInput("v1.2"), std::string(kSearch) + "v1.2");
}

TEST(UrlInput, CustomSearchTemplate) {
  EXPECT_EQ(ResolveNavigationInput("hello world",
                                   "https://duckduckgo.com/?q={q}&ia=web"),
            "https://duckduckgo.com/?q=hello+world&ia=web");
}

TEST(UrlInput, EncodesUtf8) {
  // "مرحبا" in UTF-8
  EXPECT_EQ(EncodeQueryComponent("\xD9\x85\xD8\xB1\xD8\xAD\xD8\xA8\xD8\xA7"),
            "%D9%85%D8%B1%D8%AD%D8%A8%D8%A7");
  EXPECT_EQ(EncodeQueryComponent("a&b=c"), "a%26b%3Dc");
}

// Each window passes its profile's template (PRF-001): no process-wide state.
TEST(UrlInput, PerCallSearchTemplate) {
  EXPECT_EQ(ResolveNavigationInput("two words",
                                   "https://www.startpage.com/sp/search?query={q}"),
            "https://www.startpage.com/sp/search?query=two+words");
  // URLs are unaffected by the template.
  EXPECT_EQ(ResolveNavigationInput("example.com", "https://e.test/?q={q}"),
            "https://example.com");
  // The one-argument form and an empty template use the default.
  EXPECT_EQ(ResolveNavigationInput("cats"), std::string(kSearch) + "cats");
  EXPECT_EQ(ResolveNavigationInput("cats", ""), std::string(kSearch) + "cats");
}
