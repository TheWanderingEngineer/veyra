// Covers: PWD-002 (login form classification on HTML fixtures)
//
// The fixtures are HTML snippets; a tiny parser turns their <input> tags into the FieldInfo list the
// renderer-side watch builds from the live DOM (type, autocomplete, name/id/placeholder/aria-label
// hints, hidden = style="display:none" or type=hidden, disabled, value of password inputs).

#include "app/features/passwords/core/form_classifier.h"

#include <cctype>
#include <map>
#include <string>
#include <vector>

#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra::passwords;

namespace {

std::string Lower(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

// Attributes of every <input ...> tag in |html|, in order.
std::vector<std::map<std::string, std::string>> Inputs(const std::string& html) {
  std::vector<std::map<std::string, std::string>> out;
  size_t pos = 0;
  while ((pos = Lower(html).find("<input", pos)) != std::string::npos) {
    const size_t end = html.find('>', pos);
    const std::string tag = html.substr(pos + 6, end - pos - 6);
    std::map<std::string, std::string> attrs;
    size_t i = 0;
    while (i < tag.size()) {
      while (i < tag.size() && (std::isspace(static_cast<unsigned char>(tag[i])) || tag[i] == '/')) ++i;
      size_t n = i;
      while (n < tag.size() && tag[n] != '=' && !std::isspace(static_cast<unsigned char>(tag[n]))) ++n;
      std::string name = Lower(tag.substr(i, n - i));
      std::string value;
      if (n < tag.size() && tag[n] == '=') {
        ++n;
        const char q = tag[n];
        if (q == '"' || q == '\'') {
          const size_t close = tag.find(q, n + 1);
          value = tag.substr(n + 1, close - n - 1);
          n = close + 1;
        } else {
          size_t e = n;
          while (e < tag.size() && !std::isspace(static_cast<unsigned char>(tag[e]))) ++e;
          value = tag.substr(n, e - n);
          n = e;
        }
      }
      if (!name.empty()) attrs[name] = value;
      i = n;
    }
    out.push_back(attrs);
    pos = end;
  }
  return out;
}

std::vector<FieldInfo> Fields(const std::string& html) {
  std::vector<FieldInfo> out;
  for (auto& a : Inputs(html)) {
    FieldInfo f;
    f.type = Lower(a.count("type") ? a["type"] : "text");
    if (f.type == "text") f.type = "text";
    f.autocomplete = Lower(a["autocomplete"]);
    // checkbox, submit, hidden (unless autocomplete=username): the watch skips them too.
    if (!IsCandidateField(f.type, f.autocomplete)) continue;
    f.hints = Lower(a["name"] + " " + a["id"] + " " + a["placeholder"] + " " + a["aria-label"]);
    const std::string style = Lower(a["style"]);
    f.visible = f.type != "hidden" && a.count("hidden") == 0 &&
                style.find("display:none") == std::string::npos &&
                style.find("opacity:0") == std::string::npos && Lower(a["aria-hidden"]) != "true";
    f.disabled = a.count("disabled") > 0;
    f.readonly = a.count("readonly") > 0;
    if (f.type == "password") f.value = a["value"];
    out.push_back(f);
  }
  return out;
}

FormRoles Classify(const std::string& html, bool next_button = false) {
  return ClassifyForm(Fields(html), next_button);
}

}  // namespace

TEST(PasswordsForm, SimpleLogin) {
  const FormRoles r = Classify(R"(<form>
      <input type="email" name="email" placeholder="Email">
      <input type="password" name="pass">
      <input type="checkbox" name="remember"><input type="submit" value="Sign in"></form>)");
  EXPECT_EQ(r.kind, FormKind::kLogin);
  EXPECT_EQ(r.username, 0);
  EXPECT_EQ(r.password, 1);
  EXPECT_EQ(r.new_password, -1);
  EXPECT_STREQ(FocusRole(r, 0), "login");
  EXPECT_STREQ(FocusRole(r, 1), "login");
}

TEST(PasswordsForm, AutocompleteWins) {
  // A search box first, then the labelled username far from the password.
  const FormRoles r = Classify(R"(<input type=search name=q>
      <input name=login_id autocomplete="username">
      <input name="nickname">
      <input type=password autocomplete="current-password">)");
  EXPECT_EQ(r.kind, FormKind::kLogin);
  EXPECT_EQ(r.username, 0);  // Index among candidate fields (search is not one).
  EXPECT_EQ(r.password, 2);
}

TEST(PasswordsForm, UsernamePrefersHints) {
  const FormRoles r = Classify(R"(<input name="user_login"><input name="captcha_code">
      <input type=password name=pwd>)");
  EXPECT_EQ(r.username, 0);  // Not the captcha just before the password.
  EXPECT_EQ(r.password, 2);
}

TEST(PasswordsForm, Signup) {
  const FormRoles r = Classify(R"(<input name=username><input type=email name=email>
      <input type=password name=password value="Abc!12345"><input type=password name=password2 value="Abc!12345">)");
  EXPECT_EQ(r.kind, FormKind::kSignup);
  EXPECT_EQ(r.new_password, 2);
  EXPECT_EQ(r.confirm, 3);
  EXPECT_EQ(r.username, 1);  // email is preferred over the plain name field
  EXPECT_STREQ(FocusRole(r, 2), "new");
  EXPECT_STREQ(FocusRole(r, 1), "none");  // No account chooser on a signup form.
}

TEST(PasswordsForm, SignupByAutocomplete) {
  const FormRoles r = Classify(R"(<input autocomplete=username name=u>
      <input type=password autocomplete=new-password id=np>)");
  EXPECT_EQ(r.kind, FormKind::kSignup);
  EXPECT_EQ(r.new_password, 1);
  EXPECT_EQ(r.password, -1);
}

TEST(PasswordsForm, SingleNewPasswordByHint) {
  const FormRoles r = Classify(R"(<input name=email><input type=password name="create_password">)");
  EXPECT_EQ(r.kind, FormKind::kSignup);
  EXPECT_EQ(r.new_password, 1);
}

TEST(PasswordsForm, ChangePassword) {
  const FormRoles r = Classify(R"(<input type=password name=current value="old-one">
      <input type=password name=new value="New-One-2"><input type=password name=confirm value="New-One-2">)");
  EXPECT_EQ(r.kind, FormKind::kChangePassword);
  EXPECT_EQ(r.password, 0);
  EXPECT_EQ(r.new_password, 1);
  EXPECT_EQ(r.confirm, 2);
}

TEST(PasswordsForm, TwoDifferentValuesAreCurrentAndNew) {
  const FormRoles r = Classify(R"(<input type=password name=a value="one"><input type=password name=b value="two">)");
  EXPECT_EQ(r.kind, FormKind::kChangePassword);
  EXPECT_EQ(r.password, 0);
  EXPECT_EQ(r.new_password, 1);
}

TEST(PasswordsForm, TwoEmptyWithOldHint) {
  const FormRoles r = Classify(R"(<input type=password name=old_password><input type=password name=password>)");
  EXPECT_EQ(r.kind, FormKind::kChangePassword);
}

TEST(PasswordsForm, HiddenPasswordIgnoredWhenAVisibleOneExists) {
  const FormRoles r = Classify(R"(<input name=user><input type=password name=trap style="display:none">
      <input type=password name=pass>)");
  EXPECT_EQ(r.kind, FormKind::kLogin);
  EXPECT_EQ(r.password, 2);
}

TEST(PasswordsForm, ShowPasswordToggle) {
  // The page switched the password input to type=text ("show password").
  const FormRoles r = Classify(R"(<input name=user><input type=text name=pass autocomplete=current-password>)");
  EXPECT_EQ(r.kind, FormKind::kLogin);
  EXPECT_EQ(r.password, 1);
  EXPECT_EQ(r.username, 0);
}

TEST(PasswordsForm, UsernameFirstStep) {
  const FormRoles r = Classify(R"(<input type=email name=identifier autocomplete="username webauthn">)");
  EXPECT_EQ(r.kind, FormKind::kUsernameOnly);
  EXPECT_EQ(r.username, 0);
  EXPECT_STREQ(FocusRole(r, 0), "login");
}

TEST(PasswordsForm, NotALoginForm) {
  EXPECT_EQ(Classify(R"(<input name=q type=search><input name=city>)").kind, FormKind::kNone);
  EXPECT_EQ(Classify(R"(<input name=first><input name=last><input type=tel name=phone>)").kind, FormKind::kNone);
  // A one-time code is never the username.
  const FormRoles otp = Classify(R"(<input name=code autocomplete=one-time-code><input type=password name=p>)");
  EXPECT_EQ(otp.username, -1);
  EXPECT_EQ(otp.kind, FormKind::kLogin);
}

TEST(PasswordsForm, DisabledFieldsIgnored) {
  const FormRoles r = Classify(R"(<input name=user disabled><input type=password name=p>)");
  EXPECT_EQ(r.username, -1);
  EXPECT_EQ(r.password, 1);
}

// Which clicks in a login form's scope may be the sign-in (script sign-ins included).
TEST(PasswordsForm, ClickMayCommit) {
  // Submit buttons, links and button-like elements.
  EXPECT_TRUE(ClickMayCommit("button", "submit", "sign in"));
  EXPECT_TRUE(ClickMayCommit("button", "", "continue"));
  EXPECT_TRUE(ClickMayCommit("input", "submit", "log in"));
  EXPECT_TRUE(ClickMayCommit("input", "image", ""));
  EXPECT_TRUE(ClickMayCommit("a", "", "sign in"));
  // A <div> sign-in button of a script sign-in.
  EXPECT_TRUE(ClickMayCommit("div", "", "login-button next"));
  EXPECT_TRUE(ClickMayCommit("span", "", ""));
  // Form fields themselves: focusing them is not a sign-in.
  EXPECT_FALSE(ClickMayCommit("input", "password", ""));
  EXPECT_FALSE(ClickMayCommit("input", "text", "username"));
  EXPECT_FALSE(ClickMayCommit("input", "checkbox", "remember me"));
  EXPECT_FALSE(ClickMayCommit("select", "", ""));
  EXPECT_FALSE(ClickMayCommit("textarea", "", ""));
  EXPECT_FALSE(ClickMayCommit("label", "", "password"));
  EXPECT_FALSE(ClickMayCommit("button", "reset", "clear"));
  // Controls that do not sign in: dismiss, reveal, elsewhere.
  EXPECT_FALSE(ClickMayCommit("button", "button", "cancel"));
  EXPECT_FALSE(ClickMayCommit("button", "button", "close dialog"));
  EXPECT_FALSE(ClickMayCommit("button", "", "x"));
  EXPECT_FALSE(ClickMayCommit("button", "", " \xC3\x97 "));
  EXPECT_FALSE(ClickMayCommit("button", "button", "show password"));
  EXPECT_FALSE(ClickMayCommit("button", "button", "toggle-visibility"));
  EXPECT_FALSE(ClickMayCommit("a", "", "forgot your password?"));
  EXPECT_FALSE(ClickMayCommit("a", "", "sign up"));
  EXPECT_FALSE(ClickMayCommit("a", "", "create account"));
  EXPECT_FALSE(ClickMayCommit("a", "", "register"));
  // A sign-up form's own button commits.
  EXPECT_TRUE(ClickMayCommit("button", "submit", "create account"));
  EXPECT_TRUE(ClickMayCommit("button", "", "sign up"));
  EXPECT_FALSE(ClickMayCommit("button", "", "go back"));
  // Whole words only.
  EXPECT_TRUE(ClickMayCommit("button", "submit", "showcase login"));
  EXPECT_TRUE(ClickMayCommit("button", "submit", "sign in to backend"));
}

// Identifier-first sign-ins (Google, Microsoft, Apple, Amazon): the first page asks only for the
// email or phone, the second only for the password.
TEST(PasswordsForm, IdentifierStepWithHiddenPasswordTrap) {
  // Google's identifier page keeps a password input the user never sees: not a password form.
  const FormRoles r = Classify(R"(<input type=email name=identifier id=identifierId
      autocomplete="username webauthn">
      <input type=password name=hiddenPassword aria-hidden="true" tabindex="-1">)");
  EXPECT_EQ(r.kind, FormKind::kUsernameOnly);
  EXPECT_EQ(r.username, 0);
  EXPECT_FALSE(r.username_hidden);
  EXPECT_EQ(r.password, -1);
  EXPECT_STREQ(FocusRole(r, 0), "login");
  EXPECT_STREQ(FormStep(r), "identifier");
  // A hidden password input holding a value at capture time (a site copying the password) counts.
  const FormRoles copied = Classify(R"(<input name=user autocomplete=username>
      <input type=password name=pw style="display:none" value="Typed-Pass!1">)");
  EXPECT_EQ(copied.kind, FormKind::kLogin);
  EXPECT_EQ(copied.password, 1);
}

TEST(PasswordsForm, IdentifierStepWithoutAutocomplete) {
  // type=email alone.
  EXPECT_EQ(Classify(R"(<input type=email name=loginfmt>)").kind, FormKind::kUsernameOnly);
  // Username / email / phone hints, autocomplete tel.
  EXPECT_EQ(Classify(R"(<input name="ap_email_or_phone" placeholder="Email or mobile phone number">)").kind,
            FormKind::kUsernameOnly);
  EXPECT_EQ(Classify(R"(<input type=tel name=mobile autocomplete=tel>)").kind, FormKind::kUsernameOnly);
  // A lone field with nothing username-like: only with a Next / Continue button.
  EXPECT_EQ(Classify(R"(<input name=q1>)").kind, FormKind::kNone);
  const FormRoles next = Classify(R"(<input name=q1>)", /*next_button=*/true);
  EXPECT_EQ(next.kind, FormKind::kUsernameOnly);
  EXPECT_EQ(next.username, 0);
  // Never a captcha or one-time-code field, even with a Next button.
  EXPECT_EQ(Classify(R"(<input name=captcha_answer>)", true).kind, FormKind::kNone);
  EXPECT_EQ(Classify(R"(<input name=code autocomplete=one-time-code>)", true).kind, FormKind::kNone);
  // Several visible text fields without autocomplete: an ordinary form, not a sign-in step.
  EXPECT_EQ(Classify(R"(<input type=email name=email><input name=name>)", true).kind, FormKind::kNone);
  // A read-only lone field is no step either.
  EXPECT_EQ(Classify(R"(<input type=email name=email readonly>)").kind, FormKind::kNone);
  // autocomplete=off on the email field (Apple's sign-in) does not hide it.
  EXPECT_EQ(Classify(R"(<input type=text id=account_name_text_field autocomplete=off
      aria-label="Email or Phone Number">)").kind,
            FormKind::kUsernameOnly);
}

TEST(PasswordsForm, AutocompleteOffUsername) {
  // autocomplete=off on a field that says username / email is still the username...
  EXPECT_EQ(Classify(R"(<input name=email autocomplete=off><input type=password name=p>)").username, 0);
  EXPECT_EQ(Classify(R"(<input type=email name=x autocomplete=off><input type=password name=p>)").username, 0);
  // ...one that says nothing is not.
  EXPECT_EQ(Classify(R"(<input name=field7 autocomplete=off><input type=password name=p>)").username, -1);
}

TEST(PasswordsForm, PasswordStepWithHiddenUsername) {
  // Google's password page: the identifier kept in a hidden, read-only input marked username.
  const FormRoles r = Classify(R"(<input type=email name=identifier autocomplete=username hidden readonly
      value="you@example.com"><input type=password name=Passwd autocomplete=current-password>)");
  EXPECT_EQ(r.kind, FormKind::kLogin);
  EXPECT_EQ(r.username, 0);
  EXPECT_TRUE(r.username_hidden);  // Read at capture, never filled.
  EXPECT_EQ(r.password, 1);
  EXPECT_STREQ(FormStep(r), "password");
  // type=hidden with autocomplete=username.
  const FormRoles h = Classify(R"(<input type=hidden name=user autocomplete=username value=me>
      <input type=password name=p>)");
  EXPECT_EQ(h.kind, FormKind::kLogin);
  EXPECT_EQ(h.username, 0);
  EXPECT_TRUE(h.username_hidden);
  // Other hidden inputs are no candidates at all.
  EXPECT_EQ(Classify(R"(<input type=hidden name=csrf value=x><input type=password name=p>)").password, 0);
  // A visible username marked username wins over the hidden copy.
  const FormRoles both = Classify(R"(<input type=hidden autocomplete=username name=u0>
      <input name=u1 autocomplete=username><input type=password name=p>)");
  EXPECT_EQ(both.username, 1);
  EXPECT_FALSE(both.username_hidden);
  // A hidden username alone is no sign-in step.
  EXPECT_EQ(Classify(R"(<input type=hidden autocomplete=username name=u value=me>)").kind, FormKind::kNone);
  // No username at all on a password-only page.
  const FormRoles none = Classify(R"(<input type=password name=Passwd autocomplete=current-password>)");
  EXPECT_EQ(none.kind, FormKind::kLogin);
  EXPECT_EQ(none.username, -1);
}

TEST(PasswordsForm, ReadonlyFieldsIgnored) {
  // Read-only inputs are not typed into: neither the username (unless marked) nor a password.
  const FormRoles r = Classify(R"(<input name=user readonly><input name=login><input type=password name=p>)");
  EXPECT_EQ(r.username, 1);
  EXPECT_EQ(Classify(R"(<input name=user><input type=password name=p readonly>)").password, -1);
}

TEST(PasswordsForm, NextLabel) {
  EXPECT_TRUE(IsNextLabel("next"));
  EXPECT_TRUE(IsNextLabel("  continue "));
  EXPECT_TRUE(IsNextLabel("identifiernext next"));
  EXPECT_TRUE(IsNextLabel("weiter"));
  EXPECT_FALSE(IsNextLabel("sign in"));
  EXPECT_FALSE(IsNextLabel("nextpage"));  // Whole words only.
  EXPECT_FALSE(IsNextLabel(""));
}
