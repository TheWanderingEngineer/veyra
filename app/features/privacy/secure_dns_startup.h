// Veyra's secure DNS default at startup (SEC-022, privacy audit P7).
//
// Chromium keeps secure DNS in Local State, which is installation-wide: every
// profile and private windows use the same setting. VeyraApp calls
//   RegisterSecureDnsPrefs   from OnRegisterCustomPreferences (global prefs):
//                            Veyra's marker pref kDnsDefaultVersionPref;
//   ApplySecureDnsDefault    first thing in OnContextInitialized, i.e. after
//                            Local State is loaded and before any window,
//                            tab or Veyra request exists, so the first
//                            navigation already resolves through Quad9.
// The decision itself is privacy::DecideDnsDefault (core/secure_dns.h, unit
// tested): fresh installs and installs whose user never chose get
// mode "secure" + Quad9 once; a user's choice and policy-managed settings are
// left alone; the marker makes it a one-time step, so a later "automatic" or
// "off" chosen in Settings is never overwritten.

#pragma once

#include "include/cef_preference.h"

namespace veyra::privacy {

void RegisterSecureDnsPrefs(CefRawPtr<CefPreferenceRegistrar> registrar);
void ApplySecureDnsDefault();

// Records that the user made a secure DNS choice (privacy.setDns), so the
// default is never applied over it later.
void RecordSecureDnsChoice();

}  // namespace veyra::privacy
