#include "app/features/passwords/core/form_classifier.h"

#include <initializer_list>
#include <string_view>

namespace veyra::passwords {
namespace {

bool HasToken(const std::string& autocomplete, std::string_view token) {
  size_t i = 0;
  while (i < autocomplete.size()) {
    while (i < autocomplete.size() && autocomplete[i] == ' ') ++i;
    size_t end = autocomplete.find(' ', i);
    if (end == std::string::npos) end = autocomplete.size();
    if (std::string_view(autocomplete).substr(i, end - i) == token) return true;
    i = end;
  }
  return false;
}

bool HintHas(const std::string& hints, std::initializer_list<std::string_view> words) {
  for (std::string_view w : words) {
    if (hints.find(w) != std::string::npos) return true;
  }
  return false;
}

bool IsTextLike(const std::string& type) {
  return type.empty() || type == "text" || type == "email" || type == "tel" || type == "number" ||
         type == "url";
}

bool IsPasswordField(const FieldInfo& f) {
  if (f.type == "password") return true;
  return IsTextLike(f.type) &&
         (HasToken(f.autocomplete, "current-password") || HasToken(f.autocomplete, "new-password"));
}

bool UsernameHints(const std::string& hints) {
  return HintHas(hints, {"user", "login", "email", "e-mail", "mail", "account", "logon", "signin",
                         "sign-in", "identifier"});
}

bool NeverUsername(const FieldInfo& f) {
  if (HasToken(f.autocomplete, "one-time-code") ||
      HintHas(f.hints, {"search", "captcha", "otp", "one-time", "verification code", "coupon",
                        "promo"})) {
    return true;
  }
  // autocomplete="off" says nothing about a field the user types an identifier into (many sign-in
  // pages set it on their email field, Apple's among them), unless nothing else says username.
  return HasToken(f.autocomplete, "off") && f.type != "email" && !UsernameHints(f.hints);
}

// autocomplete="username" (or "webauthn": passkey-capable username fields).
bool UsernameToken(const std::string& autocomplete) {
  return HasToken(autocomplete, "username") || HasToken(autocomplete, "webauthn");
}

// Whole words of a lowercase label (ASCII letters and digits; anything else separates).
std::vector<std::string_view> Words(std::string_view l) {
  std::vector<std::string_view> words;
  auto alnum = [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); };
  for (size_t i = 0; i < l.size();) {
    while (i < l.size() && !alnum(l[i])) ++i;
    size_t end = i;
    while (end < l.size() && alnum(l[end])) ++end;
    if (end > i) words.push_back(l.substr(i, end - i));
    i = end;
  }
  return words;
}

}  // namespace

bool IsCandidateType(const std::string& t) { return t == "password" || IsTextLike(t); }

bool IsCandidateField(const std::string& t, const std::string& autocomplete) {
  return IsCandidateType(t) || (t == "hidden" && HasToken(autocomplete, "username"));
}

bool IsNextLabel(const std::string& label) {
  for (std::string_view w : Words(label)) {
    if (w == "next" || w == "continue" || w == "weiter" || w == "suivant" || w == "siguiente" ||
        w == "avanti" || w == "volgende" || w == "proceed") {
      return true;
    }
  }
  return false;
}

