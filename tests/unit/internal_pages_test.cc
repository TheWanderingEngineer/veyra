// Covers: ARC-005, SEC-006 (internal pages: hosts, files, navigation policy)

#include "app/core/internal_pages.h"

#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra;

TEST(InternalPages, HostOfKnownPages) {
  EXPECT_EQ(InternalPageHost("veyra://newtab/"), "newtab");
  EXPECT_EQ(InternalPageHost("veyra://history/?q=x#y"), "history");
  EXPECT_EQ(InternalPageHost("veyra://bookmarks"), "bookmarks");
  EXPECT_EQ(InternalPageHost("VEYRA://settings/"), "settings");
}

TEST(InternalPages, RejectsOtherUrls) {
  EXPECT_EQ(InternalPageHost("veyra://ui/index.html"), "");  // Sidebar only.
  EXPECT_EQ(InternalPageHost("veyra://unknown/"), "");
  EXPECT_EQ(InternalPageHost("veyra://newtabx/"), "");
  EXPECT_EQ(InternalPageHost("veyra://NEWTAB/"), "");  // Hosts arrive lowercased.
  EXPECT_EQ(InternalPageHost("https://newtab/"), "");
  EXPECT_EQ(InternalPageHost("veyra:newtab"), "");
  EXPECT_EQ(InternalPageHost(""), "");
}

TEST(InternalPages, IsVeyraUrl) {
  EXPECT_TRUE(IsVeyraUrl("veyra://ui/"));
  EXPECT_TRUE(IsVeyraUrl("Veyra://anything"));
  EXPECT_FALSE(IsVeyraUrl("veyra:"));
  EXPECT_FALSE(IsVeyraUrl("https://veyra.app/"));
}

TEST(InternalPages, ServesOnlyOwnPageAndAssets) {
  EXPECT_EQ(InternalPageFile("newtab", ""), "newtab.html");
  EXPECT_EQ(InternalPageFile("newtab", "/"), "newtab.html");
  EXPECT_EQ(InternalPageFile("newtab", "/newtab.html"), "newtab.html");
  EXPECT_EQ(InternalPageFile("newtab", "/assets/newtab-abc.js"), "assets/newtab-abc.js");
  EXPECT_EQ(InternalPageFile("newtab", "/index.html"), "");    // Sidebar page.
  EXPECT_EQ(InternalPageFile("newtab", "/history.html"), "");  // Other page.
  EXPECT_EQ(InternalPageFile("ui", "/index.html"), "");        // Not a tab page.
  EXPECT_EQ(InternalPageFile("evil", "/"), "");
}

TEST(InternalPages, NavigationPolicy) {
  EXPECT_TRUE(IsTrustedInternalNavigation(kTransitionExplicit));
  EXPECT_TRUE(IsTrustedInternalNavigation(kTransitionReload));
  EXPECT_TRUE(IsTrustedInternalNavigation(kTransitionLink | kTransitionForwardBackFlag));
  EXPECT_FALSE(IsTrustedInternalNavigation(kTransitionLink));
  EXPECT_FALSE(IsTrustedInternalNavigation(kTransitionFormSubmit));
  EXPECT_FALSE(IsTrustedInternalNavigation(kTransitionAutoSubframe));
  EXPECT_FALSE(IsTrustedInternalNavigation(kTransitionManualSubframe));
  EXPECT_FALSE(IsTrustedInternalNavigation(kTransitionExplicit | kTransitionClientRedirectFlag));
  EXPECT_FALSE(IsTrustedInternalNavigation(kTransitionLink | kTransitionForwardBackFlag |
                                           kTransitionClientRedirectFlag));
}

// Covers: KEY-003, SEC-006 (the command palette page exists only in its overlay)
TEST(InternalPages, PaletteIsAnOverlayOnlyPage) {
  EXPECT_EQ(InternalPageHost("veyra://palette/"), "palette");
  EXPECT_EQ(InternalPageHost("veyra://palette/#mode=tabs"), "palette");
  EXPECT_EQ(InternalPageFile("palette", ""), "palette.html");
  EXPECT_EQ(InternalPageFile("palette", "/settings.html"), "");
  EXPECT_TRUE(IsOverlayOnlyPage("palette"));
  for (std::string_view host : {"newtab", "history", "bookmarks", "settings", "downloads",
                                "error", "profiles", "ui", ""}) {
    EXPECT_FALSE(IsOverlayOnlyPage(host)) << host;
  }
}

