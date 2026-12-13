// --veyra-privacy-test=<port>[:verify]: end-to-end check of the privacy and
// security defaults in real tabs against the local fixture server of
// tests/privacy/privacy_e2e.ps1 (http://127.0.0.1:<port> as the first party,
// http://localhost:<port> as a different site; both are potentially
// trustworthy origins, so SameSite=None; Secure cookies work over plain HTTP).
//
// Covers: PRIV-010, PERM-006, PRIV-014, PRIV-015, SEC-021 (setting read-back
// only), SEC-022 (pref read-back), SEC-023, SEC-024 (decision only), SEC-025,
// PERM-003, PERM-007, INC-007 (with --veyra-private-window).
//
// Run 1 (fresh profile):
//   0  Chromium pref read-backs; Veyra's secure DNS default (secure + Quad9,
//      marker set) and ECH on; Secure DNS set/read-back/restore to
//      "automatic" through the bridge; then the fixture page in a tab (phase 1).
//   1  phase 1 page results (title "PRIVACYTEST1 k=v ..."): first-party cookie
//      works, third-party cookies blocked (document.cookie, Set-Cookie and the
//      Cookie header), cross-origin referrer capped to the origin even with
//      referrerPolicy unsafe-url, WebRTC exposes no address, window.open
//      without a gesture returns null and opens no tab, file:// cannot be
//      fetched or framed; external protocols reached the handler with the
//      expected decisions (never handed to the OS in test mode). Then a cookie
//      rule "allow third-party cookies on 127.0.0.1" and "pop-ups allowed" for
//      the origin are set through the bridge and the page reloads (phase 2).
//   2  phase 2: third-party cookies now work and the pop-up opens as a tab.
//   3  a file:// page cannot read a file next to it (fetch, XHR, iframe).
//   4  cookie viewer: both sites listed with cookies, "clear site data" of
//      localhost deletes its cookies, the site page reports the origin's
//      permissions and storage usage; camera blocked for the origin.
//   5  SEC-022 failure hint: secure DNS with a provider that cannot be reached
//      (a custom template on doh.veyra-test.invalid, which never resolves), a
//      tab on a name that needs DNS: Veyra's error page says "Secure DNS
//      (...) could not be reached" and its "Secure DNS settings" button opens
//      veyra://settings/#secure-dns; privacy.dnsCheck calls a LAN name a
//      private name; then back to "automatic".
// Run 2 (":verify", same profile): the camera block, pop-up exception and
// cookie rule are still there after a restart, and the user's "automatic"
// secure DNS choice was not replaced by Veyra's default.
// "PRIVACYTEST RESULT PASS|FAIL" in the debug log; the browser quits itself.

#include <set>
#include <string>

#include "app/features/privacy/core/privacy_policy.h"
#include "app/features/privacy/core/secure_dns.h"
#include "app/features/privacy/privacy_feature.h"
#include "app/services/prefs/prefs.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_command_line.h"
#include "include/cef_cookie.h"
#include "include/cef_parser.h"
#include "include/cef_preference.h"
#include "include/cef_request_context.h"
#include "include/wrapper/cef_closure_task.h"

namespace veyra {

struct PrivacyFeature::TestState {
  bool verify = false;
  std::string base;       // http://127.0.0.1:<port>
  std::string third;      // http://localhost:<port>
  std::string file_page;  // file:///.../filepage.html (optional)
  int tab_id = 0;
  int phase = 0;          // Page phase whose title is awaited.
  int polls = 0;
  bool ok = true;
  bool done = false;
  bool private_tab = false;
  bool file_frame = false;  // A file: frame committed inside the web page.
  int dns_tab_id = 0;       // Phase 5: the tab on a name secure DNS cannot look up.
  int dns_polls = 0;
};

namespace {

constexpr char kTestSwitch[] = "veyra-privacy-test";

void PostDelayed(std::function<void()> task, int64_t delay_ms) {
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::function<void()> t) { t(); }, std::move(task)),
                     delay_ms);
}

std::string Field(const std::string& results, const std::string& key) {
  const std::string needle = " " + key + "=";
  const size_t at = (" " + results).find(needle);
  if (at == std::string::npos) return {};
  const size_t start = at + needle.size() - 1;
  const size_t end = results.find(' ', start);
  return results.substr(start, end == std::string::npos ? std::string::npos : end - start);
}

