// Privacy and security defaults of the "privacy" feature, without CEF:
// setting keys and their Chromium pref values (PRIV-010, PRIV-015, PERM-006),
// cross-origin referrer capping (PRIV-014), the external-protocol policy
// (SEC-024) and the per-site permission names (PERM-003).
//
// Unit tested: tests/unit/privacy_policy_test.cc.

#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace veyra::privacy {

// ------------------------------------------------------------ settings

// Veyra prefs (per profile, <profile>/Veyra/prefs.db).
inline constexpr char kBlockThirdPartyCookiesKey[] = "privacy.blockThirdPartyCookies";
inline constexpr char kReferrerPolicyKey[] = "privacy.referrerPolicy";
inline constexpr char kWebRtcPolicyKey[] = "privacy.webrtcIpPolicy";

// Chromium prefs Veyra drives from those (per profile request context).
inline constexpr char kCookieControlsModePref[] = "profile.cookie_controls_mode";
inline constexpr char kWebRtcIpHandlingPref[] = "webrtc.ip_handling_policy";
inline constexpr char kCookieExceptionsPref[] = "profile.content_settings.exceptions.cookies";
// PRIV-021: Chromium's hyperlink auditing (<a ping>); Veyra keeps it false in
// every context (VeyraWindow::ApplyPageDefaults). No setting.
inline constexpr char kHyperlinkAuditingPref[] = "enable_a_ping";
// PRIV-004 / SEC-022: Chromium's "Use a web service to help resolve navigation errors". While on, a failed
// lookup (e.g. secure DNS that cannot reach its provider) makes Chromium probe Google: its captive-portal check
// (http://connectivitycheck.gstatic.com/generate_204, with plain DNS) and its DNS probe (google.com). Veyra keeps
// it false in every profile (privacy feature); its own error page explains secure DNS failures. No setting.
inline constexpr char kAlternateErrorPagesPref[] = "alternate_error_pages.enabled";

// PRIV-010: on by default.
inline constexpr bool kDefaultBlockThirdPartyCookies = true;

// Chromium's CookieControlsMode: 0 allow all, 1 block third-party cookies,
// 2 block them in incognito only (Chromium's default). "Off" maps to 2, not
// 0, so private windows keep blocking them (INC-007).
int CookieControlsModeFor(bool block_third_party);

// PRIV-015. Stored names and Chromium's webrtc.ip_handling_policy values:
//   "default"      -> "default" (all interfaces; host candidates hidden
//                     behind mDNS names unless the site has camera/mic access)
//   "public-only"  -> "default_public_interface_only" (default route only, no
//                     local addresses at all, also with camera/mic access)
//   "proxy-only"   -> "disable_non_proxied_udp" (no UDP unless a proxy
//                     supports it: hides the public address too, breaks most
//                     calls without a proxy)
inline constexpr char kDefaultWebRtcPolicy[] = "public-only";
const std::vector<std::string_view>& WebRtcPolicyNames();
// Chromium value for a stored name (the default's value for unknown names).
std::string_view ChromiumWebRtcPolicy(std::string_view name);

// ------------------------------------------------------------ referrer

// PRIV-014. Chromium already defaults to strict-origin-when-cross-origin,
// but a page may loosen it (unsafe-url, no-referrer-when-downgrade, ...).
//   "chromium"  leave what Chromium computed (page policy wins)
//   "trim"      cross-origin requests carry at most the referrer's origin,
//               whatever the page asked for; downgrades carry nothing
//   "strict"    no referrer at all for cross-origin requests
inline constexpr char kDefaultReferrerPolicy[] = "trim";
const std::vector<std::string_view>& ReferrerPolicyNames();
enum class ReferrerMode { kChromium, kTrim, kStrict };
ReferrerMode ParseReferrerMode(std::string_view name);  // Unknown -> default.

// Mirrors cef_referrer_policy_t (same order, so the glue can cast).
enum class RefPolicy {
  kNoReferrerWhenDowngrade = 0,  // CLEAR_REFERRER_ON_TRANSITION_FROM_SECURE_TO_INSECURE
  kStrictOriginWhenCrossOrigin,  // REDUCE_REFERRER_GRANULARITY_ON_TRANSITION_CROSS_ORIGIN
  kOriginWhenCrossOrigin,        // ORIGIN_ONLY_ON_TRANSITION_CROSS_ORIGIN
  kUnsafeUrl,                    // NEVER_CLEAR_REFERRER
  kOrigin,                       // ORIGIN
  kSameOrigin,                   // CLEAR_REFERRER_ON_TRANSITION_CROSS_ORIGIN
  kStrictOrigin,                 // ORIGIN_CLEAR_ON_TRANSITION_FROM_SECURE_TO_INSECURE
  kNoReferrer,                   // NO_REFERRER
};

