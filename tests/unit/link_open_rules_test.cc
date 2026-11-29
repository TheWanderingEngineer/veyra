// Covers: TAB-015
//
// app/core/link_open_rules.h: which clicks the page reports, which navigations
// a plain link click turns into a new tab, same site, double clicks.

#include "app/core/link_open_rules.h"

#include "app/features/settings/core/settings_schema.h"
#include "tests/gtest/include/gtest/gtest.h"

#include <string>

namespace veyra::link_open {
namespace {

constexpr unsigned kLink = 0;                 // TT_LINK
constexpr unsigned kExplicit = 1;             // TT_EXPLICIT (typed, Veyra's LoadURL)
constexpr unsigned kAutoBookmark = 2;
constexpr unsigned kManualSubframe = 4;
constexpr unsigned kFormSubmit = 7;
constexpr unsigned kReload = 8;
constexpr unsigned kForwardBack = 0x01000000;
constexpr unsigned kDirectLoad = 0x02000000;
constexpr unsigned kChain = 0x10000000 | 0x20000000;
constexpr unsigned kClientRedirect = 0x40000000;
constexpr unsigned kServerRedirect = 0x80000000;

// A plain left click on a cross-site link of a web page.
Navigation Nav(std::string url = "https://other.example/page", std::string from = "https://news.test/a") {
  Navigation n;
  n.url = std::move(url);
  n.source_url = std::move(from);
  n.method = "GET";
  n.main_frame = true;
  n.user_gesture = true;
  n.transition = kLink | kChain;
  n.clicked = true;
  return n;
}

Click PlainClick(std::string href = "https://example.com/x") {
  Click c;
  c.trusted = true;
  c.main_frame = true;
  c.href = std::move(href);
  return c;
}

TEST(LinkOpenRules, ModesMatchTheSettingsSchema) {
  EXPECT_EQ(ParseMode("new-tab"), Mode::kNewTab);
  EXPECT_EQ(ParseMode("same-tab"), Mode::kSameTab);
  EXPECT_EQ(ParseMode("other-sites"), Mode::kOtherSites);
  EXPECT_EQ(ParseMode(""), Mode::kNewTab);
  EXPECT_EQ(ParseMode("bogus"), Mode::kNewTab);
  // Every choice of the pref round-trips; the default is "new tab".
  size_t n = 0;
  for (std::string_view name : settings::kLinkClickModes) {
    EXPECT_EQ(ModeName(ParseMode(name)), name);
    ++n;
  }
  EXPECT_EQ(n, 3u);
  EXPECT_EQ(ParseMode(settings::kDefaultLinkClick), Mode::kNewTab);
  EXPECT_TRUE(settings::ValidateSetting(settings::kLinkClickKey, std::string("other-sites")).ok);
  EXPECT_FALSE(settings::ValidateSetting(settings::kLinkClickKey, std::string("newtab")).ok);
  EXPECT_FALSE(settings::ValidateSetting(settings::kLinkClickKey, true).ok);
}

TEST(LinkOpenRules, PlainClickOpensANewTab) {
  const Result r = Decide(Mode::kNewTab, Nav());
  EXPECT_EQ(r.decision, Decision::kNewTab);
  EXPECT_EQ(r.reason, "new-tab");
  // Without the chain qualifiers too, and http pages and links.
  Navigation n = Nav("http://plain.test/", "http://127.0.0.1:8080/");
  n.transition = kLink;
  EXPECT_EQ(Decide(Mode::kNewTab, n).decision, Decision::kNewTab);
  // A link within the same site as well, in the default mode.
  EXPECT_EQ(Decide(Mode::kNewTab, Nav("https://news.test/b", "https://news.test/a")).decision, Decision::kNewTab);
}

TEST(LinkOpenRules, SameTabModeKeepsEverything) {
  EXPECT_EQ(Decide(Mode::kSameTab, Nav()).decision, Decision::kKeep);
  EXPECT_EQ(Decide(Mode::kSameTab, Nav()).reason, "same-tab");
}

TEST(LinkOpenRules, OtherSitesMode) {
  EXPECT_EQ(Decide(Mode::kOtherSites, Nav("https://other.example/", "https://news.test/")).decision,
            Decision::kNewTab);
  // Same registrable domain, other subdomain or scheme: stays.
  EXPECT_EQ(Decide(Mode::kOtherSites, Nav("https://www.news.test/b", "https://m.news.test/a")).reason, "same-site");
  EXPECT_EQ(Decide(Mode::kOtherSites, Nav("http://news.test/b", "https://news.test/a")).reason, "same-site");
  EXPECT_EQ(Decide(Mode::kOtherSites, Nav("https://a.example.co.uk/", "https://b.example.co.uk/")).reason,
            "same-site");
  // Private suffixes: two github.io sites are two sites.
  EXPECT_EQ(Decide(Mode::kOtherSites, Nav("https://alice.github.io/", "https://bob.github.io/")).decision,
            Decision::kNewTab);
  // Loopback names: the exact host decides (the e2e uses 127.0.0.1 and localhost).
  EXPECT_EQ(Decide(Mode::kOtherSites, Nav("http://127.0.0.1:9/b", "http://127.0.0.1:8/a")).reason, "same-site");
  EXPECT_EQ(Decide(Mode::kOtherSites, Nav("http://localhost:8/b", "http://127.0.0.1:8/a")).decision,
            Decision::kNewTab);
}

TEST(LinkOpenRules, OnlyPlainLinkClicks) {
  auto keep = [](Navigation n, std::string_view reason) {
    const Result r = Decide(Mode::kNewTab, n);
    EXPECT_EQ(r.decision, Decision::kKeep) << reason;
    EXPECT_EQ(r.reason, reason);
  };
  Navigation n = Nav();
  n.main_frame = false;
  keep(n, "subframe");
  n = Nav();
  n.transition = kManualSubframe;
  n.main_frame = false;
  keep(n, "subframe");
  n = Nav();
  n.is_redirect = true;
  keep(n, "redirect");
  n = Nav();
  n.transition = kFormSubmit | kChain;  // GET forms too.
  keep(n, "not-a-link");
  n = Nav();
  n.transition = kReload;
  keep(n, "not-a-link");
  n = Nav();
  n.transition = kExplicit | kDirectLoad;  // Address bar, bookmarks bar, Veyra's own loads.
  keep(n, "not-a-link");
  n = Nav();
  n.transition = kAutoBookmark;
  keep(n, "not-a-link");
  n = Nav();
  n.transition = kLink | kForwardBack;
  keep(n, "qualified");
  n = Nav();
  n.transition = kLink | kClientRedirect | kChain;  // location.href during load, meta refresh.
  keep(n, "qualified");
  n = Nav();
  n.transition = kLink | kServerRedirect;
  keep(n, "qualified");
  n = Nav();
  n.transition = kLink | kDirectLoad;
  keep(n, "qualified");
  n = Nav();
  n.user_gesture = false;  // Script without a user action.
  keep(n, "no-gesture");
  n = Nav();
  n.method = "POST";  // Never re-sent as a GET in another tab.
  keep(n, "not-get");
}

TEST(LinkOpenRules, OnlyWebPagesAndWebLinks) {
  auto reason = [](std::string url, std::string from) { return Decide(Mode::kNewTab, Nav(url, from)).reason; };
  EXPECT_EQ(reason("mailto:a@b.test", "https://a.test/"), "not-web-target");
  EXPECT_EQ(reason("javascript:void(0)", "https://a.test/"), "not-web-target");
  EXPECT_EQ(reason("ftp://a.test/f", "https://a.test/"), "not-web-target");
  EXPECT_EQ(reason("veyra://settings/", "https://a.test/"), "not-web-target");
  EXPECT_EQ(reason("data:text/html,x", "https://a.test/"), "not-web-target");
  // Veyra's own pages (new tab page tiles, settings, vault) keep their behaviour.
  EXPECT_EQ(reason("https://a.test/", "veyra://newtab/"), "not-web-page");
  EXPECT_EQ(reason("https://a.test/", "veyra://settings/"), "not-web-page");
  EXPECT_EQ(reason("https://a.test/", "about:blank"), "not-web-page");
  EXPECT_EQ(reason("https://a.test/", ""), "not-web-page");
  EXPECT_EQ(reason("https://a.test/", "file:///C:/x.html"), "not-web-page");
  EXPECT_EQ(reason("https://a.test/", "data:text/html,<a href=x>"), "not-web-page");
}

TEST(LinkOpenRules, NeedsTheReportedClick) {
  Navigation n = Nav();
  n.clicked = false;  // e.g. a script navigating within seconds of a click.
  EXPECT_EQ(Decide(Mode::kNewTab, n).reason, "no-click");
}

TEST(LinkOpenRules, SameDocumentStays) {
  EXPECT_EQ(Decide(Mode::kNewTab, Nav("https://a.test/p#top", "https://a.test/p")).reason, "same-document");
  EXPECT_EQ(Decide(Mode::kNewTab, Nav("https://a.test/p", "https://a.test/p#x")).reason, "same-document");
  EXPECT_EQ(Decide(Mode::kNewTab, Nav("https://a.test/p", "https://a.test/p")).reason, "same-document");
  EXPECT_EQ(Decide(Mode::kNewTab, Nav("https://a.test/p?q=2", "https://a.test/p?q=1")).decision, Decision::kNewTab);
}

TEST(LinkOpenRules, WhichClicksAreReported) {
  EXPECT_TRUE(ShouldReport(PlainClick()));
  for (const char* t : {"", "_self", "_top", "_parent", "_SELF"}) {
    Click c = PlainClick();
    c.target = t;
    EXPECT_TRUE(ShouldReport(c)) << t;
  }
  for (const char* t : {"_blank", "frame1", "_new"}) {
    Click c = PlainClick();
    c.target = t;
    EXPECT_FALSE(ShouldReport(c)) << t;
  }
  Click c = PlainClick();
  c.trusted = false;  // element.click() / dispatchEvent from the page.
  EXPECT_FALSE(ShouldReport(c));
  c = PlainClick();
  c.main_frame = false;
  EXPECT_FALSE(ShouldReport(c));
  for (int button : {1, 2}) {
    c = PlainClick();
    c.button = button;
    EXPECT_FALSE(ShouldReport(c));
  }
  c = PlainClick();
  c.ctrl = true;
  EXPECT_FALSE(ShouldReport(c));
  c = PlainClick();
  c.shift = true;
  EXPECT_FALSE(ShouldReport(c));
  c = PlainClick();
  c.alt = true;
  EXPECT_FALSE(ShouldReport(c));
  c = PlainClick();
  c.meta = true;
  EXPECT_FALSE(ShouldReport(c));
  c = PlainClick();
  c.download = true;
  EXPECT_FALSE(ShouldReport(c));
  for (const char* href : {"", "mailto:x@y.test", "javascript:alert(1)", "veyra://settings/", "blob:https://a/1"}) {
    EXPECT_FALSE(ShouldReport(PlainClick(href))) << href;
  }
  EXPECT_TRUE(ShouldReport(PlainClick("HTTP://EXAMPLE.COM/")));
  EXPECT_FALSE(ShouldReport(PlainClick("https://a.test/" + std::string(kMaxReportedUrlLength, 'x'))));
}

TEST(LinkOpenRules, RecentClicks) {
  RecentClicks clicks;
  NoteClick(clicks, "https://a.test/1#frag", 1000);
  EXPECT_TRUE(MatchClick(clicks, "https://a.test/1", 1500, /*consume=*/false));
  EXPECT_TRUE(MatchClick(clicks, "https://a.test/1#other", 1500, false));
  EXPECT_FALSE(MatchClick(clicks, "https://a.test/2", 1500, false));
  // Too old.
  EXPECT_FALSE(MatchClick(clicks, "https://a.test/1", 1000 + kClickWindowMs + 1, false));
  // Consumed once.
  EXPECT_TRUE(MatchClick(clicks, "https://a.test/1", 2000, true));
  EXPECT_FALSE(MatchClick(clicks, "https://a.test/1", 2000, true));
  // Bounded; old ones dropped when new ones come.
  for (int i = 0; i < 10; ++i) NoteClick(clicks, "https://a.test/n" + std::to_string(i), 3000 + i);
  EXPECT_EQ(clicks.size(), kMaxRecentClicks);
  EXPECT_TRUE(MatchClick(clicks, "https://a.test/n9", 3100, false));
  EXPECT_FALSE(MatchClick(clicks, "https://a.test/n0", 3100, false));
  NoteClick(clicks, "https://a.test/late", 3009 + kClickWindowMs + 1);
  EXPECT_EQ(clicks.size(), 1u);
  NoteClick(clicks, "", 1);
  NoteClick(clicks, std::string(kMaxReportedUrlLength + 1, 'h'), 1);
  EXPECT_EQ(clicks.size(), 1u);
}

TEST(LinkOpenRules, RepeatOpens) {
  EXPECT_TRUE(IsRepeatOpen("https://a.test/x", 1000, "https://a.test/x", 1500));
  EXPECT_TRUE(IsRepeatOpen("https://a.test/x#a", 1000, "https://a.test/x#b", 1500));
  EXPECT_FALSE(IsRepeatOpen("https://a.test/x", 1000, "https://a.test/y", 1500));
  EXPECT_FALSE(IsRepeatOpen("https://a.test/x", 1000, "https://a.test/x", 1000 + kRepeatWindowMs + 1));
  EXPECT_FALSE(IsRepeatOpen("", 1000, "https://a.test/x", 1000));
}

TEST(LinkOpenRules, Hosts) {
  EXPECT_EQ(HostOf("https://WWW.Example.COM:8443/p?q#f"), "www.example.com");
  EXPECT_EQ(HostOf("http://user:pw@host.test/"), "host.test");
  EXPECT_EQ(HostOf("http://[::1]:8080/"), "::1");
  EXPECT_EQ(HostOf("https://example.com."), "example.com");
  EXPECT_EQ(HostOf("http://127.0.0.1:5/x"), "127.0.0.1");
  EXPECT_EQ(HostOf("mailto:x@y"), "");
  EXPECT_TRUE(IsSameSite("https://a.example.com/", "http://b.example.com:81/"));
  EXPECT_FALSE(IsSameSite("https://example.com/", "https://example.org/"));
  EXPECT_FALSE(IsSameSite("https://co.uk/", "https://x.co.uk/"));  // A public suffix is no site.
  EXPECT_FALSE(IsSameSite("http://10.0.0.1/", "http://10.0.0.2/"));
  EXPECT_TRUE(IsSameSite("http://[::1]:1/", "http://[::1]:2/"));
  EXPECT_FALSE(IsSameSite("mailto:a@b", "mailto:a@b"));
  EXPECT_EQ(WithoutFragment("https://a/#x#y"), "https://a/");
  EXPECT_TRUE(IsWebUrl("HtTpS://a/"));
  EXPECT_FALSE(IsWebUrl("httpx://a/"));
}

}  // namespace
}  // namespace veyra::link_open
