// Covers: SAFE-001 (local phishing / malware lists: parsing, matching, shared hosts, update schedule,
// large-list lookup time and memory), SAFE-003 (the warning page's address).

#include "app/features/safebrowsing/core/safe_lists.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra::safebrowsing;

namespace {

Matcher MatcherFor(std::string_view phishing, std::string_view malware = {}) {
  Matcher m;
  m.Add(Threat::kPhishing, ParseList(phishing));
  if (!malware.empty()) m.Add(Threat::kMalware, ParseList(malware));
  return m;
}

constexpr int64_t kStart = 1'800'000'000'000;

}  // namespace

TEST(SafeBrowsingLists, CatalogIsHttpsAndComplete) {
  ASSERT_EQ(BuiltinLists().size(), 2u);
  for (const ListSpec& spec : BuiltinLists()) {
    EXPECT_EQ(spec.url.substr(0, 8), "https://") << spec.id;
    EXPECT_FALSE(spec.name.empty());
    EXPECT_FALSE(spec.license.empty());
    EXPECT_NE(spec.threat, Threat::kNone);
    EXPECT_EQ(FindList(spec.id), &spec);
  }
  EXPECT_EQ(FindList("nope"), nullptr);
}

TEST(SafeBrowsingLists, UrlKeys) {
  UrlKeys k;
  ASSERT_TRUE(MakeUrlKeys("https://User:pw@Evil.Example.COM.:443/A/b?Q=1#frag", &k));
  EXPECT_EQ(k.host, "evil.example.com");
  EXPECT_EQ(k.full, "evil.example.com/a/b?q=1");
  EXPECT_EQ(k.no_query, "evil.example.com/a/b");
  ASSERT_TRUE(MakeUrlKeys("http://example.com", &k));
  EXPECT_EQ(k.full, "example.com/");
  ASSERT_TRUE(MakeUrlKeys("http://example.com:8080?x", &k));
  EXPECT_EQ(k.full, "example.com:8080/?x");
  EXPECT_EQ(k.no_query, "example.com:8080/");
  ASSERT_TRUE(MakeUrlKeys("http://[::1]:99/x", &k));
  EXPECT_EQ(k.host, "[::1]");
  EXPECT_FALSE(MakeUrlKeys("ftp://example.com/", &k));
  EXPECT_FALSE(MakeUrlKeys("veyra://newtab/", &k));
  EXPECT_FALSE(MakeUrlKeys("data:text/html,x", &k));
  EXPECT_FALSE(MakeUrlKeys("https:///nohost", &k));
  EXPECT_FALSE(MakeUrlKeys("https://bad host/", &k));
  EXPECT_FALSE(MakeUrlKeys("https://a.com:99999/", &k));
}

TEST(SafeBrowsingLists, ParsesTheListFormats) {
  ParseStats st;
  const ListIndex idx = ParseList(
      "! Title: Phishing URL Blocklist\n"
      "# comment\n"
      "[Adblock Plus 2.0]\n"
      "plain.example\n"
      "||abp.example^\n"
      "||opts.example^$all\n"
      "0.0.0.0 hosts.example\n"
      "127.0.0.1 hosts2.example  # trailing\n"
      "  spaced.example  \r\n"
      "||1.2.3.4^\n"
      "||site.example/path/page.html^$all\n"
      "||site.example/q?a=1&amp;amp;b=2^$all\n"
      "https://scheme.example/x\n"
      "@@||exception.example^\n"
      "example.com##.ad\n"
      "||wild*.example^\n"
      "/regex/\n"
      "bad host.example\n"
      "\n",
      &st);
  EXPECT_EQ(st.hosts, 7u);
  EXPECT_EQ(st.urls, 3u);
  EXPECT_EQ(st.unsupported, 5u);
  EXPECT_EQ(idx.entries(), 10u);
}

