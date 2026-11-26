// Login form classification (PWD-002): which inputs of a form are the username, the current
// password, a new password and its confirmation. The renderer-side watch (password_renderer.cc)
// reads the inputs of the form around a focused or submitted field through the browser's own DOM
// getters and passes them here; nothing in this file sees the page's JavaScript. No CEF dependency
// (unit tested on HTML fixtures: tests/unit/passwords_form_test.cc).
//
// Rules, in order:
//   - Candidates: text-like inputs (text, email, tel, number, url, search excluded) and password
//     inputs (type=password, or a text input with autocomplete current-password / new-password: a
//     "show password" toggle). Disabled inputs are ignored. If any password input is visible,
//     hidden ones are ignored.
//   - autocomplete="current-password" / "new-password" decide. Unlabelled password inputs: one is
//     the current password unless its name, id, placeholder or label say new/create/register/
//     signup/confirm; two are new + confirmation when their values are equal (or, while empty, when
//     the first does not say current/old), else current + new; three or more: current, new,
//     confirmation.
//   - Username: autocomplete="username" (or "email"); otherwise the last visible text-like input
//     before the first password input, preferring one whose hints say user/login/email/account;
//     never a one-time-code, search or captcha input.
//   - A form with a username input marked autocomplete="username" and no password input is a
//     username-first step (kUsernameOnly).

#pragma once

#include <string>
#include <vector>

namespace veyra::passwords {

struct FieldInfo {
  std::string type;          // Lowercase input type ("" = text).
  std::string autocomplete;  // Lowercase autocomplete attribute.
  // Lowercase name, id, placeholder and aria-label joined by spaces: hints only.
  std::string hints;
  bool visible = true;
  bool disabled = false;
  // Password inputs only, at capture time (empty while just focused).
  std::string value;
};

enum class FormKind { kNone, kLogin, kSignup, kChangePassword, kUsernameOnly };

struct FormRoles {
  FormKind kind = FormKind::kNone;
  int username = -1;
  int password = -1;  // Current password.
  int new_password = -1;
  int confirm = -1;
};

FormRoles ClassifyForm(const std::vector<FieldInfo>& fields);

// The role of input |index| for the account chooser: "login" (username or current password),
// "new" (new password or confirmation), "none".
const char* FocusRole(const FormRoles& roles, int index);

// Candidate inputs of interest: worth reading (type is text-like or password).
bool IsCandidateType(const std::string& lowercase_type);

// A click (or Space / Enter on a focused element) in the scope of a login form: may it be the
// sign-in, so that typed credentials are worth reporting as "pending"? The renderer passes what it
// read with the browser's own getters: the clicked control (the closest button, link or
// role=button / role=link element, else the clicked element itself), lowercase:
//   tag    tag name ("button", "a", "div", ...; "a" for role=link elements);
//   type   the type attribute (inputs and buttons);
//   label  aria-label, title, value, id, name and, when at most 60 bytes, the text content.
// Never: form fields themselves (inputs other than submit / image / button, select, textarea,
// option, label), controls whose label says they cancel, close, go back, show or hide the password,
// or help with a forgotten one, and links to sign-up or reset pages (a sign-up form's own "Create
// account" button does commit).
// Everything else may: real submit buttons, links and button-like elements, and plain elements
// with a click handler (sign-ins done by script with a <div> as button). A "pending" capture only
// becomes a save prompt if the page then navigates without coming back to a login form, or the
// password field goes away.
bool ClickMayCommit(const std::string& tag, const std::string& type, const std::string& label);

}  // namespace veyra::passwords
