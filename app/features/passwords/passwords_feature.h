// "passwords" feature: Veyra's built-in password manager (PWD-002..PWD-006), one instance per
// profile. Bridge commands and renderer messages: docs/bridge/passwords.md.
//
// Pieces:
//   - the vault, <profile>/Veyra/passwords.db on its own DbWorker (core/vault_store.h): secrets
//     sealed with the profile's vault key from the OS keystore ("passwords.vault.<profile dir>");
//   - capture: the renderer-side watch (password_renderer.h) reports typed credentials; the
//     browser decides from the frame it knows (origin from CefFrame::GetURL, the frame must be
//     the main frame or a same-site subframe, never a private tab) and, once the sign-in looks
//     successful (the page navigated away without coming back to a login form, or the password
//     field went away after an XHR sign-in), shows "Save password for example.com?" / "Update
//     password?" in the window's notice bar (Save / Never for this site / close = not now);
//   - fill: only after the user picked one login in the sidebar's account chooser, that one login
//     goes to the frame whose login field was focused last, after checking again that the frame's
//     current origin matches the login (origin_match.h: exact first, same-site shown with its host,
//     never an https login on an http page, never into a cross-site frame);
//   - identifier-first sign-ins (docs/bridge/passwords.md): the username typed on a username-only
//     step is kept per tab and site and attached to the password captured on the next step; a pick
//     there fills the username only and the password step that follows (same origin) after it; a
//     login saved without a username gets one ("Update ... with username ...?": a new entry);
//   - Settings > Passwords: list, search, reveal / copy / edit / export behind OS
//     re-authentication (os_auth.h, 60 s grace), delete with Undo, never-saved sites, weak and
//     reused passwords, CSV import / export (core/csv.h);
//   - sync: implements PasswordSyncSource (password_sync_source.h), registered under the
//     profile's directory name.
//
// Covers: PWD-002, PWD-003, PWD-004 (local side), PWD-005, PWD-006 (local checks), HIS-003
// (passwords category), PRF-007 (keystore item, with app/core/profile_hub.cc)

#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "app/features/feature.h"
#include "app/features/passwords/core/reauth_policy.h"
#include "app/features/passwords/core/vault_store.h"
#include "app/features/passwords/password_sync_source.h"
#include "app/services/db/db_worker.h"
#include "include/cef_browser.h"
#include "veyra_build_config.h"

namespace veyra {

class PasswordsFeature : public Feature, public passwords::PasswordSyncSource {
 public:
  PasswordsFeature();
  ~PasswordsFeature() override;

  std::string_view name() const override { return "passwords"; }
  void Start(FeatureHost& host) override;
  void Shutdown() override;

  void OnTabClosed(const TabInfo& info, bool window_closing) override;
  void OnTabNavigated(const TabInfo& info, NavigationKind kind) override;
  void OnFrameLoadStart(const TabInfo& info, CefRefPtr<CefFrame> frame) override;
  void OnTabTitleChanged(const TabInfo& info) override;
  bool OnFrameMessage(const TabInfo& info, CefRefPtr<CefFrame> frame,
                      CefRefPtr<CefProcessMessage> message) override;

  bool AllowCommandFromPage(std::string_view page_host, std::string_view cmd) const override;
  void HandleCommand(const BridgeRequest& request, BridgeCallback callback) override;

  // passwords::PasswordSyncSource (UI thread).
  void GetAll(std::function<void(std::vector<passwords::SyncedPassword>)> done) override;
  void ApplyFromSync(const passwords::SyncedPassword& entry, std::function<void(bool)> done) override;
  void SetLocalChangeObserver(std::function<void(const passwords::SyncedPassword&)> observer) override;

 private:
  using VaultStore = passwords::VaultStore;
  using VaultEntry = passwords::VaultEntry;

  // Credentials typed into a form of a tab, waiting for the sign-in to succeed.
  struct Pending {
    std::string origin;
    std::string username;
    std::string password;
    int64_t at_ms = 0;
    bool ready = false;       // Submitted, or the password field went away.
    bool navigated = false;   // The tab navigated since: wait for the new document's report.
    bool shadow = false;      // Typed into a login form inside a shadow root.
    bool scan_asked = false;  // The new document was asked to look through its shadow roots.
    int seq = 0;
  };
  struct TabState {
    CefRefPtr<CefBrowser> browser;
    // The frame whose login field was focused last, its origin then, and the field's role.
    std::string focus_frame;
    std::string focus_origin;
    std::string field = "none";
    // The sign-in step of that field's form: "identifier" (username only), "password" or "".
    std::string step;
    std::optional<Pending> pending;
    // Identifier-first sign-ins: the username typed (or picked) on the first step, its frame's
    // origin; attached to a password captured later in this tab on the same site.
    std::string hint_username;
    std::string hint_origin;
    int64_t hint_ms = 0;
    // The login the user picked on an identifier step (only its username was filled): filled into
    // the password step that follows in this tab at the same origin, once.
    std::string pick_id;
    std::string pick_origin;
    int64_t pick_ms = 0;
  };
  // The save / update question being shown.
  struct Offer {
    std::string origin;
    std::string username;
    std::string password;
    std::string update_id;  // Update this entry's password; empty: save a new one.
    // An entry of this origin saved without a username (same password): give it |username|.
    std::string rename_id;
  };
  // UI-thread state that posted tasks can reach after Shutdown.
  struct Shared {
    bool alive = false;
    PasswordsFeature* feature = nullptr;
  };

  void Post(std::function<void(VaultStore&)> task);
  void RefreshCache();
  void NotifyChanged();
  void NotifyLocal(const VaultEntry& entry);
  bool Ready() const;

