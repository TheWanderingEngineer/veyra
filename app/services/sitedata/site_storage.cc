#include "app/services/sitedata/site_storage.h"

#include <cctype>
#include <fstream>
#include <system_error>

#include "app/services/sitedata/leveldb_keys.h"
#include "app/services/util/utf8_path.h"
#include "sqlite3.h"

namespace veyra::sitedata {
namespace {

namespace fs = std::filesystem;

bool StartsWith(std::string_view s, std::string_view prefix) {
  return s.substr(0, prefix.size()) == prefix;
}

void AddKey(std::string_view key, StoreKeys* out) {
  if (key.empty()) return;
  if (IsWebStorageKey(key)) {
    out->web.insert(NormalizeStorageKey(key));
  } else {
    out->other = true;
  }
}

bool Exists(const fs::path& path) {
  std::error_code ec;
  // symlink_status: a link counts itself, never what it points to.
  return fs::exists(fs::symlink_status(path, ec));
}

// Removes |path| (file or folder; a link itself, not its target) and its
// SQLite side files. False if any of them is still there.
bool RemoveEntry(const fs::path& path, int* removed) {
  bool gone = true;
  for (std::string_view suffix : {"", "-journal", "-wal", "-shm"}) {
    fs::path p = path;
    p += PathFromUtf8(suffix);
    if (!Exists(p)) continue;
    std::error_code ec;
    if (fs::remove_all(p, ec) > 0 && !ec) ++*removed;
    if (Exists(p)) gone = false;
  }
  return gone;
}

StoreKeys LevelDbStore(const fs::path& db_dir, void (*add)(const std::vector<std::string>&, StoreKeys*)) {
  StoreKeys keys;
  if (!Exists(db_dir)) {
    keys.readable = true;
    return keys;
  }
  std::vector<std::string> raw;
  keys.readable = ReadLevelDbKeys(db_dir, &raw);
  add(raw, &keys);
  return keys;
}

}  // namespace

std::string_view StorageKeyOrigin(std::string_view key) {
  // Chromium's serialization: "<origin>/" then "^<n><value>" parts.
  key = key.substr(0, key.find('^'));
  while (!key.empty() && key.back() == '/') key.remove_suffix(1);
  return key;
}

bool IsWebOrigin(std::string_view origin) {
  std::string_view rest;
  if (StartsWith(origin, "https://")) {
    rest = origin.substr(8);
  } else if (StartsWith(origin, "http://")) {
    rest = origin.substr(7);
  } else {
    return false;
  }
  // A host (and port), nothing more.
  return !rest.empty() && rest.find_first_of("/?#^ ") == std::string_view::npos;
}

bool IsWebStorageKey(std::string_view key) { return IsWebOrigin(StorageKeyOrigin(key)); }

std::string NormalizeStorageKey(std::string_view key) {
  if (key.find('^') == std::string_view::npos) return std::string(StorageKeyOrigin(key));
  return std::string(key);
}

std::string OriginFromIdentifier(std::string_view id) {
  const size_t first = id.find('_');
  const size_t last = id.rfind('_');
  if (first == std::string_view::npos || first == 0 || last == first || last + 1 >= id.size()) return {};
  const std::string_view scheme = id.substr(0, first);
  if (scheme != "http" && scheme != "https") return {};
  const std::string_view port = id.substr(last + 1);
  if (port.size() > 5) return {};
  int port_number = 0;
  for (char c : port) {
    if (!std::isdigit(static_cast<unsigned char>(c))) return {};
    port_number = port_number * 10 + (c - '0');
  }
  if (port_number > 65535) return {};
  std::string host(id.substr(first + 1, last - first - 1));
  if (host.empty()) return {};
  // IPv6: "[__1]" stands for "[::1]".
  if (host.front() == '[') {
    for (char& c : host) {
      if (c == '_') c = ':';
    }
  }
  for (char c : host) {
    if (c == '/' || c == '\\' || c == '?' || c == '#' || c == '^' || c == ' ' || c == '\0') return {};
  }
  std::string origin = std::string(scheme) + "://" + host;
  if (port_number != 0) origin += ":" + std::string(port);
  return origin;
}

std::string WebOriginOfUrl(std::string_view url) {
  const size_t scheme_end = url.find("://");
  if (scheme_end == std::string_view::npos) return {};
  std::string_view authority = url.substr(scheme_end + 3);
  authority = authority.substr(0, authority.find_first_of("/?#"));
  if (const size_t at = authority.rfind('@'); at != std::string_view::npos) authority.remove_prefix(at + 1);
  std::string origin = std::string(url.substr(0, scheme_end + 3)) + std::string(authority);
  return IsWebOrigin(origin) ? origin : std::string();
}

ClearCall ClearCallFor(std::string_view normalized_key) {
  if (normalized_key.find('^') == std::string_view::npos) {
    return {"Storage.clearDataForOrigin", "origin", std::string(normalized_key)};
  }
  return {"Storage.clearDataForStorageKey", "storageKey", std::string(normalized_key)};
}

void AddLocalStorageKeys(const std::vector<std::string>& raw, StoreKeys* out) {
  for (const std::string& k : raw) {
    std::string_view key = k;
    if (StartsWith(key, "META:")) {
      AddKey(key.substr(5), out);
    } else if (StartsWith(key, "METAACCESS:")) {
      AddKey(key.substr(11), out);
    } else if (StartsWith(key, "_")) {
      key.remove_prefix(1);
      AddKey(key.substr(0, key.find('\0')), out);
    }
    // "VERSION" and other bookkeeping keys belong to no site.
  }
}

void AddServiceWorkerKeys(const std::vector<std::string>& raw, StoreKeys* out) {
  for (const std::string& k : raw) {
    std::string_view key = k;
    if (StartsWith(key, "INITDATA_UNIQUE_ORIGIN:")) {
      AddKey(key.substr(23), out);
    } else if (StartsWith(key, "REG:")) {
      key.remove_prefix(4);
      AddKey(key.substr(0, key.find('\0')), out);
    }
  }
}

void AddFileSystemKeys(const std::vector<std::string>& raw, StoreKeys* out) {
  for (const std::string& k : raw) {
    std::string_view key = k;
    if (!StartsWith(key, "ORIGIN:")) continue;
    const std::string origin = OriginFromIdentifier(key.substr(7));
    if (origin.empty()) {
      out->other = true;
    } else {
      out->web.insert(origin);
    }
  }
}

StoreKeys LocalStorageKeys(const fs::path& profile) {
  return LevelDbStore(profile / "Local Storage" / "leveldb", &AddLocalStorageKeys);
}

StoreKeys ServiceWorkerKeys(const fs::path& profile) {
  return LevelDbStore(profile / "Service Worker" / "Database", &AddServiceWorkerKeys);
}

StoreKeys FileSystemKeys(const fs::path& profile) {
  return LevelDbStore(profile / "File System" / "Origins", &AddFileSystemKeys);
}

StoreKeys IndexedDbKeys(const fs::path& profile) {
  StoreKeys keys;
  keys.readable = true;
  const fs::path dir = profile / "IndexedDB";
  std::error_code ec;
  if (!fs::is_directory(fs::symlink_status(dir, ec))) return keys;
  for (const auto& entry : fs::directory_iterator(dir, ec)) {
    std::string name = PathToUtf8(entry.path().filename());
    name = name.substr(0, name.find(".indexeddb"));
    const std::string origin = OriginFromIdentifier(name);
    if (origin.empty()) {
      keys.other = true;
    } else {
      keys.web.insert(origin);
    }
  }
  if (ec) keys.readable = false;
  return keys;
}

StoreKeys QuotaKeys(const fs::path& profile, const fs::path& scratch) {
  StoreKeys keys;
  const fs::path source = profile / "WebStorage" / "QuotaManager";
  if (!Exists(source)) {
    keys.readable = true;
    return keys;
  }
  fs::path db_path = source;
  std::error_code ec;
  if (!scratch.empty()) {
    fs::create_directories(scratch, ec);
    db_path = scratch / "QuotaManager.copy";
    // Streams, not copy_file: Windows' CopyFile refuses a file another
    // process has open for writing; a stream shares read and write.
    std::ifstream in(source, std::ios::binary);
    std::ofstream out(db_path, std::ios::binary | std::ios::trunc);
    if (!in || !out) return keys;
    out << in.rdbuf();
    out.close();
    if (in.bad() || !out) {
      fs::remove(db_path, ec);
      return keys;
    }
  }
  sqlite3* db = nullptr;
  bool ok = sqlite3_open_v2(PathToUtf8(db_path).c_str(), &db, SQLITE_OPEN_READONLY, nullptr) == SQLITE_OK;
  sqlite3_stmt* stmt = nullptr;
  if (ok) ok = sqlite3_prepare_v2(db, "SELECT storage_key FROM buckets", -1, &stmt, nullptr) == SQLITE_OK;
  if (ok) {
    int rc = SQLITE_ROW;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
      const unsigned char* text = sqlite3_column_text(stmt, 0);
      const int size = sqlite3_column_bytes(stmt, 0);
      if (text) AddKey(std::string_view(reinterpret_cast<const char*>(text), static_cast<size_t>(size)), &keys);
    }
    ok = rc == SQLITE_DONE;
  }
  sqlite3_finalize(stmt);
  sqlite3_close(db);
  keys.readable = ok;
  if (!scratch.empty()) fs::remove(db_path, ec);
  return keys;
}

