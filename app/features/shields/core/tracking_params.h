// PRIV-012: removes tracking parameters (utm_*, fbclid, gclid, ...) from
// main-frame navigation URLs. No CEF dependency (unit tested:
// tests/unit/shields_tracking_params_test.cc).

#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace veyra::shields {

// True for a query parameter name Veyra strips: every "utm_" prefix plus the
// list in tracking_params.cc (click ids of Google, Microsoft, Meta, TikTok,
// X, Yandex, HubSpot, Mailchimp, Instagram, LinkedIn, Marketo, Olytics, ...).
// Names are compared case-sensitively, as servers do.
bool IsTrackingParam(std::string_view name);

// The URL without tracking parameters, or nullopt if nothing was removed (or
// the URL is not http(s)). Keeps the order of the other parameters and the
// fragment; drops the '?' when no parameter is left.
std::optional<std::string> StripTrackingParams(std::string_view url);

}  // namespace veyra::shields
