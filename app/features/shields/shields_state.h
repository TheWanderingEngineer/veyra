// State a Shields feature instance shares between the UI thread and the IO
// thread (its CefResourceRequestHandler): the profile's current policy (an
// immutable snapshot swapped on every change), browser id -> tab mapping,
// per-tab blocked counters and pending redirect resources. Thread-safe.

#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "app/features/shields/core/site_policy.h"
#include "app/services/shields/engine.h"
#include "app/services/shields/filter_lists.h"

namespace veyra {

struct ShieldsPolicy {
  shields::Level global = shields::Level::kStandard;
  bool strip_params = true;
  bool gpc = true;
  std::shared_ptr<const shields::SiteSettings> normal;
  // Copy-on-write overlay for private windows (memory only, INC-001); null
  // until the first per-site change made in a private window.
  std::shared_ptr<const shields::SiteSettings> private_overlay;
  // SHLD-007: the profile's own rules (Settings > Shields > Custom rules and
  // the element picker's rules), without their +js lines; null if none.
  std::shared_ptr<const shields::Engine> custom;
  // Their @@ exceptions, plus rules matching every URL: a request it reports
  // as excepted is never blocked by the lists (null if none).
  std::shared_ptr<const shields::Engine> custom_allow;
  // Their +js lines (run in the renderer, untrusted scriptlets only).
  std::string custom_scriptlets;
  // Their $popup rules as document rules (pop-up guard; null if none).
  std::shared_ptr<const shields::Engine> custom_popup;
  // Sites where the pop-up guard is off (pref shields.popupAllow, SEC-023).
  std::shared_ptr<const std::set<std::string, std::less<>>> popup_allow;

  // PRIV-018: fingerprint protection (pref shields.fingerprinting) and the
  // sites excepted from it (pref shields.fingerprintAllow); null = none.
  bool fingerprinting = true;
  std::shared_ptr<const std::set<std::string, std::less<>>> fingerprint_allow;

  bool PopupsAllowed(std::string_view site_key) const {
    return popup_allow && !site_key.empty() && shields::HostMatches(*popup_allow, site_key);
  }
  // True if the site itself is excepted from fingerprint protection.
  bool FingerprintExcepted(std::string_view site_key) const {
    return fingerprint_allow && !site_key.empty() && shields::HostMatches(*fingerprint_allow, site_key);
  }

  const shields::SiteSettings& Sites(bool is_private) const {
    return is_private && private_overlay ? *private_overlay : *normal;
  }
  shields::Level LevelFor(std::string_view site_key, bool is_private) const {
    return shields::EffectiveLevel(global, Sites(is_private), site_key, is_private);
  }
};

class ShieldsState {
 public:
  ShieldsState();

  std::shared_ptr<const ShieldsPolicy> policy() const;
  void SetPolicy(std::shared_ptr<const ShieldsPolicy> policy);

  // ---- tabs (UI) ----
  void TrackTab(int browser_id, int tab_id, bool is_private);
  void ForgetBrowser(int browser_id);
  // A main-frame navigation committed (UI): resets the counter unless the IO
  // thread already did for this URL (back/forward cache restores have no
  // network request). Returns true if the counter was reset here.
  bool NoteCommittedNavigation(int browser_id, const std::string& url);

  // ---- IO ----
  std::optional<bool> KnownPrivate(int browser_id) const;
  void SetPrivate(int browser_id, bool is_private);
  void ResetCount(int browser_id, const std::string& nav_url);
  void SetNavigationUrl(int browser_id, const std::string& nav_url);
  void Increment(int browser_id);

  int Count(int browser_id) const;

  // ---- pop-up guard (SEC-023; UI writes, IO reads) ----
  // A pop-up blocked in this tab: counts in Count() too.
  void IncrementPopups(int browser_id);
  int Popups(int browser_id) const;
  // Tab-unders (popup_guard.h IsTabUnder): navigations of the tab's page to
  // another site are suspicious until |until| (steady ms); |clicked_href| is
  // the link the user last clicked there.
  void ArmTabUnderGuard(int browser_id, int64_t until);
  void SetClickedHref(int browser_id, std::string href);
  void TabUnderGuard(int browser_id, int64_t* until, std::string* clicked_href) const;
  // Browser ids whose counter changed since the last call (UI flush).
  std::vector<int> TakeDirty();
  // Called once when the first change after a TakeDirty() happens (any thread).
  void SetDirtyCallback(std::function<void()> callback);

  // Redirect resources chosen in OnBeforeResourceLoad, served by
  // GetResourceHandler (keyed by CefRequest::GetIdentifier()).
  void PutRedirect(uint64_t request_id, std::string data_url);
  std::optional<std::string> TakeRedirect(uint64_t request_id);

 private:
  struct Tab {
    int tab_id = 0;
    int count = 0;
    int popups = 0;
    int64_t tabunder_until = 0;
    std::string clicked_href;
    int8_t is_private = -1;  // -1 unknown
    std::string nav_url;
  };
  void MarkDirtyLocked(int browser_id, std::function<void()>* to_call);

  mutable std::mutex mutex_;
  std::shared_ptr<const ShieldsPolicy> policy_;
  std::map<int, Tab> tabs_;
  std::set<int> dirty_;
  bool flush_pending_ = false;
  std::function<void()> dirty_callback_;
  std::deque<std::pair<uint64_t, std::string>> redirects_;
};

}  // namespace veyra
