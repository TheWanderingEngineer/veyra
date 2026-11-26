// --veyra-passwords-test=<port>[:chromium]: end-to-end check of the built-in password manager
// (PWD-002) in real tabs against the local fixture server of tests/passwords/passwords_e2e.ps1
// (http://127.0.0.1:<port> is the site under test, http://localhost:<port> another site). Test
// builds only; OS re-authentication is skipped while this switch is on (never the owner's real
// Windows prompt in an automated run).
//
//   0  Chromium's own password manager is off (credentials_enable_service false); the vault opened.
//   1  login form: the page fills in alice / a password, the test clicks "Sign in" (DevTools
//      input to the tab, not OS input); the form posts and navigates to a page without a login
//      form -> Veyra offers "Save the password for alice on 127.0.0.1:<port>?"; the test presses
//      Save (the notice action's code path). The vault lists the login; reveal returns the password.
//   2  revisit: a click into the username field -> the sidebar's account chooser data
//      (passwords.forTab) lists the login; picking it (passwords.fill, as the sidebar does) fills
//      both fields of the page.
//   3  the same form with a new password -> "Update the saved password ..." -> Update; reveal
//      returns the new one with the old one in the history.
//   4  a page with a login form in a cross-site iframe (localhost): the frame's watch reports to the
//      browser and is refused (counted), passwords.forTab shows no login field, passwords.fill
//      answers 409 and the frame stays empty.
// ":chromium" instead turns Chromium's password manager back on (credentials_enable_service
// true) and only runs step 1 without accepting, so the script can look for Chromium's own save
// bubble (a window screenshot) and rows in "Login Data".
// "PWDTEST RESULT PASS|FAIL" in the debug log; the browser quits itself.
//
// Covers: PWD-002, PWD-003 (vault round trip), PWD-007/010 (Chromium manager off only)

#include <string>

#include "app/features/passwords/core/origin_match.h"
#include "app/features/passwords/passwords_feature.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_command_line.h"
#include "include/cef_parser.h"
#include "include/cef_request_context.h"
#include "include/wrapper/cef_closure_task.h"

namespace veyra {

struct PasswordsFeature::Test {
  bool chromium = false;
  std::string a;  // http://127.0.0.1:<port>
  std::string b;  // http://localhost:<port>
  int tab_id = 0;
  std::string await;  // Title prefix awaited.
  std::string last_title;
  std::string entry_id;
  std::string offer_phase;  // "save" / "update": what the next offer must be.
  int polls = 0;
  bool ok = true;
  bool done = false;
};

namespace {

constexpr char kSwitch[] = "veyra-passwords-test";
constexpr char kSavePassword[] = "S3cret-Pass!x";
constexpr char kNewPassword[] = "N3w-Pass!word9";

void Later(std::function<void()> task, int64_t delay_ms) {
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::function<void()> t) { t(); }, std::move(task)),
                     delay_ms);
}

class TestCallback : public CefMessageRouterBrowserSide::Callback {
 public:
  using Done = std::function<void(bool, int, CefRefPtr<CefDictionaryValue>)>;
  explicit TestCallback(Done done) : done_(std::move(done)) {}
  void Success(const CefString& response) override {
    CefRefPtr<CefValue> v = CefParseJSON(response, JSON_PARSER_RFC);
    Finish(true, 200, v && v->GetType() == VTYPE_DICTIONARY ? v->GetDictionary() : CefDictionaryValue::Create());
  }
  void Success(const void* data, size_t size) override { Finish(false, 500, nullptr); }
  void Failure(int error_code, const CefString& error_message) override {
    Finish(false, error_code, nullptr);
  }

 private:
  void Finish(bool ok, int code, CefRefPtr<CefDictionaryValue> d) {
    if (!done_) return;
    Done done = std::move(done_);
    done_ = nullptr;
    Later([done, ok, code, d] { done(ok, code, d); }, 0);
  }
  Done done_;
  IMPLEMENT_REFCOUNTING(TestCallback);
};

std::string Str(CefRefPtr<CefDictionaryValue> d, const char* key) {
  return d && d->GetType(key) == VTYPE_STRING ? d->GetString(key).ToString() : std::string();
}

