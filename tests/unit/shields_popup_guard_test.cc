// Covers: SEC-023 (pop-up guard: which new tabs a page may open, tab-unders,
// $popup rules), SHLD-002 (user-added filter list addresses, titles, limits).

#include "app/features/shields/core/popup_guard.h"

#include <string>

#include "app/services/shields/filter_lists.h"
#include "app/services/shields/list_update.h"
#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra::shields;

namespace {

constexpr int64_t kT = 1'000'000;
const char kPage[] = "https://video.example/watch/1";

ClickReport Click(ClickKind kind, double seq = 1, std::string href = "", int64_t time = kT) {
  ClickReport c;
  c.time = time;
  c.seq = seq;
  c.frame_id = "main";
  c.frame_url = kPage;
  c.main_frame = true;
  c.kind = kind;
  c.href = std::move(href);
  return c;
}

PopupRequest Open(std::string url, int64_t now = kT + 100) {
  PopupRequest r;
  r.url = std::move(url);
  r.top_url = kPage;
  r.frame_url = kPage;
  r.frame_id = "main";
  r.now = now;
  return r;
}

OpenReport Called(std::string url, bool delegated, int64_t time = kT + 50) {
  OpenReport o;
  o.time = time;
  o.frame_id = "main";
  o.url = std::move(url);
  o.delegated = delegated;
  return o;
}

}  // namespace

TEST(PopupGuard, LinkTheUserClickedOpens) {
  PopupGuard g;
  ClickReport c = Click(ClickKind::kLink, 1, "https://news.other/article");
  c.new_tab = true;
  g.NoteClick(c);
  PopupVerdict v = g.Decide(Open("https://news.other/article"));
  EXPECT_FALSE(v.block);
  EXPECT_EQ(v.reason, "link");
  // At most one tab per click.
  v = g.Decide(Open("https://news.other/article"));
  EXPECT_TRUE(v.block);
  EXPECT_EQ(v.reason, "repeat");
  // The next click opens again.
  g.NoteClick(Click(ClickKind::kLink, 2, "https://news.other/b", kT + 500));
  EXPECT_FALSE(g.Decide(Open("https://news.other/b", kT + 600)).block);
}

TEST(PopupGuard, NoGestureNoClickBlankAndList) {
  PopupGuard g;
  EXPECT_EQ(g.Decide(Open("https://ads.example/")).reason, "no-click");
  g.NoteClick(Click(ClickKind::kControl));
  PopupRequest r = Open("https://shop.example/");
  r.user_gesture = false;
  EXPECT_EQ(g.Decide(r).reason, "no-gesture");
  EXPECT_EQ(g.Decide(Open("about:blank")).reason, "blank");
  EXPECT_EQ(g.Decide(Open("")).reason, "blank");
  EXPECT_EQ(g.Decide(Open("javascript:void(0)")).reason, "blank");
  r = Open("https://shop.example/");
  r.list_match = true;
  EXPECT_EQ(g.Decide(r).reason, "list");
  // The click is too old.
  EXPECT_EQ(g.Decide(Open("https://shop.example/", kT + kPopupClickWindowMs + 1)).reason, "no-click");
}

TEST(PopupGuard, ClickAnywhereHandlerBlocked) {
  PopupGuard g;
  // A click on plain page content: another site's tab is an ad.
  g.NoteClick(Click(ClickKind::kPlain));
  PopupVerdict v = g.Decide(Open("https://ads.example/landing"));
  EXPECT_TRUE(v.block);
  EXPECT_EQ(v.reason, "plain-click");
  // ... the page's own site is fine.
  g.NoteClick(Click(ClickKind::kPlain, 2, "", kT + 10));
  EXPECT_FALSE(g.Decide(Open("https://video.example/help", kT + 20)).block);
  // A click on a button, but the open came from a document-wide listener.
  g.NoteClick(Click(ClickKind::kControl, 3, "", kT + 30));
  g.NoteOpen(Called("https://ads.example/x", true, kT + 40));
  v = g.Decide(Open("https://ads.example/x", kT + 50));
  EXPECT_TRUE(v.block);
  EXPECT_EQ(v.reason, "page-wide-handler");
}

