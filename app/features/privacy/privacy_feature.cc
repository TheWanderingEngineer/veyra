#include "app/features/privacy/privacy_feature.h"

#include <algorithm>
#include <chrono>
#include <set>

#include "app/features/privacy/core/privacy_policy.h"
#include "app/features/privacy/core/secure_dns.h"
#include "app/features/privacy/core/site_keys.h"
#include "app/features/privacy/secure_dns_startup.h"
#include "app/services/prefs/prefs.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_command_line.h"
#include "include/cef_cookie.h"
#include "include/cef_devtools_message_observer.h"
#include "include/cef_parser.h"
#include "include/cef_preference.h"
#include "include/cef_request_context.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"
#include "veyra_build_config.h"

namespace veyra {

using namespace privacy;  // NOLINT: the feature's own core.

namespace {

#if VEYRA_TEST_HOOKS
constexpr char kTestSwitch[] = "veyra-privacy-test";
#endif
constexpr size_t kMaxCookiesPerSite = 500;
constexpr size_t kMaxSites = 2000;
constexpr int kDevToolsTimeoutMs = 3000;

void PostDelayedToUi(std::function<void()> task, int64_t delay_ms) {
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::function<void()> t) { t(); }, std::move(task)),
                     delay_ms);
}

// ------------------------------------------------------------ permissions

struct PermType {
  std::string_view name;               // PermissionSpec::name
  cef_content_setting_types_t type;
  const char* pref;                    // Chromium's exceptions pref suffix
};

const std::vector<PermType>& PermTypes() {
  static const std::vector<PermType> types = {
      {"location", CEF_CONTENT_SETTING_TYPE_GEOLOCATION, "geolocation"},
      {"camera", CEF_CONTENT_SETTING_TYPE_MEDIASTREAM_CAMERA, "media_stream_camera"},
      {"microphone", CEF_CONTENT_SETTING_TYPE_MEDIASTREAM_MIC, "media_stream_mic"},
      {"notifications", CEF_CONTENT_SETTING_TYPE_NOTIFICATIONS, "notifications"},
      {"clipboard", CEF_CONTENT_SETTING_TYPE_CLIPBOARD_READ_WRITE, "clipboard"},
      {"automaticDownloads", CEF_CONTENT_SETTING_TYPE_AUTOMATIC_DOWNLOADS, "automatic_downloads"},
      {"popups", CEF_CONTENT_SETTING_TYPE_POPUPS, "popups"},
      {"javascript", CEF_CONTENT_SETTING_TYPE_JAVASCRIPT, "javascript"},
      {"images", CEF_CONTENT_SETTING_TYPE_IMAGES, "images"},
      {"sound", CEF_CONTENT_SETTING_TYPE_SOUND, "sound"},
      // MED-005: Veyra's store for per-site autoplay rules (privacy_policy.h).
      {"autoplay", CEF_CONTENT_SETTING_TYPE_AUTOPLAY, "autoplay"},
  };
  return types;
}

const PermType* FindPermType(std::string_view name) {
  for (const PermType& t : PermTypes()) {
    if (t.name == name) return &t;
  }
  return nullptr;
}

const char* ValueName(cef_content_setting_values_t v) {
  switch (v) {
    case CEF_CONTENT_SETTING_VALUE_ALLOW:
    case CEF_CONTENT_SETTING_VALUE_SESSION_ONLY:
      return "allow";
    case CEF_CONTENT_SETTING_VALUE_BLOCK:
      return "block";
    case CEF_CONTENT_SETTING_VALUE_ASK:
      return "ask";
    default:
      return "default";
  }
}

cef_content_setting_values_t ValueFromName(std::string_view name) {
  if (name == "allow") return CEF_CONTENT_SETTING_VALUE_ALLOW;
  if (name == "block") return CEF_CONTENT_SETTING_VALUE_BLOCK;
  if (name == "ask") return CEF_CONTENT_SETTING_VALUE_ASK;
  return CEF_CONTENT_SETTING_VALUE_DEFAULT;
}

// The explicit setting a site exception gives |origin| for |type| (DEFAULT
// if none). Read from Chromium's exceptions prefs, which hold every
// exception the profile stores.
cef_content_setting_values_t ExplicitValue(CefRefPtr<CefRequestContext> context,
                                           const PermType& type, const std::string& origin) {
  CefRefPtr<CefValue> value =
      context->GetPreference(std::string("profile.content_settings.exceptions.") + type.pref);
  if (!value || value->GetType() != VTYPE_DICTIONARY) return CEF_CONTENT_SETTING_VALUE_DEFAULT;
  CefRefPtr<CefDictionaryValue> dict = value->GetDictionary();
  CefDictionaryValue::KeyList keys;
  dict->GetKeys(keys);
  for (const CefString& k : keys) {
    const std::string key = k.ToString();
    const std::string primary = key.substr(0, key.find(','));
    if (!PatternMatchesOrigin(primary, origin)) continue;
    CefRefPtr<CefDictionaryValue> entry = dict->GetDictionary(k);
    if (entry && entry->GetType("setting") == VTYPE_INT && entry->GetInt("setting") > 0) {
      return static_cast<cef_content_setting_values_t>(entry->GetInt("setting"));
    }
  }
  return CEF_CONTENT_SETTING_VALUE_DEFAULT;
}

// ------------------------------------------------------------ helpers

bool SetChromiumPref(CefRefPtr<CefPreferenceManager> manager, const std::string& name,
                     CefRefPtr<CefValue> value) {
  if (!manager) return false;
  CefRefPtr<CefValue> current = manager->GetPreference(name);
  if (current && value && current->IsEqual(value)) return true;
  CefString error;
  if (!manager->CanSetPreference(name) || !manager->SetPreference(name, value, error)) {
    VLOG(1) << "privacy: cannot set " << name << ": " << error.ToString();
    return false;
  }
  return true;
}

CefRefPtr<CefValue> IntValue(int v) {
  CefRefPtr<CefValue> out = CefValue::Create();
  out->SetInt(v);
  return out;
}

CefRefPtr<CefValue> BoolValue(bool v) {
  CefRefPtr<CefValue> out = CefValue::Create();
  out->SetBool(v);
  return out;
}

// Calls |on_change| (posted to the UI thread) when an AUTOPLAY content
// setting of the observed context changes, whoever changed it.
class AutoplaySettingObserver : public CefSettingObserver {
 public:
  explicit AutoplaySettingObserver(std::function<void()> on_change)
      : on_change_(std::move(on_change)) {}
  void OnSettingChanged(const CefString& requesting_url, const CefString& top_level_url,
                        cef_content_setting_types_t content_type) override {
    if (content_type == CEF_CONTENT_SETTING_TYPE_AUTOPLAY) PostToUi(on_change_);
  }

 private:
  std::function<void()> on_change_;
  IMPLEMENT_REFCOUNTING(AutoplaySettingObserver);
};

CefRefPtr<CefValue> StringValue(std::string_view v) {
  CefRefPtr<CefValue> out = CefValue::Create();
  out->SetString(std::string(v));
  return out;
}

