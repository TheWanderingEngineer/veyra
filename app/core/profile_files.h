// Chromium files Veyra removes from a profile directory before the profile's
// request context starts (ARC-021, PRIV-022). No CEF: unit tested in
// tests/unit/profile_files_test.cc.

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace veyra {

// Names (files or folders, relative to the profile directory) of Chromium's
// copies of what Veyra keeps itself, or of browsing records Veyra's deletes
// would not reach:
//   - session restore files ("Sessions", "Sessions_Encrypted"): Veyra restores
//     sessions itself (SES-001); Chromium's own files re-created every tab of
//     the last run as stray windows and hold the URLs of every open tab;
//   - history databases ("History", "Top Sites", "Shortcuts", "Network Action
//     Predictor"): saving is off (history.saving_disabled), old copies go;
//   - "Favicons": Chromium's favicon database maps the full address of every
//     visited page (search queries included) to its icon even with history
//     saving off; Veyra never reads it (its favicons come from the tabs).
const std::vector<std::string_view>& ChromiumProfileFilesToRemove();

// Chromium's hidden lists of the sites a profile visited (PRIV-022, privacy
// audit P4), relative to the profile directory ("/" between a folder and its
// entry; the network files are in "Network" on Windows and in the profile
// folder itself on macOS, both names are listed). Chrome empties them with "Clear browsing data"; Veyra cannot reach
// them while the profile runs (CEF has no API for them and Chromium keeps the
// files open), so a clear leaves a marker and they go at the next start
// (RequestHostListsClear):
//   - "Network/Network Persistent State": HTTP/2 + HTTP/3 hints per server
//     (every host contacted) and the computer's own public address;
//   - "Network/Reporting and NEL": reporting endpoints of visited sites;
//   - "Network/TransportSecurity": HSTS entries learned from sites (hashed
//     hosts; the built-in preload list is not in it);
//   - "Network/SCT Auditing Pending Reports": certificate reports per site;
//   - "Shared Dictionary": compression dictionaries sites stored (cache);
//   - "DIPS": sites with storage / user interaction (bounce tracking data);
//   - "Network/Trust Tokens" (private state tokens per issuer site),
//     "PersistentOriginTrials", "Site Characteristics Database",
//     "heavy_ad_intervention_opt_out.db", "BudgetDatabase": per-origin site
//     data of web platform features.
// Kept: "Network/Device Bound Sessions" (sign-ins bound to cookies that a
// history clear keeps), the cookie jar and site storage (a "Cookies" clear
// takes site storage: RequestSiteDataClear), and "Preferences" (its per-site
// visit records are cleared live: app/services/sitedata/site_storage.h).
// Every one is rebuilt empty by Chromium when it starts.
const std::vector<std::string_view>& ChromiumHostListFiles();

// Name of the marker file in the profile's Veyra data folder
// (<profile>/Veyra/<name>) that asks the next start to remove
// ChromiumHostListFiles().
inline constexpr std::string_view kHostListsClearMarker = "clear-host-lists.pending";

// Leaves the marker in <profile_dir>/Veyra (created if missing) with the time
// of the request (ms since the epoch, informational). The whole lists go at
// the next start whatever time range was cleared: they hold no per-visit
// times worth keeping (Chrome itself clears most of them in full). False if
// the marker cannot be written.
bool RequestHostListsClear(const std::string& profile_dir, int64_t now_ms);

// The profile directory of a feature's data folder (FeatureHost::DataDir(),
// "<profile>/Veyra"); empty if |data_dir| is not such a folder.
std::string ProfileDirOfDataDir(const std::string& data_dir);

// True while a clear of the host lists waits for the next start.
bool HostListsClearPending(const std::string& profile_dir);

// The "Cookies" clear's part for the next start: site storage
// (sitedata::RemoveSiteData; the live part runs at the clear). Marker
// <profile>/Veyra/<name>, written like RequestHostListsClear's.
inline constexpr std::string_view kSiteDataClearMarker = "clear-site-data.pending";
bool RequestSiteDataClear(const std::string& profile_dir, int64_t now_ms);
bool SiteDataClearPending(const std::string& profile_dir);

// What CleanChromiumProfileFiles did.
struct ProfileCleanResult {
  int removed = 0;            // files or folders removed (all lists)
  bool host_lists_cleared = false;  // a pending marker was carried out
  bool site_data_cleared = false;   // the site data marker was carried out
  std::vector<std::string> site_data_kept;  // shared stores kept whole
};

// Removes every entry of ChromiumProfileFilesToRemove() (with SQLite's
// "-journal" / "-wal" / "-shm" files) from |profile_dir| (UTF-8). With a
// pending marker and |host_lists_allowed| (Chromium does not have the profile
// open: before the context is created for the first time in this run), also
// every entry of ChromiumHostListFiles(); the marker goes once none of them
// is left (a file still in use keeps it for the next start). The same for
// the site data marker and sitedata::RemoveSiteData. Never follows a name
// outside the folder.
ProfileCleanResult CleanChromiumProfile(const std::string& profile_dir, bool host_lists_allowed);

// CleanChromiumProfile(profile_dir, true).removed.
int CleanChromiumProfileFiles(const std::string& profile_dir);

}  // namespace veyra
