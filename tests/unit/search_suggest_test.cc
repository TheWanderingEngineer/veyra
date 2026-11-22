// Covers: OMN-007 (suggestions can be disabled), INC-005 (off in private
// windows), OMN-003 (remote suggestion request and reply), PRIV-002

#include <string>

#include "app/features/search/core/search_engines.h"
#include "app/features/search/core/suggest.h"
#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra::search;

namespace {
SuggestContext Normal() {
  SuggestContext c;
  c.enabled = true;
  c.suggest_template = "https://s.example/suggest?q=%s";
  return c;
}
}  // namespace

TEST(SearchSuggest, Defaults) {
  // Requirements 16.1 (PRIV-004 table): on in normal windows, off in private.
  EXPECT_TRUE(kDefaultSuggest);
  EXPECT_FALSE(kDefaultSuggestPrivate);
  EXPECT_FALSE(SuggestContext().private_enabled);
}

TEST(SearchSuggest, GateSettings) {
  SuggestContext c = Normal();
  EXPECT_EQ(CheckSuggest("cats", c), SuggestGate::kAllowed);
  c.enabled = false;
  EXPECT_EQ(CheckSuggest("cats", c), SuggestGate::kDisabled);
  // Private windows: off by default, independent of the normal setting.
  c = Normal();
  c.is_private = true;
  EXPECT_EQ(CheckSuggest("cats", c), SuggestGate::kPrivate);
  c.private_enabled = true;
  EXPECT_EQ(CheckSuggest("cats", c), SuggestGate::kAllowed);
  c.enabled = false;  // The normal-window switch does not matter here.
  EXPECT_EQ(CheckSuggest("cats", c), SuggestGate::kAllowed);
  c = Normal();
  c.private_enabled = true;  // Not private: the normal switch decides.
  c.enabled = false;
  EXPECT_EQ(CheckSuggest("cats", c), SuggestGate::kDisabled);
}

TEST(SearchSuggest, GateText) {
  SuggestContext c = Normal();
  EXPECT_EQ(CheckSuggest("", c), SuggestGate::kEmpty);
  EXPECT_EQ(CheckSuggest("   ", c), SuggestGate::kEmpty);
  EXPECT_EQ(CheckSuggest(std::string(257, 'a'), c), SuggestGate::kTooLong);
  EXPECT_EQ(CheckSuggest(std::string(256, 'a'), c), SuggestGate::kAllowed);
  EXPECT_EQ(CheckSuggest("two words", c), SuggestGate::kAllowed);
  // Typed addresses never leave the device.
  for (const char* nav : {"example.com", "localhost:3000", "192.168.1.1", "intranet.test/x",
                          "https://secret.example/path", "printer.local", "about:blank",
                          "about:config", "mailto:a@b.example", "javascript:alert(1)",
                          "file:///C:/x"}) {
    EXPECT_EQ(CheckSuggest(nav, c), SuggestGate::kNavigation) << nav;
  }
  EXPECT_EQ(CheckSuggest("=2^10", c), SuggestGate::kLocal);  // OMN-010, answered locally.
  EXPECT_EQ(CheckSuggest(" = 1+1", c), SuggestGate::kLocal);
  EXPECT_EQ(CheckSuggest("c++: tutorial", c), SuggestGate::kAllowed);
  EXPECT_EQ(CheckSuggest("what is 2:30", c), SuggestGate::kAllowed);
  // No endpoint, or an invalid one.
  c.suggest_template = "";
  EXPECT_EQ(CheckSuggest("cats", c), SuggestGate::kNoEndpoint);
  c.suggest_template = "ftp://s.example/?q=%s";
  EXPECT_EQ(CheckSuggest("cats", c), SuggestGate::kNoEndpoint);
  // Settings are checked before anything else.
  c = Normal();
  c.is_private = true;
  EXPECT_EQ(CheckSuggest("example.com", c), SuggestGate::kPrivate);
  EXPECT_STREQ(SuggestGateName(SuggestGate::kPrivate), "private");
  EXPECT_STREQ(SuggestGateName(SuggestGate::kAllowed), "allowed");
}

