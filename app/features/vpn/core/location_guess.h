// Country and city of a WireGuard location from what the provider gave (VPN-002), without CEF and without any
// network lookup:
//   1. the file name, when it follows a known provider pattern:
//        Mullvad     "se-sto-wg-001", "us-nyc-wg-301", older "mullvad-se4"
//        Proton      "NL-FREE#12", "US-NY#44", "CH#1", Secure Core "IS-DE#1" (the exit country is the second),
//                    "wg-CH-42", "ProtonVPN-US-NY-12"
//        IVPN        "ivpn-nl1", "NL-Amsterdam-nl1", "nl1.wg.ivpn.net"
//        AirVPN      "AirVPN_Germany_UDP-1637", "AirVPN_DE-Frankfurt_Alathfar_UDP-1637"
//        Windscribe  "Windscribe-Amsterdam-Tulip", "Windscribe-Germany"
//        Surfshark   "nl-ams", "de-fra-wg"
//        anything else whose words name a country (two-letter code at the start, or an English country name) or a
//        well-known VPN city;
//   2. else a "# Country:" comment (wg_config.h hints), a code or an English name;
//   3. else nothing: the owner picks the country in the import list (searchable, flags drawn locally).
// The endpoint's host name is tried like a file name too ("se-got-wg-001.relays.mullvad.net").
//
// Unit tested: tests/unit/vpn_config_test.cc.

#pragma once

#include <string>
#include <string_view>

namespace veyra::vpn {

struct LocationGuess {
  std::string country;  // ISO 3166-1 alpha-2, upper case ("SE"), or "" if unknown
  std::string city;     // display name ("Stockholm") or ""
  std::string name;     // a display name for the location ("Sweden · Stockholm 001", "NL-FREE#12", ...)
};

// |file_name| may include a folder and the ".conf" extension. |hint_country|/|hint_city| come from comments,
// |endpoint_host| from the [Peer] Endpoint.
LocationGuess GuessLocation(std::string_view file_name, std::string_view hint_country, std::string_view hint_city,
                            std::string_view endpoint_host);

// True for a known ISO 3166-1 alpha-2 code (upper or lower case).
bool IsCountryCode(std::string_view code);
// Upper-case code for an English country name or common alias ("Germany", "UK", "USA", "Czechia"), or "".
std::string CountryFromName(std::string_view name);
// English name of a code ("" if unknown).
std::string_view CountryName(std::string_view code);

}  // namespace veyra::vpn
