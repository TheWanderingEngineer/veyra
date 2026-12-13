#include "app/features/privacy/secure_dns_startup.h"

#include <string>

#include "app/features/privacy/core/secure_dns.h"
#include "include/base/cef_logging.h"
#include "include/cef_values.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra::privacy {
namespace {

CefRefPtr<CefValue> IntValue(int v) {
  CefRefPtr<CefValue> out = CefValue::Create();
  out->SetInt(v);
  return out;
}

CefRefPtr<CefValue> StringValue(const std::string& v) {
  CefRefPtr<CefValue> out = CefValue::Create();
  out->SetString(v);
  return out;
}

bool Set(CefRefPtr<CefPreferenceManager> global, const char* name, CefRefPtr<CefValue> value) {
  CefString error;
  if (!global->CanSetPreference(name) || !global->SetPreference(name, value, error)) {
    LOG(ERROR) << "privacy: cannot set " << name << ": " << error.ToString();
    return false;
  }
  return true;
}

int DecidedVersion(CefRefPtr<CefPreferenceManager> global) {
  CefRefPtr<CefValue> v = global->GetPreference(kDnsDefaultVersionPref);
  return v && v->GetType() == VTYPE_INT ? v->GetInt() : 0;
}

}  // namespace

void RegisterSecureDnsPrefs(CefRawPtr<CefPreferenceRegistrar> registrar) {
  registrar->AddPreference(kDnsDefaultVersionPref, IntValue(0));
}

void ApplySecureDnsDefault() {
  CEF_REQUIRE_UI_THREAD();
  CefRefPtr<CefPreferenceManager> global = CefPreferenceManager::GetGlobalPreferenceManager();
  if (!global || !global->HasPreference(kDohModePref) || !global->HasPreference(kDnsDefaultVersionPref)) {
    LOG(ERROR) << "privacy: secure DNS prefs are not available; default not applied";
    return;
  }
  DnsDefaultInput in;
  // Policies (and command-line prefs) make the pref read-only for Veyra.
  in.managed = !global->CanSetPreference(kDohModePref) || !global->CanSetPreference(kDohTemplatesPref);
  in.decided_version = DecidedVersion(global);
  // A user value of the mode is in Local State's non-default values only.
  std::string user_mode;
  if (CefRefPtr<CefDictionaryValue> user = global->GetAllPreferences(/*include_defaults=*/false)) {
    CefRefPtr<CefDictionaryValue> doh = user->GetDictionary("dns_over_https");
    if (doh && doh->GetType("mode") == VTYPE_STRING) {
      in.mode_user_set = true;
      user_mode = doh->GetString("mode").ToString();
    }
  }
  in.user_mode = user_mode;
  switch (DecideDnsDefault(in)) {
    case DnsDefaultAction::kNone:
      if (in.managed) LOG(WARNING) << "privacy: secure DNS is managed by a policy; Veyra's default not applied";
      return;
    case DnsDefaultAction::kKeepUserMode:
      LOG(WARNING) << "privacy: secure DNS: keeping the user's choice (" << user_mode << ")";
      Set(global, kDnsDefaultVersionPref, IntValue(kDnsDefaultVersion));
      return;
    case DnsDefaultAction::kApplyDefault: {
      const std::string templates = TemplateForProvider(kDefaultDohProviderId, "").value_or("");
      // Templates first: "secure" must never run without a server.
      if (templates.empty() || !Set(global, kDohTemplatesPref, StringValue(templates)) ||
          !Set(global, kDohModePref, StringValue(std::string(DnsModeName(DnsMode::kSecure))))) {
        return;  // Tried again at the next start (no marker).
      }
      Set(global, kDnsDefaultVersionPref, IntValue(kDnsDefaultVersion));
      LOG(WARNING) << "privacy: secure DNS default applied (secure, Quad9)";
      return;
    }
  }
}

void RecordSecureDnsChoice() {
  CefRefPtr<CefPreferenceManager> global = CefPreferenceManager::GetGlobalPreferenceManager();
  if (global && DecidedVersion(global) < kDnsDefaultVersion) {
    Set(global, kDnsDefaultVersionPref, IntValue(kDnsDefaultVersion));
  }
}

}  // namespace veyra::privacy