// Covers: PERM-003 (veyra://settings/site/<origin> is the settings page; its relative assets resolve)
TEST(InternalPages, SiteSettingsPaths) {
  EXPECT_EQ(InternalPageFile("settings", "/site"), "settings.html");
  EXPECT_EQ(InternalPageFile("settings", "/site/"), "settings.html");
  EXPECT_EQ(InternalPageFile("settings", "/site/example.com"), "settings.html");
  EXPECT_EQ(InternalPageFile("settings", "/site/https://example.com"), "settings.html");
  EXPECT_EQ(InternalPageFile("settings", "/site/http://127.0.0.1:8080"), "settings.html");
  EXPECT_EQ(InternalPageFile("settings", "/site/assets/settings-abc.js"), "assets/settings-abc.js");
  EXPECT_EQ(InternalPageFile("settings", "/site/https://assets/Sites-x.js"), "assets/Sites-x.js");
  // Nothing below assets/, and no other host gets the site routes.
  EXPECT_EQ(InternalPageFile("settings", "/site/assets/"), "");
  EXPECT_EQ(InternalPageFile("settings", "/site/assets/a/b.js"), "");
  EXPECT_EQ(InternalPageFile("history", "/site/example.com"), "");
  EXPECT_EQ(InternalPageFile("settings", "/sites"), "");
  EXPECT_EQ(InternalPageFile("settings", "/other/x"), "");
}

// THM-013: the Glossy finish's stylesheet is served on every page host, and
// pages served while it is on carry it from the first paint.
TEST(InternalPages, GlossyStylesheet) {
  EXPECT_EQ(InternalPageFile("newtab", "/glossy.css"), "glossy.css");
  EXPECT_EQ(InternalPageFile("settings", "/glossy.css"), "glossy.css");
  EXPECT_EQ(InternalPageFile("palette", "glossy.css"), "glossy.css");
  EXPECT_EQ(InternalPageFile("evil", "/glossy.css"), "");
  EXPECT_EQ(InternalPageFile("newtab", "/x/glossy.css"), "");
}

TEST(InternalPages, MarkHtmlGlossy) {
  EXPECT_EQ(MarkHtmlGlossy("<!doctype html>\n<html lang=\"en\">\n<head><title>x</title></head><body>"),
            "<!doctype html>\n<html data-finish=\"glossy\" lang=\"en\">\n<head><title>x</title>"
            "<link rel=\"stylesheet\" href=\"/glossy.css\" id=\"veyra-glossy\"></head><body>");
  // Private pages are marked first (data-private), then glossy.
  EXPECT_EQ(MarkHtmlGlossy("<html data-private><head></head>"),
            "<html data-finish=\"glossy\" data-private><head>"
            "<link rel=\"stylesheet\" href=\"/glossy.css\" id=\"veyra-glossy\"></head>");
  // No head: the attribute only (the page adds the stylesheet itself).
  EXPECT_EQ(MarkHtmlGlossy("<html>"), "<html data-finish=\"glossy\">");
  // Already marked, lookalikes, no markup: unchanged.
  EXPECT_EQ(MarkHtmlGlossy("<html data-finish=\"matte\"><head></head>"),
            "<html data-finish=\"matte\"><head></head>");
  EXPECT_EQ(MarkHtmlGlossy("<htmlx><head></head>"), "<htmlx><head></head>");
  EXPECT_EQ(MarkHtmlGlossy("no markup"), "no markup");
  EXPECT_EQ(MarkHtmlGlossy("<html"), "<html");
}

// 2026-11-25 audit F2: web pages could load veyra:// stylesheets and scripts
// (a cross-site "uses Veyra, this build" signal).
TEST(InternalPages, ForeignSubresourcesAreRefused) {
  // A web page (or an opaque / unknown origin) asking for a veyra:// file.
  EXPECT_TRUE(IsForeignInternalSubresource("veyra://newtab/glossy.css", false, "https://example.com"));
  EXPECT_TRUE(IsForeignInternalSubresource("veyra://ui/assets/index-x.js", false, "http://127.0.0.1:8080"));
  EXPECT_TRUE(IsForeignInternalSubresource("VEYRA://ui/index.html", false, "null"));
  EXPECT_TRUE(IsForeignInternalSubresource("veyra://settings/", false, ""));
  EXPECT_TRUE(IsForeignInternalSubresource("veyra://ui/x.css", false, "chrome-extension://abc"));
  // Veyra's own pages load their assets; navigations are OnBeforeBrowse's job;
  // other URLs are not this check's business.
  EXPECT_FALSE(IsForeignInternalSubresource("veyra://newtab/assets/a.js", false, "veyra://newtab"));
  EXPECT_FALSE(IsForeignInternalSubresource("veyra://settings/glossy.css", false, "veyra://settings"));
  EXPECT_FALSE(IsForeignInternalSubresource("veyra://error/?x", true, "https://example.com"));
  EXPECT_FALSE(IsForeignInternalSubresource("https://example.com/a.css", false, "https://example.com"));
}