class TestCallback : public CefMessageRouterBrowserSide::Callback {
 public:
  using Done = std::function<void(bool, CefRefPtr<CefDictionaryValue>)>;
  explicit TestCallback(Done done) : done_(std::move(done)) {}
  void Success(const CefString& response) override {
    CefRefPtr<CefValue> v = CefParseJSON(response, JSON_PARSER_RFC);
    Finish(true, v && v->GetType() == VTYPE_DICTIONARY ? v->GetDictionary()
                                                       : CefDictionaryValue::Create());
  }
  void Success(const void* data, size_t size) override { Finish(false, nullptr); }
  void Failure(int error_code, const CefString& error_message) override {
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetInt("code", error_code);
    d->SetString("error", error_message);
    Finish(false, d);
  }

 private:
  void Finish(bool ok, CefRefPtr<CefDictionaryValue> d) {
    if (!done_) return;
    Done done = std::move(done_);
    done_ = nullptr;
    // Replies may arrive synchronously inside HandleCommand: continue later.
    PostDelayed([done, ok, d] { done(ok, d); }, 0);
  }
  Done done_;
  IMPLEMENT_REFCOUNTING(TestCallback);
};

CefRefPtr<CefDictionaryValue> Args(std::initializer_list<std::pair<const char*, std::string>> kv) {
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  for (const auto& [k, v] : kv) d->SetString(k, v);
  return d;
}

// The entry of |site| in a privacy.listSites reply (null if absent).
CefRefPtr<CefDictionaryValue> FindSite(CefRefPtr<CefDictionaryValue> reply, const std::string& site) {
  CefRefPtr<CefListValue> list = reply ? reply->GetList("sites") : nullptr;
  for (size_t i = 0; list && i < list->GetSize(); ++i) {
    CefRefPtr<CefDictionaryValue> d = list->GetDictionary(i);
    if (d && d->GetString("site").ToString() == site) return d;
  }
  return nullptr;
}

std::string GlobalString(const char* name) {
  CefRefPtr<CefPreferenceManager> global = CefPreferenceManager::GetGlobalPreferenceManager();
  CefRefPtr<CefValue> v = global ? global->GetPreference(name) : nullptr;
  return v && v->GetType() == VTYPE_STRING ? v->GetString().ToString() : std::string("?");
}

int GlobalInt(const char* name) {
  CefRefPtr<CefPreferenceManager> global = CefPreferenceManager::GetGlobalPreferenceManager();
  CefRefPtr<CefValue> v = global ? global->GetPreference(name) : nullptr;
  return v && v->GetType() == VTYPE_INT ? v->GetInt() : -1;
}

constexpr char kDnsFailHost[] = "veyra-dns-test.example";

std::string PermValue(CefRefPtr<CefDictionaryValue> site_reply, const std::string& name) {
  CefRefPtr<CefListValue> list = site_reply ? site_reply->GetList("permissions") : nullptr;
  for (size_t i = 0; list && i < list->GetSize(); ++i) {
    CefRefPtr<CefDictionaryValue> d = list->GetDictionary(i);
    if (d && d->GetString("name").ToString() == name) return d->GetString("value").ToString();
  }
  return {};
}

}  // namespace

#define TEST_CHECK(name, cond, detail)                                                   \
  do {                                                                                   \
    const bool pass_ = (cond);                                                           \
    LOG(WARNING) << "PRIVACYTEST " << (name) << (pass_ ? " PASS" : " FAIL")              \
                 << (std::string(detail).empty() ? "" : " ") << std::string(detail);     \
    if (!pass_) test_->ok = false;                                                       \
  } while (0)

void PrivacyFeature::TestStart() {
  test_ = std::make_shared<TestState>();
  CefRefPtr<CefCommandLine> cl = CefCommandLine::GetGlobalCommandLine();
  std::string value = cl->GetSwitchValue(kTestSwitch).ToString();
  if (const size_t colon = value.find(':'); colon != std::string::npos) {
    test_->verify = value.substr(colon + 1) == "verify";
    value.resize(colon);
  }
  int port = 0;
  for (char c : value) port = (c >= '0' && c <= '9' && port < 65536) ? port * 10 + (c - '0') : -1;
  if (port <= 0 || port > 65535) {
    LOG(WARNING) << "PRIVACYTEST bad port \"" << value << "\"";
    LOG(WARNING) << "PRIVACYTEST RESULT FAIL";
    test_->done = true;
    return;
  }
  test_->base = "http://127.0.0.1:" + std::to_string(port);
  test_->third = "http://localhost:" + std::to_string(port);
  test_->file_page = cl->GetSwitchValue("veyra-privacy-test-file").ToString();
  LOG(WARNING) << "PRIVACYTEST start" << (test_->verify ? " (verify)" : "");
  auto alive = alive_;
  PostDelayed([alive, this] { if (*alive) TestStep(0); }, 1500);
  // Overall limit.
  PostDelayed(
      [alive, this] {
        if (!*alive || !test_ || test_->done) return;
        LOG(WARNING) << "PRIVACYTEST timeout in phase " << test_->phase;
        test_->ok = false;
        TestFinish();
      },
      150000);
}