FormRoles ClassifyForm(const std::vector<FieldInfo>& fields, bool next_button) {
  FormRoles r;
  const int n = static_cast<int>(fields.size());
  bool any_visible_password = false;
  for (const FieldInfo& f : fields) {
    if (!f.disabled && !f.readonly && IsPasswordField(f) && f.visible) any_visible_password = true;
  }
  std::vector<int> pw;
  for (int i = 0; i < n; ++i) {
    const FieldInfo& f = fields[i];
    if (f.disabled || f.readonly || !IsPasswordField(f)) continue;
    // A password input the user cannot see: only when none is visible and it holds a value (read at
    // capture time; while just focused values are empty, so a hidden one never makes a login form).
    if (!f.visible && (any_visible_password || f.value.empty())) continue;
    pw.push_back(i);
  }

  // Labelled password inputs first.
  std::vector<int> unlabelled;
  for (int i : pw) {
    const FieldInfo& f = fields[i];
    if (HasToken(f.autocomplete, "new-password")) {
      if (r.new_password < 0) {
        r.new_password = i;
      } else if (r.confirm < 0) {
        r.confirm = i;
      }
    } else if (HasToken(f.autocomplete, "current-password")) {
      if (r.password < 0) r.password = i;
    } else {
      unlabelled.push_back(i);
    }
  }
  auto says_new = [&](int i) {
    return HintHas(fields[i].hints, {"new", "create", "regist", "signup", "sign-up", "sign_up",
                                     "confirm", "repeat", "retype", "again", "verify"});
  };
  auto says_current = [&](int i) { return HintHas(fields[i].hints, {"current", "old", "existing"}); };
  if (r.new_password < 0 && r.password < 0) {
    if (unlabelled.size() == 1) {
      (says_new(unlabelled[0]) && !says_current(unlabelled[0]) ? r.new_password : r.password) =
          unlabelled[0];
    } else if (unlabelled.size() == 2) {
      const FieldInfo& a = fields[unlabelled[0]];
      const FieldInfo& b = fields[unlabelled[1]];
      bool signup;
      if (!a.value.empty() && !b.value.empty()) {
        signup = a.value == b.value;
      } else {
        signup = !says_current(unlabelled[0]);
      }
      if (signup) {
        r.new_password = unlabelled[0];
        r.confirm = unlabelled[1];
      } else {
        r.password = unlabelled[0];
        r.new_password = unlabelled[1];
      }
    } else if (unlabelled.size() >= 3) {
      r.password = unlabelled[0];
      r.new_password = unlabelled[1];
      r.confirm = unlabelled[2];
    }
  } else {
    // Some were labelled: the rest complete the picture in order.
    for (int i : unlabelled) {
      if (r.new_password >= 0 && r.confirm < 0 && i > r.new_password) {
        r.confirm = i;
      } else if (r.password >= 0 && r.new_password < 0 && i > r.password) {
        r.new_password = i;
      } else if (r.new_password >= 0 && r.password < 0 && i < r.new_password) {
        r.password = i;
      }
    }
  }

  // Username: marked by autocomplete, a visible editable one first, else a hidden / read-only one
  // (type=hidden only with autocomplete="username").
  for (int pass = 0; pass < 2 && r.username < 0; ++pass) {
    for (int i = 0; i < n && r.username < 0; ++i) {
      const FieldInfo& f = fields[i];
      if (f.disabled || IsPasswordField(f)) continue;
      const bool hidden_type = f.type == "hidden";
      if (hidden_type ? !HasToken(f.autocomplete, "username")
                      : !IsTextLike(f.type) || !UsernameToken(f.autocomplete)) {
        continue;
      }
      const bool hidden = hidden_type || !f.visible || f.readonly;
      if (hidden != (pass == 1)) continue;
      r.username = i;
      r.username_hidden = hidden;
    }
  }
  const int first_pw = pw.empty() ? n : pw.front();
  if ((r.username < 0 || r.username_hidden) && pw.empty()) {
    // An identifier-first step: the only visible editable text-like input, when it looks like one.
    int only = -1, count = 0;
    for (int i = 0; i < n; ++i) {
      const FieldInfo& f = fields[i];
      if (f.disabled || f.readonly || !f.visible || !IsTextLike(f.type) || IsPasswordField(f)) continue;
      ++count;
      only = i;
    }
    if (count == 1 && !NeverUsername(fields[only])) {
      const FieldInfo& f = fields[only];
      if (next_button || f.type == "email" || HasToken(f.autocomplete, "email") ||
          HasToken(f.autocomplete, "tel") ||
          HintHas(f.hints, {"user", "login", "email", "e-mail", "mail", "account", "logon",
                            "signin", "sign-in", "identifier", "phone"})) {
        r.username = only;
        r.username_hidden = false;
      }
    }
  }
  if (r.username < 0 && !pw.empty()) {
    for (int i = 0; i < first_pw && r.username < 0; ++i) {
      const FieldInfo& f = fields[i];
      if (!f.disabled && !f.readonly && f.visible && IsTextLike(f.type) &&
          HasToken(f.autocomplete, "email")) {
        r.username = i;
      }
    }
    int fallback = -1;
    int preferred = -1;
    for (int i = 0; i < first_pw && r.username < 0; ++i) {
      const FieldInfo& f = fields[i];
      if (f.disabled || f.readonly || !f.visible || !IsTextLike(f.type) || IsPasswordField(f) ||
          NeverUsername(f)) {
        continue;
      }
      fallback = i;
      if (f.type == "email" || HintHas(f.hints, {"user", "login", "email", "e-mail", "mail", "account",
                                                   "logon", "signin", "identifier"})) {
        preferred = i;
      }
    }
    if (r.username < 0) r.username = preferred >= 0 ? preferred : fallback;
  }

  if (r.password >= 0 && r.new_password >= 0) {
    r.kind = FormKind::kChangePassword;
  } else if (r.new_password >= 0) {
    r.kind = FormKind::kSignup;
  } else if (r.password >= 0) {
    r.kind = FormKind::kLogin;
  } else if (r.username >= 0 && !r.username_hidden) {
    // (A hidden username alone, without a field the user types into, is no sign-in step.)
    r.kind = FormKind::kUsernameOnly;
  }
  return r;
}

