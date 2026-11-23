#include "app/features/settings/settings_feature.h"

#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include "app/core/internal_pages.h"
#include "app/core/ui_scheme.h"
#include "app/features/settings/core/settings_schema.h"
#include "app/services/prefs/prefs.h"
#include "include/base/cef_logging.h"
#include "include/cef_callback.h"
#include "include/cef_cookie.h"
#include "include/cef_request_context.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra {
namespace {

using prefs::Prefs;
using settings::Validation;

constexpr size_t kMaxKeyLength = 128;

CefRefPtr<CefValue> ToCefValue(const prefs::Value& value) {
  CefRefPtr<CefValue> out = CefValue::Create();
  if (const bool* b = std::get_if<bool>(&value)) {
    out->SetBool(*b);
  } else if (const int64_t* i = std::get_if<int64_t>(&value)) {
    // JSON numbers: int when it fits, else double (exact up to 2^53).
    if (*i >= INT32_MIN && *i <= INT32_MAX) {
      out->SetInt(static_cast<int>(*i));
    } else {
      out->SetDouble(static_cast<double>(*i));
    }
  } else {
    out->SetString(std::get<std::string>(value));
  }
  return out;
}

// JSON value from a bridge argument -> prefs value. False for null, lists,
// objects and non-integral numbers.
bool FromCefValue(CefRefPtr<CefValue> value, prefs::Value* out) {
  if (!value) return false;
  switch (value->GetType()) {
    case VTYPE_BOOL:
      *out = value->GetBool();
      return true;
    case VTYPE_INT:
      *out = static_cast<int64_t>(value->GetInt());
      return true;
    case VTYPE_DOUBLE: {
      const double d = value->GetDouble();
      if (!std::isfinite(d) || std::floor(d) != d || std::fabs(d) > 9.0e15) {
        return false;
      }
      *out = static_cast<int64_t>(d);
      return true;
    }
    case VTYPE_STRING:
      *out = value->GetString().ToString();
      return true;
    default:
      return false;
  }
}

// {key, value} for replies and the settings.changed event.
CefRefPtr<CefDictionaryValue> KeyValue(Prefs& prefs, const std::string& key) {
  CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
  out->SetString("key", key);
  if (const prefs::Value* v = prefs.Find(key)) {
    out->SetValue("value", ToCefValue(*v));
  } else {
    out->SetNull("value");
  }
  return out;
}

// Reads args.key: a non-empty string of at most kMaxKeyLength bytes.
bool KeyArg(CefRefPtr<CefDictionaryValue> args, std::string* key) {
  if (args->GetType("key") != VTYPE_STRING) return false;
  *key = args->GetString("key").ToString();
  return !key->empty() && key->size() <= kMaxKeyLength;
}

// THM-001: the color mode of Chromium's own UI and of web content
// (prefers-color-scheme in every page, internal pages and the sidebar
// included), for every browser of the profile's request context (PRF-001:
// each profile has its own theme).
void ApplyTheme(CefRefPtr<CefRequestContext> context, const std::string& name) {
  if (!context) return;
  cef_color_variant_t variant = CEF_COLOR_VARIANT_SYSTEM;
  switch (settings::ParseTheme(name)) {
    case settings::Theme::kLight:
      variant = CEF_COLOR_VARIANT_LIGHT;
      break;
    case settings::Theme::kDark:
      variant = CEF_COLOR_VARIANT_DARK;
      break;
    default:
      break;
  }
  // 0: Chromium's default user color for its own UI.
  context->SetChromeColorScheme(variant, 0);
}

// THM-013: pages of the profile's context are served with the finish
// applied (the sidebar and the native strip follow the sidebar's colors).
void ApplyFinish(CefRefPtr<CefRequestContext> context, const std::string& name) {
  SetUiFinishGlossy(context, settings::ParseFinish(name) == settings::Finish::kGlossy);
}

// Calls |done| once after |count| Done() calls (UI thread).
class Barrier {
 public:
  Barrier(int count, std::function<void()> done)
      : remaining_(count), done_(std::move(done)) {}
  void Done() {
    if (--remaining_ == 0 && done_) done_();
  }

 private:
  int remaining_;
  std::function<void()> done_;
};

class DeleteCookiesCallback : public CefDeleteCookiesCallback {
 public:
  explicit DeleteCookiesCallback(std::function<void(int)> done)
      : done_(std::move(done)) {}
  void OnComplete(int num_deleted) override {
    PostToUi([done = done_, num_deleted] { done(num_deleted); });
  }

 private:
  std::function<void(int)> done_;
  IMPLEMENT_REFCOUNTING(DeleteCookiesCallback);
};

class CompletionCallback : public CefCompletionCallback {
 public:
  explicit CompletionCallback(std::function<void()> done)
      : done_(std::move(done)) {}
  void OnComplete() override { PostToUi(done_); }

 private:
  std::function<void()> done_;
  IMPLEMENT_REFCOUNTING(CompletionCallback);
};

}  // namespace

SettingsFeature::SettingsFeature() = default;
SettingsFeature::~SettingsFeature() = default;

