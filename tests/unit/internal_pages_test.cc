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