TEST(SafeBrowsingLists, HostEntriesCoverSubdomains) {
  const Matcher m = MatcherFor("evil.example\n||1.2.3.4^\n");
  Match r = m.Check("https://evil.example/login");
  ASSERT_TRUE(r);
  EXPECT_EQ(r.threat, Threat::kPhishing);
  EXPECT_FALSE(r.by_url);
  EXPECT_EQ(r.host, "evil.example");
  r = m.Check("http://a.b.EVIL.example./x?y#z");
  ASSERT_TRUE(r);
  EXPECT_EQ(r.host, "a.b.evil.example");
  EXPECT_FALSE(m.Check("https://notevil.example/"));
  EXPECT_FALSE(m.Check("https://evil.example.com/"));
  EXPECT_FALSE(m.Check("https://example/"));
  EXPECT_TRUE(m.Check("http://1.2.3.4:8080/x"));
  EXPECT_FALSE(m.Check("http://11.2.3.4/"));
  EXPECT_FALSE(m.Check("veyra://evil.example/"));
}

TEST(SafeBrowsingLists, UrlEntriesMatchExactlyThatAddress) {
  const Matcher m = MatcherFor(
      "||docs.google.com/forms/d/abc/viewform^$all\n"
      "||sites.example/a?ref=1^$all\n"
      "||PORT.example:8080/x^\n"
      "||raw.githubusercontent.com/u/r/main/x.zip^$all\n"
      "||q.example/a?b=1&amp;amp;c=2^$all\n");
  Match r = m.Check("https://docs.google.com/forms/d/abc/viewform");
  ASSERT_TRUE(r);
  EXPECT_TRUE(r.by_url);
  // The query is optional when the entry has none; case does not matter; the fragment is never compared.
  EXPECT_TRUE(m.Check("https://docs.google.com/forms/d/abc/viewform?usp=sf_link#top"));
  EXPECT_TRUE(m.Check("https://DOCS.google.com/Forms/d/ABC/viewform"));
  // Never a prefix, never another page, never another host.
  EXPECT_FALSE(m.Check("https://docs.google.com/forms/d/abc/viewform2"));
  EXPECT_FALSE(m.Check("https://docs.google.com/forms/d/abc/"));
  EXPECT_FALSE(m.Check("https://docs.google.com/forms/d/other/viewform"));
  EXPECT_FALSE(m.Check("https://docs.google.com/"));
  EXPECT_FALSE(m.Check("https://mail.docs.google.com/forms/d/abc/viewform"));
  // An entry with a query needs that query.
  EXPECT_TRUE(m.Check("http://sites.example/a?ref=1"));
  EXPECT_FALSE(m.Check("http://sites.example/a"));
  EXPECT_FALSE(m.Check("http://sites.example/a?ref=2"));
  EXPECT_FALSE(m.Check("http://sites.example/"));
  EXPECT_TRUE(m.Check("http://port.example:8080/x"));
  EXPECT_FALSE(m.Check("http://port.example/x"));
  EXPECT_TRUE(m.Check("https://raw.githubusercontent.com/u/r/main/x.zip"));
  EXPECT_FALSE(m.Check("https://raw.githubusercontent.com/u/r/main/y.zip"));
  // HTML-escaped entries ("&amp;amp;") match the real address.
  EXPECT_TRUE(m.Check("https://q.example/a?b=1&c=2"));
}

