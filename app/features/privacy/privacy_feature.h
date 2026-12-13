// "privacy" feature: privacy and security defaults on top of Chromium, and
// the per-site settings / site data pages. Bridge: docs/bridge/privacy.md.
//
//   PRIV-010 / PERM-006  third-party cookies blocked by default
//                        (profile.cookie_controls_mode = 1 on the profile's
//                        request context), per-site cookie rules as Chromium
//                        cookie exceptions (allow third-party / clear on exit
//                        / block); storage partitioning and CHIPS stay as
//                        Chromium ships them.
//   PRIV-014             cross-origin referrers capped to the origin
//                        (PrivacyRequestHandler), configurable.
//   PRIV-015             WebRTC IP handling (webrtc.ip_handling_policy).
//   SEC-022              Secure DNS: Chromium's dns_over_https.* prefs in
//                        Local State (installation-wide); Veyra's default is
//                        "secure" with Quad9 (secure_dns_startup.h), and
//                        veyra://error explains lookups it made fail
//                        (privacy.dnsCheck).
//   SEC-023 / PERM-003   per-site permissions (pop-ups, camera, ...) and
//                        their defaults through CEF's content settings API.
//   SEC-024              external protocols (PrivacyRequestHandler).
//   MED-005              autoplay: audible autoplay needs an interaction with
//                        the page by default, muted autoplay works, per-site
//                        allow / block (privacy_policy.h has the mechanism).
//   PERM-007             cookie and site data viewer: cookies per site
//                        (CefCookieManager), storage usage / clearing per
//                        origin (DevTools protocol Storage.* on a tab of the
//                        profile).
//
// Prefs (per profile): privacy.blockThirdPartyCookies (true),
// privacy.referrerPolicy ("trim"), privacy.webrtcIpPolicy ("public-only"),
// privacy.autoplayDefault ("block").
// Chromium prefs derived from them are written to the profile's context at
// startup and on every change, so Veyra's prefs stay the source of truth.
//
// Private windows: they share the off-the-record context of the Default
// profile. Third-party cookies are always blocked there (veyra_window.cc,
// INC-007), the referrer cap and the external-protocol policy apply (same
// handler), WebRTC follows the Default profile's setting (Chromium reads it
// through). Site settings and site data commands refuse private callers.
// Autoplay rules of the Default profile apply there too (Chromium reads its
// autoplay prefs and content settings through the off-the-record profile).
//
// --veyra-privacy-test=<port>[:verify] runs the end-to-end check against the
// local fixture server of tests/privacy/privacy_e2e.ps1 (privacy_selftest.cc).
// --veyra-autoplay-test=<port>[:verify] runs the autoplay check
// (tests/privacy/autoplay_e2e.ps1, autoplay_selftest.cc).

#pragma once

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "app/features/feature.h"
#include "app/features/privacy/privacy_request_handler.h"
#include "include/cef_browser.h"
#include "include/cef_registration.h"
#include "include/cef_request_context.h"

namespace veyra {

class PrivacyFeature : public Feature {
 public:
  PrivacyFeature();
  ~PrivacyFeature() override;

  std::string_view name() const override { return "privacy"; }
  void Start(FeatureHost& host) override;
  void Shutdown() override;

  void OnTabCreated(const TabInfo& info) override;
  void OnTabClosed(const TabInfo& info, bool window_closing) override;
  void OnTabTitleChanged(const TabInfo& info) override;
  void OnFrameLoadStart(const TabInfo& info, CefRefPtr<CefFrame> frame) override;

  bool AllowCommandFromPage(std::string_view page_host,
                            std::string_view cmd) const override;
  void HandleCommand(const BridgeRequest& request, BridgeCallback callback) override;

  CefRefPtr<CefResourceRequestHandler> GetResourceRequestHandler() override;

 private:
  // Chromium prefs of the profile context from Veyra's prefs; retried while
  // the context is still initializing (non-Default profiles).
  void ApplyChromiumPrefs(int attempt);
  void OnPrefChanged(const std::string& key);

