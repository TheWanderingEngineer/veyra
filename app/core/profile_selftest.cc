// --veyra-profile-test: the end-to-end profile isolation check (a
// VeyraWindow member, kept out of veyra_window.cc).

#include <cstdio>
#include <filesystem>
#include <random>
#include <string>
#include <system_error>

#include "app/core/private_browsing.h"
#include "app/core/profile_hub.h"
#include "app/core/test_fixtures.h"
#include "app/core/ui_scheme.h"
#include "app/core/veyra_app.h"
#include "app/core/veyra_window.h"
#include "app/services/crypto/crypto.h"
#include "app/services/util/utf8_path.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_cookie.h"
#include "include/cef_request_context.h"
#include "include/wrapper/cef_closure_task.h"

namespace veyra {

// --veyra-profile-test (PRF-001, PRF-007)
//
// From the first (Default) window: create profile B, open a window in it on
// a page under a unique token, set a cookie and a pref there, then check that
// B has its own request context and directory, that the Default profile's
// cookie store, history and prefs do not see B's data, that B's Veyra
// databases live in B's directory, that closing B's last window unloads it,
// and that deleting B removes its directory and its password vault key from
// the OS keystore (the Default profile's stays). "PROFILETEST RESULT PASS|FAIL"
// in the debug log; the process exits with 0 only on pass.

namespace {

struct ProfileTestState {
  std::string token;
  int64_t b_id = 0;
  std::string b_dir;
  bool ok = true;
  int polls = 0;
  bool cookie_in_a = false;
  bool cookie_in_b = false;
  std::string history_a;  // history.search replies (JSON).
  std::string history_b;
};

ProfileTestState& ProfileTest() {
  static ProfileTestState state;
  return state;
}

// Whether the OS keystore holds the password vault key of the profile in |dir|
// (app/features/passwords; the secret itself is wiped right away).
bool VaultKeyExists(const std::string& dir) {
  std::optional<crypto::Bytes> key = crypto::KeystoreGet("passwords.vault." + dir);
  if (!key) return false;
  crypto::Wipe(*key);
  return true;
}

void ProfileTestCheck(const char* what, bool ok, const std::string& detail = {}) {
  LOG(WARNING) << "PROFILETEST " << what << (ok ? " PASS" : " FAIL")
               << (detail.empty() ? "" : " ") << detail;
  if (!ok) ProfileTest().ok = false;
}

class ProfileTestCookieVisitor : public CefCookieVisitor {
 public:
  explicit ProfileTestCookieVisitor(bool* found) : found_(found) {}
  bool Visit(const CefCookie& cookie, int, int, bool&) override {
    if (CefString(&cookie.name).ToString().find(ProfileTest().token) !=
        std::string::npos) {
      *found_ = true;
    }
    return true;
  }

 private:
  bool* found_;
  IMPLEMENT_REFCOUNTING(ProfileTestCookieVisitor);
};

// Captures a feature's bridge reply.
class CaptureCallback : public CefMessageRouterBrowserSide::Callback {
 public:
  explicit CaptureCallback(std::string* out) : out_(out) {}
  void Success(const CefString& response) override { *out_ = response.ToString(); }
  void Success(const void* data, size_t size) override {
    out_->assign(static_cast<const char*>(data), size);
  }
  void Failure(int error_code, const CefString& error_message) override {
    *out_ = "ERROR " + std::to_string(error_code) + " " + error_message.ToString();
  }

