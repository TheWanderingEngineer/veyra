// Covers: AGT-011 (page tools: which pages agents may open or act on, which keys they may press).

#include <string>

#include "app/features/agent/core/page_rules.h"
#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::agent {
namespace {

TEST(AgentPageRules, WebUrlsOnly) {
  EXPECT_TRUE(IsAgentWebUrl("https://example.com/"));
  EXPECT_TRUE(IsAgentWebUrl("HTTP://example.com"));
  EXPECT_TRUE(IsAgentWebUrl("about:blank"));
  for (const char* url : {"veyra://settings", "veyra://passwords", "chrome://settings", "devtools://devtools",
                          "chrome-extension://abc/x.html", "file:///C:/Users/x", "data:text/html,hi",
                          "javascript:alert(1)", "view-source:https://a.b", "blob:https://a.b/1", "about:config",
                          "https:///nohost", "", "http:/x"}) {
    EXPECT_FALSE(IsAgentWebUrl(url)) << url;
  }
}

TEST(AgentPageRules, NormalizesNavigateUrls) {
  std::string url, error;
  ASSERT_TRUE(NormalizeNavigateUrl("  https://example.com/a?b=1 ", &url, &error));
  EXPECT_EQ(url, "https://example.com/a?b=1");
  ASSERT_TRUE(NormalizeNavigateUrl("example.com/x", &url, &error));
  EXPECT_EQ(url, "https://example.com/x");
  ASSERT_TRUE(NormalizeNavigateUrl("localhost:3000/app", &url, &error));
  EXPECT_EQ(url, "http://localhost:3000/app");
  ASSERT_TRUE(NormalizeNavigateUrl("127.0.0.1:8080", &url, &error));
  EXPECT_EQ(url, "http://127.0.0.1:8080");
  ASSERT_TRUE(NormalizeNavigateUrl("about:blank", &url, &error));
  for (const char* bad : {"veyra://settings", "file:///etc/passwd", "javascript:alert(1)", "data:text/html,x",
                          "chrome://flags", "how to cook rice", "word", "", "https://a b.com", "mailto:a@b.c"}) {
    EXPECT_FALSE(NormalizeNavigateUrl(bad, &url, &error)) << bad;
    EXPECT_FALSE(error.empty());
  }
  EXPECT_FALSE(NormalizeNavigateUrl(std::string(9000, 'a') + ".com", &url, &error));
}

TEST(AgentPageRules, KeyCombos) {
  KeySpec k;
  std::string error;
  ASSERT_TRUE(ParseKeyCombo("Enter", &k, &error));
  EXPECT_EQ(k.key, "Enter");
  EXPECT_EQ(k.key_code, 13);
  EXPECT_EQ(k.text, "\r");
  ASSERT_TRUE(ParseKeyCombo("Shift+Tab", &k, &error));
  EXPECT_EQ(k.modifiers, kModShift);
  ASSERT_TRUE(ParseKeyCombo("Control+a", &k, &error));
  EXPECT_EQ(k.modifiers, kModControl);
  EXPECT_EQ(k.code, "KeyA");
  EXPECT_TRUE(k.text.empty());
  ASSERT_TRUE(ParseKeyCombo("Meta+z", &k, &error));
  ASSERT_TRUE(ParseKeyCombo("Shift+a", &k, &error));
  EXPECT_EQ(k.text, "A");
  ASSERT_TRUE(ParseKeyCombo("Alt+ArrowLeft", &k, &error));
  ASSERT_TRUE(ParseKeyCombo("Shift++", &k, &error));
  EXPECT_EQ(k.key, "+");
  ASSERT_TRUE(ParseKeyCombo("down", &k, &error));
  EXPECT_EQ(k.key, "ArrowDown");
  for (const char* bad : {"Control+w", "Control+t", "Control+v", "Meta+v", "Control+c", "Control+Shift+n", "Alt+F4",
                          "F5", "F12", "Alt+d", "Control+Alt+a", "Hyper+a", "Control+", "PrintScreen", ""}) {
    EXPECT_FALSE(ParseKeyCombo(bad, &k, &error)) << bad;
  }
}

}  // namespace
}  // namespace veyra::agent