TEST(SearchSuggest, BuildUrl) {
  EXPECT_EQ(BuildSuggestUrl("https://s.example/suggest?q=%s", "  cat videos "),
            "https://s.example/suggest?q=cat+videos");
  EXPECT_EQ(BuildSuggestUrl("https://s.example/ac/?q={q}&type=list", "a&b=c#d"),
            "https://s.example/ac/?q=a%26b%3Dc%23d&type=list");
  EXPECT_EQ(BuildSuggestUrl("https://s.example/?q=%s", "\xC3\xA9t\xC3\xA9"),
            "https://s.example/?q=%C3%A9t%C3%A9");
  EXPECT_EQ(BuildSuggestUrl("https://s.example/?q=%s", "100%"), "https://s.example/?q=100%25");
  EXPECT_EQ(BuildSuggestUrl("not a url %s", "x"), "");
  // Every built-in endpoint builds a URL on its own host.
  for (const Engine& e : BuiltinEngines()) {
    if (e.suggest_template.empty()) continue;
    const std::string url = BuildSuggestUrl(e.suggest_template, "q");
    EXPECT_EQ(url.rfind("https://", 0), 0u) << e.id;
    EXPECT_NE(url.find("q"), std::string::npos) << e.id;
  }
}

TEST(SearchSuggest, ParseOpenSearch) {
  auto s = ParseSuggestResponse(R"(["cat",["cat videos","Cat facts","cat videos","cat",""]])",
                                "cat");
  ASSERT_EQ(s.size(), 2u);
  EXPECT_EQ(s[0], "cat videos");
  EXPECT_EQ(s[1], "Cat facts");
  // Extra elements (descriptions, URLs, objects) are ignored.
  s = ParseSuggestResponse(
      R"( ["rust", ["rust lang", "rust book"], ["d1", "d2"], ["https://a", "https://b"],)"
      R"( {"google:suggesttype": ["QUERY", "QUERY"], "n": 1.5e3, "t": true, "z": null}] )",
      "rust");
  ASSERT_EQ(s.size(), 2u);
  EXPECT_EQ(s[1], "rust book");
  // Escapes, including a surrogate pair.
  s = ParseSuggestResponse(R"(["x",["caf\u00e9 \"q\"","emoji \ud83d\ude00","a\/b"]])", "x");
  ASSERT_EQ(s.size(), 3u);
  EXPECT_EQ(s[0], "caf\xC3\xA9 \"q\"");
  EXPECT_EQ(s[1], "emoji \xF0\x9F\x98\x80");
  EXPECT_EQ(s[2], "a/b");
  // Non-string entries inside the list are skipped.
  s = ParseSuggestResponse(R"(["x",[1,"one",{"a":[2]},"two"]])", "x");
  ASSERT_EQ(s.size(), 2u);
  // At most kMaxSuggestions.
  s = ParseSuggestResponse(R"(["x",["a","b","c","d","e","f","g","h"]])", "x");
  EXPECT_EQ(s.size(), kMaxSuggestions);
  // BOM tolerated; empty list fine.
  EXPECT_EQ(ParseSuggestResponse("\xEF\xBB\xBF[\"x\",[\"y\"]]", "x").size(), 1u);
  EXPECT_TRUE(ParseSuggestResponse(R"(["x",[]])", "x").empty());
}

TEST(SearchSuggest, ParseRejectsBadInput) {
  for (const char* bad : {"", "null", "{}", "[]", R"(["x"])", R"(["x",{}])", R"([1,["a"]])",
                          R"(["x",["a")", R"(["x",["a",]])", R"(["x",["\ud800"]])",
                          R"(["x",["\q"]])", "<html>", R"(["x",["a"] )"}) {
    // Truncated input after a valid list still returns what was read only if
    // the list itself closed; a broken list yields nothing.
    const auto s = ParseSuggestResponse(bad, "x");
    if (std::string(bad) == R"(["x",["a"] )") {
      EXPECT_EQ(s.size(), 1u);
    } else {
      EXPECT_TRUE(s.empty()) << bad;
    }
  }
  // Control characters, overlong entries and invalid UTF-8 are dropped.
  auto s = ParseSuggestResponse(R"(["x",["ok","tab\there","new\nline"]])", "x");
  ASSERT_EQ(s.size(), 1u);
  s = ParseSuggestResponse("[\"x\",[\"" + std::string(300, 'a') + "\",\"fine\"]]", "x");
  ASSERT_EQ(s.size(), 1u);
  EXPECT_EQ(s[0], "fine");
  s = ParseSuggestResponse("[\"x\",[\"bad \xFF byte\",\"good\"]]", "x");
  ASSERT_EQ(s.size(), 1u);
  EXPECT_EQ(s[0], "good");
  // Oversized bodies are not parsed at all.
  EXPECT_TRUE(ParseSuggestResponse("[\"x\",[\"a\"]]" + std::string(kMaxSuggestBodyBytes, ' '),
                                   "x")
                  .empty());
}