std::string GetStringPref(CefRefPtr<CefPreferenceManager> manager, const char* name) {
  CefRefPtr<CefValue> v = manager ? manager->GetPreference(name) : nullptr;
  return v && v->GetType() == VTYPE_STRING ? v->GetString().ToString() : std::string();
}

// Chromium's base::Time serialization: microseconds since 1601-01-01.
std::string ChromiumNow() {
  const int64_t unix_us = std::chrono::duration_cast<std::chrono::microseconds>(
                              std::chrono::system_clock::now().time_since_epoch())
                              .count();
  return std::to_string(unix_us + 11644473600000000LL);
}

double CookieTimeMs(const cef_basetime_t& t) {
  // cef_basetime_t: microseconds since 1601-01-01 (Windows epoch).
  return static_cast<double>((t.val - 11644473600000000LL) / 1000);
}

const char* SameSiteName(cef_cookie_same_site_t s) {
  switch (s) {
    case CEF_COOKIE_SAME_SITE_NO_RESTRICTION:
      return "none";
    case CEF_COOKIE_SAME_SITE_LAX_MODE:
      return "lax";
    case CEF_COOKIE_SAME_SITE_STRICT_MODE:
      return "strict";
    default:
      return "unspecified";
  }
}

// args[key] as a string of 1..max bytes (nullopt: missing or wrong type).
std::optional<std::string> StringArg(const CefRefPtr<CefDictionaryValue>& args, const char* key,
                                     size_t max) {
  if (args->GetType(key) != VTYPE_STRING) return std::nullopt;
  std::string s = args->GetString(key).ToString();
  if (s.empty() || s.size() > max) return std::nullopt;
  return s;
}

// Visits every cookie of a profile; deletes those |remove| selects; hands
// the rest (and the number deleted) to |done| on the UI thread. CEF does not
// call Visit at all when there are no cookies, so completion is the
// visitor's destruction (CEF drops it after the last cookie).
class CookieWalker : public CefCookieVisitor {
 public:
  using Done = std::function<void(std::vector<CefCookie> kept, int deleted)>;
  CookieWalker(std::function<bool(const CefCookie&)> remove, Done done)
      : remove_(std::move(remove)), done_(std::move(done)) {}
  ~CookieWalker() override {
    PostToUi([done = std::move(done_), kept = std::move(kept_), deleted = deleted_]() mutable {
      if (done) done(std::move(kept), deleted);
    });
  }
  bool Visit(const CefCookie& cookie, int count, int total, bool& delete_cookie) override {
    if (remove_ && remove_(cookie)) {
      delete_cookie = true;
      ++deleted_;
    } else if (kept_.size() < 100000) {
      kept_.push_back(cookie);
    }
    return true;
  }

 private:
  std::function<bool(const CefCookie&)> remove_;
  Done done_;
  std::vector<CefCookie> kept_;
  int deleted_ = 0;
  IMPLEMENT_REFCOUNTING(CookieWalker);
};

void WalkCookies(CefRefPtr<CefRequestContext> context,
                 std::function<bool(const CefCookie&)> remove, CookieWalker::Done done) {
  CefRefPtr<CefCookieManager> manager = context ? context->GetCookieManager(nullptr) : nullptr;
  CefRefPtr<CookieWalker> walker = new CookieWalker(std::move(remove), std::move(done));
  if (!manager || !manager->VisitAllCookies(walker)) {
    LOG(WARNING) << "privacy: cookies are not available";
  }
  // |walker| is released here or after the visit: either way |done| runs.
}

std::string CefStr(const cef_string_t& s) { return CefString(&s).ToString(); }

// One DevTools protocol call on |browser| (UI thread). |done| gets the
// result dictionary (JSON), or false after an error or kDevToolsTimeoutMs.
class DevToolsCall : public CefDevToolsMessageObserver {
 public:
  using Done = std::function<void(bool ok, CefRefPtr<CefDictionaryValue> result)>;

  static void Run(CefRefPtr<CefBrowser> browser, const std::string& method,
                  CefRefPtr<CefDictionaryValue> params, Done done) {
    if (!browser) {
      done(false, nullptr);
      return;
    }
    CefRefPtr<DevToolsCall> call = new DevToolsCall(std::move(done));
    call->registration_ = browser->GetHost()->AddDevToolsMessageObserver(call);
    call->id_ = browser->GetHost()->ExecuteDevToolsMethod(0, method, params);
    if (call->id_ == 0) {
      call->Finish(false, nullptr);
      return;
    }
    PostDelayedToUi([call] { call->Finish(false, nullptr); }, kDevToolsTimeoutMs);
  }

  void OnDevToolsMethodResult(CefRefPtr<CefBrowser> browser, int message_id, bool success,
                              const void* result, size_t result_size) override {
    if (message_id != id_) return;
    CefRefPtr<CefDictionaryValue> dict;
    if (success && result && result_size > 0) {
      CefRefPtr<CefValue> v = CefParseJSON(result, result_size, JSON_PARSER_RFC);
      if (v && v->GetType() == VTYPE_DICTIONARY) dict = v->GetDictionary();
    }
    // Not from inside the observer call: dropping the registration there
    // would remove the observer while CEF iterates over the list.
    CefRefPtr<DevToolsCall> self(this);
    PostToUi([self, success, dict] { self->Finish(success, dict); });
  }

 private:
  explicit DevToolsCall(Done done) : done_(std::move(done)) {}
  void Finish(bool ok, CefRefPtr<CefDictionaryValue> result) {
    if (!done_) return;
    Done done = std::move(done_);
    done_ = nullptr;
    registration_ = nullptr;
    done(ok, result);
  }

  Done done_;
  int id_ = 0;
  CefRefPtr<CefRegistration> registration_;
  IMPLEMENT_REFCOUNTING(DevToolsCall);
};

// The origins whose storage "clear site data" removes for |site|.
std::vector<std::string> StorageOrigins(const std::string& site, const std::string& extra) {
  std::vector<std::string> out;
  if (!extra.empty()) out.push_back(extra);
  for (const char* scheme : {"https://", "http://"}) {
    for (const std::string& host : {site, std::string("www.") + site}) {
      if (IsIpLiteral(site) && host != site) continue;
      const std::string origin = scheme + host;
      if (std::find(out.begin(), out.end(), origin) == out.end()) out.push_back(origin);
    }
  }
  return out;
}

// Calls |done| once after |count| Done() calls.
class Barrier {
 public:
  Barrier(int count, std::function<void()> done) : remaining_(count), done_(std::move(done)) {
    if (remaining_ <= 0 && done_) done_();
  }
  void Done() {
    if (--remaining_ == 0 && done_) done_();
  }

 private:
  int remaining_;
  std::function<void()> done_;
};

}  // namespace

// ===================================================================== feature

PrivacyFeature::PrivacyFeature() = default;
PrivacyFeature::~PrivacyFeature() = default;