void Click(CefRefPtr<CefBrowser> browser, int x, int y) {
  if (!browser) return;
  browser->GetHost()->SetFocus(true);
  // The test window may not be the active window (the desktop is never touched): let the page act
  // as focused, so a click into a field fires focus events as it would for the user.
  CefRefPtr<CefDictionaryValue> focus = CefDictionaryValue::Create();
  focus->SetBool("enabled", true);
  browser->GetHost()->ExecuteDevToolsMethod(0, "Emulation.setFocusEmulationEnabled", focus);
  for (const char* type : {"mousePressed", "mouseReleased"}) {
    CefRefPtr<CefDictionaryValue> p = CefDictionaryValue::Create();
    p->SetString("type", type);
    p->SetInt("x", x);
    p->SetInt("y", y);
    p->SetString("button", "left");
    p->SetInt("buttons", 1);
    p->SetInt("clickCount", 1);
    browser->GetHost()->ExecuteDevToolsMethod(0, "Input.dispatchMouseEvent", p);
  }
}

}  // namespace

namespace {

void Check(bool& ok, const std::string& name, bool pass, const std::string& detail) {
  LOG(WARNING) << "PWDTEST " << name << (pass ? " PASS" : " FAIL") << (detail.empty() ? "" : " ")
               << detail;
  if (!pass) ok = false;
}

}  // namespace

#define PW_CHECK(name, cond, detail) Check(test_->ok, (name), (cond), (detail))
#define PW_CHECK_F(f, name, cond, detail) Check((f)->test_->ok, (name), (cond), (detail))

void PasswordsFeature::TestStart() {
  test_ = std::make_shared<Test>();
  std::string value = CefCommandLine::GetGlobalCommandLine()->GetSwitchValue(kSwitch).ToString();
  if (const size_t colon = value.find(':'); colon != std::string::npos) {
    test_->chromium = value.substr(colon + 1) == "chromium";
    value.resize(colon);
  }
  int port = 0;
  for (char c : value) port = (c >= '0' && c <= '9' && port < 65536) ? port * 10 + (c - '0') : -1;
  if (port <= 0 || port > 65535) {
    LOG(WARNING) << "PWDTEST bad port";
    LOG(WARNING) << "PWDTEST RESULT FAIL";
    test_->done = true;
    return;
  }
  test_->a = "http://127.0.0.1:" + std::to_string(port);
  test_->b = "http://localhost:" + std::to_string(port);
  std::shared_ptr<Shared> shared = shared_;
  Later(
      [shared] {
        if (shared->alive && shared->feature->test_) shared->feature->TestOnTitle(TabInfo());
      },
      1500);
  Later(
      [shared] {
        PasswordsFeature* f = shared->alive ? shared->feature : nullptr;
        if (!f || !f->test_ || f->test_->done) return;
        LOG(WARNING) << "PWDTEST timeout waiting for \"" << f->test_->await << "\"";
        f->test_->ok = false;
        f->TestFinish();
      },
      90000);
}

