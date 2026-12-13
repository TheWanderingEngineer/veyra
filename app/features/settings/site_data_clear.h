// The live part of a "Cookies" clear (PRIV-022 follow-up, privacy audit P4):
// Chromium clears every kind of site data (Local Storage, IndexedDB, Cache
// Storage, service workers, File System, ...) of each listed site through the
// DevTools protocol (Storage.clearDataForOrigin / clearDataForStorageKey with
// storageTypes "all"; app/services/sitedata/site_storage.h has the list and
// why). The calls go to one browser: the Settings page that asked (DevTools
// then stays attached to that page until it closes, which only turns off the
// "page isn't responding" notice for it; web tabs get no DevTools client).
// Chromium updates open pages of those sites itself: their localStorage reads
// empty, open IndexedDB connections are closed (the page gets a "close"
// event), caches are gone and service workers are unregistered (a controlled
// page keeps its worker until it is reloaded). Pages do not crash.
// UI thread.

#pragma once

#include <functional>
#include <string>
#include <vector>

#include "include/cef_browser.h"

namespace veyra {

// Clears the data of every normalized storage key in |keys| on |browser|'s
// storage partition, a few calls at a time. |done| (UI thread, once) gets how
// many calls succeeded and how many failed or were not answered within the
// time limit (30 s in all; calls still running then finish on their own).
void ClearSiteStorage(CefRefPtr<CefBrowser> browser, std::vector<std::string> keys,
                      std::function<void(int cleared, int failed)> done);

}  // namespace veyra