void SettingsFeature::Start(FeatureHost& host) {
  CEF_REQUIRE_UI_THREAD();
  host_ = &host;
  Prefs& prefs = host_->Prefs();
  prefs.Register(settings::kThemeKey, std::string(settings::kDefaultTheme));
  prefs.Register(settings::kFinishKey, std::string(settings::kDefaultFinish));
  // Applied before the first window opens: pages paint in the right theme.
  // (The search engine is the search feature's, app/features/search.)
  ApplyTheme(host.RequestContext(), prefs.GetString(settings::kThemeKey));
  ApplyFinish(host.RequestContext(), prefs.GetString(settings::kFinishKey));
  observer_id_ = prefs.AddObserver(
      [this](const std::string& key) { OnPrefChanged(key); });
}

void SettingsFeature::Shutdown() {
  if (observer_id_ && host_) host_->Prefs().RemoveObserver(observer_id_);
  observer_id_ = 0;
  host_ = nullptr;
}

void SettingsFeature::OnPrefChanged(const std::string& key) {
  if (!host_) return;
  if (key == settings::kThemeKey) {
    ApplyTheme(host_->RequestContext(), host_->Prefs().GetString(key));
  } else if (key == settings::kFinishKey) {
    ApplyFinish(host_->RequestContext(), host_->Prefs().GetString(key));
  }
  host_->Broadcast("settings.changed", KeyValue(host_->Prefs(), key));
}

bool SettingsFeature::AllowCommandFromPage(std::string_view page_host,
                                           std::string_view cmd) const {
  // Every internal page reads the theme at load (ui/src/lib/theme.ts).
  if (cmd == "settings.getTheme") {
    for (std::string_view host : kInternalPageHosts) {
      if (host == page_host) return true;
    }
    return false;
  }
  return page_host == "settings" &&
         (cmd == "settings.getAll" || cmd == "settings.set" ||
          cmd == "settings.reset" || cmd == "settings.clearBrowsingData");
}

std::vector<commands::CommandSpec> SettingsFeature::Commands() const {
  return {
      // KEY-001: palette / main menu only on Windows, Cmd+, on macOS.
      {.id = "settings.open",
       .title = "Settings",
       .category = "Pages",
       .keywords = "preferences options configure",
       .mac_keys = {"Cmd+,"}},
      // THM-001 from the palette (the same pref the settings page sets).
      {.id = "settings.themeLight",
       .title = "Theme: Light",
       .category = "Appearance",
       .keywords = "color scheme mode bright"},
      {.id = "settings.themeDark",
       .title = "Theme: Dark",
       .category = "Appearance",
       .keywords = "color scheme mode night"},
      {.id = "settings.themeSystem",
       .title = "Theme: System",
       .category = "Appearance",
       .keywords = "color scheme mode auto default"},
      // THM-013: the finish, combined with the theme.
      {.id = "settings.finishMatte",
       .title = "Finish: Matte",
       .category = "Appearance",
       .keywords = "look style flat calm default"},
      {.id = "settings.finishGlossy",
       .title = "Finish: Glossy",
       .category = "Appearance",
       .keywords = "look style glass sheen shine depth"},
  };
}

bool SettingsFeature::RunCommand(std::string_view id, const TabInfo& active) {
  if (!host_) return false;
  if (id == "settings.open") {
    host_->OpenUrl("veyra://settings/", OpenDisposition::kForegroundTab, active.tab_id);
    return true;
  }
  if (id == "settings.finishMatte" || id == "settings.finishGlossy") {
    host_->Prefs().Set(settings::kFinishKey,
                       std::string(id == "settings.finishGlossy" ? "glossy" : "matte"));
    return true;
  }
  const char* theme = id == "settings.themeLight"    ? "light"
                      : id == "settings.themeDark"   ? "dark"
                      : id == "settings.themeSystem" ? "system"
                                                       : nullptr;
  if (!theme) return false;
  // OnPrefChanged applies it to the profile's context and tells every page.
  host_->Prefs().Set(settings::kThemeKey, std::string(theme));
  return true;
}

void SettingsFeature::HandleCommand(const BridgeRequest& request,
                                    BridgeCallback callback) {
  CEF_REQUIRE_UI_THREAD();
  const std::string& cmd = request.cmd;
  if (cmd == "settings.getAll") {
    GetAll(callback);
  } else if (cmd == "settings.set") {
    Set(request, callback);
  } else if (cmd == "settings.reset") {
    Reset(request, callback);
  } else if (cmd == "settings.getTheme") {
    CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
    out->SetString("theme", std::string(settings::ThemeName(settings::ParseTheme(
                                host_->Prefs().GetString(settings::kThemeKey)))));
    out->SetString("finish", std::string(settings::FinishName(settings::ParseFinish(
                                 host_->Prefs().GetString(settings::kFinishKey)))));
    ReplyDictionary(callback, out);
  } else if (cmd == "settings.clearBrowsingData") {
    ClearBrowsingData(request, callback);
  } else {
    ReplyError(callback, 404, "unknown command");
  }
}