void PrivacyFeature::Start(FeatureHost& host) {
  CEF_REQUIRE_UI_THREAD();
  host_ = &host;
  alive_ = std::make_shared<bool>(true);
  prefs::Prefs& prefs = host.Prefs();
  prefs.Register(kBlockThirdPartyCookiesKey, kDefaultBlockThirdPartyCookies);
  prefs.Register(kReferrerPolicyKey, std::string(kDefaultReferrerPolicy));
  prefs.Register(kWebRtcPolicyKey, std::string(kDefaultWebRtcPolicy));
  prefs.Register(kAutoplayDefaultKey, std::string(kDefaultAutoplay));
  io_state_ = std::make_shared<PrivacyIoState>();
  io_state_->referrer_mode =
      static_cast<int>(ParseReferrerMode(prefs.GetString(kReferrerPolicyKey)));
  handler_ = new PrivacyRequestHandler(io_state_);
  ApplyChromiumPrefs(0);
  prefs_observer_ = prefs.AddObserver([this](const std::string& key) { OnPrefChanged(key); });
#if VEYRA_TEST_HOOKS  // Self-tests (privacy_selftest.cc, autoplay_selftest.cc): test builds only.
  if (CefCommandLine::GetGlobalCommandLine()->HasSwitch(kTestSwitch)) {
    io_state_->test_mode = true;
    TestStart();
  } else if (CefCommandLine::GetGlobalCommandLine()->HasSwitch("veyra-autoplay-test")) {
    AutoplayTestStart();
  } else if (CefCommandLine::GetGlobalCommandLine()->HasSwitch("veyra-privacy-demo")) {
    // After every feature started (the theme key belongs to "settings").
    PostDelayedToUi(
        [alive = alive_, this] {
          if (*alive) TestDemo();
        },
        0);
  }
#endif
}

void PrivacyFeature::Shutdown() {
  if (alive_) *alive_ = false;
  if (host_ && prefs_observer_) host_->Prefs().RemoveObserver(prefs_observer_);
  prefs_observer_ = 0;
  setting_registration_ = nullptr;
  browsers_.clear();
  host_ = nullptr;
}

CefRefPtr<CefResourceRequestHandler> PrivacyFeature::GetResourceRequestHandler() {
  return handler_;
}

void PrivacyFeature::ApplyChromiumPrefs(int attempt) {
  if (!host_) return;
  CefRefPtr<CefRequestContext> context = host_->RequestContext();
  if (!context) return;
  prefs::Prefs& prefs = host_->Prefs();
  // PRIV-010 / PERM-006: Chromium's own third-party cookie blocking (with
  // storage partitioning and CHIPS as shipped); PRIV-015: WebRTC.
  const bool cookies = SetChromiumPref(
      context, kCookieControlsModePref,
      IntValue(CookieControlsModeFor(prefs.GetBool(kBlockThirdPartyCookiesKey))));
  const bool webrtc = SetChromiumPref(
      context, kWebRtcIpHandlingPref,
      StringValue(ChromiumWebRtcPolicy(prefs.GetString(kWebRtcPolicyKey))));
  // PRIV-004 / SEC-022: no Google-backed help for failed loads (captive-portal check, DNS probe).
  const bool error_help = SetChromiumPref(context, kAlternateErrorPagesPref, BoolValue(false));
  // MED-005: autoplay default and per-site allowlist.
  const bool autoplay = ApplyAutoplay(context);
  if (cookies && webrtc && error_help && autoplay) {
    if (!setting_registration_) {
      setting_registration_ = context->AddSettingObserver(new AutoplaySettingObserver(
          [alive = alive_, this] {
            if (!*alive || !host_) return;
            if (CefRefPtr<CefRequestContext> c = host_->RequestContext()) SyncAutoplayAllowlist(c);
          }));
    }
    return;
  }
  // A new profile's context is still initializing: its prefs are not there yet.
  if (attempt >= 100) {
    LOG(ERROR) << "privacy: cannot apply the privacy defaults to the profile";
    return;
  }
  PostDelayedToUi(
      [alive = alive_, this, attempt] {
        if (*alive) ApplyChromiumPrefs(attempt + 1);
      },
      50);
}

std::string PrivacyFeature::AutoplayDefault() const {
  return std::string(NormalizeAutoplayDefault(host_->Prefs().GetString(kAutoplayDefaultKey)));
}

bool PrivacyFeature::ApplyAutoplay(CefRefPtr<CefRequestContext> context) {
  const bool allow = AutoplayDefault() == "allow";
  // The AUTOPLAY content setting's default mirrors Veyra's (Chromium ships
  // ALLOW) so the site page's generic "Default (...)" reads true. Chromium
  // itself does not act on this content setting (MED-005 checks that muted
  // autoplay still works with it set to BLOCK).
  const cef_content_setting_values_t want =
      allow ? CEF_CONTENT_SETTING_VALUE_ALLOW : CEF_CONTENT_SETTING_VALUE_BLOCK;
  if (context->GetContentSetting("", "", CEF_CONTENT_SETTING_TYPE_AUTOPLAY) != want) {
    context->SetContentSetting("", "", CEF_CONTENT_SETTING_TYPE_AUTOPLAY, want);
  }
  const bool global = SetChromiumPref(context, kAutoplayAllowedPref, BoolValue(allow));
  return SyncAutoplayAllowlist(context) && global;
}

bool PrivacyFeature::SyncAutoplayAllowlist(CefRefPtr<CefRequestContext> context) {
  std::vector<ContentException> exceptions;
  CefRefPtr<CefValue> value = context->GetPreference(kAutoplayExceptionsPref);
  if (value && value->GetType() == VTYPE_DICTIONARY) {
    CefRefPtr<CefDictionaryValue> dict = value->GetDictionary();
    CefDictionaryValue::KeyList keys;
    dict->GetKeys(keys);
    for (const CefString& k : keys) {
      CefRefPtr<CefDictionaryValue> entry = dict->GetDictionary(k);
      if (entry && entry->GetType("setting") == VTYPE_INT) {
        exceptions.push_back({k.ToString(), entry->GetInt("setting")});
      }
    }
  }
  CefRefPtr<CefListValue> list = CefListValue::Create();
  for (const std::string& pattern : AutoplayAllowlist(exceptions)) {
    list->SetString(list->GetSize(), pattern);
  }
  CefRefPtr<CefValue> out = CefValue::Create();
  out->SetList(list);
  return SetChromiumPref(context, kAutoplayAllowlistPref, out);
}

void PrivacyFeature::OnPrefChanged(const std::string& key) {
  if (!host_ || key.rfind("privacy.", 0) != 0) return;
  if (key == kReferrerPolicyKey) {
    io_state_->referrer_mode =
        static_cast<int>(ParseReferrerMode(host_->Prefs().GetString(kReferrerPolicyKey)));
  }
  ApplyChromiumPrefs(0);
  Broadcast("settings");
}

void PrivacyFeature::Broadcast(const char* what) {
  if (!host_) return;
  CefRefPtr<CefDictionaryValue> data = CefDictionaryValue::Create();
  data->SetString("what", what);
  host_->Broadcast("privacy.changed", data);
}

