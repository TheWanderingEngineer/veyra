#include "app/core/profile_files.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <system_error>
#include <utility>

#include "app/services/sitedata/site_storage.h"
#include "app/services/util/utf8_path.h"

namespace veyra {
namespace {

constexpr std::string_view kDataFolder = "Veyra";

std::filesystem::path MarkerPath(const std::string& profile_dir,
                                 std::string_view name = kHostListsClearMarker) {
  return PathFromUtf8(profile_dir) / PathFromUtf8(kDataFolder) / PathFromUtf8(name);
}

bool WriteMarker(const std::string& profile_dir, std::string_view name, int64_t now_ms) {
  if (profile_dir.empty()) return false;
  const std::filesystem::path marker = MarkerPath(profile_dir, name);
  std::error_code ec;
  std::filesystem::create_directories(marker.parent_path(), ec);
  {
    std::ofstream out(marker, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out << "requested " << now_ms << "\n";
    if (!out.good()) return false;
  }
  return std::filesystem::is_regular_file(marker, ec);
}

bool MarkerPending(const std::string& profile_dir, std::string_view name) {
  if (profile_dir.empty()) return false;
  std::error_code ec;
  return std::filesystem::is_regular_file(MarkerPath(profile_dir, name), ec);
}

bool Exists(const std::filesystem::path& path) {
  std::error_code ec;
  // symlink_status: a link counts itself, never what it points to.
  return std::filesystem::exists(std::filesystem::symlink_status(path, ec));
}

// Removes |name| and its SQLite side files from |dir|. Counts what went in
// |removed|; false if any of them is still there afterwards (in use).
bool RemoveWithSideFiles(const std::filesystem::path& dir, std::string_view name, int* removed) {
  bool all_gone = true;
  for (std::string_view suffix : {"", "-journal", "-wal", "-shm"}) {
    std::error_code ec;
    const std::filesystem::path path = dir / PathFromUtf8(std::string(name) + std::string(suffix));
    if (!Exists(path)) continue;
    // remove_all on a link removes the link, not its target.
    const std::uintmax_t n = std::filesystem::remove_all(path, ec);
    if (!ec && n > 0) ++*removed;
    if (Exists(path)) all_gone = false;
  }
  return all_gone;
}

}  // namespace

const std::vector<std::string_view>& ChromiumProfileFilesToRemove() {
  static const std::vector<std::string_view> names = {
      // Session restore (folders).
      "Sessions", "Sessions_Encrypted",
      // History databases.
      "History", "Top Sites", "Shortcuts", "Network Action Predictor",
      // Page address -> icon mappings (PRIV-022).
      "Favicons",
  };
  return names;
}

const std::vector<std::string_view>& ChromiumHostListFiles() {
  static const std::vector<std::string_view> names = {
      // Network service: in a "Network" folder on Windows (moved there for the
      // network sandbox), in the profile folder itself on macOS.
      "Network/Network Persistent State",
      "Network/Reporting and NEL",
      "Network/TransportSecurity",
      "Network/SCT Auditing Pending Reports",
      "Network/Trust Tokens",
      "Network Persistent State",
      "Reporting and NEL",
      "TransportSecurity",
      "SCT Auditing Pending Reports",
      "Trust Tokens",
      // Profile folder.
      "Shared Dictionary",
      "DIPS",
      "PersistentOriginTrials",
      "Site Characteristics Database",
      "heavy_ad_intervention_opt_out.db",
      "BudgetDatabase",
  };
  return names;
}

bool RequestHostListsClear(const std::string& profile_dir, int64_t now_ms) {
  return WriteMarker(profile_dir, kHostListsClearMarker, now_ms);
}

bool RequestSiteDataClear(const std::string& profile_dir, int64_t now_ms) {
  return WriteMarker(profile_dir, kSiteDataClearMarker, now_ms);
}

bool SiteDataClearPending(const std::string& profile_dir) {
  return MarkerPending(profile_dir, kSiteDataClearMarker);
}

std::string ProfileDirOfDataDir(const std::string& data_dir) {
  if (data_dir.empty()) return {};
  std::filesystem::path p = PathFromUtf8(data_dir);
  if (!p.has_filename()) p = p.parent_path();  // A trailing separator.
  if (p.filename() != PathFromUtf8(kDataFolder) || !p.has_parent_path()) return {};
  return PathToUtf8(p.parent_path());
}

bool HostListsClearPending(const std::string& profile_dir) {
  return MarkerPending(profile_dir, kHostListsClearMarker);
}

ProfileCleanResult CleanChromiumProfile(const std::string& profile_dir, bool host_lists_allowed) {
  ProfileCleanResult result;
  if (profile_dir.empty()) return result;
  const std::filesystem::path dir = PathFromUtf8(profile_dir);
  for (std::string_view name : ChromiumProfileFilesToRemove()) {
    RemoveWithSideFiles(dir, name, &result.removed);
  }
  if (!host_lists_allowed) return result;
  if (HostListsClearPending(profile_dir)) {
    bool all_gone = true;
    for (std::string_view name : ChromiumHostListFiles()) {
      all_gone = RemoveWithSideFiles(dir, name, &result.removed) && all_gone;
    }
    if (all_gone) {
      std::error_code ec;
      std::filesystem::remove(MarkerPath(profile_dir), ec);
      result.host_lists_cleared = !HostListsClearPending(profile_dir);
    }
  }
  if (SiteDataClearPending(profile_dir)) {
    sitedata::SiteDataRemoval removal = sitedata::RemoveSiteData(dir);
    result.removed += removal.removed;
    result.site_data_kept = std::move(removal.kept);
    // Shared stores kept whole are not a failure: the live clear took their
    // website entries.
    if (removal.all_gone) {
      std::error_code ec;
      std::filesystem::remove(MarkerPath(profile_dir, kSiteDataClearMarker), ec);
      result.site_data_cleared = !SiteDataClearPending(profile_dir);
    }
  }
  return result;
}

int CleanChromiumProfileFiles(const std::string& profile_dir) {
  return CleanChromiumProfile(profile_dir, true).removed;
}

}  // namespace veyra