void PrivacyFeature::TestCommand(const std::string& cmd, CefRefPtr<CefDictionaryValue> args,
                                 std::function<void(bool, CefRefPtr<CefDictionaryValue>)> done) {
  BridgeRequest request;
  request.cmd = cmd;
  request.args = args ? args : CefDictionaryValue::Create();
  request.page_host = "settings";
  request.tab_id = test_ ? test_->tab_id : 0;
  HandleCommand(request, new TestCallback(std::move(done)));
}

void PrivacyFeature::TestOnFrame(const TabInfo& info, CefRefPtr<CefFrame> frame) {
  if (!test_ || test_->done || test_->phase > 2 || !frame) return;
  // SEC-025: a web page must never get a file: document committed.
  if (frame->GetURL().ToString().rfind("file:", 0) == 0) test_->file_frame = true;
}

void PrivacyFeature::TestStep(int step) {
  if (!host_ || !test_ || test_->done) return;
  auto alive = alive_;
  auto again = [alive, this](int s, int delay) {
    PostDelayed([alive, this, s] { if (*alive) TestStep(s); }, delay);
  };
  if (step == 0) {
    if (host_->AllTabs().empty()) {
      if (++test_->polls > 60) {
        LOG(WARNING) << "PRIVACYTEST no window";
        test_->ok = false;
        TestFinish();
        return;
      }
      again(0, 500);
      return;
    }
    CefRefPtr<CefRequestContext> context = host_->RequestContext();
    // PRIV-010 / PRIV-015: Chromium prefs of the profile.
    CefRefPtr<CefValue> mode = context->GetPreference(privacy::kCookieControlsModePref);
    TEST_CHECK("pref-third-party-cookies", mode && mode->GetType() == VTYPE_INT && mode->GetInt() == 1,
               "cookie_controls_mode=" + std::string(mode && mode->GetType() == VTYPE_INT
                                                         ? std::to_string(mode->GetInt())
                                                         : "?"));
    CefRefPtr<CefValue> webrtc = context->GetPreference(privacy::kWebRtcIpHandlingPref);
    const std::string webrtc_value = webrtc && webrtc->GetType() == VTYPE_STRING
                                         ? webrtc->GetString().ToString()
                                         : std::string("?");
    TEST_CHECK("pref-webrtc", webrtc_value == "default_public_interface_only", webrtc_value);
    // PRIV-021: no <a ping> hyperlink auditing (behaviour: fingerprint_e2e.ps1).
    CefRefPtr<CefValue> ping = context->GetPreference(privacy::kHyperlinkAuditingPref);
    TEST_CHECK("pref-hyperlink-auditing-off", ping && ping->GetType() == VTYPE_BOOL && !ping->GetBool(),
               ping && ping->GetType() == VTYPE_BOOL ? (ping->GetBool() ? "true" : "false") : "?");
    // PRIV-004 / SEC-022: no captive-portal check or DNS probe to Google after a failed load.
    CefRefPtr<CefValue> help = context->GetPreference(privacy::kAlternateErrorPagesPref);
    TEST_CHECK("pref-error-help-off", help && help->GetType() == VTYPE_BOOL && !help->GetBool(),
               help && help->GetType() == VTYPE_BOOL ? (help->GetBool() ? "true" : "false") : "?");
    // SEC-023 / SEC-021: Chromium's defaults, read back.
    TEST_CHECK("default-popups-blocked",
               context->GetContentSetting("", "", CEF_CONTENT_SETTING_TYPE_POPUPS) ==
                   CEF_CONTENT_SETTING_VALUE_BLOCK,
               "");
    TEST_CHECK("default-mixed-script-blocked",
               context->GetContentSetting("", "", CEF_CONTENT_SETTING_TYPE_MIXEDSCRIPT) ==
                   CEF_CONTENT_SETTING_VALUE_BLOCK,
               "");
    if (test_->verify) {
      // Run 2: what run 1 changed survived the restart.
      TestCommand("privacy.getSite", Args({{"origin", test_->base}}),
                  [alive, this](bool ok, CefRefPtr<CefDictionaryValue> site) {
                    if (!*alive || !test_) return;
                    TEST_CHECK("persist-camera-block", ok && PermValue(site, "camera") == "block",
                               PermValue(site, "camera"));
                    TEST_CHECK("persist-popups-allow", ok && PermValue(site, "popups") == "allow",
                               PermValue(site, "popups"));
                    TEST_CHECK("persist-cookie-rule",
                               ok && site->GetString("cookieRule").ToString() == "allow",
                               ok ? site->GetString("cookieRule").ToString() : "");
                    // SEC-022: run 1 left "automatic" (the user's choice): the default never replaces it.
                    const std::string mode = GlobalString(privacy::kDohModePref);
                    TEST_CHECK("dns-user-choice-kept", mode == "automatic",
                               mode + " marker=" + std::to_string(GlobalInt(privacy::kDnsDefaultVersionPref)));
                    TestFinish();
                  });
      return;
    }
    // SEC-022: secure DNS through the bridge, read back from Local State,
    // then back to "automatic" (the user's choice from here on). No lookup happens in between.
    {
      // Veyra's default on a fresh profile: secure, Quad9, decided once.
      const std::string dns_mode = GlobalString(privacy::kDohModePref);
      const std::string templates = GlobalString(privacy::kDohTemplatesPref);
      const int marker = GlobalInt(privacy::kDnsDefaultVersionPref);
      TEST_CHECK("dns-default-secure-quad9",
                 dns_mode == "secure" && templates == "https://dns.quad9.net/dns-query" &&
                     marker == privacy::kDnsDefaultVersion,
                 dns_mode + " " + templates + " marker=" + std::to_string(marker));
      // ECH (hides site names in TLS; needs DNS HTTPS records, i.e. secure DNS) is on.
      CefRefPtr<CefPreferenceManager> global = CefPreferenceManager::GetGlobalPreferenceManager();
      CefRefPtr<CefValue> ech = global->GetPreference("ssl.ech_enabled");
      TEST_CHECK("ech-enabled", ech && ech->GetType() == VTYPE_BOOL && ech->GetBool(),
                 ech && ech->GetType() == VTYPE_BOOL ? (ech->GetBool() ? "true" : "false") : "?");
    }
    TestCommand(
        "privacy.setDns", Args({{"mode", "secure"}, {"provider", "quad9"}}),
        [alive, this](bool ok, CefRefPtr<CefDictionaryValue> reply) {
          if (!*alive || !test_) return;
          CefRefPtr<CefPreferenceManager> global = CefPreferenceManager::GetGlobalPreferenceManager();
          CefRefPtr<CefValue> m = global->GetPreference(privacy::kDohModePref);
          CefRefPtr<CefValue> t = global->GetPreference(privacy::kDohTemplatesPref);
          const std::string mode = m ? m->GetString().ToString() : "";
          const std::string templates = t ? t->GetString().ToString() : "";
          TEST_CHECK("dns-secure-applied",
                     ok && mode == "secure" && templates == "https://dns.quad9.net/dns-query",
                     mode + " " + templates);
          TestCommand(
              "privacy.setDns", Args({{"mode", "secure"}, {"provider", "custom"}, {"custom", "http://x.example/dns"}}),
              [alive, this](bool ok, CefRefPtr<CefDictionaryValue>) {
                if (!*alive || !test_) return;
                TEST_CHECK("dns-invalid-template-rejected", !ok, "");
                TestCommand(
                    "privacy.setDns", Args({{"mode", "automatic"}}),
                    [alive, this](bool ok, CefRefPtr<CefDictionaryValue>) {
                      if (!*alive || !test_) return;
                      CefRefPtr<CefPreferenceManager> global =
                          CefPreferenceManager::GetGlobalPreferenceManager();
                      CefRefPtr<CefValue> m = global->GetPreference(privacy::kDohModePref);
                      const std::string mode = m ? m->GetString().ToString() : "";
                      TEST_CHECK("dns-automatic-restored", ok && mode == "automatic", mode);
                      test_->phase = 1;
                      host_->OpenUrl(test_->base + "/privacy/top.html?phase=1",
                                     OpenDisposition::kForegroundTab);
                    });
              });
        });
    return;
  }
  if (step == 5) {  // SEC-022: the failure hint on Veyra's error page.
    TestCommand(
        "privacy.setDns",
        Args({{"mode", "secure"}, {"provider", "custom"}, {"custom", "https://doh.veyra-test.invalid/dns-query"}}),
        [alive, this, again](bool ok, CefRefPtr<CefDictionaryValue>) {
          if (!*alive || !test_) return;
          TEST_CHECK("dns-unreachable-provider-set", ok, "");
          test_->phase = 5;
          test_->dns_polls = 0;
          host_->OpenUrl(std::string("http://") + kDnsFailHost + "/", OpenDisposition::kForegroundTab);
          again(6, 3000);
        });
    return;
  }
  if (step == 6) {  // Poll the error page until its secure DNS wording shows (or give up).
    if (test_->phase != 5) return;  // Done.
    std::string title;
    for (const TabInfo& t : host_->AllTabs()) {
      if (!test_->dns_tab_id && t.url.find(kDnsFailHost) != std::string::npos) test_->dns_tab_id = t.tab_id;
      if (t.tab_id == test_->dns_tab_id) title = t.title;
    }
    // The page reported itself through its title (set by the script below; error page titles are kept by the
    // tab but not passed to features, so they are read here).
    if (title.rfind("PRIVACYTEST5 ", 0) == 0 && DnsPageChecked(title.substr(13))) return;
    CefRefPtr<CefBrowser> browser = test_->dns_tab_id ? host_->TabBrowser(test_->dns_tab_id) : nullptr;
    if (!browser) browser = BrowserFor(test_->dns_tab_id);
    if (++test_->dns_polls > 25) {
      TEST_CHECK("dns-error-page-hint", false,
                 "no secure DNS wording (tab=" + std::to_string(test_->dns_tab_id) + " last title: " + title + ")");
      test_->phase = -1;
      TestStep(8);
      return;
    }
    if (browser) {
      // Test-only: the page reports its address, heading and buttons through its title.
      browser->GetMainFrame()->ExecuteJavaScript(
          "(() => { const h = document.querySelector('h1'); const b = [...document.querySelectorAll('button')]"
          ".map((x) => x.textContent.trim()).join('|'); document.title = 'PRIVACYTEST5 n=" +
              std::to_string(test_->dns_polls) +
              " url=' + encodeURIComponent(location.href.slice(0, 40)) + ' h=' + encodeURIComponent(h ? "
              "h.textContent.trim() : '') + ' b=' + encodeURIComponent(b); })();",
          "", 0);
    }
    again(6, 1000);
    return;
  }
  if (step == 7) {  // The "Secure DNS settings" button opened the setting.
    bool opened = false;
    for (const TabInfo& t : host_->AllTabs()) {
      if (t.url == "veyra://settings/#secure-dns") opened = true;
    }
    TEST_CHECK("dns-error-page-opens-setting", opened, "");
    TestStep(8);
    return;
  }
  if (step == 8) {  // A LAN name: explained without any lookup; then back to "automatic".
    TestCommand("privacy.dnsCheck", Args({{"host", "veyra-nas"}}),
                [alive, this](bool ok, CefRefPtr<CefDictionaryValue> reply) {
                  if (!*alive || !test_) return;
                  const std::string hint = ok ? reply->GetString("hint").ToString() : "";
                  TEST_CHECK("dns-check-private-name", hint == "privateName", hint);
                  TestCommand("privacy.setDns", Args({{"mode", "automatic"}}),
                              [alive, this](bool ok, CefRefPtr<CefDictionaryValue>) {
                                if (!*alive || !test_) return;
                                TEST_CHECK("dns-automatic-restored-2",
                                           ok && GlobalString(privacy::kDohModePref) == "automatic", "");
                                TestFinish();
                              });
                });
    return;
  }
  if (step == 4) {  // Cookie viewer and site page (normal profile only).
    TestCommand("privacy.listSites", nullptr, [alive, this](bool ok, CefRefPtr<CefDictionaryValue> list) {
      if (!*alive || !test_) return;
      CefRefPtr<CefDictionaryValue> first = FindSite(list, "127.0.0.1");
      CefRefPtr<CefDictionaryValue> third = FindSite(list, "localhost");
      TEST_CHECK("viewer-lists-first-party", ok && first && first->GetInt("cookies") >= 1,
                 first ? std::to_string(first->GetInt("cookies")) : "absent");
      TEST_CHECK("viewer-lists-third-party", ok && third && third->GetInt("cookies") >= 1,
                 third ? std::to_string(third->GetInt("cookies")) : "absent");
      TEST_CHECK("viewer-cookie-rule", first && first->GetString("cookieRule").ToString() == "allow",
                 first ? first->GetString("cookieRule").ToString() : "");
      TestCommand(
          "privacy.clearSiteData", Args({{"origin", test_->third}}),
          [alive, this](bool ok, CefRefPtr<CefDictionaryValue> cleared) {
            if (!*alive || !test_) return;
            TEST_CHECK("viewer-delete-site", ok && cleared->GetInt("cookiesDeleted") >= 1,
                       ok ? "deleted=" + std::to_string(cleared->GetInt("cookiesDeleted")) +
                                " storage=" + std::to_string(cleared->GetInt("storageCleared"))
                          : "");
            TestCommand("privacy.listSites", nullptr, [alive, this](bool ok, CefRefPtr<CefDictionaryValue> list) {
              if (!*alive || !test_) return;
              CefRefPtr<CefDictionaryValue> third = FindSite(list, "localhost");
              TEST_CHECK("viewer-site-gone", ok && (!third || third->GetInt("cookies") == 0), "");
              TestCommand(
                  "privacy.setSitePermission",
                  Args({{"origin", test_->base}, {"name", "camera"}, {"value", "block"}}),
                  [alive, this](bool ok, CefRefPtr<CefDictionaryValue> perm) {
                    if (!*alive || !test_) return;
                    TEST_CHECK("site-permission-set",
                               ok && perm->GetString("value").ToString() == "block" &&
                                   perm->GetString("effective").ToString() == "block",
                               ok ? perm->GetString("value").ToString() : "");
                    TestCommand("privacy.getSite", Args({{"origin", test_->base}}),
                                [alive, this](bool ok, CefRefPtr<CefDictionaryValue> site) {
                                  if (!*alive || !test_) return;
                                  TEST_CHECK("site-page", ok && site->GetInt("cookieCount") >= 1 &&
                                                              PermValue(site, "popups") == "allow" &&
                                                              PermValue(site, "camera") == "block",
                                             ok ? "cookies=" + std::to_string(site->GetInt("cookieCount"))
                                                : "");
                                  const double usage = ok ? site->GetDouble("storageUsage") : -1;
                                  TEST_CHECK("site-storage-usage", usage >= 0,
                                             "usage=" + std::to_string(static_cast<long long>(usage)));
                                  TestStep(5);
                                });
                  });
            });
          });
    });
  }
}

