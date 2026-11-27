// Covers: THM-001, EXT-003 (page canvas fallback: which pages get it, and
// that the script stays weak and theme-gated).

#include "app/core/page_canvas.h"

#include <string>

#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra;

TEST(PageCanvas, WebAndExtensionPagesGetTheFallback) {
  EXPECT_TRUE(WantsCanvasFallback("https://example.com/"));
  EXPECT_TRUE(WantsCanvasFallback("http://example.com/a?b#c"));
  EXPECT_TRUE(WantsCanvasFallback("HTTPS://EXAMPLE.COM/"));
  EXPECT_TRUE(WantsCanvasFallback("file:///C:/notes.html"));
  EXPECT_TRUE(WantsCanvasFallback("data:text/html,<p>x</p>"));
  EXPECT_TRUE(WantsCanvasFallback("chrome-extension://aapbdbdomjkkjkaonfhkkikfgjllcleb/popup.html"));
}

TEST(PageCanvas, OwnAndChromiumPagesAreLeftAlone) {
  EXPECT_FALSE(WantsCanvasFallback("veyra://newtab/"));
  EXPECT_FALSE(WantsCanvasFallback("veyra://ui/"));
  EXPECT_FALSE(WantsCanvasFallback("chrome://extensions/"));
  EXPECT_FALSE(WantsCanvasFallback("devtools://devtools/bundled/inspector.html"));
  EXPECT_FALSE(WantsCanvasFallback("about:blank"));
  EXPECT_FALSE(WantsCanvasFallback(""));
  EXPECT_FALSE(WantsCanvasFallback("not a url"));
}

TEST(PageCanvas, ScriptIsWeakAndThemeGated) {
  const std::string script = CanvasFallbackScript();
  // A cascade layer: any rule of the page wins over it.
  EXPECT_NE(script.find("@layer veyra-canvas"), std::string::npos);
  // Chrome's canvas color for the page's own color-scheme, never a fixed
  // dark color or a filter.
  EXPECT_NE(script.find("background-color:Canvas"), std::string::npos);
  EXPECT_EQ(script.find("filter"), std::string::npos);
  EXPECT_EQ(script.find("invert"), std::string::npos);
  // Only with the dark theme: starts on dark, stops on light.
  EXPECT_NE(script.find("prefers-color-scheme: dark"), std::string::npos);
  EXPECT_NE(script.find("if (dark.matches) start(); else stop();"), std::string::npos);
  // Coalesced to animation frames, bounded re-adds, attribute watch that ends.
  EXPECT_NE(script.find("requestAnimationFrame(update)"), std::string::npos);
  EXPECT_NE(script.find("MAX_READDS = 3"), std::string::npos);
  EXPECT_NE(script.find("STABLE_MS = 10000"), std::string::npos);
}

TEST(PageCanvas, ScriptFitsOneStringLiteral) {
  // MSVC limits a single string literal to about 16 KB.
  EXPECT_LT(std::string(CanvasFallbackScript()).size(), 16000u);
}