// ------------------------------------------------------------------ tabs

void PrivacyFeature::OnTabCreated(const TabInfo& info) {
  private_tabs_[info.tab_id] = info.is_private;
}

void PrivacyFeature::OnTabClosed(const TabInfo& info, bool window_closing) {
  browsers_.erase(info.tab_id);
  private_tabs_.erase(info.tab_id);
}

void PrivacyFeature::OnFrameLoadStart(const TabInfo& info, CefRefPtr<CefFrame> frame) {
  // Remember a browser per normal tab: DevTools storage calls (PERM-007)
  // run on a tab of the profile, never on a private one (other storage).
  if (frame && frame->IsMain() && !info.is_private) browsers_[info.tab_id] = frame->GetBrowser();
#if VEYRA_TEST_HOOKS
  if (test_) TestOnFrame(info, frame);
  if (autoplay_test_) AutoplayTestOnFrame(info, frame);
#endif
}

void PrivacyFeature::OnTabTitleChanged(const TabInfo& info) {
#if VEYRA_TEST_HOOKS
  if (test_) TestOnTitle(info);
  if (autoplay_test_) AutoplayTestOnTitle(info);
#endif
}

CefRefPtr<CefBrowser> PrivacyFeature::BrowserFor(int tab_id) const {
  if (auto it = browsers_.find(tab_id); it != browsers_.end()) return it->second;
  return browsers_.empty() ? nullptr : browsers_.begin()->second;
}

// ------------------------------------------------------------------ bridge

bool PrivacyFeature::AllowCommandFromPage(std::string_view page_host,
                                          std::string_view cmd) const {
  // veyra://error (a "site can't be found" page, SEC-022): whether secure DNS
  // explains the failure, and a way to its setting. Nothing else.
  if (page_host == "error") return cmd == "privacy.dnsCheck" || cmd == "privacy.openDnsSettings";
  // veyra://settings/ (Privacy section and veyra://settings/site/...): all
  // but openSiteSettings, which acts on the sidebar's window.
  return page_host == "settings" && cmd != "privacy.openSiteSettings";
}

void PrivacyFeature::HandleCommand(const BridgeRequest& request, BridgeCallback callback) {
  CEF_REQUIRE_UI_THREAD();
  if (!host_) {
    ReplyError(callback, 503, "not available");
    return;
  }
  const std::string& cmd = request.cmd;
  // Site settings and site data belong to the normal profile: a private
  // window may neither see nor change them (INC-001).
  static const std::set<std::string> kSiteCommands = {
      "privacy.listSites",      "privacy.getSite",       "privacy.setSitePermission",
      "privacy.setSiteCookies", "privacy.resetSite",     "privacy.clearSiteData",
      "privacy.clearAllSiteData", "privacy.setDefault"};
  if (request.is_private && kSiteCommands.count(cmd)) {
    ReplyError(callback, 403, "site settings are not available in private windows");
    return;
  }
  if (cmd == "privacy.getSettings") {
    ReplyDictionary(callback, SettingsDict());
  } else if (cmd == "privacy.setSettings") {
    SetSettings(request, callback);
  } else if (cmd == "privacy.setDns") {
    SetDns(request, callback);
  } else if (cmd == "privacy.dnsCheck") {
    DnsCheck(request, callback);
  } else if (cmd == "privacy.openDnsSettings") {
    host_->OpenUrl("veyra://settings/#secure-dns", OpenDisposition::kForegroundTab, request.tab_id);
    ReplyOk(callback);
  } else if (cmd == "privacy.listSites") {
    ListSites(callback);
  } else if (cmd == "privacy.getSite") {
    GetSite(request, callback);
  } else if (cmd == "privacy.setSitePermission") {
    SetSitePermission(request, callback);
  } else if (cmd == "privacy.setSiteCookies") {
    SetSiteCookies(request, callback);
  } else if (cmd == "privacy.resetSite") {
    ResetSite(request, callback);
  } else if (cmd == "privacy.clearSiteData") {
    ClearSiteData(request, callback);
  } else if (cmd == "privacy.clearAllSiteData") {
    ClearAllSiteData(request, callback);
  } else if (cmd == "privacy.getDefaults") {
    GetDefaults(callback);
  } else if (cmd == "privacy.setDefault") {
    SetDefault(request, callback);
  } else if (cmd == "privacy.openSiteSettings") {
    OpenSiteSettings(request, callback);
  } else {
    ReplyError(callback, 404, "unknown command");
  }
}

CefRefPtr<CefDictionaryValue> PrivacyFeature::SettingsDict() const {
  prefs::Prefs& prefs = host_->Prefs();
  CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
  out->SetBool("blockThirdPartyCookies", prefs.GetBool(kBlockThirdPartyCookiesKey));
  out->SetString("referrerPolicy", prefs.GetString(kReferrerPolicyKey));
  out->SetString("webrtcPolicy", prefs.GetString(kWebRtcPolicyKey));
  auto names = [](const std::vector<std::string_view>& list) {
    CefRefPtr<CefListValue> l = CefListValue::Create();
    for (std::string_view n : list) l->SetString(l->GetSize(), std::string(n));
    return l;
  };
  out->SetList("referrerPolicies", names(ReferrerPolicyNames()));
  out->SetList("webrtcPolicies", names(WebRtcPolicyNames()));
  CefRefPtr<CefListValue> allowed = CefListValue::Create();
  for (const auto& [site, rule] : CookieRules()) {
    if (rule == "allow") allowed->SetString(allowed->GetSize(), site);
  }
  out->SetList("thirdPartyAllowed", allowed);

  CefRefPtr<CefPreferenceManager> global = CefPreferenceManager::GetGlobalPreferenceManager();
  CefRefPtr<CefDictionaryValue> dns = CefDictionaryValue::Create();
  const std::string mode = GetStringPref(global, kDohModePref);
  const std::string templates = GetStringPref(global, kDohTemplatesPref);
  std::string custom;
  const std::string provider = templates.empty() ? std::string() : ProviderForTemplate(templates, &custom);
  dns->SetString("mode", ParseDnsMode(mode) ? mode : std::string("automatic"));
  dns->SetString("provider", provider);
  dns->SetString("custom", custom);
  dns->SetString("providerName", templates.empty() ? std::string() : DohProviderShortName(templates));
  dns->SetBool("editable", global && global->CanSetPreference(kDohModePref) &&
                               global->CanSetPreference(kDohTemplatesPref));
  out->SetDictionary("dns", dns);
  CefRefPtr<CefListValue> providers = CefListValue::Create();
  for (const DohProvider& p : DohProviders()) {
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetString("id", std::string(p.id));
    d->SetString("name", std::string(p.name));
    d->SetString("template", std::string(p.url_template));
    providers->SetDictionary(providers->GetSize(), d);
  }
  out->SetList("dnsProviders", providers);
  return out;
}