struct ReferrerDecision {
  bool change = false;    // false: leave the request alone
  std::string referrer;   // new referrer ("" removes it)
  RefPolicy policy = RefPolicy::kStrictOriginWhenCrossOrigin;  // for redirects
};

// What to send for a request to |request_url| whose computed referrer is
// |referrer| under |policy|. The policy is tightened too, so a later
// cross-origin redirect cannot leak more than the first hop.
ReferrerDecision CapReferrer(ReferrerMode mode, std::string_view referrer, RefPolicy policy,
                             std::string_view request_url);

// "scheme://host[:port]" of an http(s) URL with default ports removed; ""
// for anything else.
std::string OriginOf(std::string_view url);

// --------------------------------------------------- external protocols

// SEC-024. kBlock: never handed to the OS. kChromiumPrompt: Chromium's
// external-protocol handling decides (its "Open <app>?" dialog with "always
// allow this site", user-gesture and flood checks). kVeyraPrompt: schemes
// Chromium would launch without asking (mailto, news, snews): Veyra asks
// first.
enum class ProtocolAction { kBlock, kChromiumPrompt, kVeyraPrompt };

// Lowercase scheme of |url| ("" if it has no valid scheme).
std::string SchemeOf(std::string_view url);
ProtocolAction ClassifyExternalProtocol(std::string_view url);
// URLs Veyra itself may hand to the OS after the user confirmed: a
// kVeyraPrompt scheme, at most 2048 bytes, no control characters or spaces.
bool IsLaunchableUrl(std::string_view url);

// --------------------------------------------------- site permissions

// PERM-003: the permissions the site page shows. "ask" is only valid where
// Chromium prompts.
struct PermissionSpec {
  std::string_view name;   // bridge name: "camera", "popups", ...
  bool can_ask = false;
};
const std::vector<PermissionSpec>& Permissions();
const PermissionSpec* FindPermission(std::string_view name);
// "default" | "allow" | "block" | "ask" (only when can_ask).
bool IsValidPermissionValue(const PermissionSpec& spec, std::string_view value);

// --------------------------------------------------- autoplay (MED-005)

// Chromium decides autoplay per tab from the main frame's URL when a
// navigation commits (ChromeContentBrowserClient::
// OverrideWebPreferencesAfterNavigation): the tab gets "no user gesture
// required" if media.autoplay_allowed is true or the URL matches a
// ContentSettingsPattern string in media.autoplay_whitelist (the enterprise
// AutoplayAllowed / AutoplayAllowlist prefs; Chromium reads them whether or
// not a policy manages them). Otherwise it keeps its default
// "document user activation required": audible playback waits until the user
// interacted with the page (or a page it navigated from on the same site);
// muted videos may autoplay. Veyra turns off the Media Engagement Index
// bypass, so sites never earn autoplay with sound by being visited often.
//
// Veyra's store: the global default is the Veyra pref below; per-site rules
// are exceptions of Chromium's (otherwise unused) AUTOPLAY content setting,
// so they persist, list and reset like the other site permissions. Veyra
// derives media.autoplay_allowed and media.autoplay_whitelist from them.
// Chromium has no per-site "deny" list: while the default is "allow", a
// site's "block" cannot take effect (EffectiveAutoplay reports that).
inline constexpr char kAutoplayDefaultKey[] = "privacy.autoplayDefault";
inline constexpr char kDefaultAutoplay[] = "block";
inline constexpr char kAutoplayAllowedPref[] = "media.autoplay_allowed";
inline constexpr char kAutoplayAllowlistPref[] = "media.autoplay_whitelist";
inline constexpr char kAutoplayExceptionsPref[] = "profile.content_settings.exceptions.autoplay";
// Upper bound of allowlist entries written to Chromium.
inline constexpr size_t kMaxAutoplayAllowlist = 5000;

// "allow" | "block" (anything else reads as the default, "block").
std::string_view NormalizeAutoplayDefault(std::string_view value);

// One entry of Chromium's exceptions dictionary: its key
// ("<primary pattern>,<secondary pattern>") and its "setting" value.
struct ContentException {
  std::string key;
  int setting = 0;
};

// media.autoplay_whitelist entries for the AUTOPLAY exceptions: the primary
// pattern of every ALLOW (1) exception, sorted, without duplicates, without
// the wildcard "*" (Chromium skips it anyway) and without patterns that are
// empty, too long (> 2048) or contain control characters; at most
// kMaxAutoplayAllowlist.
std::vector<std::string> AutoplayAllowlist(const std::vector<ContentException>& exceptions);

// What a site gets ("allow" | "block") for a global default and the site's
// explicit rule ("default" | "allow" | "block").
std::string_view EffectiveAutoplay(std::string_view global_default, std::string_view site_rule);

}  // namespace veyra::privacy
