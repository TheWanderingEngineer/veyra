// Process-wide fetcher of Chromium's certificate safety data from the user's
// update server (PRIV-004, security audit S8; core/certdata.h explains the
// design, docs/adr/0017-certificate-data-via-own-feed.md the evidence).
//
// While any profile runs: about 90 s after start, then every 6 h (failures:
// 30 min, doubling up to 6 h), when an update server is set and "Check for
// updates automatically" is on (Settings → Updates), it
//   - GETs <feed>/certdata/index.json (CefURLRequest on the global context: no
//     cookies, stored credentials or HTTP cache, redirects refused; ≤ 64 KB);
//   - for each component whose listed version is newer than the newest one
//     installed under <user data root>/<component dir>/, GETs the named file
//     from the same folder, checks size and SHA-256 against the index, then
//     the CRX3 signature of the component's pinned Google key, and unpacks
//     the ZIP (core/install.cc: miniz, safe names only) into <dir>/.veyra-staging,
//     which it renames to <dir>/<version> once manifest.json says that
//     version. Chromium loads the highest version at the next start.
// No feed, auto-check off, or no user data root: no request at all.
// UI thread only.

#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "app/features/certdata/core/certdata.h"
#include "include/cef_values.h"

namespace veyra {

class CertDataUpdater {
 public:
  static CertDataUpdater& Get();

  // Called by every profile's "certdata" feature; the first starts the timer,
  // the last stops it (pending requests are cancelled).
  void AddUser();
  void RemoveUser();

  // {enabled, checking, lastCheck, lastError, components: [{id, name, dir,
  //  installed, active, state, offered, error}]}; installed = newest valid
  // version on disk, active = what Chromium's component updater loaded at
  // start ("" if Chromium has no such component, i.e. components are off).
  CefRefPtr<CefDictionaryValue> Status();

 private:
  class Fetch;
  struct Result {
    std::string offered;
    std::string state;  // "", "current", "installed", "failed"
    std::string error;
  };

  CertDataUpdater() = default;
  void Schedule(int64_t delay_ms);
  void Tick(int generation);
  void StartCheck();
  void OnIndex(const std::string& body, const std::string& error);
  void NextDownload();
  void OnFile(const std::string& body, const std::string& error);
  void OnInstalled(const std::string& id, const std::string& version, const std::string& error);
  void Finish(const std::string& error);
  bool Enabled();

  int users_ = 0;
  int generation_ = 0;
  bool checking_ = false;
  int failures_ = 0;
  int64_t first_delay_ms_ = 90 * 1000;
  int64_t last_check_ = 0;  // Wall clock ms of the last finished check.
  std::string last_error_;
  std::string root_;  // User data root ("" = off).
  std::string base_;  // <feed>/certdata/ of the running check.
  std::vector<certdata::IndexEntry> queue_;
  certdata::IndexEntry current_;
  std::string check_error_;  // First error of the running check.
  std::map<std::string, Result> results_;  // By component ID.
  CefRefPtr<Fetch> fetch_;
};

}  // namespace veyra