void PrivacyFeature::SetSettings(const BridgeRequest& request, BridgeCallback callback) {
  const CefRefPtr<CefDictionaryValue>& args = request.args;
  const cef_value_type_t block_type = args->GetType("blockThirdPartyCookies");
  const bool has_block = block_type == VTYPE_BOOL;
  std::optional<std::string> referrer;
  std::optional<std::string> webrtc;
  bool bad = block_type != VTYPE_INVALID && block_type != VTYPE_NULL && !has_block;
  auto choice = [&](const char* key, const std::vector<std::string_view>& allowed,
                    std::optional<std::string>* out) {
    const cef_value_type_t type = args->GetType(key);
    if (type == VTYPE_INVALID || type == VTYPE_NULL) return;
    if (type != VTYPE_STRING) {
      bad = true;
      return;
    }
    const std::string v = args->GetString(key).ToString();
    if (std::find(allowed.begin(), allowed.end(), v) == allowed.end()) {
      bad = true;
      return;
    }
    *out = v;
  };
  choice("referrerPolicy", ReferrerPolicyNames(), &referrer);
  choice("webrtcPolicy", WebRtcPolicyNames(), &webrtc);
  if (bad || (!has_block && !referrer && !webrtc)) {
    ReplyError(callback, 400,
               "expected {blockThirdPartyCookies?: boolean, referrerPolicy?: 'chromium'|'trim'|"
               "'strict', webrtcPolicy?: 'default'|'public-only'|'proxy-only'}");
    return;
  }
  prefs::Prefs& prefs = host_->Prefs();
  // OnPrefChanged applies each change to Chromium and broadcasts.
  if (has_block) prefs.Set(kBlockThirdPartyCookiesKey, args->GetBool("blockThirdPartyCookies"));
  if (referrer) prefs.Set(kReferrerPolicyKey, *referrer);
  if (webrtc) prefs.Set(kWebRtcPolicyKey, *webrtc);
  ReplyDictionary(callback, SettingsDict());
}

void PrivacyFeature::SetDns(const BridgeRequest& request, BridgeCallback callback) {
  const std::optional<std::string> mode_name = StringArg(request.args, "mode", 16);
  const std::optional<DnsMode> mode = mode_name ? ParseDnsMode(*mode_name) : std::nullopt;
  if (!mode) {
    ReplyError(callback, 400, "mode: expected 'off' | 'automatic' | 'secure'");
    return;
  }
  CefRefPtr<CefPreferenceManager> global = CefPreferenceManager::GetGlobalPreferenceManager();
  if (!global || !global->CanSetPreference(kDohModePref) ||
      !global->CanSetPreference(kDohTemplatesPref)) {
    ReplyError(callback, 409, "secure DNS is managed by a policy");
    return;
  }
  std::string templates;  // Off and automatic: no custom server.
  if (*mode == DnsMode::kSecure) {
    const std::optional<std::string> provider = StringArg(request.args, "provider", 32);
    std::string custom;
    if (request.args->GetType("custom") == VTYPE_STRING) {
      custom = request.args->GetString("custom").ToString();
    }
    if (!provider || custom.size() > 512) {
      ReplyError(callback, 400, "secure mode: expected {provider: string, custom?: string}");
      return;
    }
    std::optional<std::string> t = TemplateForProvider(*provider, custom);
    if (!t) {
      ReplyError(callback, 400,
                 *provider == "nextdns" ? "custom: expected a NextDNS configuration ID"
                 : *provider == "custom"
                     ? "custom: expected an https:// DNS-over-HTTPS URL template"
                     : "provider: unknown");
      return;
    }
    templates = *t;
  }
  // Templates first: switching to "secure" must never run without a server.
  if (!SetChromiumPref(global, kDohTemplatesPref, StringValue(templates)) ||
      !SetChromiumPref(global, kDohModePref, StringValue(DnsModeName(*mode)))) {
    ReplyError(callback, 500, "could not change the secure DNS setting");
    return;
  }
  LOG(WARNING) << "privacy: secure DNS mode " << DnsModeName(*mode);
  RecordSecureDnsChoice();  // Veyra's default never replaces a choice (secure_dns_startup.h).
  Broadcast("settings");
  ReplyDictionary(callback, SettingsDict());
}

namespace {

// One ResolveHost probe with a time limit; |done| runs once on the UI thread.
class DnsProbe : public CefResolveCallback {
 public:
  using Done = std::function<void(bool answered)>;
  explicit DnsProbe(Done done) : done_(std::move(done)) {}
  void OnResolveCompleted(cef_errorcode_t result, const std::vector<CefString>& ips) override {
    Finish(result == ERR_NONE && !ips.empty());
  }
  void Finish(bool answered) {
    if (!done_) return;
    Done done = std::move(done_);
    done_ = nullptr;
    done(answered);
  }

 private:
  Done done_;
  IMPLEMENT_REFCOUNTING(DnsProbe);
};

// A secure DNS lookup that has not answered in this time counts as failed.
constexpr int kDnsProbeTimeoutMs = 8000;

}  // namespace

void PrivacyFeature::DnsCheck(const BridgeRequest& request, BridgeCallback callback) {
  std::string host;
  if (request.args->GetType("host") == VTYPE_STRING) host = request.args->GetString("host").ToString();
  if (host.size() > 253) {
    ReplyError(callback, 400, "expected {host: string}");
    return;
  }
  CefRefPtr<CefPreferenceManager> global = CefPreferenceManager::GetGlobalPreferenceManager();
  const std::string mode_name = GetStringPref(global, kDohModePref);
  const std::string templates = GetStringPref(global, kDohTemplatesPref);
  const DnsMode mode = ParseDnsMode(mode_name).value_or(DnsMode::kAutomatic);
  auto reply = [callback, mode, templates](DnsHint hint) {
    CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
    out->SetString("mode", std::string(DnsModeName(mode)));
    out->SetString("provider", templates.empty() ? std::string() : DohProviderShortName(templates));
    out->SetString("hint", std::string(DnsHintName(hint)));
    ReplyDictionary(callback, out);
  };
  // Decided without a lookup when possible (not secure, or a LAN name).
  const DnsHint quick = DnsFailureHint(mode, host, std::nullopt);
  const std::string probe_host = DohTemplateHost(templates);
  CefRefPtr<CefRequestContext> context = host_->RequestContext();
  if (mode != DnsMode::kSecure || quick != DnsHint::kNone || probe_host.empty() || !context) {
    reply(quick);
    return;
  }
  // Does the provider answer at all? Ask it for its own name: no other party
  // learns anything, and the failed site name is not looked up again.
  CefRefPtr<DnsProbe> probe = new DnsProbe([reply, mode, host](bool answered) {
    const DnsHint hint = DnsFailureHint(mode, host, answered);
    LOG(WARNING) << "privacy: secure DNS check: provider " << (answered ? "answered" : "did not answer");
    reply(hint);
  });
  context->ResolveHost("https://" + probe_host + "/", probe);
  PostDelayedToUi([probe] { probe->Finish(false); }, kDnsProbeTimeoutMs);
}

// ------------------------------------------------------------- cookie rules