bool PrivacyFeature::DnsPageChecked(const std::string& r) {
  auto decode = [](const std::string& s) {
    CefString out = CefURIDecode(s, true, static_cast<cef_uri_unescape_rule_t>(
                                              UU_SPACES | UU_PATH_SEPARATORS | UU_URL_SPECIAL_CHARS_EXCEPT_PATH_SEPARATORS));
    return out.ToString();
  };
  const std::string heading = decode(Field(r, "h"));
  const std::string buttons = decode(Field(r, "b"));
  const bool error_page = decode(Field(r, "url")).rfind("veyra://error/", 0) == 0;
  if (!(error_page && heading.find("could not be reached") != std::string::npos)) return false;  // Not (yet).
  test_->phase = -1;
  TEST_CHECK("dns-error-page-hint", heading == "Secure DNS (doh.veyra-test.invalid) could not be reached", heading);
  TEST_CHECK("dns-error-page-settings-button", buttons.find("Secure DNS settings") != std::string::npos, buttons);
  // Press it (a script click: the bridge needs no user gesture).
  if (CefRefPtr<CefBrowser> b = host_->TabBrowser(test_->dns_tab_id)) {
    b->GetMainFrame()->ExecuteJavaScript(
        "[...document.querySelectorAll('button')].find((x) => x.textContent.trim() === "
        "'Secure DNS settings')?.click();",
        "", 0);
  }
  auto alive = alive_;
  PostDelayed([alive, this] { if (*alive) TestStep(7); }, 2000);
  return true;
}

