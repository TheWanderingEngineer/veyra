// Site storage of a Chromium profile: which sites have data where, and what a
// "Cookies" clear removes (PRIV-022 follow-up, privacy audit P4). CEF-free,
// unit tested in tests/unit/site_storage_test.cc.
//
// Chromium 158 keeps what sites store (Local Storage, Session Storage,
// IndexedDB, Cache Storage, service workers, File System / OPFS, storage
// buckets, media licenses, notifications of service workers) in the profile
// folder. CEF has no API to clear it, and the DevTools protocol clears only
// one site (storage key) per call and cannot list them (Storage.
// clearDataForOrigin / clearDataForStorageKey; there is no enumeration in
// 158). So Veyra:
//   1. now (live): lists the sites from the stores' own indexes on disk
//      (CollectWebStorageKeys: read-only) plus the open tabs, and has Chromium
//      clear each one through DevTools (app/features/settings/
//      site_data_clear.h). Chromium updates open pages itself.
//   2. at the next start, before Chromium opens the profile (RemoveSiteData):
//      removes what is left of the stores that hold nothing but website data.
//      Stores that also hold Veyra's own pages' data (veyra://) or
//      extensions' data are kept whole: their website entries were cleared in
//      step 1. Never touched: Veyra's folder, cookies (cleared live), Login
//      Data, Web Data, Bookmarks, Preferences, Extensions and their settings
//      ("Local Extension Settings", "Extension State", ...), caches.

#pragma once

#include <filesystem>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace veyra::sitedata {

// The origin part of a serialized storage key: "https://a.com/^0https://b.com"
// (a frame of a.com under b.com) -> "https://a.com"; "https://a.com/" and
// "https://a.com" (Local Storage's first-party form) -> "https://a.com".
std::string_view StorageKeyOrigin(std::string_view key);

// A website's origin: http:// or https://. Not veyra:// (Veyra's own pages),
// chrome-extension://, chrome://, file:// or opaque origins.
bool IsWebOrigin(std::string_view origin);

// The key belongs to a website (its origin is one; the top-level site of a
// partitioned key does not matter).
bool IsWebStorageKey(std::string_view key);

// The one form Veyra uses: a first-party key as its origin
// ("https://a.com"), a partitioned key as Chromium serializes it.
std::string NormalizeStorageKey(std::string_view key);

// Chromium's origin identifier (folder names in IndexedDB, File System):
// "https_example.com_0" -> "https://example.com" (port 0: the default),
// "http_127.0.0.1_8080" -> "http://127.0.0.1:8080". Empty unless http(s).
std::string OriginFromIdentifier(std::string_view id);

// The website origin of a (canonical) page URL: "https://a.com:8443/x?y" ->
// "https://a.com:8443"; empty unless http(s).
std::string WebOriginOfUrl(std::string_view url);

// The DevTools call that clears every kind of data of one normalized key:
// Storage.clearDataForOrigin {origin} for a first-party key,
// Storage.clearDataForStorageKey {storageKey} for a partitioned one; both
// with storageTypes "all".
struct ClearCall {
  std::string method;
  std::string param;  // "origin" or "storageKey"
  std::string value;
};
ClearCall ClearCallFor(std::string_view normalized_key);

// The sites one store has data for.
struct StoreKeys {
  std::set<std::string> web;  // Normalized website keys.
  bool other = false;         // Also data of Veyra's pages, extensions, ...
  bool readable = false;      // The index could be read completely.
};

// From a store's raw index keys (LevelDB keys, see leveldb_keys.h).
//   Local Storage: "META:<key>", "METAACCESS:<key>", "_<key>\0<name>".
void AddLocalStorageKeys(const std::vector<std::string>& raw, StoreKeys* out);
//   Service Worker/Database: "INITDATA_UNIQUE_ORIGIN:<key>", "REG:<key>\0<id>".
void AddServiceWorkerKeys(const std::vector<std::string>& raw, StoreKeys* out);
//   File System/Origins: "ORIGIN:<origin identifier>".
void AddFileSystemKeys(const std::vector<std::string>& raw, StoreKeys* out);

// The stores of |profile| (Chromium's profile folder). A missing store is
// readable and empty.
StoreKeys LocalStorageKeys(const std::filesystem::path& profile);
StoreKeys ServiceWorkerKeys(const std::filesystem::path& profile);
StoreKeys FileSystemKeys(const std::filesystem::path& profile);
// First-party IndexedDB folders ("IndexedDB/<identifier>.indexeddb.leveldb").
StoreKeys IndexedDbKeys(const std::filesystem::path& profile);
// The storage buckets database (WebStorage/QuotaManager: every IndexedDB,
// Cache Storage, service worker and File System user, partitioned ones
// included). While Chromium runs, pass a |scratch| folder: the database is
// copied there and the copy is read (Chromium holds it locked); empty
// |scratch|: read in place, read-only (before Chromium starts).
StoreKeys QuotaKeys(const std::filesystem::path& profile, const std::filesystem::path& scratch);

// Live clear: every website key of the stores above (|scratch| as for
// QuotaKeys; its copy is removed). |complete| is false if a store could not
// be read completely (the next start still removes what is left).
std::set<std::string> CollectWebStorageKeys(const std::filesystem::path& profile,
                                            const std::filesystem::path& scratch, bool* complete);

// Removed whole at the next start (folder or file; SQLite side files too):
// they hold website data only.
//   "Session Storage": sessionStorage of the last run's tabs; Veyra never
//     restores Chromium's sessions, so nothing reads it again.
//   "Platform Notifications": notifications shown by service workers.
//   "CdmStorage.db": media licenses (DRM) sites stored.
//   "databases": Web SQL (removed from the web; old data).
const std::vector<std::string_view>& SiteDataFiles();

// Stores shared with Veyra's pages or extensions, removed whole at the next
// start only when they hold website data alone (RemoveSiteData):
//   "Local Storage" (veyra:// pages keep small settings there),
//   "WebStorage" (storage buckets), "Service Worker" (registrations, scripts,
//   Cache Storage; Chromium registers extensions' workers again when they
//   are missing), "File System" (File System API and OPFS).
const std::vector<std::string_view>& SharedSiteDataStores();

// What RemoveSiteData did.
struct SiteDataRemoval {
  int removed = 0;                // Files or folders removed.
  bool all_gone = true;           // Nothing it meant to remove is left.
  std::vector<std::string> kept;  // Shared stores kept (see above).
};

// The next-start part of a "Cookies" clear, while Chromium does not have
// |profile| open: SiteDataFiles(); the IndexedDB folders of websites; each of
// SharedSiteDataStores() that holds website data only (its index read
// completely; for WebStorage, Service Worker and File System also the storage
// buckets: no bucket of a non-website). Never follows a link out of the
// profile.
SiteDataRemoval RemoveSiteData(const std::filesystem::path& profile);

// Per-site records in Chromium's profile Preferences
// ("profile.content_settings.exceptions.<name>").
// Visit records, cleared with History (whatever the time range: they hold
// one entry per site, not per visit): site and media engagement scores (a
// list of visited sites with visit counts and times), the "important sites"
// derived from them, install-banner, form-fill, intent-picker, notification
// interaction, last picked folder and ad-filter activation records.
const std::vector<std::string_view>& VisitRecordPrefs();
// What sites asked Veyra to send them, cleared with Cookies (site state like
// cookies): accepted client hints and the reduced Accept-Language.
const std::vector<std::string_view>& SiteStatePrefs();

}  // namespace veyra::sitedata
