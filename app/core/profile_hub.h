// Profiles at runtime (PRF-001..004, PRF-007, ARC-008; docs/adr/0011-profiles.md).
//
// The process-wide profile list lives in profiles::ProfileStore
// (<root>/Veyra/profiles.db). Each profile has a BrowserProfile here; while
// it has windows it is "loaded":
//   - its own CefRequestContext (the global context for the Default profile;
//     <root>/<dir> as cache_path for the others) with the veyra:// scheme
//     handlers registered and Chromium's history switched off;
//   - its own prefs store (<profile>/Veyra/prefs.db);
//   - its own FeatureRegistry (one instance of every feature) and its own
//     FeatureHost, scoped to the profile's windows.
// A profile is loaded when its first window is created and unloaded (its
// features shut down, its prefs flushed, its context released) when its last
// window closes, so everything is written before CEF shuts down.
//
// Private windows are off-the-record windows of the Default (global)
// context (veyra_window.cc); for features they belong to the profile they
// were opened from.
//
// UI thread only.

#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "app/features/feature.h"
#include "app/services/prefs/prefs.h"
#include "app/services/profiles/profile_store.h"
#include "include/base/cef_build.h"
#include "include/cef_request_context.h"
#include "include/wrapper/cef_message_router.h"

namespace veyra {

// ARC-021: Chrome-style CEF runs Chromium's own history service. Veyra's
// history feature is the only history store, so Chromium's is switched off
// (same as the SavingBrowserHistoryDisabled policy), and the network action
// predictor, which records typed URLs, too. Called for every profile context
// once it is initialized.
void DisableChromiumHistory(CefRefPtr<CefRequestContext> context);

class BrowserProfile {
 public:
  explicit BrowserProfile(int64_t id) : id_(id) {}
  BrowserProfile(const BrowserProfile&) = delete;
  BrowserProfile& operator=(const BrowserProfile&) = delete;

  int64_t id() const { return id_; }
  bool is_default() const { return id_ == profiles::kDefaultProfileId; }
  bool loaded() const { return loaded_; }
  // The stored entry (name, color, ...); null once the profile was deleted.
  const profiles::Profile* entry() const;

  // The profile's request context (valid while loaded).
  CefRefPtr<CefRequestContext> context() const { return context_; }
  // What tab browsers are created with: null for the Default profile (the
  // global context, exactly as before profiles), else context().
  CefRefPtr<CefRequestContext> tab_context() const {
    return is_default() ? nullptr : context_;
  }
  // Absolute profile directory (Chromium's) and <dir>/Veyra (Veyra's DBs).
  const std::string& cache_path() const { return cache_path_; }
  std::string data_dir() const;

  prefs::Prefs& prefs() { return *prefs_; }
  FeatureRegistry& features() { return *features_; }
  FeatureHost& host() { return *host_; }

  // Address-bar search: default template and keywords (OMN-005, OMN-006).
  const SearchSettings& search() const { return search_; }
  const std::string& search_template() const { return search_.default_template; }
  void set_search_template(std::string t) { search_.default_template = std::move(t); }
  // One source's keywords ("engines" first, then the others by name).
  void set_search_keywords(const std::string& source, std::vector<SearchKeyword> keywords);
  // The bookmarks bar's items (FeatureHost::SetBookmarksBar, TB-004).
  const std::vector<bookmarks_bar::Item>& bookmarks_bar() const { return bookmarks_bar_; }
  void set_bookmarks_bar(std::vector<bookmarks_bar::Item> items) { bookmarks_bar_ = std::move(items); }

  // Windows of this profile (created or being created), private included.
  int window_count() const { return window_count_; }
  int normal_window_count() const { return normal_window_count_; }
  bool pending_delete() const { return pending_delete_; }

 private:
  friend class ProfileHub;

  const int64_t id_;
  bool loaded_ = false;
  bool pending_delete_ = false;
  std::string dir_;
  std::string cache_path_;
  CefRefPtr<CefRequestContext> context_;
  std::unique_ptr<prefs::Prefs> prefs_ = std::make_unique<prefs::Prefs>();
  std::unique_ptr<FeatureRegistry> features_ = std::make_unique<FeatureRegistry>();
  std::unique_ptr<FeatureHost> host_;
  SearchSettings search_;
  std::map<std::string, std::vector<SearchKeyword>> keyword_sources_;
  std::vector<bookmarks_bar::Item> bookmarks_bar_;
  int window_count_ = 0;
  int normal_window_count_ = 0;
};

class ProfileHub {
 public:
  static ProfileHub& Get();