void PrivacyFeature::TestOnTitle(const TabInfo& info) {
  if (!test_ || test_->done || test_->verify) return;
  const std::string prefix = "PRIVACYTEST" + std::to_string(test_->phase) + " ";
  if (info.title.rfind(prefix, 0) != 0) return;
  const std::string r = info.title.substr(prefix.size());
  LOG(WARNING) << "PRIVACYTEST page " << test_->phase << ": " << r;
  test_->tab_id = info.tab_id;
  test_->private_tab = info.is_private;
  auto alive = alive_;
  const int phase = test_->phase;
  test_->phase = -1;  // Ignore further titles until the next phase starts.
  // Pop-ups and external-protocol decisions land a little later.
  PostDelayed(
      [alive, this, phase, r] {
        if (!*alive || !test_ || test_->done) return;
        int popup_tabs = 0;
        for (const TabInfo& t : host_->AllTabs()) {
          if (t.url.find("/privacy/popup.html") != std::string::npos) ++popup_tabs;
        }
        if (phase == 1) {
          TEST_CHECK("first-party-cookie", Field(r, "firstparty") == "1", "");
          TEST_CHECK("third-party-cookie-js-blocked", Field(r, "tpjs") == "0", "");
          TEST_CHECK("third-party-cookie-header-blocked",
                     Field(r, "tpsrv") == "0" && Field(r, "tpsent") == "0", "");
          TEST_CHECK("referrer-cross-origin-capped", Field(r, "refcap") == "1", Field(r, "refcapv"));
          TEST_CHECK("referrer-cross-origin-default", Field(r, "refdefault") == "1", "");
          TEST_CHECK("referrer-same-origin-full", Field(r, "refsame") == "1", "");
          TEST_CHECK("webrtc-no-ip", Field(r, "webrtc").find("ok") != std::string::npos,
                     Field(r, "webrtc"));
          TEST_CHECK("popup-blocked-no-gesture", Field(r, "popupnull") == "1" && popup_tabs == 0,
                     "tabs=" + std::to_string(popup_tabs));
          TEST_CHECK("file-fetch-blocked", Field(r, "filefetch") == "0", "");
          TEST_CHECK("file-frame-blocked", !test_->file_frame, "");
          std::set<std::string> decisions;
          {
            std::lock_guard<std::mutex> lock(io_state_->mutex);
            decisions.insert(io_state_->protocol_log.begin(), io_state_->protocol_log.end());
          }
          std::string seen;
          for (const std::string& d : decisions) seen += (seen.empty() ? "" : ",") + d;
          TEST_CHECK("protocol-custom-prompts", decisions.count("veyra-e2e-test chromium-prompt") == 1, seen);
          TEST_CHECK("protocol-dangerous-blocked", decisions.count("search-ms block") == 1, seen);
          TEST_CHECK("protocol-mailto-veyra-prompt", decisions.count("mailto veyra-prompt") == 1, seen);
          // Per-site exceptions through the bridge (normal profile), then phase 2.
          TestCommand(
              "privacy.setSiteCookies", Args({{"site", "127.0.0.1"}, {"rule", "allow"}}),
              [alive, this](bool ok, CefRefPtr<CefDictionaryValue> reply) {
                if (!*alive || !test_) return;
                TEST_CHECK("cookie-rule-set", ok && reply->GetString("rule").ToString() == "allow", "");
                TestCommand(
                    "privacy.setSitePermission",
                    Args({{"origin", test_->base}, {"name", "popups"}, {"value", "allow"}}),
                    [alive, this](bool ok, CefRefPtr<CefDictionaryValue> reply) {
                      if (!*alive || !test_) return;
                      TEST_CHECK("popup-exception-set",
                                 ok && reply->GetString("effective").ToString() == "allow", "");
                      test_->phase = 2;
                      host_->OpenUrl(test_->base + "/privacy/top.html?phase=2",
                                     OpenDisposition::kCurrentTab, test_->tab_id);
                    });
              });
        } else if (phase == 2) {
          // Private windows block third-party cookies whatever the normal
          // profile's rules say (INC-007); report what the rule does there.
          if (test_->private_tab) {
            LOG(WARNING) << "PRIVACYTEST info private: cookie rule applies in private window: "
                         << (Field(r, "tpjs") == "1" ? "yes" : "no");
          } else {
            TEST_CHECK("third-party-cookie-exception", Field(r, "tpjs") == "1" && Field(r, "tpsent") == "1",
                       "js=" + Field(r, "tpjs") + " sent=" + Field(r, "tpsent"));
          }
          // Veyra opens allowed pop-ups as tabs without an opener (OnBeforePopup
          // cancels the native pop-up), so window.open still returns null here.
          TEST_CHECK("popup-exception-opens", popup_tabs >= 1,
                     "tabs=" + std::to_string(popup_tabs) + " windowOpenNull=" + Field(r, "popupnull"));
          TEST_CHECK("file-frame-blocked-2", !test_->file_frame, "");
          if (!test_->file_page.empty()) {
            test_->phase = 3;
            host_->OpenUrl(test_->file_page, OpenDisposition::kCurrentTab, test_->tab_id);
          } else {
            LOG(WARNING) << "PRIVACYTEST file page skipped (no --veyra-privacy-test-file)";
            if (test_->private_tab) {
              TestFinish();
            } else {
              TestStep(4);
            }
          }
        } else if (phase == 3) {
          TEST_CHECK("file-page-fetch-blocked", Field(r, "fetch") == "0", "");
          TEST_CHECK("file-page-xhr-blocked", Field(r, "xhr") == "0", "");
          TEST_CHECK("file-page-frame-isolated", Field(r, "frame") == "0", "");
          // The cookie viewer reads the normal profile; a private run ends here.
          if (test_->private_tab) {
            TestFinish();
          } else {
            TestStep(4);
          }
        }
      },
      1500);
}