std::set<std::string> CollectWebStorageKeys(const fs::path& profile, const fs::path& scratch, bool* complete) {
  std::set<std::string> all;
  bool readable = true;
  for (const StoreKeys& keys : {LocalStorageKeys(profile), ServiceWorkerKeys(profile), FileSystemKeys(profile),
                                IndexedDbKeys(profile), QuotaKeys(profile, scratch)}) {
    all.insert(keys.web.begin(), keys.web.end());
    readable = readable && keys.readable;
  }
  if (complete) *complete = readable;
  return all;
}

const std::vector<std::string_view>& SiteDataFiles() {
  static const std::vector<std::string_view> names = {
      "Session Storage",
      "Platform Notifications",
      "CdmStorage.db",
      "databases",
  };
  return names;
}

const std::vector<std::string_view>& SharedSiteDataStores() {
  static const std::vector<std::string_view> names = {
      "Local Storage",
      "WebStorage",
      "Service Worker",
      "File System",
  };
  return names;
}

SiteDataRemoval RemoveSiteData(const fs::path& profile) {
  SiteDataRemoval result;
  if (profile.empty()) return result;
  for (std::string_view name : SiteDataFiles()) {
    result.all_gone = RemoveEntry(profile / PathFromUtf8(name), &result.removed) && result.all_gone;
  }
  // IndexedDB: one folder (or two: .leveldb and .blob) per site.
  {
    const fs::path dir = profile / "IndexedDB";
    std::error_code ec;
    std::vector<fs::path> doomed;
    if (fs::is_directory(fs::symlink_status(dir, ec))) {
      for (const auto& entry : fs::directory_iterator(dir, ec)) {
        std::string name = PathToUtf8(entry.path().filename());
        if (!OriginFromIdentifier(name.substr(0, name.find(".indexeddb"))).empty()) doomed.push_back(entry.path());
      }
    }
    for (const fs::path& p : doomed) result.all_gone = RemoveEntry(p, &result.removed) && result.all_gone;
  }
  // The storage buckets: every IndexedDB / Cache Storage / service worker /
  // File System user. Websites only: those three stores may go whole.
  const StoreKeys quota = QuotaKeys(profile, {});
  const bool buckets_web_only = quota.readable && !quota.other;
  auto shared = [&](std::string_view name, const StoreKeys& keys, bool also_buckets) {
    const fs::path path = profile / PathFromUtf8(name);
    if (!Exists(path)) return;
    if (keys.readable && !keys.other && (!also_buckets || buckets_web_only)) {
      result.all_gone = RemoveEntry(path, &result.removed) && result.all_gone;
    } else {
      result.kept.emplace_back(name);
    }
  };
  shared("Local Storage", LocalStorageKeys(profile), false);
  shared("Service Worker", ServiceWorkerKeys(profile), true);
  shared("File System", FileSystemKeys(profile), true);
  shared("WebStorage", quota, true);
  return result;
}

const std::vector<std::string_view>& VisitRecordPrefs() {
  static const std::vector<std::string_view> names = {
      "profile.content_settings.exceptions.site_engagement",
      "profile.content_settings.exceptions.media_engagement",
      "profile.content_settings.exceptions.important_site_info",
      "profile.content_settings.exceptions.app_banner",
      "profile.content_settings.exceptions.formfill_metadata",
      "profile.content_settings.exceptions.intent_picker_auto_display",
      "profile.content_settings.exceptions.notification_interactions",
      "profile.content_settings.exceptions.file_system_last_picked_directory",
      "profile.content_settings.exceptions.subresource_filter_data",
  };
  return names;
}

const std::vector<std::string_view>& SiteStatePrefs() {
  static const std::vector<std::string_view> names = {
      "profile.content_settings.exceptions.client_hints",
      "profile.content_settings.exceptions.reduced_accept_language",
  };
  return names;
}

}  // namespace veyra::sitedata
