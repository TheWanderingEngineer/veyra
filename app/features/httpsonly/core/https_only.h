// "Always use secure connections" (SEC-020 HTTPS-Only, security audit 2026-12-12 S8(c)): the decisions, CEF-free.
// Unit tested in tests/unit/httpsonly_test.cc. The glue is app/features/httpsonly/httpsonly_feature.cc; the design
// and why Veyra does not use Chromium's own HTTPS-First Mode: docs/design/https-only.md.
//
// When the setting is on, every plain http:// main-frame navigation of a tab to a public host is held: Veyra first
// asks the https:// address of the same URL (one HEAD request, no cookies); if any answer comes back, the tab loads
// the https:// address; if not, the tab shows veyra://insecure-site/ ("This site doesn't support a secure
// connection"), with "Continue to site" and "Go back". Continuing remembers the host for the rest of the session
// (until Veyra quits; private windows: until the last private window closes), at most kAllowHours hours.
//
// Never upgraded or warned (exempt): localhost and loopback, private and link-local networks (10/8, 172.16/12,
// 192.168/16, 169.254/16, fc00::/7, fe80::/10), the Tailscale / carrier-grade NAT range 100.64.0.0/10 and *.ts.net
// (the owner's sync and update servers live on the tailnet), names that can only be local (.local, .internal,
// .test, .localhost, .lan, .home.arpa, .localdomain) and single-label names ("router", "nas"): none of them can
// get a public certificate, and their traffic does not cross the internet provider.
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <string_view>

namespace veyra::httpsonly {

// The profile pref (bool, default false) behind Settings > Privacy and security > Always use secure connections.
inline constexpr char kPrefKey[] = "security.httpsOnly";
// The warning page (an internal page, ui/insecure-site.html).
inline constexpr char kWarningPageHost[] = "insecure-site";
inline constexpr char kWarningPagePrefix[] = "veyra://insecure-site/";
// How long "Continue to site" is remembered at most (it is forgotten earlier when the session ends).
inline constexpr int kAllowHours = 24;
inline constexpr int64_t kAllowMs = int64_t{kAllowHours} * 60 * 60 * 1000;
// How long Veyra waits for the https:// answer before it shows the warning.
inline constexpr int kProbeTimeoutMs = 10000;
// An http:// redirect to a host whose https:// address was just loaded in the same tab (within this time) is a
// downgrade (the site sends https visitors back to http): warn instead of trying https again (a loop).
inline constexpr int64_t kDowngradeWindowMs = 30000;
// Longest URL the warning page carries (a longer one: the page carries the site's root, http://<host>/).
inline constexpr size_t kMaxWarnUrl = 4096;

// The parts of an http(s) URL that matter here. Chromium hands OnBeforeBrowse canonical URLs (lowercase scheme and
// host, IPv6 in brackets), so this is a small parser, not a general one.
struct UrlParts {
  std::string scheme;  // "http" / "https" (lowercase), else empty.
  std::string host;    // Lowercase; IPv6 without the brackets.
  int port = -1;       // -1: none given (the scheme's default).
  std::string rest;    // Path, query and fragment ("/" if none).
};
// False if |url| is not an http:// or https:// URL with a host.
bool ParseUrl(std::string_view url, UrlParts* out);

// True for hosts that are never upgraded or warned (see the top of this file). |host| as in UrlParts (lowercase,
// IPv6 without brackets).
bool IsExemptHost(std::string_view host);

// The https:// URL for an http:// URL (same host, path and query; the port kept unless it is 80, then dropped). A
// test build may map one http port to the https port of its local test server (|test_http_port| ->
// |test_https_port|, both > 0). Empty if |url| is not an http:// URL.
std::string UpgradeUrl(std::string_view url, int test_http_port = 0, int test_https_port = 0);

// The warning page's address for |http_url|: veyra://insecure-site/?url=<percent-encoded>. And back: false if
// |page_url| is not one, or what it carries is not an http:// URL.
std::string WarningPageUrl(std::string_view http_url);
bool ParseWarningPageUrl(std::string_view page_url, std::string* http_url);

// Hosts the user chose "Continue to site" for, normal and private windows apart. In memory only.
class Allowlist {
 public:
  void Allow(std::string_view host, bool is_private, int64_t now_ms);
  bool IsAllowed(std::string_view host, bool is_private, int64_t now_ms) const;
  // Forgets the private windows' hosts (the last private window closed) or all.
  void ClearPrivate();
  void Clear();
  size_t size() const { return normal_.size() + private_.size(); }

 private:
  std::map<std::string, int64_t, std::less<>> normal_;   // host -> allowed until (ms)
  std::map<std::string, int64_t, std::less<>> private_;
};

// What to do with one main-frame navigation of a tab.
enum class Action {
  kAllow,    // Let it load (not http, setting off, exempt or allowed host).
  kUpgrade,  // Hold it and try its https:// address first.
  kWarn,     // Show the warning page right away (a downgrade, or a form sent over http).
};

struct Navigation {
  std::string url;
  std::string method = "GET";
  bool is_redirect = false;      // A server redirect.
  bool client_redirect = false;  // A script or meta-refresh redirect (the transition's client-redirect bit).
  bool is_private = false;
};

// The tab's last upgrade, for downgrade detection: the host whose https:// address it loaded and when (0: none).
struct TabUpgrade {
  std::string host;
  int64_t at_ms = 0;
  int count = 0;  // Upgrades of |host| in a row, each within kLoopWindowMs of the one before.
};
// This many upgrades of one host in a row, each within kLoopWindowMs of the one before (a page that keeps sending
// itself to http://), and the next one warns. Slower than a person clicks links on an old site with http:// links.
inline constexpr int kMaxUpgradesInRow = 3;
inline constexpr int64_t kLoopWindowMs = 3000;

// The decision (setting on). Exempt and allowed hosts: kAllow. Other http:// navigations: kUpgrade, except: a server or
// script redirect back to http:// of the host the tab just upgraded (|last|, within kDowngradeWindowMs), or one more
// upgrade of that host after kMaxUpgradesInRow quick ones (a loop); anything but GET / HEAD (a form posted over http: its
// body cannot be sent again to https): kWarn. A link click to http:// on an upgraded site is upgraded again.
Action Decide(const Navigation& nav, const Allowlist& allowed, const TabUpgrade& last, int64_t now_ms);

const char* ActionName(Action action);

}  // namespace veyra::httpsonly
