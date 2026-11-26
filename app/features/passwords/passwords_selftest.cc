// --veyra-passwords-test=<port>[:chromium]: end-to-end check of the built-in password manager
// (PWD-002..PWD-006) in real tabs against the local fixture server of
// tests/passwords/passwords_e2e.ps1 (http://127.0.0.1:<port> is the site under test,
// http://localhost:<port> another site). Test builds only; OS re-authentication is skipped while
// this switch is on (never the owner's real Windows prompt in an automated run), the clipboard is
// an in-process stand-in (never the owner's clipboard) and import / export use files in
// <profile root>/pwdtest instead of the OS file dialog.
//
//    0  Chromium's own password manager is off (credentials_enable_service false); the vault opened.
//    1  login form: the page fills in alice / a password, the test clicks "Sign in" (DevTools
//       input to the tab, not OS input); the form posts and navigates to a page without a login
//       form -> Veyra offers "Save the password for alice on 127.0.0.1:<port>?" (screenshot
//       "after-sign-in": one window, no Chromium bubble); the test presses
//       Save (the notice action's code path). The vault lists the login; reveal returns the password.
//    2  revisit: a click into the username field -> the sidebar's account chooser opens by itself
//       (screenshots "chooser-light" / "chooser-dark"); its data (passwords.forTab) lists the
//       login; picking it (passwords.fill, as the sidebar does) fills both fields of the page.
//    3  the same form with a new password -> "Update the saved password ..." -> Update; reveal
//       returns the new one with the old one in the history.
//    4  a page with a login form in a cross-site iframe (localhost): the frame's watch reports to the
//       browser and is refused (counted), passwords.forTab shows no login field, passwords.fill
//       answers 409 and the frame stays empty.
//    5  a login form inside an open shadow root (a web component), signed in by script: a click on
//       its <div> "button", fetch(), the form goes away (no submit, no navigation) -> offer for bob.
//    6  the same component signing in with a wrong password navigates to a page whose login form
//       is again in a shadow root: the browser asks the page to look through its shadow roots, the
//       login form is found, no offer.
//   6b  a page that dispatches Enter, submit and click events itself on its filled login form and
//       then removes it: untrusted events are ignored, nothing is pending, no offer.
//    7  a page with its own shadow-root login form and a cross-site iframe holding another one: a
//       click into the iframe's field is refused, fill answers 409; the top page's shadow fields
//       get bob's login after a pick; the iframe never receives anything.
//    8  sign-up form: focus on the new-password field, passwords.generate + fillGenerated fill both
//       new-password fields, "Create account" submits -> offer for carol with the generated
//       password -> Save; reveal returns it.
//    9  passwords.export writes a CSV (Chrome format) with every login; passwords.import of a
//       Chrome CSV adds two, updates one (old password kept in the history) and skips one.
//   10  passwords.copy: the password reaches the clipboard (sensitive) and is cleared after the
//       delay (shortened); a username is not cleared; a newer copy by the user is not cleared.
//   11  passwords.delete then undoDelete brings the login back; undoDelete of a live one is 410.
//   12  veyra://settings/#passwords in light and dark, its import rows, then the "Import from
//       another browser" guide (screenshots "settings-*", "settings-import-*", "import-guide-*").
//   Identifier-first sign-ins (twostep.html: page 1 the email and "Next", with a password input the
//   user never sees; page 2 the password):
//   13  SPA (page 2 replaces page 1) without a username on page 2: the offer carries the email
//       typed on page 1 (dana) -> Save.
//   14  a real navigation to page 2, which keeps a hidden read-only autocomplete=username copy: erik.
//   15  an email typed on the other site (localhost) in this tab, then a password page of the site
//       under test without a username field: the offer has no username (never another site's) ->
//       Save (a login without a username, as before this fix).
//   16  that login used with a known identifier (fay, same password): "Update the saved password
//       ... with username fay@...?" -> Update: a new entry for fay replaces it (password kept).
//   17  revisit (SPA): a click into the email field -> the chooser (step "identifier", fay
//       preselected as typed last); picking dana fills the email only (the hidden password input
//       stays empty); "Next" -> page 2 focuses its password field -> dana's password is filled.
//   18  the same with a navigation and page 2's hidden username (erik).
//   19  a pick on the email field, then a page with a login form in a cross-site frame: refused.
// Screenshots: "PWDTEST shot <name>" in the debug log; the script takes them (PrintWindow of this
// test's own window) while the test waits.
// ":chromium" instead turns Chromium's password manager back on (credentials_enable_service
// true) and only runs step 1 without accepting, so the script can look for Chromium's own save
// bubble (a window screenshot) and rows in "Login Data".
// "PWDTEST RESULT PASS|FAIL" in the debug log; the browser quits itself.
//
// Covers: PWD-002, PWD-003 (vault round trip), PWD-005 (CSV round trip), PWD-007/010 (Chromium
// manager off only)

#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "app/features/passwords/core/origin_match.h"
#include "app/features/passwords/passwords_feature.h"
#include "app/services/prefs/prefs.h"
#include "app/services/util/utf8_path.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_command_line.h"
#include "include/cef_parser.h"
#include "include/cef_request_context.h"
#include "include/wrapper/cef_closure_task.h"