TEST(SafeBrowsingLists, SharedHostsAreNeverFlaggedWholesale) {
  ParseStats st;
  const ListIndex idx = ParseList(
      "google.com\ndocs.google.com\ndrive.google.com\nsites.google.com\nblogspot.com\nsomeone.blogspot.com\n"
      "github.io\ngithub.com\nweb.app\ncom\nco.uk\nweebly.com\npages.dev\nraw.githubusercontent.com\n"
      "sharepoint.com\ncontoso.sharepoint.com\n"
      // User sites on hosting roots stay host entries.
      "phisher.github.io\nscam.web.app\nfake-bank.weebly.com\nx.pages.dev\n",
      &st);
  EXPECT_EQ(st.hosts, 4u);
  EXPECT_EQ(st.shared, 16u);
  Matcher m;
  m.Add(Threat::kPhishing, idx);
  for (const char* url : {"https://docs.google.com/document/d/1/edit", "https://drive.google.com/file/d/2",
                          "https://www.google.com/", "https://someone.blogspot.com/", "https://github.io/",
                          "https://friend.github.io/", "https://github.com/user/repo", "https://example.co.uk/",
                          "https://contoso.sharepoint.com/sites/x", "https://ok.web.app/"}) {
    EXPECT_FALSE(m.Check(url)) << url;
  }
  EXPECT_TRUE(m.Check("https://phisher.github.io/login"));
  EXPECT_TRUE(m.Check("https://scam.web.app/"));
  EXPECT_TRUE(m.Check("https://fake-bank.weebly.com/"));
  EXPECT_TRUE(m.Check("https://deep.x.pages.dev/"));

  EXPECT_TRUE(IsTooBroadForHostEntry("com"));
  EXPECT_TRUE(IsTooBroadForHostEntry("github.io"));
  EXPECT_TRUE(IsTooBroadForHostEntry("docs.google.com"));
  EXPECT_TRUE(IsTooBroadForHostEntry("accounts.google.com"));
  EXPECT_FALSE(IsTooBroadForHostEntry("evil.example"));
  EXPECT_FALSE(IsTooBroadForHostEntry("1.2.3.4"));
  EXPECT_FALSE(IsTooBroadForHostEntry("googlecom.example"));
  EXPECT_FALSE(IsTooBroadForHostEntry("notgoogle.com"));
  // Per-customer hosts of cloud services are one site each; the services' own hosts are not.
  EXPECT_FALSE(IsTooBroadForHostEntry("phish-bucket.s3.eu-west-1.amazonaws.com"));
  EXPECT_FALSE(IsTooBroadForHostEntry("ec2-44-243-189-40.us-west-2.compute.amazonaws.com"));
  EXPECT_FALSE(IsTooBroadForHostEntry("bucket.storage.googleapis.com"));
  EXPECT_FALSE(IsTooBroadForHostEntry("evil.blob.core.windows.net"));
  EXPECT_FALSE(IsTooBroadForHostEntry("d111111abcdef8.cloudfront.net"));
  EXPECT_TRUE(IsTooBroadForHostEntry("s3.eu-west-1.amazonaws.com"));
  EXPECT_TRUE(IsTooBroadForHostEntry("s3.amazonaws.com"));
  EXPECT_TRUE(IsTooBroadForHostEntry("storage.googleapis.com"));
  EXPECT_TRUE(IsTooBroadForHostEntry("www.googleapis.com"));
  EXPECT_TRUE(IsTooBroadForHostEntry("cloudfront.net"));
  EXPECT_TRUE(IsTooBroadForHostEntry("login.microsoftonline.com"));
}

TEST(SafeBrowsingLists, PhishingIsReportedBeforeMalware) {
  Matcher m;
  m.Add(Threat::kMalware, ParseList("both.example\nonlymal.example\n"));
  m.Add(Threat::kPhishing, ParseList("both.example\n"));
  EXPECT_EQ(m.Check("https://both.example/").threat, Threat::kPhishing);
  EXPECT_EQ(m.Check("https://onlymal.example/").threat, Threat::kMalware);
  EXPECT_EQ(m.entries(), 3u);
  EXPECT_GT(m.MemoryBytes(), 0u);
  EXPECT_FALSE(Matcher().Check("https://both.example/"));
  EXPECT_EQ(ThreatName(Threat::kMalware), "malware");
  EXPECT_EQ(ParseThreat("phishing"), Threat::kPhishing);
  EXPECT_EQ(ParseThreat("x"), Threat::kNone);
}

TEST(SafeBrowsingLists, UpdateSchedule) {
  veyra::shields::UpdateState s;
  // First check no sooner than 5 minutes after startup.
  EXPECT_EQ(NextCheckDelay(s, kStart, kStart, 0), kFirstCheckDelay);
  EXPECT_EQ(NextCheckDelay(s, kStart + 6 * kMinute, kStart, 7 * kMinute), 0);
  // Then every 12 h plus the process's jitter.
  s.last_check = s.last_attempt = kStart - kHour;
  EXPECT_EQ(NextCheckDelay(s, kStart + 10 * kMinute, kStart, 0), kUpdateInterval - kHour - 10 * kMinute);
  EXPECT_EQ(NextCheckDelay(s, kStart + 10 * kMinute, kStart, 20 * kMinute), kUpdateInterval - kHour + 10 * kMinute);
  // Jitter is capped.
  EXPECT_EQ(NextCheckDelay(s, kStart, kStart, 10 * kHour), kUpdateInterval - kHour + kMaxJitter);
  // A failed attempt is retried after an hour (plus a quarter of the jitter).
  s.last_attempt = kStart;
  s.last_check = kStart - 20 * kHour;
  EXPECT_EQ(NextCheckDelay(s, kStart + 10 * kMinute, kStart, 8 * kMinute), kRetryInterval + 2 * kMinute - 10 * kMinute);
  // A clock that went backwards does not postpone updates.
  s.last_check = s.last_attempt = kStart + 100 * kHour;
  EXPECT_EQ(NextCheckDelay(s, kStart, kStart, 0), kFirstCheckDelay);
  s.auto_update = false;
  EXPECT_EQ(NextCheckDelay(s, kStart, kStart, 0), -1);
}