  CefRefPtr<CefDictionaryValue> SettingsDict() const;
  void SetSettings(const BridgeRequest& request, BridgeCallback callback);
  void SetDns(const BridgeRequest& request, BridgeCallback callback);
  // privacy.dnsCheck {host}: what secure DNS has to do with a failed lookup
  // of |host| (DnsFailureHint); checks that the provider answers by resolving
  // its own host name through secure DNS (never |host| itself).
  void DnsCheck(const BridgeRequest& request, BridgeCallback callback);
  void ListSites(BridgeCallback callback);
  void GetSite(const BridgeRequest& request, BridgeCallback callback);
  void SetSitePermission(const BridgeRequest& request, BridgeCallback callback);
  void SetSiteCookies(const BridgeRequest& request, BridgeCallback callback);
  void ResetSite(const BridgeRequest& request, BridgeCallback callback);
  void ClearSiteData(const BridgeRequest& request, BridgeCallback callback);
  void ClearAllSiteData(const BridgeRequest& request, BridgeCallback callback);
  void GetDefaults(BridgeCallback callback);
  void SetDefault(const BridgeRequest& request, BridgeCallback callback);
  void OpenSiteSettings(const BridgeRequest& request, BridgeCallback callback);

  // MED-005: Chromium's autoplay prefs from the default and the AUTOPLAY
  // exceptions (false while the context's prefs are not there yet).
  bool ApplyAutoplay(CefRefPtr<CefRequestContext> context);
  bool SyncAutoplayAllowlist(CefRefPtr<CefRequestContext> context);
  std::string AutoplayDefault() const;

  // Cookie rules stored as Chromium cookie exceptions (site -> rule).
  std::map<std::string, std::string> CookieRules() const;
  bool WriteCookieRule(const std::string& site, const std::string& rule);
  // A browser of this profile for DevTools calls: the calling tab's, else
  // any normal tab's (null if none).
  CefRefPtr<CefBrowser> BrowserFor(int tab_id) const;
  void Broadcast(const char* what);

  // End-to-end test (privacy_selftest.cc).
  void TestStart();
  void TestStep(int step);
  void TestOnTitle(const TabInfo& info);
  // SEC-022 phase: the error page's report (title fields) checked; false while not there yet.
  bool DnsPageChecked(const std::string& report);
  void TestOnFrame(const TabInfo& info, CefRefPtr<CefFrame> frame);
  void TestCommand(const std::string& cmd, CefRefPtr<CefDictionaryValue> args,
                   std::function<void(bool ok, CefRefPtr<CefDictionaryValue> reply)> done);
  void TestFinish();
  // --veyra-privacy-demo=light|dark (screenshots, fresh profile only): sample
  // site data and exceptions, and the theme; combine with --veyra-start-url.
  void TestDemo();

  FeatureHost* host_ = nullptr;
  std::shared_ptr<bool> alive_;
  std::shared_ptr<PrivacyIoState> io_state_;
  CefRefPtr<PrivacyRequestHandler> handler_;
  int prefs_observer_ = 0;
  // Main-frame browsers of normal tabs (tab id -> browser), for DevTools.
  std::map<int, CefRefPtr<CefBrowser>> browsers_;
  std::map<int, bool> private_tabs_;

  // --veyra-autoplay-test=<port>[:verify] (autoplay_selftest.cc, MED-005).
  void AutoplayTestStart();
  void AutoplayTestStep(int step);
  void AutoplayTestOnTitle(const TabInfo& info);
  void AutoplayTestOnFrame(const TabInfo& info, CefRefPtr<CefFrame> frame);
  void AutoplayTestFinish();

  struct TestState;
  std::shared_ptr<TestState> test_;  // Defined in privacy_selftest.cc.
  struct AutoplayTest;
  std::shared_ptr<AutoplayTest> autoplay_test_;  // Defined in autoplay_selftest.cc.
  // Resyncs the autoplay allowlist when AUTOPLAY exceptions change elsewhere.
  CefRefPtr<CefRegistration> setting_registration_;
};

}  // namespace veyra