  // Loads the profile list from <root>/Veyra/profiles.db (|root| = CEF's
  // root_cache_path) and removes directories of deleted profiles.
  void Init(const std::string& root);
  // Unloads every profile and closes the store (app quit, before CEF stops).
  void Shutdown();

  profiles::ProfileStore& store() { return store_; }
  const std::string& root() const { return root_; }
  bool initialized() const { return initialized_; }

  // The runtime object of a stored profile (null if it does not exist or
  // was deleted). Objects are never destroyed before exit, so pointers stay
  // valid (a deleted profile's object is just never loaded again).
  BrowserProfile* Find(int64_t id);
  BrowserProfile* Default() { return Find(profiles::kDefaultProfileId); }
  // Loads the profile if needed (context, prefs, features started).
  BrowserProfile* EnsureLoaded(int64_t id);
  // The loaded profile whose context is (or shares storage with) |context|;
  // the Default profile for the global context; null for private contexts.
  BrowserProfile* ForContext(CefRefPtr<CefRequestContext> context);
  void ForEachLoaded(const std::function<void(BrowserProfile&)>& fn);

  // Window accounting (VeyraWindow constructor / OnWindowDestroyed).
  void OnWindowOpened(BrowserProfile* profile, bool is_private);
  // Returns true if it was the profile's last window. |app_last|: it was the
  // last window of the app (the profile stays recorded as open at exit).
  bool OnWindowClosed(BrowserProfile* profile, bool is_private, bool app_last);
  // After the features saw the last window close.
  void Unload(BrowserProfile* profile);
  // Windows of every profile, created or being created.
  int TotalWindowCount() const;

  // The app is quitting (main menu Exit, macOS Quit): every profile with
  // normal windows is recorded as open at exit, and features are told.
  void OnQuitRequested();
  bool quitting() const { return quitting_; }
  // SES-001: the OS ends the user session (platform::WatchSessionEnd):
  // OnQuitRequested(), then every loaded feature saves synchronously
  // (Feature::OnSessionEnding) while the windows are still open.
  void OnSessionEnding();

  // macOS only ("Keep Veyra running when its last window closes", Settings >
  // On startup; off by default): the app stays running without a window
  // until Quit. Elsewhere always false: the last window closing quits.
#if defined(OS_MAC)
  static constexpr bool kKeepRunningSupported = true;
#else
  static constexpr bool kKeepRunningSupported = false;
#endif
  bool KeepRunningWithoutWindows() const {
    return kKeepRunningSupported && store_.keep_running_without_windows();
  }

  // Opens the profile: focuses its most recently active window, else loads
  // it and lets its features restore its windows (else one new tab page).
  void OpenProfile(int64_t id);
  // Opens the startup window(s) of |id|. |explicit_start|: test/start-page
  // runs skip session restore; |is_private| opens a private window.
  void OpenStartupWindows(int64_t id, bool explicit_start, bool is_private);

  // "profiles.*" bridge commands (docs/bridge/profiles.md). |caller| is the
  // calling window's profile (null for the startup picker). |after_open|
  // runs after a successful profiles.open (the picker closes itself).
  static bool AllowCommandFromPage(const std::string& page_host,
                                   const std::string& cmd);
  void HandleCommand(const std::string& cmd,
                     CefRefPtr<CefDictionaryValue> args,
                     BrowserProfile* caller,
                     BridgeCallback callback,
                     std::function<void()> after_open = nullptr);

  // {id, name, color, avatar} of |profile| for the sidebar state.
  CefRefPtr<CefDictionaryValue> StateFor(const BrowserProfile* profile);
  // Called after any change of the list: windows refresh title and state,
  // "profiles.changed" goes to every window and the picker.
  void NotifyChanged();

  // Delete a profile (PRF-007). Exposed for the profile self-test.
  bool DeleteProfile(int64_t id, std::string* error);
  // Removes <root>/<dir> on a file thread, retrying while files are locked.
  void RemoveDirectoryLater(const std::string& dir, int attempt);

 private:
  ProfileHub() = default;
  void UpdateOpenSet();
  CefRefPtr<CefDictionaryValue> ToValue(const profiles::Profile& p);

  bool initialized_ = false;
  bool quitting_ = false;
  std::string root_;
  profiles::ProfileStore store_;
  std::map<int64_t, std::unique_ptr<BrowserProfile>> profiles_;
  // Profile folders whose request context was created in this run: Chromium
  // may still hold their files after an unload, so a pending clear of their
  // host lists (profile_files.h) waits for the next start.
  std::vector<std::string> contexts_created_;
};

}  // namespace veyra