std::map<std::string, std::string> PrivacyFeature::CookieRules() const {
  std::map<std::string, std::string> out;
  CefRefPtr<CefRequestContext> context = host_ ? host_->RequestContext() : nullptr;
  CefRefPtr<CefValue> value = context ? context->GetPreference(kCookieExceptionsPref) : nullptr;
  if (!value || value->GetType() != VTYPE_DICTIONARY) return out;
  CefRefPtr<CefDictionaryValue> dict = value->GetDictionary();
  CefDictionaryValue::KeyList keys;
  dict->GetKeys(keys);
  for (const CefString& k : keys) {
    CefRefPtr<CefDictionaryValue> entry = dict->GetDictionary(k);
    if (!entry || entry->GetType("setting") != VTYPE_INT) continue;
    if (auto parsed = ParseCookieException(k.ToString(), entry->GetInt("setting"))) {
      out[parsed->site] = std::string(CookieRuleName(parsed->rule));
    }
  }
  return out;
}

bool PrivacyFeature::WriteCookieRule(const std::string& site, const std::string& rule_name) {
  const std::optional<CookieRule> rule = ParseCookieRule(rule_name);
  CefRefPtr<CefRequestContext> context = host_ ? host_->RequestContext() : nullptr;
  if (!rule || !context) return false;
  // Chromium has no API for a cookie exception keyed on the top-level site
  // ("allow third-party cookies on this site"); CEF's SetContentSetting only
  // writes the default scope. Chromium's content settings pref provider
  // observes this dictionary and reloads it on every change (the same path
  // Chrome Sync uses), so Veyra edits the exceptions directly.
  CefRefPtr<CefValue> current = context->GetPreference(kCookieExceptionsPref);
  CefRefPtr<CefDictionaryValue> dict =
      current && current->GetType() == VTYPE_DICTIONARY ? current->GetDictionary()->Copy(false)
                                                        : CefDictionaryValue::Create();
  CefDictionaryValue::KeyList keys;
  dict->GetKeys(keys);
  for (const CefString& k : keys) {
    if (IsCookieExceptionKeyFor(k.ToString(), site)) dict->Remove(k);
  }
  if (*rule != CookieRule::kDefault) {
    CefRefPtr<CefDictionaryValue> entry = CefDictionaryValue::Create();
    entry->SetString("last_modified", ChromiumNow());
    entry->SetInt("setting", *rule == CookieRule::kAllowThirdParty ? kContentSettingAllow
                             : *rule == CookieRule::kBlock         ? kContentSettingBlock
                                                                   : kContentSettingSessionOnly);
    dict->SetDictionary(CookieExceptionKey(*rule, site), entry);
  }
  CefRefPtr<CefValue> value = CefValue::Create();
  value->SetDictionary(dict);
  CefString error;
  if (!context->CanSetPreference(kCookieExceptionsPref) ||
      !context->SetPreference(kCookieExceptionsPref, value, error)) {
    LOG(ERROR) << "privacy: cannot store the cookie rule: " << error.ToString();
    return false;
  }
  return true;
}

// ------------------------------------------------------------- sites

void PrivacyFeature::ListSites(BridgeCallback callback) {
  CefRefPtr<CefRequestContext> context = host_->RequestContext();
  if (!context) {
    ReplyError(callback, 503, "not available");
    return;
  }
  struct Entry {
    int cookies = 0;
    std::string rule = "default";
    std::set<std::string> origins;
    int permissions = 0;
  };
  auto sites = std::make_shared<std::map<std::string, Entry>>();
  for (const auto& [site, rule] : CookieRules()) (*sites)[site].rule = rule;
  // Permission exceptions (every type the site page shows).
  for (const PermType& type : PermTypes()) {
    CefRefPtr<CefValue> value =
        context->GetPreference(std::string("profile.content_settings.exceptions.") + type.pref);
    if (!value || value->GetType() != VTYPE_DICTIONARY) continue;
    CefDictionaryValue::KeyList keys;
    value->GetDictionary()->GetKeys(keys);
    for (const CefString& k : keys) {
      const std::string key = k.ToString();
      const std::string primary = key.substr(0, key.find(','));
      const std::string site = PatternSiteKey(primary);
      if (site.empty()) continue;
      Entry& e = (*sites)[site];
      ++e.permissions;
      if (std::string origin = PatternOrigin(primary); !origin.empty()) e.origins.insert(origin);
    }
  }
  WalkCookies(context, nullptr,
              [sites, callback](std::vector<CefCookie> cookies, int) {
                for (const CefCookie& c : cookies) {
                  const std::string site = CookieSiteKey(CefStr(c.domain));
                  if (!site.empty()) ++(*sites)[site].cookies;
                }
                CefRefPtr<CefListValue> list = CefListValue::Create();
                for (const auto& [site, e] : *sites) {
                  if (list->GetSize() >= kMaxSites) break;
                  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
                  d->SetString("site", site);
                  d->SetInt("cookies", e.cookies);
                  d->SetString("cookieRule", e.rule);
                  d->SetInt("permissions", e.permissions);
                  // The page to open for it: an origin with exceptions, else https.
                  d->SetString("origin", e.origins.empty() ? "https://" + site : *e.origins.begin());
                  list->SetDictionary(list->GetSize(), d);
                }
                CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
                out->SetList("sites", list);
                out->SetInt("totalCookies", static_cast<int>(cookies.size()));
                ReplyDictionary(callback, out);
              });
}