TEST(SafeBrowsingLists, FetchDecisions) {
  const ListSpec& spec = BuiltinLists()[0];
  using veyra::shields::FetchOutcome;
  std::string good;
  for (int i = 0; i < 150; ++i) good += "host" + std::to_string(i) + ".example\n";
  EXPECT_EQ(EvaluateFetch(spec, 200, good, "", spec.min_entries).outcome, FetchOutcome::kUpdated);
  EXPECT_EQ(EvaluateFetch(spec, 304, "", "", spec.min_entries).outcome, FetchOutcome::kNotModified);
  EXPECT_EQ(EvaluateFetch(spec, 404, good, "", spec.min_entries).error, "HTTP 404");
  EXPECT_EQ(EvaluateFetch(spec, 0, "", "", spec.min_entries).error, "network error");
  EXPECT_EQ(EvaluateFetch(spec, 200, "<!doctype html><html>" + good, "", spec.min_entries).outcome,
            FetchOutcome::kFailed);
  EXPECT_EQ(EvaluateFetch(spec, 200, "a.example\nb.example\n", "", spec.min_entries).outcome,
            FetchOutcome::kFailed);
  EXPECT_EQ(EvaluateFetch(spec, 200, "a.example\nb.example\n", "", 1).outcome, FetchOutcome::kUpdated);
  std::string huge(spec.max_bytes + 1, 'a');
  EXPECT_EQ(EvaluateFetch(spec, 200, huge, "", 1).error, "list too large");
}

TEST(SafeBrowsingLists, WarningPageUrl) {
  WarningInfo in;
  in.url = "https://evil.example/login?next=/a&b=c d#frag";
  in.threat = Threat::kMalware;
  in.by_url = true;
  const std::string url = BuildWarningPageUrl(in);
  EXPECT_EQ(url.rfind("veyra://dangerous/?url=https%3A%2F%2Fevil.example%2Flogin%3Fnext%3D%2Fa%26b%3Dc%20d%23frag", 0), 0u)
      << url;
  WarningInfo out;
  ASSERT_TRUE(ParseWarningPageUrl(url, &out));
  EXPECT_EQ(out.url, in.url);
  EXPECT_EQ(out.threat, Threat::kMalware);
  EXPECT_TRUE(out.by_url);
  EXPECT_FALSE(ParseWarningPageUrl("veyra://dangerous/?url=javascript%3Aalert(1)&threat=phishing", &out));
  EXPECT_FALSE(ParseWarningPageUrl("veyra://dangerous/?url=https%3A%2F%2Fa.example%2F%0A", &out));
  EXPECT_FALSE(ParseWarningPageUrl("veyra://error/?url=https%3A%2F%2Fa.example%2F", &out));
  EXPECT_FALSE(ParseWarningPageUrl("veyra://dangerous/", &out));
  ASSERT_TRUE(ParseWarningPageUrl("veyra://dangerous/?threat=phishing&url=http%3A%2F%2Fa.example%2F", &out));
  EXPECT_EQ(out.threat, Threat::kPhishing);
  EXPECT_FALSE(out.by_url);
}