TEST(PopupGuard, ButtonPopupsAllowed) {
  PopupGuard g;
  // A share / sign-in button with its own listener.
  g.NoteClick(Click(ClickKind::kControl));
  g.NoteOpen(Called("https://partner.example/connect", false));
  PopupVerdict v = g.Decide(Open("https://partner.example/connect"));
  EXPECT_FALSE(v.block);
  EXPECT_EQ(v.reason, "control");
  // Known sign-in pages even from a document-wide listener (React 16, jQuery delegation).
  g.NoteClick(Click(ClickKind::kControl, 2, "", kT + 200));
  g.NoteOpen(Called("https://accounts.google.com/o/oauth2/v2/auth?x=1", true, kT + 210));
  EXPECT_FALSE(g.Decide(Open("https://accounts.google.com/o/oauth2/v2/auth?x=1", kT + 220)).block);
  g.NoteClick(Click(ClickKind::kPlain, 3, "", kT + 300));
  EXPECT_FALSE(g.Decide(Open("https://www.paypal.com/checkoutnow?token=1", kT + 310)).block);
}

TEST(PopupGuard, OverlayBlocked) {
  PopupGuard g;
  g.NoteClick(Click(ClickKind::kOverlay));
  // The click report of the same press says "link" (the overlay is an <a>): still the overlay.
  g.NoteClick(Click(ClickKind::kLink, 1, "https://ads.example/"));
  PopupVerdict v = g.Decide(Open("https://ads.example/"));
  EXPECT_TRUE(v.block);
  EXPECT_EQ(v.reason, "overlay");
}

TEST(PopupGuard, LinkSwapOpensTheOriginal) {
  PopupGuard g;
  ClickReport press = Click(ClickKind::kLink, 1, "https://video.example/next");
  press.new_tab = true;
  g.NoteClick(press);
  ClickReport click = Click(ClickKind::kLink, 1, "https://ads.example/redirect", kT + 80);
  click.new_tab = true;
  g.NoteClick(click);
  PopupVerdict v = g.Decide(Open("https://ads.example/redirect"));
  EXPECT_TRUE(v.block);
  EXPECT_EQ(v.reason, "link-swap");
  EXPECT_EQ(v.open_instead, "https://video.example/next");
  // That counted as the click's tab.
  EXPECT_EQ(g.Decide(Open("https://video.example/next")).reason, "repeat");

  // A placeholder link ("#") that gets its real address on press is not a swap.
  PopupGuard h;
  press = Click(ClickKind::kLink, 1, std::string(kPage) + "#");
  press.new_tab = true;
  h.NoteClick(press);
  click = Click(ClickKind::kLink, 1, "https://docs.other/page", kT + 80);
  h.NoteClick(click);
  v = h.Decide(Open("https://docs.other/page"));
  EXPECT_FALSE(v.block);
  EXPECT_EQ(v.reason, "link");
}

TEST(PopupGuard, ThirdPartyFrames) {
  PopupGuard g;
  g.NoteClick(Click(ClickKind::kPlain));
  // An ad iframe nobody clicked.
  PopupRequest r = Open("https://ads.example/x");
  r.frame_id = "ad";
  r.main_frame = false;
  r.frame_url = "https://ads.example/frame";
  EXPECT_EQ(g.Decide(r).reason, "third-party-frame");
  // A clicked embed (a map, a video player) opening its own site.
  ClickReport c = Click(ClickKind::kPlain, 2, "", kT + 10);
  c.frame_id = "embed";
  c.main_frame = false;
  c.frame_url = "https://maps.other/embed";
  g.NoteClick(c);
  r = Open("https://maps.other/place", kT + 20);
  r.frame_id = "embed";
  r.main_frame = false;
  r.frame_url = "https://maps.other/embed";
  EXPECT_FALSE(g.Decide(r).block);
  // ... but a button in a third-party frame opening some third site.
  c = Click(ClickKind::kControl, 3, "", kT + 30);
  c.frame_id = "embed";
  g.NoteClick(c);
  r.url = "https://ads.example/x";
  r.now = kT + 40;
  EXPECT_EQ(g.Decide(r).reason, "third-party-frame");
}

