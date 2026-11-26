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

bool NeverUsername(const FieldInfo& f) {
  return HasToken(f.autocomplete, "one-time-code") || HasToken(f.autocomplete, "off") ||
         HintHas(f.hints, {"search", "captcha", "otp", "one-time", "verification code", "coupon",
                           "promo"});
}

}  // namespace

bool IsCandidateType(const std::string& t) { return t == "password" || IsTextLike(t); }

FormRoles ClassifyForm(const std::vector<FieldInfo>& fields) {
  FormRoles r;
  const int n = static_cast<int>(fields.size());
  bool any_visible_password = false;
  for (const FieldInfo& f : fields) {
    if (!f.disabled && IsPasswordField(f) && f.visible) any_visible_password = true;
  }
  std::vector<int> pw;
  for (int i = 0; i < n; ++i) {
    const FieldInfo& f = fields[i];
    if (f.disabled || !IsPasswordField(f)) continue;
    if (any_visible_password && !f.visible) continue;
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

  // Username.
  for (int i = 0; i < n && r.username < 0; ++i) {
    const FieldInfo& f = fields[i];
    if (!f.disabled && IsTextLike(f.type) && !IsPasswordField(f) &&
        HasToken(f.autocomplete, "username")) {
      r.username = i;
    }
  }
  const int first_pw = pw.empty() ? n : pw.front();
  if (r.username < 0 && !pw.empty()) {
    for (int i = 0; i < first_pw && r.username < 0; ++i) {
      const FieldInfo& f = fields[i];
      if (!f.disabled && f.visible && IsTextLike(f.type) && HasToken(f.autocomplete, "email")) {
        r.username = i;
      }
    }
    int fallback = -1;
    int preferred = -1;
    for (int i = 0; i < first_pw && r.username < 0; ++i) {
      const FieldInfo& f = fields[i];
      if (f.disabled || !f.visible || !IsTextLike(f.type) || IsPasswordField(f) || NeverUsername(f)) {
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
  } else if (r.username >= 0) {
    r.kind = FormKind::kUsernameOnly;
  }
  return r;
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

}  // namespace veyra::passwords