namespace veyra {

struct PasswordsFeature::Test {
  bool chromium = false;
  int port = 0;
  std::string a;  // http://127.0.0.1:<port>
  std::string b;  // http://localhost:<port>
  std::string dir;  // <profile root>/pwdtest: CSV files.
  int tab_id = 0;
  std::string await;  // Title prefix awaited.
  std::string last_title;
  std::map<std::string, std::string> ids;  // Entry IDs by username.
  std::string entry_id;                    // alice's.
  std::string
      offer_phase;  // What the next offer must be ("save", "update", "shadow", "generated").
  std::string generated;
  int unexpected_offers = 0;
  bool frame_filled_seen = false;  // A cross-site iframe reported filled fields.
  int refused_mark = 0;            // Refused frame messages before a page loaded.
  bool signed_in_shot = false;
  // The clipboard stand-in.
  std::string clipboard;
  bool clipboard_sensitive = false;
  uint64_t clipboard_seq = 0;
  int polls = 0;
  // Steps 13..19 (identifier-first sign-ins): which one runs ("" before them).
  std::string ts_step;
  std::set<std::string> ts_shots;
  bool ok = true;
  bool done = false;
};

namespace {

constexpr char kSwitch[] = "veyra-passwords-test";
constexpr char kSavePassword[] = "S3cret-Pass!x";
constexpr char kNewPassword[] = "N3w-Pass!word9";
constexpr char kShadowPassword[] = "Shad0w-Pass!7";
constexpr char kChangedPassword[] = "Changed-Pass!8";
constexpr int64_t kTestClipboardClearMs = 1200;
constexpr int kShotPauseMs = 1600;  // The script's PrintWindow of every window takes a moment.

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

int IntOf(CefRefPtr<CefDictionaryValue> d, const char* key) {
  if (!d) return -1;
  if (d->GetType(key) == VTYPE_INT) return d->GetInt(key);
  if (d->GetType(key) == VTYPE_DOUBLE) return static_cast<int>(d->GetDouble(key));
  return -1;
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

void Check(bool& ok, const std::string& name, bool pass, const std::string& detail) {
  LOG(WARNING) << "PWDTEST " << name << (pass ? " PASS" : " FAIL") << (detail.empty() ? "" : " ")
               << detail;
  if (!pass) ok = false;
}

std::string ReadFile(const std::string& path) {
  std::ifstream in(PathFromUtf8(path), std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

bool Has(const std::string& s, const std::string& part) {
  return s.find(part) != std::string::npos;
}

}  // namespace

#define PW_CHECK(name, cond, detail) Check(test_->ok, (name), (cond), (detail))
#define PW_CHECK_F(f, name, cond, detail) Check((f)->test_->ok, (name), (cond), (detail))
// The feature, while it and its test are alive (posted tasks and replies).
#define PW_FEATURE(f)                                              \
  PasswordsFeature* f = shared->alive ? shared->feature : nullptr; \
  if (!f || !f->test_ || f->test_->done) return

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
  test_->port = port;
  test_->a = "http://127.0.0.1:" + std::to_string(port);
  test_->b = "http://localhost:" + std::to_string(port);
  // DataDir = <root>/<profile>/Veyra: the CSV files go next to the profiles, inside the test's root.
  if (host_ && !host_->DataDir().empty()) {
    const std::filesystem::path root = PathFromUtf8(host_->DataDir()).parent_path().parent_path();
    std::error_code ec;
    std::filesystem::create_directories(root / "pwdtest", ec);
    const std::u8string d = (root / "pwdtest").u8string();
    test_->dir.assign(d.begin(), d.end());
  }
  // The clipboard stand-in, with the feature's own scheduling of the clear (CopyText).
  std::shared_ptr<Test> t = test_;
  test_copy_ = [t](const std::string& text, bool sensitive) {
    t->clipboard = text;
    t->clipboard_sensitive = sensitive;
    return ++t->clipboard_seq;
  };
  test_clear_ = [t](uint64_t token) {
    if (t->clipboard_seq == token) t->clipboard.clear();
  };
  test_clear_ms_ = kTestClipboardClearMs;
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
      420000);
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
  auto click = [shared](int x, int y, int delay_ms) {
    Later(
        [shared, x, y] {
          PW_FEATURE(f);
          auto it = f->tabs_.find(f->test_->tab_id);
          Click(it == f->tabs_.end() ? nullptr : it->second.browser, x, y);
        },
        delay_ms);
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
    host_->Prefs().Set("appearance.theme", std::string("light"));
    t.offer_phase = "save";
    open(t.a + "/pwd/login.html?phase=save", "PWDTEST ready-save");
    return;
  }

  if (info.title.rfind("PWDTEST fs-frame-filled", 0) == 0) t.frame_filled_seen = true;
  if (info.tab_id == t.tab_id || t.tab_id == 0) t.last_title = info.title;
  if (t.await.empty() || info.title.rfind(t.await, 0) != 0) {
    if (info.title.rfind("PWDTEST", 0) == 0) LOG(WARNING) << "PWDTEST title (not awaited): " << info.title;
    return;
  }
  const std::string title = info.title;
  t.await.clear();
  t.tab_id = info.tab_id;
  LOG(WARNING) << "PWDTEST page: " << title;
  if (!t.ts_step.empty()) return TestTwoStep(title);

  // ---- 1, 3: the page filled the form itself; a real click on "Sign in" submits it.
  if (title.rfind("PWDTEST ready-save", 0) == 0 || title.rfind("PWDTEST ready-update", 0) == 0) {
    click(100, 220, 300);
    if (t.chromium) {
      // Leave Chromium's bubble (if any) on screen for the script's screenshot, then stop.
      Later(
          [shared] {
            if (shared->alive && shared->feature->test_) shared->feature->TestFinish();
          },
          8000);
    }
    return;
  }

  // ---- 2: fill after a pick, with the chooser's screenshots.
  if (title.rfind("PWDTEST ready-fill", 0) == 0) {
    t.await = "PWDTEST focused";
    click(60, 75, 300);  // Into the username field.
    return;
  }
  if (title.rfind("PWDTEST focused", 0) == 0) {
    // The sidebar opened the account chooser by itself: light, then dark.
    Later(
        [shared] {
          PW_FEATURE(f);
          LOG(WARNING) << "PWDTEST shot chooser-light";
          Later(
              [shared] {
                PW_FEATURE(f);
                f->host_->Prefs().Set("appearance.theme", std::string("dark"));
                // Focus moves to the password field: the chooser opens again if anything closed it.
                auto it = f->tabs_.find(f->test_->tab_id);
                Click(it == f->tabs_.end() ? nullptr : it->second.browser, 60, 125);
                Later(
                    [shared] {
                      PW_FEATURE(f);
                      LOG(WARNING) << "PWDTEST shot chooser-dark";
                      Later(
                          [shared] {
                            PW_FEATURE(f);
                            f->host_->Prefs().Set("appearance.theme", std::string("light"));
                            f->TestFillAfterPick();
                          },
                          kShotPauseMs);
                    },
                    1200);
              },
              kShotPauseMs);
        },
        1200);
    return;
  }
  if (title.rfind("PWDTEST filled", 0) == 0) {
    const std::string expect = std::string("PWDTEST filled u=alice p=") + kSavePassword;
    PW_CHECK("page-filled", title == expect, "");
    t.offer_phase = "update";
    open(t.a + "/pwd/login.html?phase=update", "PWDTEST ready-update");
    return;
  }

  // ---- 4: cross-site frame.
  if (title.rfind("PWDTEST frame-ready", 0) == 0) {
    // A click into the cross-site frame's username field (focus events in an out-of-process
    // frame may not fire while the test window is inactive: not required). What is required:
    // the frame's watch reported to the browser (its form report) and was refused.
    click(60, 85, 300);
    Later(
        [shared, command] {
          PW_FEATURE(f);
          Test& t = *f->test_;
          PW_CHECK_F(f, "cross-site-frame-messages-refused", f->test_refused_frame_messages_ > 0,
                     std::to_string(f->test_refused_frame_messages_) + " title=" + t.last_title);
          CefRefPtr<CefDictionaryValue> args = CefDictionaryValue::Create();
          args->SetInt("tabId", t.tab_id);
          command("passwords.forTab", args,
                  [shared, command](bool ok, int, CefRefPtr<CefDictionaryValue> d) {
                    PW_FEATURE(f);
                    Test& t = *f->test_;
                    PW_CHECK_F(f, "cross-site-frame-no-field", ok && Str(d, "field") == "none",
                               Str(d, "field"));
                    CefRefPtr<CefDictionaryValue> fill = CefDictionaryValue::Create();
                    fill->SetInt("tabId", t.tab_id);
                    fill->SetString("id", t.entry_id);
                    command("passwords.fill", fill,
                            [shared](bool ok, int code, CefRefPtr<CefDictionaryValue>) {
                              PW_FEATURE(f);
                              PW_CHECK_F(f, "cross-site-frame-fill-refused", !ok && code == 409,
                                         std::to_string(code));
                              Later(
                                  [shared] {
                                    PW_FEATURE(f);
                                    Test& t = *f->test_;
                                    PW_CHECK_F(f, "cross-site-frame-empty",
                                               t.last_title.rfind("PWDTEST frame-filled", 0) != 0,
                                               t.last_title);
                                    t.offer_phase = "shadow";
                                    t.await = "PWDTEST ready-shadow-save";
                                    f->host_->OpenUrl(t.a + "/pwd/shadow.html?phase=save",
                                                      OpenDisposition::kCurrentTab, t.tab_id);
                                  },
                                  1500);
                            });
                  });
        },
        1500);
    return;
  }

  // ---- 5: shadow root, script sign-in (a click on a <div>, fetch, the form goes away).
  if (title.rfind("PWDTEST ready-shadow-save", 0) == 0) {
    t.await = "PWDTEST shadow-signed-in";
    click(60, 125, 300);   // Into the password field (the page filled both).
    click(100, 220, 900);  // The <div> "Sign in".
    return;
  }
  if (title.rfind("PWDTEST shadow-signed-in", 0) == 0) return;  // The offer follows (TestOnOffer).

  // ---- 6: wrong password: back to a shadow-root login form -> no offer.
  if (title.rfind("PWDTEST ready-shadow-fail", 0) == 0) {
    t.await = "PWDTEST shadow-failed-page";
    t.offer_phase.clear();  // Any offer now is unexpected.
    click(60, 125, 300);
    click(100, 220, 900);
    return;
  }
  if (title.rfind("PWDTEST shadow-failed-page", 0) == 0) {
    Later(
        [shared] {
          PW_FEATURE(f);
          Test& t = *f->test_;
          PW_CHECK_F(f, "shadow-failed-sign-in-no-offer", t.unexpected_offers == 0 && !f->offer_,
                     std::to_string(t.unexpected_offers));
          t.await = "PWDTEST synthetic-done";
          f->host_->OpenUrl(t.a + "/pwd/synthetic.html", OpenDisposition::kCurrentTab, t.tab_id);
        },
        7000);
    return;
  }

  // ---- 6b: events dispatched by the page itself (Enter, submit, click) and the form removed: the
  // watch ignores untrusted events, so nothing is pending and no offer comes.
  if (title.rfind("PWDTEST synthetic-done", 0) == 0) {
    Later(
        [shared] {
          PW_FEATURE(f);
          Test& t = *f->test_;
          auto it = f->tabs_.find(t.tab_id);
          PW_CHECK_F(f, "page-dispatched-events-ignored",
                     t.unexpected_offers == 0 && !f->offer_ &&
                         (it == f->tabs_.end() || !it->second.pending),
                     std::to_string(t.unexpected_offers));
          t.await = "PWDTEST fs-ready";
          t.refused_mark = f->test_refused_frame_messages_;
          f->host_->OpenUrl(t.a + "/pwd/frame-shadow.html", OpenDisposition::kCurrentTab, t.tab_id);
        },
        5000);
    return;
  }

  // ---- 7: shadow root fill only into the focused frame of the login's site.
  if (title.rfind("PWDTEST fs-ready", 0) == 0) {
    click(80, 325, 300);  // The cross-site iframe's shadow-root username field.
    Later(
        [shared, command] {
          PW_FEATURE(f);
          Test& t = *f->test_;
          // The iframe's watch reported (its form report, the focus if it came) and was refused.
          PW_CHECK_F(f, "shadow-cross-site-frame-refused",
                     f->test_refused_frame_messages_ > t.refused_mark,
                     std::to_string(f->test_refused_frame_messages_ - t.refused_mark));
          CefRefPtr<CefDictionaryValue> fill = CefDictionaryValue::Create();
          fill->SetInt("tabId", t.tab_id);
          fill->SetString("id", t.ids["bob"]);
          command("passwords.fill", fill,
                  [shared](bool ok, int code, CefRefPtr<CefDictionaryValue>) {
                    PW_FEATURE(f);
                    PW_CHECK_F(f, "shadow-cross-site-frame-fill-refused", !ok && code == 409,
                               std::to_string(code));
                    f->test_->await = "PWDTEST fs-top-focused";
                    auto it = f->tabs_.find(f->test_->tab_id);
                    Click(it == f->tabs_.end() ? nullptr : it->second.browser, 60,
                          75);  // Top page's own field.
                  });
        },
        1500);
    return;
  }
  if (title.rfind("PWDTEST fs-top-focused", 0) == 0) {
    Later(
        [shared, command] {
          PW_FEATURE(f);
          Test& t = *f->test_;
          CefRefPtr<CefDictionaryValue> args = CefDictionaryValue::Create();
          args->SetInt("tabId", t.tab_id);
          command("passwords.forTab", args,
                  [shared, command](bool ok, int, CefRefPtr<CefDictionaryValue> d) {
                    PW_FEATURE(f);
                    Test& t = *f->test_;
                    CefRefPtr<CefListValue> accounts = d ? d->GetList("accounts") : nullptr;
                    bool has_bob = false;
                    for (size_t i = 0; accounts && i < accounts->GetSize(); ++i) {
                      has_bob = has_bob || Str(accounts->GetDictionary(i), "id") == t.ids["bob"];
                    }
                    PW_CHECK_F(
                        f, "shadow-field-focused", ok && Str(d, "field") == "login" && has_bob,
                        Str(d, "field") +
                            " accounts=" + std::to_string(accounts ? accounts->GetSize() : 0));
                    CefRefPtr<CefDictionaryValue> fill = CefDictionaryValue::Create();
                    fill->SetInt("tabId", t.tab_id);
                    fill->SetString("id", t.ids["bob"]);
                    t.await = "PWDTEST fs-top-filled";
                    command("passwords.fill", fill,
                            [shared](bool ok, int code, CefRefPtr<CefDictionaryValue>) {
                              PW_FEATURE(f);
                              PW_CHECK_F(f, "shadow-fill-accepted", ok, std::to_string(code));
                            });
                  });
        },
        400);
    return;
  }
  if (title.rfind("PWDTEST fs-top-filled", 0) == 0) {
    PW_CHECK("shadow-fields-filled",
             title == std::string("PWDTEST fs-top-filled u=bob p=") + kShadowPassword, title);
    Later(
        [shared] {
          PW_FEATURE(f);
          Test& t = *f->test_;
          PW_CHECK_F(f, "shadow-cross-site-frame-empty", !t.frame_filled_seen, t.last_title);
          t.await = "PWDTEST ready-signup";
          f->host_->OpenUrl(t.a + "/pwd/signup.html", OpenDisposition::kCurrentTab, t.tab_id);
        },
        1500);
    return;
  }

  // ---- 8: generator on a sign-up form.
  if (title.rfind("PWDTEST ready-signup", 0) == 0) {
    t.await = "PWDTEST new-focused";
    click(60, 125, 300);  // The new-password field.
    return;
  }
  if (title.rfind("PWDTEST new-focused", 0) == 0) {
    Later(
        [shared, command] {
          PW_FEATURE(f);
          Test& t = *f->test_;
          auto it = f->tabs_.find(t.tab_id);
          PW_CHECK_F(f, "focus-new-password-field",
                     it != f->tabs_.end() && it->second.field == "new",
                     it != f->tabs_.end() ? it->second.field : "no tab");
          command("passwords.generate", nullptr,
                  [shared, command](bool ok, int, CefRefPtr<CefDictionaryValue> d) {
                    PW_FEATURE(f);
                    Test& t = *f->test_;
                    t.generated = Str(d, "password");
                    PW_CHECK_F(f, "generated", ok && t.generated.size() == 20,
                               std::to_string(t.generated.size()));
                    CefRefPtr<CefDictionaryValue> args = CefDictionaryValue::Create();
                    args->SetInt("tabId", t.tab_id);
                    args->SetString("password", t.generated);
                    t.await = "PWDTEST gen-filled";
                    command("passwords.fillGenerated", args,
                            [shared](bool ok, int code, CefRefPtr<CefDictionaryValue>) {
                              PW_FEATURE(f);
                              PW_CHECK_F(f, "fill-generated-accepted", ok, std::to_string(code));
                            });
                  });
        },
        400);
    return;
  }
  if (title.rfind("PWDTEST gen-filled", 0) == 0) {
    PW_CHECK("generated-in-both-fields",
             title == "PWDTEST gen-filled " + std::to_string(t.generated.size()), title);
    t.offer_phase = "generated";
    click(100, 220, 300);  // "Create account".
    return;
  }
}

// Step 2 after the chooser's screenshots: what the chooser lists, then the pick.
void PasswordsFeature::TestFillAfterPick() {
  std::shared_ptr<Shared> shared = shared_;
  auto command = [this](const std::string& cmd, CefRefPtr<CefDictionaryValue> args,
                        TestCallback::Done done) {
    BridgeRequest request;
    request.cmd = cmd;
    request.args = args ? args : CefDictionaryValue::Create();
    request.page_host = "ui";
    HandleCommand(request, new TestCallback(std::move(done)));
  };
  Test& t = *test_;
  auto it = tabs_.find(t.tab_id);
  PW_CHECK("focus-login-field", it != tabs_.end() && it->second.field == "login",
           it != tabs_.end() ? it->second.field : "no tab");
  CefRefPtr<CefDictionaryValue> args = CefDictionaryValue::Create();
  args->SetInt("tabId", t.tab_id);
  command(
      "passwords.forTab", args, [shared, command](bool ok, int, CefRefPtr<CefDictionaryValue> d) {
        PW_FEATURE(f);
        Test& t = *f->test_;
        CefRefPtr<CefListValue> accounts = d ? d->GetList("accounts") : nullptr;
        CefRefPtr<CefDictionaryValue> first =
            accounts && accounts->GetSize() > 0 ? accounts->GetDictionary(0) : nullptr;
        PW_CHECK_F(f, "chooser-lists-login",
                   ok && accounts && accounts->GetSize() == 1 &&
                       Str(first, "username") == "alice" && first->GetBool("exact") &&
                       Str(first, "id") == t.entry_id && Str(d, "field") == "login",
                   "accounts=" + std::to_string(accounts ? accounts->GetSize() : 0) +
                       " field=" + Str(d, "field"));
        CefRefPtr<CefDictionaryValue> fill = CefDictionaryValue::Create();
        fill->SetInt("tabId", t.tab_id);
        fill->SetString("id", t.entry_id);
        t.await = "PWDTEST filled";
        command("passwords.fill", fill, [shared](bool ok, int code, CefRefPtr<CefDictionaryValue>) {
          PW_FEATURE(f);
          PW_CHECK_F(f, "fill-accepted", ok, std::to_string(code));
        });
      });
}

// An offer is shown (the notice): check it and press its button.
void PasswordsFeature::TestOnOffer() {
  if (!test_ || test_->done || !offer_) return;
  Test& t = *test_;
  if (t.chromium) return;  // Only Chromium's own UI is of interest in that mode.
  std::shared_ptr<Shared> shared = shared_;
  const std::string phase = t.offer_phase;
  t.offer_phase.clear();
  if (phase == "save" && !t.signed_in_shot) {
    // The window right after the sign-in, with the save question: one window only (no Chromium
    // save bubble). Then the same offer again.
    t.signed_in_shot = true;
    t.offer_phase = phase;
    LOG(WARNING) << "PWDTEST shot after-sign-in";
    Later(
        [shared] {
          PW_FEATURE(f);
          f->TestOnOffer();
        },
        kShotPauseMs);
    return;
  }
  if (phase == "save") {
    PW_CHECK("offer-save", offer_->origin == t.a && offer_->username == "alice" &&
                               offer_->update_id.empty() && offer_->password == kSavePassword,
             offer_->origin + " " + offer_->username);
  } else if (phase == "update") {
    PW_CHECK("offer-update", offer_->update_id == t.entry_id && offer_->password == kNewPassword,
             offer_->update_id);
  } else if (phase == "shadow") {
    PW_CHECK("offer-shadow-script-sign-in",
             offer_->origin == t.a && offer_->username == "bob" && offer_->update_id.empty() &&
                 offer_->password == kShadowPassword,
             offer_->origin + " " + offer_->username);
  } else if (phase.rfind("ts-", 0) == 0) {
    return TestTwoStepOffer(phase);
  } else if (phase == "generated") {
    PW_CHECK("offer-generated",
             offer_->origin == t.a && offer_->username == "carol" && offer_->update_id.empty() &&
                 offer_->password == t.generated,
             offer_->origin + " " + offer_->username);
  } else {
    ++t.unexpected_offers;
    PW_CHECK("unexpected-offer", false, offer_->origin + " " + offer_->username);
    DropOffer();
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
  Later(
      [shared, phase, command] {
        PW_FEATURE(f);
        command(
            "passwords.list", nullptr,
            [shared, phase, command](bool ok, int, CefRefPtr<CefDictionaryValue> d) {
              PW_FEATURE(f);
              Test& t = *f->test_;
              CefRefPtr<CefListValue> entries = d ? d->GetList("entries") : nullptr;
              const std::string user = phase == "shadow"      ? "bob"
                                       : phase == "generated" ? "carol"
                                                              : "alice";
              const size_t want = phase == "shadow" ? 2 : phase == "generated" ? 3 : 1;
              CefRefPtr<CefDictionaryValue> e;
              for (size_t i = 0; entries && i < entries->GetSize(); ++i) {
                CefRefPtr<CefDictionaryValue> x = entries->GetDictionary(i);
                if (Str(x, "username") == user && Str(x, "origin") == t.a) e = x;
              }
              PW_CHECK_F(f, phase + "-listed", ok && e && entries->GetSize() == want,
                         "entries=" + std::to_string(entries ? entries->GetSize() : 0));
              if (!e) return f->TestFinish();
              t.ids[user] = Str(e, "id");
              if (user == "alice") t.entry_id = t.ids[user];
              CefRefPtr<CefDictionaryValue> args = CefDictionaryValue::Create();
              args->SetString("id", t.ids[user]);
              command(
                  "passwords.reveal", args,
                  [shared, phase](bool ok, int code, CefRefPtr<CefDictionaryValue> r) {
                    PW_FEATURE(f);
                    Test& t = *f->test_;
                    CefRefPtr<CefListValue> history = r ? r->GetList("history") : nullptr;
                    if (phase == "save") {
                      PW_CHECK_F(f, "save-reveal", ok && Str(r, "password") == kSavePassword,
                                 std::to_string(code));
                      t.await = "PWDTEST ready-fill";
                      f->host_->OpenUrl(t.a + "/pwd/login.html?phase=fill",
                                        OpenDisposition::kCurrentTab, t.tab_id);
                    } else if (phase == "update") {
                      CefRefPtr<CefDictionaryValue> old =
                          history && history->GetSize() == 1 ? history->GetDictionary(0) : nullptr;
                      PW_CHECK_F(f, "update-reveal",
                                 ok && Str(r, "password") == kNewPassword && old &&
                                     Str(old, "password") == kSavePassword,
                                 std::to_string(history ? history->GetSize() : -1));
                      t.await = "PWDTEST frame-ready";
                      f->host_->OpenUrl(t.a + "/pwd/frame.html", OpenDisposition::kCurrentTab,
                                        t.tab_id);
                    } else if (phase == "shadow") {
                      PW_CHECK_F(f, "shadow-reveal", ok && Str(r, "password") == kShadowPassword,
                                 std::to_string(code));
                      t.await = "PWDTEST ready-shadow-fail";
                      f->host_->OpenUrl(t.a + "/pwd/shadow.html?phase=fail",
                                        OpenDisposition::kCurrentTab, t.tab_id);
                    } else {
                      PW_CHECK_F(f, "generated-reveal", ok && Str(r, "password") == t.generated,
                                 std::to_string(code));
                      f->TestCsvAndMore();
                    }
                  });
            });
      },
      700);
}

// Steps 9..11: bridge commands only.
void PasswordsFeature::TestCsvAndMore() {
  std::shared_ptr<Shared> shared = shared_;
  auto command = [this](const std::string& cmd, CefRefPtr<CefDictionaryValue> args,
                        TestCallback::Done done) {
    BridgeRequest request;
    request.cmd = cmd;
    request.args = args ? args : CefDictionaryValue::Create();
    request.page_host = "settings";
    request.tab_id = test_->tab_id;  // The window for the (replaced) file dialog.
    HandleCommand(request, new TestCallback(std::move(done)));
  };
  Test& t = *test_;
  PW_CHECK("csv-dir", !t.dir.empty(), t.dir);
  const std::string export_path = t.dir + "/export.csv";
  const std::string import_path = t.dir + "/import.csv";
  test_dialog_path_ = export_path;
  command(
      "passwords.export", nullptr,
      [shared, command, export_path, import_path](bool ok, int code,
                                                  CefRefPtr<CefDictionaryValue> d) {
        PW_FEATURE(f);
        Test& t = *f->test_;
        const std::string csv = ReadFile(export_path);
        PW_CHECK_F(f, "export", ok && IntOf(d, "count") == 3,
                   std::to_string(code) + " count=" + std::to_string(IntOf(d, "count")));
        PW_CHECK_F(f, "export-file",
                   csv.rfind("name,url,username,password,note", 0) == 0 && Has(csv, "alice") &&
                       Has(csv, kNewPassword) && Has(csv, "bob") && Has(csv, kShadowPassword) &&
                       Has(csv, "carol") && Has(csv, t.generated),
                   std::to_string(csv.size()) + " bytes");
        {
          std::ofstream out(PathFromUtf8(import_path), std::ios::binary | std::ios::trunc);
          out << "name,url,username,password,note\n"
              << "dave.example,https://dave.example/,dave,Dave-Pass!123,\n"
              << "erin.example,https://login.erin.example/sign-in,erin,Erin-Pass!456,from the "
                 "import\n"
              << "127.0.0.1," << t.a << "/,alice," << kNewPassword << ",\n"
              << "127.0.0.1," << t.a << "/,bob," << kChangedPassword << ",\n";
        }
        f->test_dialog_path_ = import_path;
        command(
            "passwords.import", nullptr,
            [shared, command](bool ok, int code, CefRefPtr<CefDictionaryValue> r) {
              PW_FEATURE(f);
              f->test_dialog_path_.clear();
              PW_CHECK_F(f, "import",
                         ok && IntOf(r, "added") == 2 && IntOf(r, "updated") == 1 &&
                             IntOf(r, "skipped") == 1 && IntOf(r, "failed") == 0 &&
                             Str(r, "format") == "chrome",
                         std::to_string(code) + " added=" + std::to_string(IntOf(r, "added")) +
                             " updated=" + std::to_string(IntOf(r, "updated")) +
                             " skipped=" + std::to_string(IntOf(r, "skipped")));
              command(
                  "passwords.list", nullptr,
                  [shared, command](bool ok, int, CefRefPtr<CefDictionaryValue> d) {
                    PW_FEATURE(f);
                    Test& t = *f->test_;
                    CefRefPtr<CefListValue> entries = d ? d->GetList("entries") : nullptr;
                    for (size_t i = 0; entries && i < entries->GetSize(); ++i) {
                      CefRefPtr<CefDictionaryValue> x = entries->GetDictionary(i);
                      t.ids[Str(x, "username")] = Str(x, "id");
                    }
                    PW_CHECK_F(f, "import-listed",
                               ok && entries && entries->GetSize() == 5 && !t.ids["dave"].empty() &&
                                   !t.ids["erin"].empty(),
                               "entries=" + std::to_string(entries ? entries->GetSize() : 0));
                    CefRefPtr<CefDictionaryValue> args = CefDictionaryValue::Create();
                    args->SetString("id", t.ids["bob"]);
                    command(
                        "passwords.reveal", args,
                        [shared, command](bool ok, int, CefRefPtr<CefDictionaryValue> r) {
                          PW_FEATURE(f);
                          Test& t = *f->test_;
                          CefRefPtr<CefListValue> history = r ? r->GetList("history") : nullptr;
                          CefRefPtr<CefDictionaryValue> old = history && history->GetSize() >= 1
                                                                  ? history->GetDictionary(0)
                                                                  : nullptr;
                          PW_CHECK_F(f, "import-updated-keeps-history",
                                     ok && Str(r, "password") == kChangedPassword && old &&
                                         Str(old, "password") == kShadowPassword,
                                     "");
                          // ---- 10: clipboard.
                          CefRefPtr<CefDictionaryValue> copy = CefDictionaryValue::Create();
                          copy->SetString("id", t.ids["bob"]);
                          copy->SetString("field", "password");
                          command(
                              "passwords.copy", copy,
                              [shared, command](bool ok, int, CefRefPtr<CefDictionaryValue> c) {
                                PW_FEATURE(f);
                                Test& t = *f->test_;
                                PW_CHECK_F(f, "copy-password",
                                           ok && IntOf(c, "clearMs") == 30000 &&
                                               t.clipboard == kChangedPassword &&
                                               t.clipboard_sensitive,
                                           "");
                                Later(
                                    [shared, command] {
                                      PW_FEATURE(f);
                                      Test& t = *f->test_;
                                      PW_CHECK_F(f, "clipboard-cleared-after-delay",
                                                 t.clipboard.empty(), "");
                                      CefRefPtr<CefDictionaryValue> copy =
                                          CefDictionaryValue::Create();
                                      copy->SetString("id", t.ids["alice"]);
                                      copy->SetString("field", "username");
                                      command(
                                          "passwords.copy", copy,
                                          [shared, command](bool ok, int,
                                                            CefRefPtr<CefDictionaryValue> c) {
                                            PW_FEATURE(f);
                                            Test& t = *f->test_;
                                            PW_CHECK_F(f, "copy-username",
                                                       ok && IntOf(c, "clearMs") == 0 &&
                                                           t.clipboard == "alice" &&
                                                           !t.clipboard_sensitive,
                                                       "");
                                            CefRefPtr<CefDictionaryValue> copy =
                                                CefDictionaryValue::Create();
                                            copy->SetString("id", t.ids["alice"]);
                                            copy->SetString("field", "password");
                                            command(
                                                "passwords.copy", copy,
                                                [shared](bool ok, int,
                                                                  CefRefPtr<CefDictionaryValue>) {
                                                  PW_FEATURE(f);
                                                  Test& t = *f->test_;
                                                  // The user copies something else before the delay is over: theirs stays.
                                                  t.clipboard = "copied by the user";
                                                  ++t.clipboard_seq;
                                                  Later(
                                                      [shared] {
                                                        PW_FEATURE(f);
                                                        Test& t = *f->test_;
                                                        PW_CHECK_F(
                                                            f, "clipboard-newer-copy-kept",
                                                            t.clipboard == "copied by the user",
                                                            t.clipboard);
                                                        f->TestDeleteUndo();
                                                      },
                                                      kTestClipboardClearMs + 600);
                                                });
                                          });
                                    },
                                    kTestClipboardClearMs + 600);
                              });
                        });
                  });
            });
      });
}

void PasswordsFeature::TestDeleteUndo() {
  std::shared_ptr<Shared> shared = shared_;
  auto command = [this](const std::string& cmd, CefRefPtr<CefDictionaryValue> args,
                        TestCallback::Done done) {
    BridgeRequest request;
    request.cmd = cmd;
    request.args = args ? args : CefDictionaryValue::Create();
    request.page_host = "settings";
    HandleCommand(request, new TestCallback(std::move(done)));
  };
  auto listed = [](CefRefPtr<CefDictionaryValue> d, const std::string& id) {
    CefRefPtr<CefListValue> entries = d ? d->GetList("entries") : nullptr;
    for (size_t i = 0; entries && i < entries->GetSize(); ++i) {
      if (Str(entries->GetDictionary(i), "id") == id) return true;
    }
    return false;
  };
  CefRefPtr<CefDictionaryValue> args = CefDictionaryValue::Create();
  args->SetString("id", test_->ids["dave"]);
  command(
      "passwords.delete", args,
      [shared, command, listed](bool ok, int code, CefRefPtr<CefDictionaryValue>) {
        PW_FEATURE(f);
        PW_CHECK_F(f, "delete", ok, std::to_string(code));
        command(
            "passwords.list", nullptr,
            [shared, command, listed](bool ok, int, CefRefPtr<CefDictionaryValue> d) {
              PW_FEATURE(f);
              Test& t = *f->test_;
              PW_CHECK_F(f, "deleted-not-listed", ok && !listed(d, t.ids["dave"]), "");
              CefRefPtr<CefDictionaryValue> args = CefDictionaryValue::Create();
              args->SetString("id", t.ids["dave"]);
              command(
                  "passwords.undoDelete", args,
                  [shared, command, listed](bool ok, int code, CefRefPtr<CefDictionaryValue> e) {
                    PW_FEATURE(f);
                    Test& t = *f->test_;
                    PW_CHECK_F(f, "undo-delete",
                               ok && Str(e, "id") == t.ids["dave"] && Str(e, "username") == "dave",
                               std::to_string(code));
                    command(
                        "passwords.list", nullptr,
                        [shared, command, listed](bool ok, int, CefRefPtr<CefDictionaryValue> d) {
                          PW_FEATURE(f);
                          Test& t = *f->test_;
                          PW_CHECK_F(f, "undone-listed-again", ok && listed(d, t.ids["dave"]), "");
                          CefRefPtr<CefDictionaryValue> args = CefDictionaryValue::Create();
                          args->SetString("id", t.ids["alice"]);
                          command("passwords.undoDelete", args,
                                  [shared](bool ok, int code, CefRefPtr<CefDictionaryValue>) {
                                    PW_FEATURE(f);
                                    PW_CHECK_F(f, "undo-of-live-entry-410", !ok && code == 410,
                                               std::to_string(code));
                                    f->TestSettingsShots();
                                  });
                        });
                  });
            });
      });
}

// Step 12: Settings > Passwords in both themes, then the import guide.
void PasswordsFeature::TestSettingsShots() {
  std::shared_ptr<Shared> shared = shared_;
  host_->Prefs().Set("appearance.theme", std::string("light"));
  host_->OpenUrl("veyra://settings/#passwords", OpenDisposition::kCurrentTab, test_->tab_id);
  auto js = [shared](const std::string& code) {
    PasswordsFeature* f = shared->alive ? shared->feature : nullptr;
    if (!f || !f->test_) return;
    auto it = f->tabs_.find(f->test_->tab_id);
    CefRefPtr<CefBrowser> b = it == f->tabs_.end() ? nullptr : it->second.browser;
    if (b && b->GetMainFrame())
      b->GetMainFrame()->ExecuteJavaScript(code, b->GetMainFrame()->GetURL(), 0);
  };
  // Steps, each after its delay: a screenshot ("shot:<name>"), a theme ("theme:<name>"), script in the page.
  struct Step {
    std::string what;
    int delay_ms;
  };
  auto steps = std::make_shared<std::vector<Step>>(std::vector<Step>{
      {"shot:settings-light", 3500},
      {"theme:dark", kShotPauseMs},
      {"shot:settings-dark", 1200},
      {"js:document.getElementById('passwords-import-guide')?.scrollIntoView({block: 'center'});",
       kShotPauseMs},
      {"shot:settings-import-dark", 1000},
      {"theme:light", kShotPauseMs},
      {"shot:settings-import-light", 1200},
      {"js:document.querySelector('#passwords-import-guide button')?.click();", kShotPauseMs},
      {"shot:import-guide-light", 1500},
      {"theme:dark", kShotPauseMs},
      {"shot:import-guide-dark", 1200},
      {"finish", kShotPauseMs},
  });
  auto run = std::make_shared<std::function<void(size_t)>>();
  *run = [shared, js, steps, run](size_t i) {
    if (i >= steps->size()) return;
    Later(
        [shared, js, steps, run, i] {
          PW_FEATURE(f);
          const std::string& what = (*steps)[i].what;
          if (what.rfind("shot:", 0) == 0) {
            LOG(WARNING) << "PWDTEST shot " << what.substr(5);
          } else if (what.rfind("theme:", 0) == 0) {
            f->host_->Prefs().Set("appearance.theme", what.substr(6));
          } else if (what.rfind("js:", 0) == 0) {
            js(what.substr(3));
          } else {
            *run = nullptr;  // Breaks the cycle.
            f->host_->Prefs().Set("appearance.theme", std::string("light"));
            return f->TestTwoStepStart();
          }
          (*run)(i + 1);
        },
        (*steps)[i].delay_ms);
  };
  (*run)(0);
}
// ---- 13..19: identifier-first sign-ins (twostep.html: page 1 the email + "Next", page 2 the password).
namespace {
constexpr char kDana[] = "dana@example.test";
constexpr char kDanaPassword[] = "Dana-Pass!42";
constexpr char kErik[] = "erik@example.test";
constexpr char kErikPassword[] = "Erik-Pass!43";
constexpr char kFay[] = "fay@example.test";
constexpr char kBlankPassword[] = "Blank-Pass!44";  // Saved without a username, then fay's.
}  // namespace

void PasswordsFeature::TestTwoStepStart() {
  Test& t = *test_;
  // 13: SPA (page 2 replaces page 1, no navigation), no username on page 2 -> saved as dana.
  t.ts_step = "dana";
  t.offer_phase = "ts-dana";
  t.await = "PWDTEST ts-id-ready-save";
  host_->OpenUrl(t.a + "/pwd/twostep.html?mode=spa&hidden=0&phase=save&user=dana",
                 OpenDisposition::kCurrentTab, t.tab_id);
}

void PasswordsFeature::TestTwoStep(const std::string& title) {
  Test& t = *test_;
  std::shared_ptr<Shared> shared = shared_;
  auto click = [shared](int x, int y, int delay_ms) {
    Later(
        [shared, x, y] {
          PW_FEATURE(f);
          auto it = f->tabs_.find(f->test_->tab_id);
          Click(it == f->tabs_.end() ? nullptr : it->second.browser, x, y);
        },
        delay_ms);
  };
  auto command = [this](const std::string& cmd, CefRefPtr<CefDictionaryValue> args,
                        TestCallback::Done done) {
    BridgeRequest request;
    request.cmd = cmd;
    request.args = args ? args : CefDictionaryValue::Create();
    request.page_host = "ui";
    HandleCommand(request, new TestCallback(std::move(done)));
  };
  const std::string user = t.ts_step == "fill-nav" ? kErik : kDana;
  const std::string password = t.ts_step == "fill-nav" ? kErikPassword : kDanaPassword;

  if (title == "PWDTEST ts-id-ready-save") {
    t.await = "PWDTEST ts-pw-ready-save";
    click(100, 220, 300);  // "Next" (the page filled the email).
    return;
  }
  if (title == "PWDTEST ts-pw-ready-save") {
    if (t.ts_step == "intruder") {
      // 15: another site's identifier is the newest in this tab now; a password page of the site
      // under test without a username field must not get it -> saved without a username.
      t.ts_step = "blank";
      t.offer_phase = "ts-blank";
      t.await = "PWDTEST ts-pw-ready-save";
      host_->OpenUrl(t.a + "/pwd/twostep-pw.html?hidden=0&phase=save&user=fay",
                     OpenDisposition::kCurrentTab, t.tab_id);
      return;
    }
    click(100, 220, 300);  // "Sign in": posts, navigates -> the offer (TestTwoStepOffer).
    return;
  }
  // ---- 17..19: revisit: the chooser on the email field fills the email only, the password step
  // gets the password after that pick.
  if (title == "PWDTEST ts-id-ready-fill") {
    t.await = "PWDTEST ts-id-focused";
    click(60, 75, 300);  // Into the email field.
    return;
  }
  if (title == "PWDTEST ts-id-focused") {
    const bool shot = t.ts_step == "fill-spa";
    if (shot) {
      // The chooser the email field opened (its note: the password follows on the next step).
      Later([] { LOG(WARNING) << "PWDTEST shot ts-chooser-identifier"; }, 1200);
    }
    Later(
        [shared, command, user] {
          PW_FEATURE(f);
          Test& t = *f->test_;
          CefRefPtr<CefDictionaryValue> args = CefDictionaryValue::Create();
          args->SetInt("tabId", t.tab_id);
          command("passwords.forTab", args,
                  [shared, command, user](bool ok, int, CefRefPtr<CefDictionaryValue> d) {
                    PW_FEATURE(f);
                    Test& t = *f->test_;
                    CefRefPtr<CefListValue> accounts = d ? d->GetList("accounts") : nullptr;
                    bool has = false;
                    for (size_t i = 0; accounts && i < accounts->GetSize(); ++i) {
                      has = has || Str(accounts->GetDictionary(i), "id") == t.ids[user];
                    }
                    PW_CHECK_F(f, "ts-" + t.ts_step + "-chooser-on-identifier",
                               ok && Str(d, "field") == "login" && Str(d, "step") == "identifier" && has,
                               Str(d, "field") + " step=" + Str(d, "step") +
                                   " accounts=" + std::to_string(accounts ? accounts->GetSize() : 0));
                    if (t.ts_step == "fill-spa") {
                      // fay was typed on the identifier step of this site in this tab last.
                      PW_CHECK_F(f, "ts-chooser-preselects-typed-identifier",
                                 Str(d, "preselect") == t.ids[kFay], Str(d, "preselect"));
                    }
                    CefRefPtr<CefDictionaryValue> fill = CefDictionaryValue::Create();
                    fill->SetInt("tabId", t.tab_id);
                    fill->SetString("id", t.ids[user]);
                    t.await = "PWDTEST ts-id-filled";
                    command("passwords.fill", fill,
                            [shared](bool ok, int code, CefRefPtr<CefDictionaryValue>) {
                              PW_FEATURE(f);
                              PW_CHECK_F(f, "ts-" + f->test_->ts_step + "-identifier-fill-accepted", ok,
                                         std::to_string(code));
                            });
                  });
        },
        shot ? 1200 + kShotPauseMs : 400);
    return;
  }
  if (title.rfind("PWDTEST ts-id-filled", 0) == 0) {
    // The email only; the page's hidden password input got nothing.
    PW_CHECK("ts-" + t.ts_step + "-identifier-only-filled",
             title == "PWDTEST ts-id-filled u=" + user + " trap=", title);
    if (t.ts_step == "frame") {
      // 19: with that pick held, a login form in a cross-site frame is still refused.
      t.refused_mark = test_refused_frame_messages_;
      t.await = "PWDTEST frame-ready";
      host_->OpenUrl(t.a + "/pwd/frame.html", OpenDisposition::kCurrentTab, t.tab_id);
      return;
    }
    t.await = "PWDTEST ts-pw-filled";
    click(100, 220, 600);  // "Next": page 2 focuses its password field.
    return;
  }
  if (title.rfind("PWDTEST ts-pw-filled", 0) == 0) {
    PW_CHECK("ts-" + t.ts_step + "-password-step-filled-after-pick",
             title == "PWDTEST ts-pw-filled p=" + password, title);
    if (t.ts_step == "fill-spa") {
      // 18: the same with a real navigation to page 2 and its hidden username (never written).
      t.ts_step = "fill-nav";
      t.await = "PWDTEST ts-id-ready-fill";
      host_->OpenUrl(t.a + "/pwd/twostep.html?mode=nav&hidden=1&phase=fill&user=erik",
                     OpenDisposition::kCurrentTab, t.tab_id);
    } else {
      t.ts_step = "frame";
      t.await = "PWDTEST ts-id-ready-fill";
      host_->OpenUrl(t.a + "/pwd/twostep.html?mode=spa&hidden=0&phase=fill&user=dana",
                     OpenDisposition::kCurrentTab, t.tab_id);
    }
    return;
  }
  if (title.rfind("PWDTEST frame-ready", 0) == 0 && t.ts_step == "frame") {
    click(60, 85, 300);  // The cross-site frame's username field.
    Later(
        [shared, command] {
          PW_FEATURE(f);
          Test& t = *f->test_;
          PW_CHECK_F(f, "ts-cross-site-frame-refused-after-pick",
                     f->test_refused_frame_messages_ > t.refused_mark &&
                         t.last_title.rfind("PWDTEST frame-filled", 0) != 0,
                     std::to_string(f->test_refused_frame_messages_ - t.refused_mark) + " " +
                         t.last_title);
          CefRefPtr<CefDictionaryValue> args = CefDictionaryValue::Create();
          args->SetInt("tabId", t.tab_id);
          command("passwords.forTab", args, [shared](bool ok, int, CefRefPtr<CefDictionaryValue> d) {
            PW_FEATURE(f);
            PW_CHECK_F(f, "ts-cross-site-frame-no-field", ok && Str(d, "field") == "none", Str(d, "field"));
            f->TestFinish();
          });
        },
        2000);
    return;
  }
  LOG(WARNING) << "PWDTEST two-step: unhandled " << title;
}

// An offer of steps 13..16: check it, press its button, then the vault.
void PasswordsFeature::TestTwoStepOffer(const std::string& phase) {
  Test& t = *test_;
  std::shared_ptr<Shared> shared = shared_;
  // Screenshots of the notice bar: the save question with the email, the username update.
  const std::string shot = phase == "ts-dana" ? "ts-offer-save" : phase == "ts-fay" ? "ts-offer-username" : "";
  if (!shot.empty() && t.ts_shots.insert(shot).second) {
    LOG(WARNING) << "PWDTEST shot " << shot;
    Later(
        [shared, phase] {
          PW_FEATURE(f);
          if (f->offer_) f->TestTwoStepOffer(phase);
        },
        kShotPauseMs);
    return;
  }
  const Offer& o = *offer_;
  if (phase == "ts-dana") {
    PW_CHECK("ts-spa-capture-with-identifier",
             o.origin == t.a && o.username == kDana && o.update_id.empty() && o.rename_id.empty() &&
                 o.password == kDanaPassword,
             o.origin + " " + o.username);
  } else if (phase == "ts-erik") {
    PW_CHECK("ts-nav-hidden-username-capture",
             o.origin == t.a && o.username == kErik && o.update_id.empty() && o.rename_id.empty() &&
                 o.password == kErikPassword,
             o.origin + " " + o.username);
  } else if (phase == "ts-blank") {
    PW_CHECK("ts-other-site-identifier-not-attached",
             o.origin == t.a && o.username.empty() && o.update_id.empty() && o.rename_id.empty() &&
                 o.password == kBlankPassword,
             o.origin + " [" + o.username + "]");
  } else if (phase == "ts-fay") {
    PW_CHECK("ts-offer-username-for-blank-entry",
             o.origin == t.a && o.username == kFay && !t.ids[""].empty() && o.rename_id == t.ids[""] &&
                 o.update_id.empty() && o.password == kBlankPassword,
             o.username + " rename=" + o.rename_id);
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
  Later(
      [shared, phase, command] {
        PW_FEATURE(f);
        command("passwords.list", nullptr, [shared, phase, command](bool ok, int, CefRefPtr<CefDictionaryValue> d) {
          PW_FEATURE(f);
          Test& t = *f->test_;
          CefRefPtr<CefListValue> entries = d ? d->GetList("entries") : nullptr;
          bool blank_listed = false;
          t.ids.erase("");
          for (size_t i = 0; entries && i < entries->GetSize(); ++i) {
            CefRefPtr<CefDictionaryValue> x = entries->GetDictionary(i);
            if (Str(x, "origin") != t.a) continue;
            t.ids[Str(x, "username")] = Str(x, "id");
            if (Str(x, "username").empty()) blank_listed = true;
          }
          auto open = [f](const std::string& url) {
            f->host_->OpenUrl(url, OpenDisposition::kCurrentTab, f->test_->tab_id);
          };
          if (phase == "ts-dana") {
            PW_CHECK_F(f, "ts-dana-listed", ok && !t.ids[kDana].empty(), "");
            // 14: a real navigation to page 2, which keeps a hidden read-only copy of the email.
            t.ts_step = "erik";
            t.offer_phase = "ts-erik";
            t.await = "PWDTEST ts-id-ready-save";
            open(t.a + "/pwd/twostep.html?mode=nav&hidden=1&phase=save&user=erik");
          } else if (phase == "ts-erik") {
            PW_CHECK_F(f, "ts-erik-listed", ok && !t.ids[kErik].empty(), "");
            // 15: an identifier typed on the other site (localhost), then (TestTwoStep) a password
            // page of this one.
            t.ts_step = "intruder";
            t.await = "PWDTEST ts-id-ready-save";
            open(t.b + "/pwd/twostep.html?mode=spa&hidden=0&phase=save&user=intruder");
          } else if (phase == "ts-blank") {
            PW_CHECK_F(f, "ts-blank-listed", ok && blank_listed, "");
            // 16: the saved login without a username is used with a known identifier: Veyra offers
            // to give it that username (a new entry replaces it, keeping its password and history).
            t.ts_step = "fay";
            t.offer_phase = "ts-fay";
            t.await = "PWDTEST ts-id-ready-save";
            open(t.a + "/pwd/twostep.html?mode=spa&hidden=0&phase=save&user=fay");
          } else {
            PW_CHECK_F(f, "ts-blank-entry-renamed", ok && !blank_listed && !t.ids[kFay].empty(), "");
            CefRefPtr<CefDictionaryValue> args = CefDictionaryValue::Create();
            args->SetString("id", t.ids[kFay]);
            command("passwords.reveal", args, [shared](bool ok, int code, CefRefPtr<CefDictionaryValue> r) {
              PW_FEATURE(f);
              Test& t = *f->test_;
              PW_CHECK_F(f, "ts-renamed-keeps-password", ok && Str(r, "password") == kBlankPassword,
                         std::to_string(code));
              // 17: revisit, SPA.
              t.ts_step = "fill-spa";
              t.await = "PWDTEST ts-id-ready-fill";
              f->host_->OpenUrl(t.a + "/pwd/twostep.html?mode=spa&hidden=0&phase=fill&user=dana",
                                OpenDisposition::kCurrentTab, t.tab_id);
            });
          }
        });
      },
      700);
}

void PasswordsFeature::TestFinish() {
  if (!test_ || test_->done) return;
  test_->done = true;
  test_copy_ = nullptr;
  test_clear_ = nullptr;
  LOG(WARNING) << "PWDTEST RESULT " << (test_->ok ? "PASS" : "FAIL");
  std::shared_ptr<Shared> shared = shared_;
  Later([shared] {
    if (!shared->alive || !shared->feature->host_) return;
    for (const TabInfo& t : shared->feature->host_->AllTabs()) shared->feature->host_->CloseTab(t.tab_id);
  }, 500);
}

}  // namespace veyra
