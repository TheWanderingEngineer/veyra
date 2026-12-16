// Covers: ARC-005, SEC-006 (internal pages: hosts, files, navigation policy), NTP-001 (a background new tab page
// waits for its first activation)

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

TEST(InternalPages, IsNewTabPageUrl) {
  EXPECT_TRUE(IsNewTabPageUrl("veyra://newtab/"));
  EXPECT_TRUE(IsNewTabPageUrl("veyra://newtab"));
  EXPECT_TRUE(IsNewTabPageUrl("veyra://newtab/?x#y"));
  EXPECT_TRUE(IsNewTabPageUrl(kNewTabPageUrl));
  EXPECT_FALSE(IsNewTabPageUrl("veyra://newtabx/"));
  EXPECT_FALSE(IsNewTabPageUrl("veyra://history/"));
  EXPECT_FALSE(IsNewTabPageUrl("veyra://ui/newtab"));
  EXPECT_FALSE(IsNewTabPageUrl("https://newtab/"));
  EXPECT_FALSE(IsNewTabPageUrl(""));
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
                                "error", "profiles", "sync-internals", "ui", ""}) {
    EXPECT_FALSE(IsOverlayOnlyPage(host)) << host;
  }
}

// Covers: PG-002, SEC-006 (the find bar page of Alloy-style tabs exists only
// in its overlay over the page area)
TEST(InternalPages, FindBarIsAnOverlayOnlyPage) {
  EXPECT_EQ(InternalPageHost("veyra://findbar/"), "findbar");
  EXPECT_EQ(InternalPageFile("findbar", ""), "findbar.html");
  EXPECT_EQ(InternalPageFile("findbar", "/palette.html"), "");
  EXPECT_EQ(InternalPageFile("findbar", "finish.css"), "finish.css");
  EXPECT_TRUE(IsOverlayOnlyPage("findbar"));
}

// Covers: UI-060, SEC-006 (the Quick Wheel's ring exists only in its off-screen overlay)
TEST(InternalPages, WheelIsAnOverlayOnlyPage) {
  EXPECT_EQ(InternalPageHost("veyra://wheel/"), "wheel");
  EXPECT_EQ(InternalPageFile("wheel", ""), "wheel.html");
  EXPECT_EQ(InternalPageFile("wheel", "/settings.html"), "");
  EXPECT_TRUE(IsOverlayOnlyPage("wheel"));
}

// Covers: PG-007, SEC-006 (the screenshot tool exists only in its overlay); ONB-001 (the welcome page is a tab page)
TEST(InternalPages, ScreenshotIsAnOverlayOnlyPageWelcomeIsATabPage) {
  EXPECT_EQ(InternalPageHost("veyra://screenshot/#theme=dark"), "screenshot");
  EXPECT_EQ(InternalPageFile("screenshot", ""), "screenshot.html");
  EXPECT_EQ(InternalPageFile("screenshot", "/settings.html"), "");
  EXPECT_TRUE(IsOverlayOnlyPage("screenshot"));
  EXPECT_FALSE(IsTabPageOpenableUrl("veyra://screenshot/"));
  EXPECT_EQ(InternalPageHost("veyra://welcome/"), "welcome");
  EXPECT_EQ(InternalPageFile("welcome", ""), "welcome.html");
  EXPECT_FALSE(IsOverlayOnlyPage("welcome"));
  EXPECT_TRUE(IsTabPageOpenableUrl("veyra://welcome/"));
}