 private:
  std::string* out_;
  IMPLEMENT_REFCOUNTING(CaptureCallback);
};

void SearchHistory(BrowserProfile* profile, const std::string& query,
                   std::string* out) {
  *out = "ERROR no history feature";
  if (!profile || !profile->loaded()) return;
  Feature* history = profile->features().FindForCommand("history.search");
  if (!history) return;
  BridgeRequest req;
  req.cmd = "history.search";
  req.args = CefDictionaryValue::Create();
  req.args->SetString("query", query);
  req.page_host = kUiHost;
  history->HandleCommand(req, new CaptureCallback(out));
}

bool PathExists(const std::string& path) {
  std::error_code ec;
  return std::filesystem::exists(veyra::PathFromUtf8(path), ec);
}

}  // namespace

void VeyraWindow::RunProfileTestStep(int step) {
  if (!window_ || closing_) return;
  ProfileTestState& t = ProfileTest();
  ProfileHub& hub = ProfileHub::Get();
  auto next = [this](int s, int delay_ms) {
    CefPostDelayedTask(TID_UI,
                       base::BindOnce(&VeyraWindow::RunProfileTestStep,
                                      CefRefPtr<VeyraWindow>(this), s),
                       delay_ms);
  };
  auto b_window = [&t, &hub]() -> VeyraWindow* {
    return t.b_id ? NormalWindowOf(hub.Find(t.b_id)) : nullptr;
  };
  // Loopback fixture page (TST-004); the response also sets a cookie through
  // the network stack (Set-Cookie) in B's cookie store.
  auto test_url = [&t]() {
    return test_fixtures::BaseUrl() + "/page?title=ProfileTest&veyra_profile_test=" + t.token +
           "&cookie=vpfnet_" + t.token;
  };
  BrowserProfile* b = t.b_id ? hub.Find(t.b_id) : nullptr;

  switch (step) {
    case 0: {  // Create profile B and open a window in it.
      if (test_fixtures::BaseUrl().empty() && ++t.polls < 40) {
        next(0, 250);  // The fixture server starts with the app.
        return;
      }
      ProfileTestCheck("fixture-server", !test_fixtures::BaseUrl().empty(),
                       test_fixtures::BaseUrl());
      t.polls = 0;
      std::mt19937_64 rng(std::random_device{}());
      char buf[24];
      snprintf(buf, sizeof(buf), "vpf%016llx", static_cast<unsigned long long>(rng()));
      t.token = buf;
      ProfileTestCheck("starts-in-default", profile_->is_default() && !request_context_);
      profiles::Profile created;
      const profiles::Error error = hub.store().Create(
          "Profile Test B", "", "", 0,
          [](const std::string& dir) {
            return PathExists(ProfileHub::Get().root() + "/" + dir);
          },
          &created);
      ProfileTestCheck("create-profile", error == profiles::Error::kNone,
                       "dir=" + created.dir);
      if (error != profiles::Error::kNone) {
        next(9, 0);
        return;
      }
      t.b_id = created.id;
      t.b_dir = created.dir;
      hub.NotifyChanged();
      const std::string title = window_->GetTitle().ToString();
      ProfileTestCheck("title-names-profile",
                       title.size() > 10 && title.substr(title.size() - 10) == " - Default",
                       title);
      VeyraWindow::Create({test_url()}, 0, false, t.b_id);
      next(1, 1500);
      return;
    }
    case 1: {  // Wait for B's page, then write a cookie and a pref in B.
      VeyraWindow* bw = b_window();
      Tab* tab = bw ? bw->ActiveTab() : nullptr;
      const std::string fixture = test_fixtures::BaseUrl();
      const bool loaded = tab && tab->browser && !tab->loading && !fixture.empty() &&
                          tab->url.rfind(fixture + "/", 0) == 0;
      if (!loaded) {
        if (++t.polls > 60) {
          ProfileTestCheck("b-page-load", false, "the fixture page did not load");
          next(3, 0);
        } else {
          next(1, 500);
        }
        return;
      }
      ProfileTestCheck("b-page-load", true);
      CefRefPtr<CefRequestContext> global = CefRequestContext::GetGlobalContext();
      CefRefPtr<CefRequestContext> tab_ctx = tab->browser->GetHost()->GetRequestContext();
      ProfileTestCheck("b-own-context",
                       b && b->loaded() && b->context() && !b->context()->IsGlobal() &&
                           bw->request_context_ && bw->request_context_->IsSame(b->context()) &&
                           tab_ctx->IsSharingWith(b->context()) &&
                           !tab_ctx->IsSharingWith(global));
      const std::filesystem::path expected =
          veyra::PathFromUtf8(hub.root()) / veyra::PathFromUtf8(t.b_dir);
      std::error_code ec;
      ProfileTestCheck("b-cache-path",
                       b && b->context() &&
                           std::filesystem::equivalent(
                               veyra::PathFromUtf8(b->context()->GetCachePath().ToString()),
                               expected, ec),
                       b && b->context() ? b->context()->GetCachePath().ToString()
                                         : std::string());
      ProfileTestCheck("b-tab-info-not-private", !bw->MakeTabInfo(*tab).is_private);
      tab->browser->GetMainFrame()->ExecuteJavaScript(
          "document.cookie='vpft_" + t.token + "=1; max-age=86400; path=/';"
          "document.title='vpft-done';",
          tab->url, 0);
      // Prefs and search engine are per profile.
      b->prefs().Set("search.engine", std::string("duckduckgo"));
      ProfileTestCheck("prefs-isolated",
                       b->prefs().GetString("search.engine") == "duckduckgo" &&
                           profile_->prefs().GetString("search.engine") != "duckduckgo");
      const std::string in_b = bw->Resolve("two words");
      const std::string in_a = Resolve("two words");
      ProfileTestCheck("search-engine-per-window",
                       in_b.find("duckduckgo.com") != std::string::npos &&
                           in_a.find("duckduckgo.com") == std::string::npos,
                       in_b + " | " + in_a);
      next(2, 3000);
      return;
    }
    case 2: {  // Ask both profiles for the cookie and the visit.
      if (b && b->context()) {
        b->context()->GetCookieManager(nullptr)->VisitAllCookies(
            new ProfileTestCookieVisitor(&t.cookie_in_b));
      }
      CefRequestContext::GetGlobalContext()->GetCookieManager(nullptr)->VisitAllCookies(
          new ProfileTestCookieVisitor(&t.cookie_in_a));
      SearchHistory(b, t.token, &t.history_b);
      SearchHistory(profile_, t.token, &t.history_a);
      next(3, 2500);
      return;
    }
    case 3: {  // Isolation checks, then close B's window.
      ProfileTestCheck("cookie-in-b", t.cookie_in_b);
      ProfileTestCheck("cookie-not-in-default", !t.cookie_in_a);
      ProfileTestCheck("history-in-b", t.history_b.find(t.token) != std::string::npos,
                       t.history_b.substr(0, 160));
      ProfileTestCheck("history-not-in-default",
                       t.history_a.rfind("{", 0) == 0 &&
                           t.history_a.find(t.token) == std::string::npos,
                       t.history_a.substr(0, 160));
      const std::string b_data = hub.root() + "/" + t.b_dir + "/Veyra";
      for (const char* db : {"history.db", "prefs.db", "session.db", "bookmarks.db"}) {
        ProfileTestCheck((std::string("b-db-") + db).c_str(), PathExists(b_data + "/" + db));
      }
      // B's password vault key: created in the OS keystore when B's vault first opened.
      ProfileTestCheck("b-vault-key-in-keystore", VaultKeyExists(t.b_dir),
                       "passwords.vault." + t.b_dir);
      const std::string a_data = profile_->data_dir();
      for (const char* db : {"history.db", "session.db"}) {
        const std::string path = a_data + "/" + db;
        ProfileTestCheck((std::string("default-db-clean-") + db).c_str(),
                         PathExists(path) &&
                             !FileContainsToken(veyra::PathFromUtf8(path), t.token) &&
                             !FileContainsToken(veyra::PathFromUtf8(path + "-wal"), t.token));
      }
      if (VeyraWindow* bw = b_window()) {
        LOG(WARNING) << "PROFILETEST closing profile B's window";
        bw->window_->Close();
      }
      next(4, 5000);
      return;
    }
    case 4: {  // B unloaded with its data written; then delete it (PRF-007).
      ProfileTestCheck("b-unloaded", b && !b->loaded() && !b->context() &&
                                         b->window_count() == 0);
      const std::string history = hub.root() + "/" + t.b_dir + "/Veyra/history.db";
      ProfileTestCheck("b-history-on-disk",
                       FileContainsToken(veyra::PathFromUtf8(history), t.token) ||
                           FileContainsToken(veyra::PathFromUtf8(history + "-wal"), t.token));
      ProfileTestCheck("default-still-loaded", profile_->loaded());
      std::string error;
      ProfileTestCheck("delete-profile", hub.DeleteProfile(t.b_id, &error), error);
      ProfileTestCheck("default-not-deletable",
                       !hub.DeleteProfile(profiles::kDefaultProfileId, &error));
      t.polls = 0;
      next(5, 3000);
      return;
    }
    case 5: {  // The directory goes away (retried while Chromium holds files).
      const bool gone = !PathExists(hub.root() + "/" + t.b_dir);
      const bool key_gone = !VaultKeyExists(t.b_dir);
      if ((!gone || !key_gone) && ++t.polls < 20) {
        next(5, 1500);
        return;
      }
      ProfileTestCheck("b-directory-removed", gone, t.b_dir);
      // PRF-007: the vault key goes with the profile; the Default profile's stays.
      ProfileTestCheck("b-vault-key-removed", key_gone, "passwords.vault." + t.b_dir);
      ProfileTestCheck("default-vault-key-kept", VaultKeyExists("Default"));
      ProfileTestCheck("b-removed-from-list", !hub.store().Find(t.b_id));
      next(9, 0);
      return;
    }
    case 9:
    default:
      LOG(WARNING) << "PROFILETEST RESULT " << (t.ok ? "PASS" : "FAIL");
      SetBrowserExitCode(t.ok ? 0 : 1);
      window_->Close();
      return;
  }
}

}  // namespace veyra
