// Certificate safety data from Veyra's own update feed (PRIV-004, security
// audit S8; docs/adr/0016-certificate-data-via-own-feed.md).
//
// Chromium keeps two security components fresh through Google's component
// updater: the CRLSet (revoked certificates) and PKI Metadata (Certificate
// Transparency log list, key pins, Chrome Root Store updates). Veyra does not
// let Chromium talk to Google. Instead:
//   - Chromium's component updater stays registered but its update server is
//     a loopback address on a port Chromium refuses to connect to
//     (ComponentUpdaterSwitchValue), so it loads installed versions from disk
//     and every update check fails before a socket is opened. Its answers are
//     CUP-signed by Google, so no other server could answer it anyway.
//   - Veyra fetches <feed>/certdata/index.json from the user's update server,
//     downloads the newer CRX files it names, checks each against the
//     component's pinned Google key (crx3.h), and unpacks it into
//     <user data root>/<component dir>/<version>/, where Chromium's own
//     installer picks the highest version at the next start.
// This file: the component table, the index format, version and path rules.
// No CEF dependency (unit tested in tests/unit/certdata_test.cc).

#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "app/features/certdata/core/crx3.h"

namespace veyra::certdata {

struct ComponentSpec {
  const char* id;    // Chromium's component ID (CrxIdFromKeyHash(key_hash)).
  const char* name;  // As chrome://components names it.
  const char* dir;   // Folder under the user data root (installer policy's GetRelativeInstallDir).
  KeyHash key_hash;  // SHA-256 of the signing key's SubjectPublicKeyInfo (installer policy's GetHash).
  const char* required_file;  // What Chromium's VerifyInstallation needs besides manifest.json ("" = none).
  int64_t max_size;  // Largest CRX accepted.
};

// CRLSet (chrome/browser/component_updater/crl_set_component_installer.cc)
// and PKI Metadata (pki_metadata_component_installer_policy.cc) of CEF 158.
std::span<const ComponentSpec> Components();
const ComponentSpec* FindComponent(std::string_view id);

// The value of Chromium's --component-updater switch: update checks and pings
// go to http://127.0.0.1:9/ (port 9 is on Chromium's restricted-port list:
// the request ends with ERR_UNSAFE_PORT before any connection), no background
// (BITS / NSURLSession) downloader.
inline constexpr char kComponentUpdaterSwitch[] = "component-updater";
inline constexpr char kComponentUpdaterSwitchValue[] =
    "url-source=http://127.0.0.1:9/,disable-pings,disable-background-downloads";

// A component version as Chromium's base::Version reads it, limited to 1-4
// dot-separated numbers of at most 9 digits without leading zeros ("10990",
// "1863", "1.0.0.0").
bool IsComponentVersion(std::string_view v);
// <0, 0, >0 like strcmp; missing parts count as 0. Both must be valid.
int CompareComponentVersions(std::string_view a, std::string_view b);

// One entry of <feed>/certdata/index.json:
//   {"format": 1, "generated": "<ISO time>",
//    "components": [{"id": "...", "version": "10990", "file": "<plain name>.crx3",
//                    "size": 38598, "sha256": "<64 hex>"}, ...]}
// Entries for IDs Veyra does not know are ignored; "generated" is informational.
struct IndexEntry {
  const ComponentSpec* spec = nullptr;
  std::string version;
  std::string file;
  int64_t size = 0;
  std::array<uint8_t, 32> sha256{};
};
inline constexpr size_t kMaxIndexSize = 64 * 1024;
std::optional<std::vector<IndexEntry>> ParseIndex(std::string_view text, std::string* error);

// "version" of a component's manifest.json; nullopt if missing or invalid.
std::optional<std::string> ManifestVersion(std::string_view manifest_json);

// A ZIP entry name that is safe to write under the install folder: relative,
// '/'-separated, no empty, "." or ".." parts, printable ASCII without '\\' or
// ':', at most 200 bytes. Folder entries end with '/'.
bool IsSafeEntryName(std::string_view name);

// The highest valid installed version in |component_dir| (a folder named by a
// version holding manifest.json, and |required_file| if not empty), as
// Chromium's ComponentInstaller would select it.
std::optional<std::string> HighestInstalledVersion(const std::filesystem::path& component_dir,
                                                   std::string_view required_file);

// <feed>/certdata/ (the feed URL with or without its trailing slash).
std::string FolderUrl(std::string_view feed);

// Folder Veyra unpacks into before renaming it to the version. Not a version,
// so Chromium's installer neither selects nor deletes it.
inline constexpr char kStagingDir[] = ".veyra-staging";

}  // namespace veyra::certdata