// Covers: SAFE-003 (the dangerous-site warning is a tab page; it listens to no events)
TEST(InternalPages, DangerousSitePage) {
  EXPECT_EQ(InternalPageHost("veyra://dangerous/?url=https%3A%2F%2Fevil.example%2F&threat=phishing"), "dangerous");
  EXPECT_EQ(InternalPageFile("dangerous", ""), "error.html");  // shares the error page bundle
  EXPECT_EQ(InternalPageFile("dangerous", "/error.html"), "error.html");
  EXPECT_EQ(InternalPageFile("dangerous", "/dangerous.html"), "");
  EXPECT_EQ(InternalPageFile("dangerous", "assets/x.js"), "assets/x.js");
  EXPECT_FALSE(IsOverlayOnlyPage("dangerous"));
  EXPECT_TRUE(IsTabPageOpenableUrl("veyra://dangerous/"));
  EXPECT_EQ(PageEventDeliveryFor("dangerous", "safebrowsing.changed"), PageEventDelivery::kNone);
  EXPECT_EQ(PageEventDeliveryFor("dangerous", "settings.changed"), PageEventDelivery::kFull);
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

// THM-013: the finish stylesheet is served on every page host, and every
// page carries the finish and its parameters from the first paint.
TEST(InternalPages, FinishStylesheet) {
  EXPECT_EQ(InternalPageFile("newtab", "/finish.css"), "finish.css");
  EXPECT_EQ(InternalPageFile("settings", "/finish.css"), "finish.css");
  EXPECT_EQ(InternalPageFile("palette", "finish.css"), "finish.css");
  EXPECT_EQ(InternalPageFile("evil", "/finish.css"), "");
  EXPECT_EQ(InternalPageFile("newtab", "/x/finish.css"), "");
  EXPECT_EQ(InternalPageFile("newtab", "/glossy.css"), "");
}

TEST(InternalPages, MarkHtmlFinish) {
  const FinishMarkup glossy{"glossy", {{"sheen", 70}, {"depth", 0}}};
  const std::string link =
      "<link rel=\"stylesheet\" href=\"/finish.css\" id=\"veyra-finish\">"
      "<link rel=\"stylesheet\" href=\"/palette.css\" id=\"veyra-palette\">";
  EXPECT_EQ(MarkHtmlFinish("<!doctype html>\n<html lang=\"en\">\n<head><title>x</title></head><body>", glossy),
            "<!doctype html>\n<html data-finish=\"glossy\" data-fx-sheen=\"70\" data-fx-depth=\"0\" lang=\"en\">\n"
            "<head><title>x</title>" + link + "</head><body>");
  // Private pages are marked first (data-private), then the finish.
  EXPECT_EQ(MarkHtmlFinish("<html data-private><head></head>", FinishMarkup{}),
            "<html data-finish=\"matte\" data-private><head>" + link + "</head>");
  // No head: the attributes only (the page adds the stylesheet itself).
  EXPECT_EQ(MarkHtmlFinish("<html>", glossy),
            "<html data-finish=\"glossy\" data-fx-sheen=\"70\" data-fx-depth=\"0\">");
  // Values are clamped to 0..100; malformed names are dropped (the finish
  // name falls back to Matte).
  EXPECT_EQ(MarkHtmlFinish("<html>", FinishMarkup{"paper", {{"grain", 250}, {"lift", -4}, {"x\"y", 5}, {"", 1}}}),
            "<html data-finish=\"paper\" data-fx-grain=\"100\" data-fx-lift=\"0\">");
  EXPECT_EQ(MarkHtmlFinish("<html>", FinishMarkup{"<b>", {}}), "<html data-finish=\"matte\">");
  // Already marked, lookalikes, no markup: unchanged.
  EXPECT_EQ(MarkHtmlFinish("<html data-finish=\"matte\"><head></head>", glossy),
            "<html data-finish=\"matte\"><head></head>");
  EXPECT_EQ(MarkHtmlFinish("<htmlx><head></head>", glossy), "<htmlx><head></head>");
  EXPECT_EQ(MarkHtmlFinish("no markup", glossy), "no markup");
  EXPECT_EQ(MarkHtmlFinish("<html", glossy), "<html");
  // THM-014: the palette's attributes after the parameters; odd values left out.
  FinishMarkup palette{"matte", {{"grain", 30}}, {{"pal", "#0b63b6"}, {"pint", "45"}, {"pad", "#7cc0ff\" onload=\"x"}, {"P", "#000000"}}};
  EXPECT_EQ(MarkHtmlFinish("<html>", palette),
            "<html data-finish=\"matte\" data-fx-grain=\"30\" data-fx-pal=\"#0b63b6\" data-fx-pint=\"45\">");
  EXPECT_EQ(InternalPageFile("settings", "palette.css"), "palette.css");
  EXPECT_EQ(InternalPageFile("newtab", "/palette.css"), "palette.css");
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

// WRK-001: the workspace tab pages are internal pages of their own, and their documents' addresses are recognised
// exactly (history records them; everything else under veyra:// it skips).
TEST(InternalPages, WorkspaceHostsAndDocUrls) {
  for (std::string_view host : kWorkspaceHosts) {
    EXPECT_TRUE(IsWorkspaceHost(host)) << host;
    EXPECT_EQ(InternalPageHost("veyra://" + std::string(host) + "/?id=0123456789abcdef"), host);
    EXPECT_EQ(InternalPageFile(host, ""), std::string(host) + ".html");
    EXPECT_FALSE(IsOverlayOnlyPage(host));
  }
  EXPECT_FALSE(IsWorkspaceHost("newtab"));
  EXPECT_FALSE(IsWorkspaceHost("ui"));
  EXPECT_TRUE(IsWorkspaceDocUrl("veyra://kanban/?id=0123456789abcdef"));
  EXPECT_TRUE(IsWorkspaceDocUrl("veyra://pomodoro/?id=ffffffffffffffff#x"));
  EXPECT_FALSE(IsWorkspaceDocUrl("veyra://kanban/"));
  EXPECT_FALSE(IsWorkspaceDocUrl("veyra://kanban/?id=0123456789ABCDEF"));
  EXPECT_FALSE(IsWorkspaceDocUrl("veyra://kanban/?id=0123456789abcde"));
  EXPECT_FALSE(IsWorkspaceDocUrl("veyra://kanban/?id=0123456789abcdef&x=1"));
  EXPECT_FALSE(IsWorkspaceDocUrl("veyra://kanban/x?id=0123456789abcdef"));
  EXPECT_FALSE(IsWorkspaceDocUrl("veyra://settings/?id=0123456789abcdef"));
  EXPECT_FALSE(IsWorkspaceDocUrl("https://kanban/?id=0123456789abcdef"));
}

// 2026-12-12 security audit S1: feature events reach only the pages that show that feature.
TEST(InternalPages, PageEventsOnlyForTheirOwnFeatures) {
  using D = PageEventDelivery;
  // Appearance reaches every page; veyra://settings gets everything.
  EXPECT_EQ(PageEventDeliveryFor("reader", "settings.changed"), D::kFull);
  EXPECT_EQ(PageEventDeliveryFor("error", "settings.changed"), D::kFull);
  EXPECT_EQ(PageEventDeliveryFor("settings", "sync.changed"), D::kFull);
  EXPECT_EQ(PageEventDeliveryFor("settings", "agent.state"), D::kFull);
  // The sync status (it can hold a recovery key during sign-up) never reaches other pages.
  for (const char* host : {"newtab", "history", "bookmarks", "downloads", "reader", "vault", "kanban",
                           "dashboard", "error", "profiles", "unknown", ""}) {
    EXPECT_EQ(PageEventDeliveryFor(host, "sync.changed"), D::kNone) << host;
    EXPECT_EQ(PageEventDeliveryFor(host, "agent.state"), D::kNone) << host;
    EXPECT_EQ(PageEventDeliveryFor(host, "passwords.changed"), D::kNone) << host;
    EXPECT_EQ(PageEventDeliveryFor(host, "shields.changed"), D::kNone) << host;
  }
  // sync-internals: only a signal to reload.
  EXPECT_EQ(PageEventDeliveryFor("sync-internals", "sync.changed"), D::kSignal);
  EXPECT_EQ(PageEventDeliveryFor("sync-internals", "sync.devicesChanged"), D::kSignal);
  EXPECT_EQ(PageEventDeliveryFor("sync-internals", "history.changed"), D::kNone);
  // What each page listens for (ui/src/pages/<host>/).
  EXPECT_EQ(PageEventDeliveryFor("newtab", "newtab.changed"), D::kFull);
  EXPECT_EQ(PageEventDeliveryFor("newtab", "newtab.live"), D::kFull);
  EXPECT_EQ(PageEventDeliveryFor("newtab", "history.changed"), D::kFull);
  EXPECT_EQ(PageEventDeliveryFor("newtab", "session.changed"), D::kFull);
  EXPECT_EQ(PageEventDeliveryFor("history", "history.changed"), D::kFull);
  EXPECT_EQ(PageEventDeliveryFor("history", "bookmarks.changed"), D::kNone);
  EXPECT_EQ(PageEventDeliveryFor("bookmarks", "bookmarks.changed"), D::kFull);
  EXPECT_EQ(PageEventDeliveryFor("downloads", "downloads.changed"), D::kFull);
  EXPECT_EQ(PageEventDeliveryFor("profiles", "profiles.changed"), D::kFull);
  EXPECT_EQ(PageEventDeliveryFor("vault", "vault.transfers"), D::kFull);
  EXPECT_EQ(PageEventDeliveryFor("vault", "stash.changed"), D::kFull);
  EXPECT_EQ(PageEventDeliveryFor("reader", "readinglist.prefs"), D::kFull);
  EXPECT_EQ(PageEventDeliveryFor("reader", "history.changed"), D::kNone);
  EXPECT_EQ(PageEventDeliveryFor("error", "vpn.changed"), D::kFull);  // VPN-004 kill switch page
  EXPECT_EQ(PageEventDeliveryFor("newtab", "vpn.changed"), D::kNone);
  for (const char* host : {"kanban", "canvas", "mindmap", "dashboard", "pomodoro"}) {
    EXPECT_EQ(PageEventDeliveryFor(host, "workspace.changed"), D::kFull) << host;
    EXPECT_EQ(PageEventDeliveryFor(host, "workspace.alarm"), D::kFull) << host;
    EXPECT_EQ(PageEventDeliveryFor(host, "history.changed"), D::kNone) << host;
  }
  // A prefix needs its dot: "historyX.y" is not a history event.
  EXPECT_EQ(PageEventDeliveryFor("history", "historyX.changed"), D::kNone);
  EXPECT_EQ(PageEventDeliveryFor("kanban", "workspaceX.changed"), D::kNone);
}

// 2026-12-12 security audit S4: what an internal tab page may open with tabs.new / nav.go.
TEST(InternalPages, TabPagesOpenOnlyOrdinaryAddresses) {
  for (const char* url : {"https://example.com/", "http://127.0.0.1:8080/", "file:///C:/x.pdf", "chrome://gpu/",
                          "about:blank", "veyra://settings/", "veyra://history/", "veyra://kanban/?id=0123456789abcdef",
                          "veyra://newtab/"}) {
    EXPECT_TRUE(IsTabPageOpenableUrl(url)) << url;
  }
  for (const char* url : {"", "devtools://devtools/bundled/inspector.html?ws=evil.example/x",
                          "DevTools://devtools/bundled/devtools_app.html", "veyra://ui/", "veyra://vault-file/abc",
                          "veyra://palette/", "veyra://findbar/", "veyra://wheel/", "veyra://nope/"}) {
    EXPECT_FALSE(IsTabPageOpenableUrl(url)) << url;
  }
}

// Covers: SEC-020 (the "Always use secure connections" warning page is a tab page that listens to no feature event)
TEST(InternalPages, InsecureSiteWarningPage) {
  EXPECT_EQ(InternalPageHost("veyra://insecure-site/?url=http%3A%2F%2Fexample.com%2F"), "insecure-site");
  EXPECT_EQ(InternalPageFile("insecure-site", ""), "insecure-site.html");
  EXPECT_EQ(InternalPageFile("insecure-site", "/error.html"), "");
  EXPECT_FALSE(IsOverlayOnlyPage("insecure-site"));
  EXPECT_TRUE(IsTabPageOpenableUrl("veyra://insecure-site/"));
  EXPECT_EQ(PageEventDeliveryFor("insecure-site", "settings.changed"), PageEventDelivery::kFull);  // Appearance.
  EXPECT_EQ(PageEventDeliveryFor("insecure-site", "history.changed"), PageEventDelivery::kNone);
  EXPECT_EQ(PageEventDeliveryFor("insecure-site", "vpn.changed"), PageEventDelivery::kNone);
}