TEST(PopupGuard, KnownPages) {
  EXPECT_TRUE(IsKnownSignInOrPayment("https://accounts.google.com/signin"));
  EXPECT_TRUE(IsKnownSignInOrPayment("https://login.microsoftonline.com/common/oauth2"));
  EXPECT_TRUE(IsKnownSignInOrPayment("https://appleid.apple.com/auth/authorize"));
  EXPECT_TRUE(IsKnownSignInOrPayment("https://www.facebook.com/dialog/oauth?x"));
  EXPECT_TRUE(IsKnownSignInOrPayment("https://dev-123.okta.com/oauth2"));
  EXPECT_TRUE(IsKnownSignInOrPayment("https://x.com/intent/post?text=hi"));
  EXPECT_FALSE(IsKnownSignInOrPayment("https://okta.com.evil.example/"));
  EXPECT_FALSE(IsKnownSignInOrPayment("https://www.facebook.com/somepage"));
  EXPECT_FALSE(IsKnownSignInOrPayment("http://accounts.google.com.evil.example/"));
  EXPECT_FALSE(IsKnownSignInOrPayment("about:blank"));
}

TEST(PopupGuard, TabUnder) {
  const int64_t until = kT + kTabUnderWindowMs;
  EXPECT_TRUE(IsTabUnder("https://ads.example/", kPage, "", until, kT + 100, true));
  // The link the user clicked, the same site, too late, or not page-initiated: fine.
  EXPECT_FALSE(IsTabUnder("https://news.other/a", kPage, "https://news.other/a#x", until, kT + 100, true));
  EXPECT_FALSE(IsTabUnder("https://www.video.example/2", kPage, "", until, kT + 100, true));
  EXPECT_FALSE(IsTabUnder("https://ads.example/", kPage, "", until, until + 1, true));
  EXPECT_FALSE(IsTabUnder("https://ads.example/", kPage, "", until, kT + 100, false));
  EXPECT_FALSE(IsTabUnder("https://ads.example/", kPage, "", 0, kT + 100, true));
}

TEST(PopupGuard, KindNames) {
  for (ClickKind k : {ClickKind::kLink, ClickKind::kControl, ClickKind::kPlain, ClickKind::kOverlay}) {
    EXPECT_EQ(ParseClickKind(ClickKindName(k)), k);
  }
  EXPECT_EQ(ParseClickKind("bogus"), ClickKind::kNone);
  EXPECT_TRUE(PopupSameSite("blob:https://a.example/123", "https://www.a.example/"));
  EXPECT_FALSE(PopupSameSite("https://a.example/", "https://b.example/"));
}

TEST(PopupRules, SplitAndConvert) {
  EXPECT_TRUE(IsPopupRule("||ads.example^$popup"));
  EXPECT_TRUE(IsPopupRule("||ads.example^$popup,third-party"));
  EXPECT_TRUE(IsPopupRule("|https://$popup,domain=video.example"));
  EXPECT_FALSE(IsPopupRule("||ads.example^$~popup"));
  EXPECT_FALSE(IsPopupRule("||ads.example^$script"));
  EXPECT_FALSE(IsPopupRule("! comment $popup"));
  EXPECT_FALSE(IsPopupRule("example.com##.popup"));
  EXPECT_EQ(PopupRuleAsDocument("||ads.example^$popup,3p"), "||ads.example^$document,3p");
  EXPECT_EQ(PopupRuleAsDocument("||ads.example^$popup,script,domain=a.example"),
            "||ads.example^$document,domain=a.example");
  EXPECT_EQ(PopupRuleAsDocument("@@||ok.example^$popup"), "@@||ok.example^$document");
  EXPECT_EQ(PopupRuleAsDocument("||ads.example^$script"), "");

  std::string rest;
  std::string popups;
  SplitPopupRules("||a.example^$popup\n||b.example^$script\n||c.example^$document,popup\nx.example##.ad\n",
                  &rest, &popups);
  EXPECT_EQ(popups, "||a.example^$document\n||c.example^$document\n");
  EXPECT_EQ(rest, "||b.example^$script\n||c.example^$document\nx.example##.ad\n");
}