  // Capture and the save prompt.
  void OnCapture(const TabInfo& info, CefRefPtr<CefFrame> frame, const std::string& origin,
                 CefRefPtr<CefListValue> args);
  void OnFocus(const TabInfo& info, CefRefPtr<CefFrame> frame, const std::string& origin,
               const std::string& role, const std::string& step);
  // The account the chooser of |tab|'s field at |origin| starts on: the login picked on the
  // identifier step, else the one whose username was typed there ("" when none).
  std::string PreselectFor(const TabState& st, const std::string& origin) const;
  void OnFormsReport(const TabInfo& info, CefRefPtr<CefFrame> frame, bool has_password, bool deep);
  void DecideLater(int tab_id, int seq, int64_t delay_ms);
  void Decide(int tab_id, int seq);
  void OfferToSave(Pending pending);
  void ShowOffer(Offer offer);
  void AcceptOffer();
  void NeverForOffer();
  void DropOffer();

  // Accounts a frame of |origin| may be offered (exact first).
  struct Account {
    std::string id;
    std::string username;
    std::string host;
    bool exact = false;
  };
  std::vector<Account> AccountsFor(const std::string& frame_origin) const;
  std::string FrameOriginForTab(int tab_id, const TabInfo* info) const;
  CefRefPtr<CefFrame> FocusedFrame(int tab_id, std::string* origin) const;
  CefRefPtr<CefBrowser> BrowserForRequest(const BridgeRequest& request) const;
  // Reads login |id| and sends it to the frame of |tab| whose login field was focused last, if that
  // frame still has |origin| and may receive it; the username alone for an identifier step.
  // |done|(0 | 404 | 409, the step the login went to).
  void SendLogin(int tab, const std::string& id, const std::string& origin,
                 std::function<void(int, bool)> done);

  // Runs |then| after the OS confirmed the user (or within the grace period: Settings "Ask again after", ended by
  // a screen lock or sleep); replies 401/409. |action| picks the prompt's text (core/reauth_policy.h).
  void WithReauth(BridgeCallback callback, passwords::ReauthAction action, std::function<void()> then);
  void CopyText(const std::string& text, bool sensitive);

  // Commands.
  void CmdStatus(BridgeCallback callback);
  void CmdList(BridgeCallback callback);
  void CmdReveal(const std::string& id, BridgeCallback callback);
  void CmdCopy(const std::string& id, bool password, BridgeCallback callback);
  void CmdAdd(const BridgeRequest& request, BridgeCallback callback);
  void CmdUpdate(const BridgeRequest& request, BridgeCallback callback);
  void CmdDelete(const std::string& id, BridgeCallback callback);
  void CmdUndoDelete(const std::string& id, BridgeCallback callback);
  void CmdImport(const BridgeRequest& request, BridgeCallback callback);
  void CmdExport(const BridgeRequest& request, BridgeCallback callback);
  void CmdClearAll(BridgeCallback callback);
  void CmdForTab(const BridgeRequest& request, BridgeCallback callback);
  void CmdFill(const BridgeRequest& request, BridgeCallback callback);
  void CmdFillGenerated(const BridgeRequest& request, BridgeCallback callback);
  CefRefPtr<CefDictionaryValue> StatusValue() const;

  FeatureHost* host_ = nullptr;
  std::shared_ptr<Shared> shared_;
  std::string profile_dir_;
  std::map<int, TabState> tabs_;
  std::vector<passwords::LoginRef> cache_;  // Live logins, clear columns only.
  int never_count_ = 0;
  VaultStore::State state_ = VaultStore::State::kUnavailable;
  bool unlocked_ = false;  // The first unlock attempt finished.
  std::optional<Offer> offer_;
  int offer_seq_ = 0;
  int pending_seq_ = 0;
  int64_t reauth_until_ms_ = 0;
  uint64_t reauth_epoch_ = 0;  // ReauthLockEpoch() when the grace began.
  bool reauth_running_ = false;
  std::function<void(const passwords::SyncedPassword&)> sync_observer_;
  // Database thread only.
  std::unique_ptr<VaultStore> store_;
  // Declared last so it is destroyed (joined) first.
  std::unique_ptr<db::DbWorker> worker_;

#if VEYRA_TEST_HOOKS
  // --veyra-passwords-test=<port> (passwords_selftest.cc).
  struct Test;
  std::shared_ptr<Test> test_;
  bool skip_reauth_ = false;
  // --veyra-reauth-test (OSM-004): the OS prompt is replaced by this answer ("ok", "cancel", "fail"; set with
  // passwords.testReauth) and counted, so the grace policy is tested end to end without a real prompt.
  bool reauth_test_ = false;
  std::string reauth_test_answer_ = "ok";
  int reauth_test_prompts_ = 0;
  std::string reauth_test_last_reason_;
  uint64_t reauth_test_epoch_ = 0;  // bumped by passwords.testReauth {lock: true}
  int test_refused_frame_messages_ = 0;  // From cross-site frames (OnFrameMessage).
  // Import / export use this file instead of the OS file dialog (set by the self-test).
  std::string test_dialog_path_;
  // An in-process stand-in for the OS clipboard (the owner's clipboard is never touched by an
  // automated run) and a shorter clear delay; CopyText's own scheduling stays as it is.
  std::function<uint64_t(const std::string&, bool)> test_copy_;
  std::function<void(uint64_t)> test_clear_;
  int64_t test_clear_ms_ = 0;
  void TestStart();
  void TestOnTitle(const TabInfo& info);
  void TestOnOffer();
  void TestFillAfterPick();
  void TestCsvAndMore();
  void TestDeleteUndo();
  void TestSettingsShots();
  void TestTwoStepStart();
  void TestTwoStep(const std::string& title);
  void TestTwoStepOffer(const std::string& phase);
  void TestFinish();
#endif
};

}  // namespace veyra