void PrivacyFeature::TestDemo() {
  if (!host_) return;
  const std::string theme =
      CefCommandLine::GetGlobalCommandLine()->GetSwitchValue("veyra-privacy-demo").ToString();
  host_->Prefs().Set("appearance.theme", std::string(theme == "dark" ? "dark" : "light"));
  CefRefPtr<CefRequestContext> context = host_->RequestContext();
  if (!context) return;
  // Sample data in this (fresh, temporary) profile only: no page is loaded.
  WriteCookieRule("comments.example", "allow");
  WriteCookieRule("ads.example", "block");
  context->SetContentSetting("https://maps.example", "https://maps.example",
                             CEF_CONTENT_SETTING_TYPE_GEOLOCATION, CEF_CONTENT_SETTING_VALUE_ALLOW);
  context->SetContentSetting("https://news.example", "https://news.example",
                             CEF_CONTENT_SETTING_TYPE_NOTIFICATIONS, CEF_CONTENT_SETTING_VALUE_BLOCK);
  context->SetContentSetting("https://news.example", "https://news.example",
                             CEF_CONTENT_SETTING_TYPE_POPUPS, CEF_CONTENT_SETTING_VALUE_ALLOW);
  CefRefPtr<CefCookieManager> cookies = context->GetCookieManager(nullptr);
  auto add = [&](const char* url, const char* domain, const char* name, bool session) {
    CefCookie c;
    CefString(&c.name) = name;
    CefString(&c.value) = "demo";
    CefString(&c.domain) = domain;
    CefString(&c.path) = "/";
    c.secure = true;
    c.httponly = session ? 0 : 1;
    c.same_site = CEF_COOKIE_SAME_SITE_LAX_MODE;
    if (!session) {
      c.has_expires = true;
      CefTime t;
      t.year = 2027;
      t.month = 6;
      t.day_of_month = 1;
      cef_time_to_basetime(&t, &c.expires);
    }
    if (cookies) cookies->SetCookie(url, c, nullptr);
  };
  add("https://news.example/", ".news.example", "session_id", true);
  add("https://news.example/", ".news.example", "consent", false);
  add("https://news.example/", "news.example", "prefs", false);
  add("https://shop.example/", ".shop.example", "cart", false);
  add("https://comments.example/", ".comments.example", "auth", false);
}

void PrivacyFeature::TestFinish() {
  if (!test_ || test_->done) return;
  test_->done = true;
  LOG(WARNING) << "PRIVACYTEST RESULT " << (test_->ok ? "PASS" : "FAIL");
  if (CefCommandLine::GetGlobalCommandLine()->HasSwitch("veyra-privacy-test-keep")) return;
  auto alive = alive_;
  PostDelayed(
      [alive, this] {
        if (!*alive || !host_) return;
        host_->CloseAllWindows();
      },
      500);
}

}  // namespace veyra