TEST(UserLists, Titles) {
  EXPECT_EQ(ListTitle("[Adblock Plus 2.0]\n! Title: My list\n||a^\n"), "My list");
  EXPECT_EQ(ListTitle("! Title:   Spaced   \r\n||a^"), "Spaced");
  EXPECT_EQ(ListTitle("||a^\n||b^\n"), "");
  EXPECT_LE(ListTitle("! Title: " + std::string(500, 'x')).size(), 120u);
}

TEST(UserLists, Addresses) {
  EXPECT_EQ(NormalizeListUrl("https://Lists.Example/a.txt", false), "https://lists.example/a.txt");
  EXPECT_EQ(NormalizeListUrl("  https://lists.example  ", false), "https://lists.example/");
  EXPECT_EQ(NormalizeListUrl("https://lists.example/a.txt#frag", false), "https://lists.example/a.txt");
  EXPECT_EQ(NormalizeListUrl("HTTPS://lists.example:8443?x=1", false), "https://lists.example:8443/?x=1");
  EXPECT_FALSE(NormalizeListUrl("http://lists.example/a.txt", false));
  EXPECT_EQ(NormalizeListUrl("http://lists.test:8080/a.txt", true), "http://lists.test:8080/a.txt");
  EXPECT_FALSE(NormalizeListUrl("file:///c:/a.txt", false));
  EXPECT_FALSE(NormalizeListUrl("https://user:pw@lists.example/", false));
  EXPECT_FALSE(NormalizeListUrl("https://lists example/", false));
  EXPECT_FALSE(NormalizeListUrl("https://", false));
  EXPECT_FALSE(NormalizeListUrl("lists.example/a.txt", false));
  EXPECT_FALSE(NormalizeListUrl("https://" + std::string(3000, 'a'), false));

  const std::string id = UserListId("https://lists.example/a.txt");
  EXPECT_TRUE(IsUserListId(id));
  EXPECT_EQ(id.size(), 5u + 16u);
  EXPECT_EQ(id, UserListId("https://lists.example/a.txt"));
  EXPECT_NE(id, UserListId("https://lists.example/b.txt"));
  EXPECT_FALSE(IsUserListId("easylist"));
}

TEST(UserLists, Downloads) {
  EXPECT_EQ(EvaluateUserListFetch(200, "! Title: t\n||ads.example^\n", "").outcome, FetchOutcome::kUpdated);
  EXPECT_EQ(EvaluateUserListFetch(304, "", "").outcome, FetchOutcome::kNotModified);
  FetchDecision d = EvaluateUserListFetch(404, "", "");
  EXPECT_EQ(d.outcome, FetchOutcome::kFailed);
  EXPECT_EQ(d.error, "HTTP 404");
  d = EvaluateUserListFetch(0, "", "connection refused");
  EXPECT_EQ(d.error, "connection refused");
  d = EvaluateUserListFetch(200, "<html><body>Not found</body></html>", "");
  EXPECT_EQ(d.outcome, FetchOutcome::kFailed);
  d = EvaluateUserListFetch(200, std::string(kMaxUserListBytes + 1, '!'), "");
  EXPECT_EQ(d.error, "list too large (the limit is 10 MB)");
  std::string many;
  for (size_t i = 0; i <= kMaxUserListRules; ++i) many += "||a" + std::to_string(i) + ".example^\n";
  d = EvaluateUserListFetch(200, many, "");
  EXPECT_EQ(d.error, "too many rules (the limit is 300,000)");
}