void SettingsFeature::GetAll(BridgeCallback callback) {
  Prefs& prefs = host_->Prefs();
  CefRefPtr<CefListValue> items = CefListValue::Create();
  for (const auto& [key, value] : prefs.All()) {
    CefRefPtr<CefDictionaryValue> item = CefDictionaryValue::Create();
    item->SetString("key", key);
    item->SetValue("value", ToCefValue(value));
    if (const prefs::Value* def = prefs.Default(key)) {
      item->SetValue("default", ToCefValue(*def));
    }
    item->SetString("type", std::string(settings::TypeName(value)));
    const settings::KeySpec* spec = settings::FindKeySpec(key);
    item->SetBool("editable", spec != nullptr);
    if (spec && spec->kind == settings::Kind::kEnum) {
      CefRefPtr<CefListValue> choices = CefListValue::Create();
      for (std::string_view c : spec->choices) {
        choices->SetString(choices->GetSize(), std::string(c));
      }
      item->SetList("choices", choices);
    }
    if (spec && spec->kind == settings::Kind::kInt) {
      item->SetDouble("min", static_cast<double>(spec->min));
      item->SetDouble("max", static_cast<double>(spec->max));
    }
    items->SetDictionary(items->GetSize(), item);
  }
  CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
  out->SetList("items", items);
  ReplyDictionary(callback, out);
}

void SettingsFeature::Set(const BridgeRequest& request,
                          BridgeCallback callback) {
  std::string key;
  if (!KeyArg(request.args, &key)) {
    ReplyError(callback, 400, "key: expected a setting name");
    return;
  }
  Prefs& prefs = host_->Prefs();
  if (!settings::FindKeySpec(key) || !prefs.IsRegistered(key)) {
    ReplyError(callback, 400, "unknown setting");
    return;
  }
  prefs::Value value;
  if (!FromCefValue(request.args->GetValue("value"), &value)) {
    ReplyError(callback, 400, key + ": unsupported value");
    return;
  }
  Validation v = settings::ValidateSetting(key, value);
  if (!v.ok) {
    ReplyError(callback, 400, v.error);
    return;
  }
  // The registered type wins over the allow-list (another feature's key).
  if (!prefs.Set(key, std::move(v.value))) {
    ReplyError(callback, 400, key + ": wrong type");
    return;
  }
  // Broadcast by OnPrefChanged.
  ReplyDictionary(callback, KeyValue(host_->Prefs(), key));
}

void SettingsFeature::Reset(const BridgeRequest& request,
                            BridgeCallback callback) {
  std::string key;
  if (!KeyArg(request.args, &key)) {
    ReplyError(callback, 400, "key: expected a setting name");
    return;
  }
  Prefs& prefs = host_->Prefs();
  if (!settings::FindKeySpec(key) || !prefs.IsRegistered(key)) {
    ReplyError(callback, 400, "unknown setting");
    return;
  }
  prefs.Reset(key);
  ReplyDictionary(callback, KeyValue(host_->Prefs(), key));
}

// HIS-003 (partial): cookies and the HTTP cache of this profile (its own
// request context). Private windows keep their own in-memory data.
void SettingsFeature::ClearBrowsingData(const BridgeRequest& request,
                                        BridgeCallback callback) {
  auto flag = [&](const char* name, bool* out) {
    const cef_value_type_t type = request.args->GetType(name);
    if (type == VTYPE_INVALID || type == VTYPE_NULL) return true;
    if (type != VTYPE_BOOL) return false;
    *out = request.args->GetBool(name);
    return true;
  };
  bool cookies = false;
  bool cache = false;
  if (!flag("cookies", &cookies) || !flag("cache", &cache)) {
    ReplyError(callback, 400, "cookies/cache: expected booleans");
    return;
  }
  if (!cookies && !cache) {
    ReplyError(callback, 400, "nothing to clear");
    return;
  }
  CefRefPtr<CefRequestContext> context = host_->RequestContext();
  CefRefPtr<CefCookieManager> manager =
      cookies && context ? context->GetCookieManager(nullptr) : nullptr;
  if (!context || (cookies && !manager)) {
    ReplyError(callback, 503, "not available");
    return;
  }
  auto deleted = std::make_shared<int>(0);
  auto barrier = std::make_shared<Barrier>(
      (cookies ? 1 : 0) + (cache ? 1 : 0), [callback, deleted, cookies] {
        CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
        out->SetBool("ok", true);
        if (cookies) out->SetInt("cookiesDeleted", *deleted);
        ReplyDictionary(callback, out);
      });
  if (cookies) {
    // Empty URL and name: every cookie.
    if (!manager->DeleteCookies(
            "", "", new DeleteCookiesCallback([barrier, deleted](int n) {
              *deleted = n;
              barrier->Done();
            }))) {
      LOG(WARNING) << "DeleteCookies failed";
      barrier->Done();
    }
  }
  if (cache) {
    context->ClearHttpCache(new CompletionCallback([barrier] { barrier->Done(); }));
  }
}

VEYRA_REGISTER_FEATURE(SettingsFeature);

}  // namespace veyra
