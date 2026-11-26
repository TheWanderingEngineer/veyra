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
    if (!IsCandidateType(f.type)) continue;  // hidden, checkbox, submit: the watch skips them too.
    f.autocomplete = Lower(a["autocomplete"]);
    f.hints = Lower(a["name"] + " " + a["id"] + " " + a["placeholder"] + " " + a["aria-label"]);
    f.visible = Lower(a["style"]).find("display:none") == std::string::npos;
    f.disabled = a.count("disabled") > 0 || a.count("readonly") > 0;
    if (f.type == "password") f.value = a["value"];
    out.push_back(f);
  }
  return out;
}

FormRoles Classify(const std::string& html) { return ClassifyForm(Fields(html)); }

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