void PrivacyFeature::GetSite(const BridgeRequest& request, BridgeCallback callback) {
  const std::optional<std::string> input = StringArg(request.args, "origin", 2048);
  const std::optional<std::string> origin = input ? NormalizeOrigin(*input) : std::nullopt;
  const std::optional<std::string> site = origin ? NormalizeSite(*origin) : std::nullopt;
  if (!origin || !site) {
    ReplyError(callback, 400, "origin: expected a web address such as https://example.com");
    return;
  }
  CefRefPtr<CefRequestContext> context = host_->RequestContext();
  if (!context) {
    ReplyError(callback, 503, "not available");
    return;
  }
  CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
  out->SetString("origin", *origin);
  out->SetString("site", *site);
  CefRefPtr<CefListValue> perms = CefListValue::Create();
  for (const PermissionSpec& spec : Permissions()) {
    const PermType* type = FindPermType(spec.name);
    if (!type) continue;
    CefRefPtr<CefDictionaryValue> p = CefDictionaryValue::Create();
    p->SetString("name", std::string(spec.name));
    const char* explicit_value = ValueName(ExplicitValue(context, *type, *origin));
    p->SetString("value", explicit_value);
    if (type->type == CEF_CONTENT_SETTING_TYPE_AUTOPLAY) {
      // What Chromium does, which a site's "block" cannot change while the
      // default allows autoplay (MED-005).
      p->SetString("effective", std::string(EffectiveAutoplay(AutoplayDefault(), explicit_value)));
      p->SetString("default", AutoplayDefault());
    } else {
      p->SetString("effective",
                   ValueName(context->GetContentSetting(*origin, *origin, type->type)));
      p->SetString("default", ValueName(context->GetContentSetting("", "", type->type)));
    }
    p->SetBool("canAsk", spec.can_ask);
    perms->SetDictionary(perms->GetSize(), p);
  }
  out->SetList("permissions", perms);
  const auto rules = CookieRules();
  auto rule = rules.find(*site);
  out->SetString("cookieRule", rule == rules.end() ? "default" : rule->second);
  out->SetBool("thirdPartyCookiesBlocked", host_->Prefs().GetBool(kBlockThirdPartyCookiesKey));

  CefRefPtr<CefBrowser> browser = BrowserFor(request.tab_id);
  const std::string site_key = *site;
  const std::string origin_str = *origin;
  WalkCookies(context, nullptr, [out, callback, browser, site_key, origin_str](
                                    std::vector<CefCookie> cookies, int) {
    CefRefPtr<CefListValue> list = CefListValue::Create();
    int count = 0;
    for (const CefCookie& c : cookies) {
      if (CookieSiteKey(CefStr(c.domain)) != site_key) continue;
      ++count;
      if (list->GetSize() >= kMaxCookiesPerSite) continue;
      // Metadata only: cookie values are secrets and never reach a page.
      CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
      d->SetString("name", CefStr(c.name).substr(0, 256));
      d->SetString("domain", CefStr(c.domain));
      d->SetString("path", CefStr(c.path).substr(0, 256));
      d->SetInt("size", static_cast<int>(CefStr(c.value).size()));
      d->SetBool("secure", c.secure != 0);
      d->SetBool("httpOnly", c.httponly != 0);
      d->SetBool("session", c.has_expires == 0);
      d->SetDouble("expires", c.has_expires ? CookieTimeMs(c.expires) : 0.0);
      d->SetString("sameSite", SameSiteName(c.same_site));
      list->SetDictionary(list->GetSize(), d);
    }
    out->SetList("cookies", list);
    out->SetInt("cookieCount", count);
    // Quota-managed storage of the origin (IndexedDB, Cache Storage, service
    // workers, ...; not the HTTP cache) through the DevTools protocol.
    CefRefPtr<CefDictionaryValue> params = CefDictionaryValue::Create();
    params->SetString("origin", origin_str);
    DevToolsCall::Run(browser, "Storage.getUsageAndQuota", params,
                      [out, callback](bool ok, CefRefPtr<CefDictionaryValue> result) {
                        double usage = -1;
                        if (ok && result && (result->GetType("usage") == VTYPE_DOUBLE ||
                                             result->GetType("usage") == VTYPE_INT)) {
                          usage = result->GetDouble("usage");
                        }
                        out->SetDouble("storageUsage", usage);
                        ReplyDictionary(callback, out);
                      });
  });
}

void PrivacyFeature::SetSitePermission(const BridgeRequest& request, BridgeCallback callback) {
  const std::optional<std::string> input = StringArg(request.args, "origin", 2048);
  const std::optional<std::string> origin = input ? NormalizeOrigin(*input) : std::nullopt;
  const std::optional<std::string> name = StringArg(request.args, "name", 32);
  const std::optional<std::string> value = StringArg(request.args, "value", 16);
  const PermissionSpec* spec = name ? FindPermission(*name) : nullptr;
  const PermType* type = name ? FindPermType(*name) : nullptr;
  if (!origin || !spec || !type || !value || !IsValidPermissionValue(*spec, *value)) {
    ReplyError(callback, 400,
               "expected {origin: string, name: permission, value: 'default'|'allow'|'block'|'ask'}");
    return;
  }
  CefRefPtr<CefRequestContext> context = host_->RequestContext();
  if (!context) {
    ReplyError(callback, 503, "not available");
    return;
  }
  context->SetContentSetting(*origin, *origin, type->type, ValueFromName(*value));
  const bool autoplay = type->type == CEF_CONTENT_SETTING_TYPE_AUTOPLAY;
  // Now rather than after the setting observer's task: the next navigation
  // of the site must already see it (MED-005).
  if (autoplay && !SyncAutoplayAllowlist(context)) {
    LOG(ERROR) << "privacy: cannot update the autoplay allowlist";
  }
  CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
  const char* explicit_value = ValueName(ExplicitValue(context, *type, *origin));
  out->SetString("name", *name);
  out->SetString("value", explicit_value);
  out->SetString("effective",
                 autoplay ? std::string(EffectiveAutoplay(AutoplayDefault(), explicit_value))
                          : std::string(ValueName(
                                context->GetContentSetting(*origin, *origin, type->type))));
  Broadcast("sites");
  ReplyDictionary(callback, out);
}

void PrivacyFeature::SetSiteCookies(const BridgeRequest& request, BridgeCallback callback) {
  const std::optional<std::string> input = StringArg(request.args, "site", 2048);
  const std::optional<std::string> site = input ? NormalizeSite(*input) : std::nullopt;
  const std::optional<std::string> rule = StringArg(request.args, "rule", 16);
  if (!site || !rule || !ParseCookieRule(*rule)) {
    ReplyError(callback, 400,
               "expected {site: host name, rule: 'default'|'allow'|'session'|'block'}");
    return;
  }
  if (!WriteCookieRule(*site, *rule)) {
    ReplyError(callback, 500, "could not store the cookie rule");
    return;
  }
  CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
  out->SetString("site", *site);
  const auto rules = CookieRules();
  auto it = rules.find(*site);
  out->SetString("rule", it == rules.end() ? "default" : it->second);
  Broadcast("sites");
  ReplyDictionary(callback, out);
}

void PrivacyFeature::ResetSite(const BridgeRequest& request, BridgeCallback callback) {
  const std::optional<std::string> input = StringArg(request.args, "origin", 2048);
  const std::optional<std::string> origin = input ? NormalizeOrigin(*input) : std::nullopt;
  const std::optional<std::string> site = origin ? NormalizeSite(*origin) : std::nullopt;
  CefRefPtr<CefRequestContext> context = host_->RequestContext();
  if (!origin || !site) {
    ReplyError(callback, 400, "origin: expected a web address");
    return;
  }
  if (!context) {
    ReplyError(callback, 503, "not available");
    return;
  }
  for (const PermType& type : PermTypes()) {
    context->SetContentSetting(*origin, *origin, type.type, CEF_CONTENT_SETTING_VALUE_DEFAULT);
  }
  SyncAutoplayAllowlist(context);
  WriteCookieRule(*site, "default");
  Broadcast("sites");
  ReplyOk(callback);
}