// Drives the test: called with an empty TabInfo for the start poll, then on every title change.
void PasswordsFeature::TestOnTitle(const TabInfo& info) {
  if (!test_ || test_->done || !host_) return;
  Test& t = *test_;
  std::shared_ptr<Shared> shared = shared_;
  auto command = [this](const std::string& cmd, CefRefPtr<CefDictionaryValue> args,
                        TestCallback::Done done) {
    BridgeRequest request;
    request.cmd = cmd;
    request.args = args ? args : CefDictionaryValue::Create();
    request.page_host = "ui";
    HandleCommand(request, new TestCallback(std::move(done)));
  };
  auto open = [this](const std::string& url, const std::string& await) {
    test_->await = await;
    if (test_->tab_id == 0) {
      host_->OpenUrl(url, OpenDisposition::kForegroundTab);
    } else {
      host_->OpenUrl(url, OpenDisposition::kCurrentTab, test_->tab_id);
    }
  };

  if (info.tab_id == 0) {  // Start poll.
    if (!t.await.empty()) return;
    if (host_->AllTabs().empty() || !unlocked_) {
      if (++t.polls > 60) {
        PW_CHECK("start", false, "no window or vault");
        return TestFinish();
      }
      Later([shared] {
        if (shared->alive && shared->feature->test_) shared->feature->TestOnTitle(TabInfo());
      }, 500);
      return;
    }
    CefRefPtr<CefRequestContext> context = host_->RequestContext();
    if (t.chromium && context) {
      CefRefPtr<CefValue> yes = CefValue::Create();
      yes->SetBool(true);
      CefString error;
      context->SetPreference("credentials_enable_service", yes, error);
    }
    CefRefPtr<CefValue> v = context ? context->GetPreference("credentials_enable_service") : nullptr;
    const bool chromium_on = v && v->GetType() == VTYPE_BOOL && v->GetBool();
    PW_CHECK("chromium-password-manager", t.chromium ? chromium_on : !chromium_on,
             chromium_on ? "credentials_enable_service=true" : "credentials_enable_service=false");
    PW_CHECK("vault-open", Ready(), "");
    PW_CHECK("vault-empty", cache_.empty(), std::to_string(cache_.size()));
    t.offer_phase = "save";
    open(t.a + "/pwd/login.html?phase=save", "PWDTEST ready-save");
    return;
  }

  if (info.tab_id == t.tab_id || t.tab_id == 0) t.last_title = info.title;
  if (t.await.empty() || info.title.rfind(t.await, 0) != 0) {
    if (info.title.rfind("PWDTEST", 0) == 0) LOG(WARNING) << "PWDTEST title (not awaited): " << info.title;
    return;
  }
  const std::string title = info.title;
  t.await.clear();
  t.tab_id = info.tab_id;
  LOG(WARNING) << "PWDTEST page: " << title;

  if (title.rfind("PWDTEST ready-save", 0) == 0 || title.rfind("PWDTEST ready-update", 0) == 0) {
    // The page filled the form itself; a real click on "Sign in" submits it.
    Later([shared] {
      PasswordsFeature* f = shared->alive ? shared->feature : nullptr;
      if (!f || !f->test_) return;
      auto it = f->tabs_.find(f->test_->tab_id);
      Click(it == f->tabs_.end() ? nullptr : it->second.browser, 100, 220);
      if (f->test_->chromium) {
        // Leave Chromium's bubble (if any) on screen for the script's screenshot, then stop.
        Later([shared] {
          if (shared->alive && shared->feature->test_) shared->feature->TestFinish();
        }, 8000);
      }
    }, 300);
    return;
  }
  if (title.rfind("PWDTEST ready-fill", 0) == 0) {
    t.await = "PWDTEST focused";
    Later([shared] {
      PasswordsFeature* f = shared->alive ? shared->feature : nullptr;
      if (!f || !f->test_) return;
      auto it = f->tabs_.find(f->test_->tab_id);
      Click(it == f->tabs_.end() ? nullptr : it->second.browser, 60, 75);  // Into the username field.
    }, 300);
    return;
  }
  if (title.rfind("PWDTEST focused", 0) == 0) {
    Later([shared, command] {
      PasswordsFeature* f = shared->alive ? shared->feature : nullptr;
      if (!f || !f->test_) return;
      Test& t = *f->test_;
      auto it = f->tabs_.find(t.tab_id);
      PW_CHECK_F(f, "focus-login-field", it != f->tabs_.end() && it->second.field == "login",
                  it != f->tabs_.end() ? it->second.field : "no tab");
      CefRefPtr<CefDictionaryValue> args = CefDictionaryValue::Create();
      args->SetInt("tabId", t.tab_id);
      command("passwords.forTab", args, [shared, command](bool ok, int, CefRefPtr<CefDictionaryValue> d) {
        PasswordsFeature* f = shared->alive ? shared->feature : nullptr;
        if (!f || !f->test_) return;
        Test& t = *f->test_;
        CefRefPtr<CefListValue> accounts = d ? d->GetList("accounts") : nullptr;
        CefRefPtr<CefDictionaryValue> first =
            accounts && accounts->GetSize() > 0 ? accounts->GetDictionary(0) : nullptr;
        PW_CHECK_F(f, "chooser-lists-login",
                    ok && accounts && accounts->GetSize() == 1 && Str(first, "username") == "alice" &&
                        first->GetBool("exact") && Str(first, "id") == t.entry_id &&
                        Str(d, "field") == "login",
                    "accounts=" + std::to_string(accounts ? accounts->GetSize() : 0) + " field=" + Str(d, "field"));
        CefRefPtr<CefDictionaryValue> fill = CefDictionaryValue::Create();
        fill->SetInt("tabId", t.tab_id);
        fill->SetString("id", t.entry_id);
        t.await = "PWDTEST filled";
        command("passwords.fill", fill, [shared](bool ok, int code, CefRefPtr<CefDictionaryValue>) {
          PasswordsFeature* f = shared->alive ? shared->feature : nullptr;
          if (!f || !f->test_) return;
          PW_CHECK_F(f, "fill-accepted", ok, std::to_string(code));
        });
      });
    }, 400);
    return;
  }
  if (title.rfind("PWDTEST filled", 0) == 0) {
    const std::string expect = std::string("PWDTEST filled u=alice p=") + kSavePassword;
    PW_CHECK("page-filled", title == expect, "");
    t.offer_phase = "update";
    open(t.a + "/pwd/login.html?phase=update", "PWDTEST ready-update");
    return;
  }
  if (title.rfind("PWDTEST frame-ready", 0) == 0) {
    // A click into the cross-site frame's username field (focus events in an out-of-process
    // frame may not fire while the test window is inactive: not required). What is required:
    // the frame's watch reported to the browser (its form report) and was refused.
    Later([shared] {
      PasswordsFeature* f = shared->alive ? shared->feature : nullptr;
      if (!f || !f->test_) return;
      auto it = f->tabs_.find(f->test_->tab_id);
      Click(it == f->tabs_.end() ? nullptr : it->second.browser, 60, 85);
    }, 300);
    Later([shared, command] {
      PasswordsFeature* f = shared->alive ? shared->feature : nullptr;
      if (!f || !f->test_) return;
      Test& t = *f->test_;
      PW_CHECK_F(f, "cross-site-frame-messages-refused", f->test_refused_frame_messages_ > 0,
                 std::to_string(f->test_refused_frame_messages_) + " title=" + t.last_title);
      CefRefPtr<CefDictionaryValue> args = CefDictionaryValue::Create();
      args->SetInt("tabId", t.tab_id);
      command("passwords.forTab", args, [shared, command](bool ok, int, CefRefPtr<CefDictionaryValue> d) {
        PasswordsFeature* f = shared->alive ? shared->feature : nullptr;
        if (!f || !f->test_) return;
        Test& t = *f->test_;
        PW_CHECK_F(f, "cross-site-frame-no-field", ok && Str(d, "field") == "none", Str(d, "field"));
        CefRefPtr<CefDictionaryValue> fill = CefDictionaryValue::Create();
        fill->SetInt("tabId", t.tab_id);
        fill->SetString("id", t.entry_id);
        command("passwords.fill", fill, [shared](bool ok, int code, CefRefPtr<CefDictionaryValue>) {
          PasswordsFeature* f = shared->alive ? shared->feature : nullptr;
          if (!f || !f->test_) return;
          PW_CHECK_F(f, "cross-site-frame-fill-refused", !ok && code == 409, std::to_string(code));
          Later([shared] {
            PasswordsFeature* f = shared->alive ? shared->feature : nullptr;
            if (!f || !f->test_) return;
            PW_CHECK_F(f, "cross-site-frame-empty",
                        f->test_->last_title.rfind("PWDTEST frame-filled", 0) != 0, f->test_->last_title);
            f->TestFinish();
          }, 1500);
        });
      });
    }, 1500);
    return;
  }
}