bool ClickMayCommit(const std::string& tag, const std::string& type, const std::string& label) {
  if (tag == "select" || tag == "textarea" || tag == "option" || tag == "label" ||
      tag == "optgroup") {
    return false;
  }
  if (tag == "input" && type != "submit" && type != "image" && type != "button") return false;
  if (tag == "button" && type == "reset") return false;
  const std::string_view l(label);
  const std::vector<std::string_view> words = Words(l);
  auto has = [&](std::string_view w) {
    for (std::string_view x : words) {
      if (x == w) return true;
    }
    return false;
  };
  auto pair = [&](std::string_view a, std::string_view b) {
    for (size_t i = 0; i + 1 < words.size(); ++i) {
      if (words[i] == a && words[i + 1] == b) return true;
    }
    return false;
  };
  for (std::string_view w : {"cancel", "close", "dismiss", "back", "show", "hide", "reveal",
                             "toggle", "eye", "forgot", "forgotten", "recover", "help"}) {
    if (has(w)) return false;
  }
  // Links to the sign-up or reset pages (a sign-up form's own "Create account" button commits).
  if (tag == "a" && (has("register") || has("signup") || has("reset") || pair("sign", "up") ||
                     pair("create", "account") || pair("new", "account"))) {
    return false;
  }  // A lone "x" or the multiplication sign: a close button.
  const std::string_view trimmed = [&] {
    size_t a = 0, b = l.size();
    while (a < b && (l[a] == ' ' || l[a] == '\n' || l[a] == '\t')) ++a;
    while (b > a && (l[b - 1] == ' ' || l[b - 1] == '\n' || l[b - 1] == '\t')) --b;
    return l.substr(a, b - a);
  }();
  if (trimmed == "x" || trimmed == "\xC3\x97" || trimmed == "\xE2\x9C\x95")
    return false;  // x, U+00D7, U+2715
  return true;
}

const char* FocusRole(const FormRoles& roles, int index) {
  if (index < 0) return "none";
  if (index == roles.new_password || index == roles.confirm) return "new";
  if (index == roles.password) return "login";
  if (index == roles.username) {
    // The username of a signup form gets no account chooser.
    return roles.kind == FormKind::kSignup ? "none" : "login";
  }
  return "none";
}

const char* FormStep(const FormRoles& roles) {
  if (roles.kind == FormKind::kUsernameOnly) return "identifier";
  if (roles.kind == FormKind::kLogin) return "password";
  return "";
}

}  // namespace veyra::passwords