void PrivacyFeature::ClearSiteData(const BridgeRequest& request, BridgeCallback callback) {
  const std::optional<std::string> input = StringArg(request.args, "origin", 2048);
  const std::optional<std::string> origin = input ? NormalizeOrigin(*input) : std::nullopt;
  const std::optional<std::string> site = origin ? NormalizeSite(*origin) : std::nullopt;
  if (!origin || !site) {
    ReplyError(callback, 400, "origin: expected a web address");
    return;
  }
  CefRefPtr<CefRequestContext> context = host_->RequestContext();
  if (!context) {
    ReplyError(callback, 503, "not available");
    return;
  }
  const std::string site_key = *site;
  const std::vector<std::string> origins = StorageOrigins(site_key, *origin);
  CefRefPtr<CefBrowser> browser = BrowserFor(request.tab_id);
  auto alive = alive_;
  WalkCookies(
      context,
      [site_key](const CefCookie& c) { return CookieSiteKey(CefStr(c.domain)) == site_key; },
      [this, alive, callback, browser, origins](std::vector<CefCookie>, int deleted) {
        // Then the origins' storage (local storage, IndexedDB, Cache
        // Storage, service workers, ...).
        auto cleared = std::make_shared<int>(0);
        auto barrier = std::make_shared<std::unique_ptr<Barrier>>();
        *barrier = std::make_unique<Barrier>(
            static_cast<int>(origins.size()), [this, alive, callback, deleted, cleared] {
              CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
              out->SetInt("cookiesDeleted", deleted);
              out->SetInt("storageCleared", *cleared);
              if (*alive) Broadcast("sites");
              ReplyDictionary(callback, out);
            });
        for (const std::string& o : origins) {
          CefRefPtr<CefDictionaryValue> params = CefDictionaryValue::Create();
          params->SetString("origin", o);
          params->SetString("storageTypes", "all");
          DevToolsCall::Run(browser, "Storage.clearDataForOrigin", params,
                            [barrier, cleared](bool ok, CefRefPtr<CefDictionaryValue>) {
                              if (ok) ++*cleared;
                              (*barrier)->Done();
                            });
        }
      });
}

void PrivacyFeature::ClearAllSiteData(const BridgeRequest& request, BridgeCallback callback) {
  CefRefPtr<CefRequestContext> context = host_->RequestContext();
  if (!context) {
    ReplyError(callback, 503, "not available");
    return;
  }
  // Every cookie; storage of every origin Veyra knows from the cookies.
  CefRefPtr<CefBrowser> browser = BrowserFor(request.tab_id);
  auto alive = alive_;
  auto sites = std::make_shared<std::set<std::string>>();
  WalkCookies(
      context,
      [sites](const CefCookie& c) {
        const std::string site = CookieSiteKey(CefStr(c.domain));
        if (!site.empty()) sites->insert(site);
        return true;
      },
      [this, alive, callback, browser, sites](std::vector<CefCookie>, int deleted) {
        std::vector<std::string> origins;
        for (const std::string& site : *sites) {
          for (const std::string& o : StorageOrigins(site, "")) origins.push_back(o);
        }
        if (origins.size() > 400) origins.resize(400);
        auto barrier = std::make_shared<std::unique_ptr<Barrier>>();
        *barrier = std::make_unique<Barrier>(
            static_cast<int>(origins.size()), [this, alive, callback, deleted] {
              CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
              out->SetInt("cookiesDeleted", deleted);
              if (*alive) Broadcast("sites");
              ReplyDictionary(callback, out);
            });
        for (const std::string& o : origins) {
          CefRefPtr<CefDictionaryValue> params = CefDictionaryValue::Create();
          params->SetString("origin", o);
          params->SetString("storageTypes", "all");
          DevToolsCall::Run(browser, "Storage.clearDataForOrigin", params,
                            [barrier](bool, CefRefPtr<CefDictionaryValue>) { (*barrier)->Done(); });
        }
      });
}

void PrivacyFeature::GetDefaults(BridgeCallback callback) {
  CefRefPtr<CefRequestContext> context = host_->RequestContext();
  if (!context) {
    ReplyError(callback, 503, "not available");
    return;
  }
  CefRefPtr<CefListValue> list = CefListValue::Create();
  for (const PermissionSpec& spec : Permissions()) {
    const PermType* type = FindPermType(spec.name);
    if (!type) continue;
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetString("name", std::string(spec.name));
    const bool autoplay = type->type == CEF_CONTENT_SETTING_TYPE_AUTOPLAY;
    d->SetString("value", autoplay ? AutoplayDefault()
                                   : std::string(ValueName(
                                         context->GetContentSetting("", "", type->type))));
    d->SetBool("canAsk", spec.can_ask);
    list->SetDictionary(list->GetSize(), d);
  }
  CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
  out->SetList("permissions", list);
  ReplyDictionary(callback, out);
}

void PrivacyFeature::SetDefault(const BridgeRequest& request, BridgeCallback callback) {
  const std::optional<std::string> name = StringArg(request.args, "name", 32);
  const std::optional<std::string> value = StringArg(request.args, "value", 16);
  const PermissionSpec* spec = name ? FindPermission(*name) : nullptr;
  const PermType* type = name ? FindPermType(*name) : nullptr;
  // A default is a real value ("default" would remove Chromium's own).
  if (!spec || !type || !value || *value == "default" || !IsValidPermissionValue(*spec, *value)) {
    ReplyError(callback, 400, "expected {name: permission, value: 'allow'|'block'|'ask'}");
    return;
  }
  CefRefPtr<CefRequestContext> context = host_->RequestContext();
  if (!context) {
    ReplyError(callback, 503, "not available");
    return;
  }
  CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
  out->SetString("name", *name);
  if (type->type == CEF_CONTENT_SETTING_TYPE_AUTOPLAY) {
    // Veyra's pref is the source of truth: OnPrefChanged applies it to
    // Chromium (ApplyAutoplay) and broadcasts.
    host_->Prefs().Set(kAutoplayDefaultKey, *value);
    out->SetString("value", AutoplayDefault());
  } else {
    context->SetContentSetting("", "", type->type, ValueFromName(*value));
    out->SetString("value", ValueName(context->GetContentSetting("", "", type->type)));
  }
  Broadcast("sites");
  ReplyDictionary(callback, out);
}

void PrivacyFeature::OpenSiteSettings(const BridgeRequest& request, BridgeCallback callback) {
  // The site settings page for a tab: args.tabId, else the calling window's
  // active tab (sidebar entry point, e.g. a future site-info button).
  int tab_id = 0;
  if (request.args->GetType("tabId") == VTYPE_INT) tab_id = request.args->GetInt("tabId");
  const TabInfo* target = nullptr;
  const std::vector<TabInfo> tabs = host_->AllTabs();
  for (const TabInfo& t : tabs) {
    if (tab_id ? t.tab_id == tab_id : (t.window_id == request.window_id && t.active)) {
      target = &t;
      break;
    }
  }
  if (!target) {
    ReplyError(callback, 404, "no such tab");
    return;
  }
  const std::string origin = OriginOf(target->url);
  if (origin.empty() || origin.rfind("ws", 0) == 0) {
    ReplyError(callback, 409, "not a web page");
    return;
  }
  host_->OpenUrl("veyra://settings/site/" + origin, OpenDisposition::kForegroundTab,
                 target->tab_id);
  ReplyOk(callback);
}

VEYRA_REGISTER_FEATURE(PrivacyFeature);

}  // namespace veyra