// An offer is shown (the notice): check it and press its button.
void PasswordsFeature::TestOnOffer() {
  if (!test_ || test_->done || !offer_) return;
  Test& t = *test_;
  if (t.chromium) return;  // Only Chromium's own UI is of interest in that mode.
  std::shared_ptr<Shared> shared = shared_;
  const std::string phase = t.offer_phase;
  t.offer_phase.clear();
  if (phase == "save") {
    PW_CHECK("offer-save", offer_->origin == t.a && offer_->username == "alice" &&
                               offer_->update_id.empty() && offer_->password == kSavePassword,
             offer_->origin + " " + offer_->username);
  } else if (phase == "update") {
    PW_CHECK("offer-update", offer_->update_id == t.entry_id && offer_->password == kNewPassword,
             offer_->update_id);
  } else {
    PW_CHECK("unexpected-offer", false, offer_->origin);
    return;
  }
  AcceptOffer();
  auto command = [this](const std::string& cmd, CefRefPtr<CefDictionaryValue> args,
                        TestCallback::Done done) {
    BridgeRequest request;
    request.cmd = cmd;
    request.args = args ? args : CefDictionaryValue::Create();
    request.page_host = "settings";
    HandleCommand(request, new TestCallback(std::move(done)));
  };
  // Saved once the database wrote it: then the list and a reveal (re-auth skipped in tests).
  Later([shared, phase, command] {
    PasswordsFeature* f = shared->alive ? shared->feature : nullptr;
    if (!f || !f->test_) return;
    command("passwords.list", nullptr, [shared, phase, command](bool ok, int, CefRefPtr<CefDictionaryValue> d) {
      PasswordsFeature* f = shared->alive ? shared->feature : nullptr;
      if (!f || !f->test_) return;
      Test& t = *f->test_;
      CefRefPtr<CefListValue> entries = d ? d->GetList("entries") : nullptr;
      CefRefPtr<CefDictionaryValue> e = entries && entries->GetSize() == 1 ? entries->GetDictionary(0) : nullptr;
      PW_CHECK_F(f, phase + "-listed", ok && e && Str(e, "username") == "alice" && Str(e, "origin") == t.a,
                  "entries=" + std::to_string(entries ? entries->GetSize() : 0));
      if (!e) return f->TestFinish();
      t.entry_id = Str(e, "id");
      CefRefPtr<CefDictionaryValue> args = CefDictionaryValue::Create();
      args->SetString("id", t.entry_id);
      command("passwords.reveal", args, [shared, phase](bool ok, int code, CefRefPtr<CefDictionaryValue> r) {
        PasswordsFeature* f = shared->alive ? shared->feature : nullptr;
        if (!f || !f->test_) return;
        Test& t = *f->test_;
        CefRefPtr<CefListValue> history = r ? r->GetList("history") : nullptr;
        if (phase == "save") {
          PW_CHECK_F(f, "save-reveal", ok && Str(r, "password") == kSavePassword, std::to_string(code));
          t.tab_id = t.tab_id;  // Same tab: the revisit.
          t.await = "PWDTEST ready-fill";
          f->host_->OpenUrl(t.a + "/pwd/login.html?phase=fill", OpenDisposition::kCurrentTab, t.tab_id);
        } else {
          CefRefPtr<CefDictionaryValue> old = history && history->GetSize() == 1 ? history->GetDictionary(0) : nullptr;
          PW_CHECK_F(f, "update-reveal",
                      ok && Str(r, "password") == kNewPassword && old && Str(old, "password") == kSavePassword,
                      std::to_string(history ? history->GetSize() : -1));
          t.await = "PWDTEST frame-ready";
          f->host_->OpenUrl(t.a + "/pwd/frame.html", OpenDisposition::kCurrentTab, t.tab_id);
        }
      });
    });
  }, 700);
}

void PasswordsFeature::TestFinish() {
  if (!test_ || test_->done) return;
  test_->done = true;
  LOG(WARNING) << "PWDTEST RESULT " << (test_->ok ? "PASS" : "FAIL");
  std::shared_ptr<Shared> shared = shared_;
  Later([shared] {
    if (!shared->alive || !shared->feature->host_) return;
    for (const TabInfo& t : shared->feature->host_->AllTabs()) shared->feature->host_->CloseTab(t.tab_id);
  }, 500);
}

}  // namespace veyra