// Large lists: parse time, lookup time and memory for a synthetic list the size of both real lists together
// (about 20 000 host entries and 210 000 address entries). Numbers are printed for docs/adr/0016.
TEST(SafeBrowsingLists, LargeListPerformance) {
  std::string hosts, urls;
  for (int i = 0; i < 20000; ++i) hosts += "phish-" + std::to_string(i) + ".example-host.top\n";
  for (int i = 0; i < 210000; ++i) {
    urls += "||raw.githubusercontent.com/user" + std::to_string(i % 5000) + "/repo/raw/refs/heads/main/file-" +
            std::to_string(i) + ".zip^$all\n";
  }
  const auto t0 = std::chrono::steady_clock::now();
  Matcher m;
  m.Add(Threat::kPhishing, ParseList(hosts));
  m.Add(Threat::kMalware, ParseList(urls));
  const auto t1 = std::chrono::steady_clock::now();
  ASSERT_EQ(m.entries(), 230000u);
  constexpr int kLookups = 200000;
  int hits = 0;
  for (int i = 0; i < kLookups; ++i) {
    const std::string url = (i % 2) ? "https://www" + std::to_string(i) + ".news.example.com/articles/2026/12/a-long-path?id=" +
                                          std::to_string(i)
                                    : "https://raw.githubusercontent.com/user" + std::to_string(i % 5000) +
                                          "/repo/raw/refs/heads/main/file-" + std::to_string(i) + ".zip";
    if (m.Check(url)) ++hits;
  }
  const auto t2 = std::chrono::steady_clock::now();
  EXPECT_EQ(hits, kLookups / 2);
  const double parse_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
  const double lookup_us = std::chrono::duration<double, std::micro>(t2 - t1).count() / kLookups;
  std::printf("[safebrowsing] synthetic 230000 entries: parse %.0f ms, %.2f us per check, %.2f MB\n", parse_ms,
              lookup_us, m.MemoryBytes() / (1024.0 * 1024.0));
  // Generous bounds (debug builds, busy machines): a check must stay far below a navigation's cost.
  EXPECT_LT(lookup_us, 50.0);
  EXPECT_LT(m.MemoryBytes(), 4u * 1024 * 1024);
}

// The real lists, when a folder with phishing.txt / malware.txt is given (VEYRA_SAFEBROWSING_LISTS_DIR):
// numbers for docs/adr/0016 and a check that the shared-host rules leave big sites alone.
TEST(SafeBrowsingLists, RealListsIfAvailable) {
  const char* dir = std::getenv("VEYRA_SAFEBROWSING_LISTS_DIR");
  if (!dir || !*dir) GTEST_SKIP() << "VEYRA_SAFEBROWSING_LISTS_DIR not set";
  Matcher m;
  size_t bytes = 0;
  const auto t0 = std::chrono::steady_clock::now();
  for (const ListSpec& spec : BuiltinLists()) {
    std::ifstream in(std::filesystem::path(dir) / (std::string(spec.id) + ".txt"), std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (text.empty()) GTEST_SKIP() << spec.id << ".txt missing";
    bytes += text.size();
    ParseStats st;
    m.Add(spec.threat, ParseList(text, &st));
    std::printf("[safebrowsing] %s: %zu bytes, %zu hosts, %zu addresses, %zu shared dropped, %zu unsupported\n",
                std::string(spec.id).c_str(), text.size(), st.hosts, st.urls, st.shared, st.unsupported);
  }
  const auto t1 = std::chrono::steady_clock::now();
  constexpr int kLookups = 100000;
  for (int i = 0; i < kLookups; ++i) m.Check("https://www.example" + std::to_string(i) + ".com/some/page?q=" + std::to_string(i));
  const auto t2 = std::chrono::steady_clock::now();
  std::printf("[safebrowsing] real lists %.1f MB of text: parse %.0f ms, %.2f us per check, %.2f MB in memory\n",
              bytes / (1024.0 * 1024.0), std::chrono::duration<double, std::milli>(t1 - t0).count(),
              std::chrono::duration<double, std::micro>(t2 - t1).count() / kLookups,
              m.MemoryBytes() / (1024.0 * 1024.0));
  for (const char* url : {"https://www.google.com/", "https://docs.google.com/document/d/1/edit",
                          "https://drive.google.com/drive/my-drive", "https://github.com/", "https://www.youtube.com/",
                          "https://raw.githubusercontent.com/", "https://www.microsoft.com/", "https://outlook.live.com/",
                          "https://web.app/", "https://pages.dev/", "https://www.wikipedia.org/",
                          "https://www.amazon.com/", "https://www.paypal.com/", "https://www.dropbox.com/"}) {
    EXPECT_FALSE(m.Check(url)) << url;
  }
}
