#include "app/features/settings/settings_feature.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "app/core/internal_pages.h"
#include "app/core/profile_files.h"
#include "app/core/ui_scheme.h"
#include "app/features/settings/core/accent_derive.h"
#include "app/features/settings/core/palette_spec.h"
#include "app/features/settings/core/settings_schema.h"
#include "app/features/settings/site_data_clear.h"
#include "app/features/settings/system_accent.h"
#include "app/services/prefs/prefs.h"
#include "app/services/sitedata/site_storage.h"
#include "app/services/util/utf8_path.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_callback.h"
#include "include/cef_cookie.h"
#include "include/cef_request_context.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"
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

// THM-013: the profile's finish and the values of its parameters.
FinishMarkup CurrentFinish(Prefs& prefs) {
  const settings::Finish finish = settings::ParseFinish(prefs.GetString(settings::kFinishKey));
  FinishMarkup out;
  out.name = std::string(settings::FinishName(finish));
  for (const settings::FinishParam& p : settings::FinishParams(finish)) {
    const int64_t v = prefs.GetInt(settings::FinishParamKey(finish, p.name));
    out.params.emplace_back(std::string(p.name), static_cast<int>(std::clamp(
                                                     v, settings::kFinishParamMin, settings::kFinishParamMax)));
  }
  // THM-014: the palette's colors go with the finish (data-fx-p* on every page).
  if (prefs.IsRegistered(settings::kPaletteKey)) {
    const std::string spec = prefs.GetString(settings::kPaletteKey);
    out.palette = settings::PaletteAttributes(spec);
    // THM-004: a palette that follows the system takes this device's accent now (accent_derive.h).
    if (settings::FollowsSystemAccent(spec)) {
      if (auto rgb = settings::SystemAccentColor()) out.palette = settings::WithSystemAccent(spec, std::move(out.palette), *rgb);
    }
  }
  // UI-008: Comfortable density rides with the look (public/palette.css).
  if (prefs.IsRegistered(settings::kDensityKey) && prefs.GetString(settings::kDensityKey) == "comfortable") {
    out.palette.emplace_back("pdn", "1");
  }
  return out;
}

// THM-013: pages of the profile's context are served with the finish
// applied (the sidebar and the native strip follow the sidebar's colors).
void ApplyFinish(CefRefPtr<CefRequestContext> context, Prefs& prefs) {
  SetUiFinish(context, CurrentFinish(prefs));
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

// For CEF calls whose result nobody waits for (CEF calls OnComplete without a
// null check: always pass one).
class NoopCompletion : public CefCompletionCallback {
 public:
  void OnComplete() override {}
  IMPLEMENT_REFCOUNTING(NoopCompletion);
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

// Resets Chromium profile prefs to their defaults (the per-site lists in
// sitedata::VisitRecordPrefs / SiteStatePrefs: empty). Chromium's content
// settings follow the pref at once (HostContentSettingsMap observes it).
void ClearPrefs(CefRefPtr<CefRequestContext> context, const std::vector<std::string_view>& names) {
  if (!context) return;
  for (std::string_view name : names) {
    // Types a build does not register (no such pref) have nothing to clear.
    if (!context->HasPreference(std::string(name))) continue;
    CefString error;
    if (!context->SetPreference(std::string(name), nullptr, error)) {
      LOG(WARNING) << "settings: cannot clear " << name << ": " << error.ToString();
    }
  }
}

}  // namespace

SettingsFeature::SettingsFeature() = default;
SettingsFeature::~SettingsFeature() = default;

void SettingsFeature::Start(FeatureHost& host) {
  CEF_REQUIRE_UI_THREAD();
  host_ = &host;
  Prefs& prefs = host_->Prefs();
  prefs.Register(settings::kThemeKey, std::string(settings::kDefaultTheme));
  prefs.Register(settings::kFinishKey, std::string(settings::kDefaultFinish));
  // THM-014: "" = Veyra's own Indigo.
  prefs.Register(settings::kPaletteKey, std::string());
  for (settings::Finish f : settings::kFinishes) {
    for (const settings::FinishParam& p : settings::FinishParams(f)) {
      prefs.Register(settings::FinishParamKey(f, p.name), p.default_value);
    }
  }
  // GRP-001: how the sidebar draws tab group names.
  prefs.Register(settings::kGroupTitleSizeKey, std::string(settings::kDefaultGroupTitleSize));
  prefs.Register(settings::kGroupTitleWeightKey, std::string(settings::kDefaultGroupTitleWeight));
  // VT-001: the "New tab" row stays in view while the tab list scrolls.
  prefs.Register(settings::kStickyNewTabKey, true);
  // TAB-015: plain link clicks (read by VeyraWindow, app/core/veyra_window_links.cc).
  prefs.Register(settings::kLinkClickKey, std::string(settings::kDefaultLinkClick));
  // WS-001: the link preview (read by VeyraWindow, app/core/veyra_window_preview.cc).
  prefs.Register(settings::kLinkPreviewKey, std::string(settings::kDefaultLinkPreview));
  // TAB-008 / TAB-012: hover cards, their thumbnails, the duplicate tab notice
  // (read by VeyraWindow, app/core/veyra_window_tabsplus.cc, and the sidebar).
  prefs.Register(settings::kHoverCardsKey, true);
  prefs.Register(settings::kHoverThumbnailsKey, true);
  prefs.Register(settings::kDuplicateNoticeKey, true);
  // TAB-017 / TAB-018: ghost tab duration, shorter tab titles (VeyraWindow).
  prefs.Register(settings::kGhostDurationKey, std::string(settings::kDefaultGhostDuration));
  prefs.Register(settings::kShortTitlesKey, true);
  // TAB-019: after closing the active tab (VeyraWindow::CloseSuccessor).
  prefs.Register(settings::kAfterCloseKey, std::string(settings::kDefaultAfterClose));
  // VT-006: the hidden tab panel (app/core/veyra_window_autohide.cc).
  prefs.Register(settings::kAutoHideSidebarKey, false);
  prefs.Register(settings::kAutoHideRevealKey, std::string(settings::kDefaultAutoHideReveal));
  prefs.Register(settings::kAutoHideEdgeKey, int64_t{settings::kDefaultAutoHideEdge});
  prefs.Register(settings::kAutoHideLingerKey, std::string(settings::kDefaultAutoHideLinger));
  prefs.Register(settings::kDensityKey, std::string(settings::kDefaultDensity));  // UI-008
  // Applied before the first window opens: pages paint in the right theme.
  // (The search engine is the search feature's, app/features/search.)
  ApplyTheme(host.RequestContext(), prefs.GetString(settings::kThemeKey));
  ApplyFinish(host.RequestContext(), prefs);
  observer_id_ = prefs.AddObserver(
      [this](const std::string& key) { OnPrefChanged(key); });
  // THM-004: watch the OS accent once a palette follows it (now, or after a change: OnPrefChanged).
  WatchSystemAccent();
}

void SettingsFeature::Shutdown() {
  if (observer_id_ && host_) host_->Prefs().RemoveObserver(observer_id_);
  observer_id_ = 0;
  if (accent_observer_id_) settings::RemoveSystemAccentObserver(accent_observer_id_);
  accent_observer_id_ = 0;
  host_ = nullptr;
}

void SettingsFeature::WatchSystemAccent() {
  if (accent_observer_id_ || !host_ || !settings::FollowsSystemAccent(host_->Prefs().GetString(settings::kPaletteKey))) return;
  accent_observer_id_ = settings::AddSystemAccentObserver([this] {
    if (!host_ || !settings::FollowsSystemAccent(host_->Prefs().GetString(settings::kPaletteKey))) return;
    ApplyFinish(host_->RequestContext(), host_->Prefs());
    // Pages and the sidebar ask for the look again (lib/theme.ts), as after a palette change.
    host_->Broadcast("settings.changed", KeyValue(host_->Prefs(), settings::kPaletteKey));
  });
}

void SettingsFeature::OnPrefChanged(const std::string& key) {
  if (!host_) return;
  if (key == settings::kThemeKey) {
    ApplyTheme(host_->RequestContext(), host_->Prefs().GetString(key));
  } else if (key == settings::kFinishKey || settings::IsFinishParamKey(key) || key == settings::kPaletteKey ||
             key == settings::kDensityKey) {
    ApplyFinish(host_->RequestContext(), host_->Prefs());
    if (key == settings::kPaletteKey) WatchSystemAccent();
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
      {.id = "settings.finishFrosted",
       .title = "Finish: Frosted",
       .category = "Appearance",
       .keywords = "look style acrylic glass blur milky"},
      {.id = "settings.finishSatin",
       .title = "Finish: Satin",
       .category = "Appearance",
       .keywords = "look style soft luster pearl silk"},
      {.id = "settings.finishPaper",
       .title = "Finish: Paper",
       .category = "Appearance",
       .keywords = "look style warm grain texture fiber"},
      {.id = "settings.finishAurora",
       .title = "Finish: Aurora",
       .category = "Appearance",
       .keywords = "look style color glow northern lights"},
  };
}

// "settings.finishGlossy" -> the Glossy finish; nullopt for other ids.
static std::optional<settings::Finish> FinishForCommand(std::string_view id) {
  constexpr std::string_view kPrefix = "settings.finish";
  if (id.substr(0, kPrefix.size()) != kPrefix || id.size() == kPrefix.size()) return std::nullopt;
  std::string name(id.substr(kPrefix.size()));
  name[0] = static_cast<char>(std::tolower(static_cast<unsigned char>(name[0])));
  const settings::Finish finish = settings::ParseFinish(name);
  if (settings::FinishName(finish) != name) return std::nullopt;
  return finish;
}

bool SettingsFeature::RunCommand(std::string_view id, const TabInfo& active) {
  if (!host_) return false;
  if (id == "settings.open") {
    host_->OpenUrl("veyra://settings/", OpenDisposition::kForegroundTab, active.tab_id);
    return true;
  }
  if (const auto finish = FinishForCommand(id)) {
    host_->Prefs().Set(settings::kFinishKey, std::string(settings::FinishName(*finish)));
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
    // THM-013: the finish and its parameters ({name: 0..100}).
    const FinishMarkup finish = CurrentFinish(host_->Prefs());
    out->SetString("finish", finish.name);
    CefRefPtr<CefDictionaryValue> params = CefDictionaryValue::Create();
    for (const auto& [name, value] : finish.params) params->SetInt(name, value);
    // THM-014: the palette's attributes with them ("#rrggbb" strings or integers).
    for (const auto& [name, value] : finish.palette) {
      if (value[0] == '#') params->SetString(name, value);
      else params->SetInt(name, std::atoi(value.c_str()));
    }
    out->SetDictionary("params", params);
    // GRP-001: the group name style (the sidebar validates the values).
    out->SetString("groupTitleSize", host_->Prefs().GetString(settings::kGroupTitleSizeKey));
    out->SetString("groupTitleWeight", host_->Prefs().GetString(settings::kGroupTitleWeightKey));
    out->SetBool("stickyNewTab", host_->Prefs().GetBool(settings::kStickyNewTabKey));
    // THM-004: the OS accent, for the settings page's "System accent" swatch.
    if (auto rgb = settings::SystemAccentColor()) out->SetString("systemAccent", settings::RgbHex(*rgb));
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

// PRIV-022 follow-up (privacy audit P4): the live part of a "Cookies" clear
// for site storage. The stores' indexes are read on a background thread
// (app/services/sitedata/site_storage.h; the storage buckets database is
// copied to <profile>/Veyra/sitedata-scan first and the copy removed), the
// profile's open tabs add their sites, and Chromium clears each site through
// the Settings page that asked (site_data_clear.h). Without that page's
// browser only the next start clears site storage.
void SettingsFeature::ClearSiteDataNow(int tab_id, const std::string& profile_dir,
                                       std::shared_ptr<SiteDataResult> result, std::function<void()> done) {
  CefRefPtr<CefBrowser> browser = host_ ? host_->TabBrowser(tab_id) : nullptr;
  // Only a page of this profile's own context reaches its storage (a private
  // window's Settings page would clear the private, in-memory one).
  CefRefPtr<CefRequestContext> page_context = browser ? browser->GetHost()->GetRequestContext() : nullptr;
  if (!browser || profile_dir.empty() || !page_context || !host_->RequestContext() ||
      !page_context->IsSharingWith(host_->RequestContext())) {
    result->complete = false;
    done();
    return;
  }
  std::vector<std::string> tab_sites;
  for (const TabInfo& tab : host_->AllTabs()) {
    if (tab.is_private) continue;
    if (std::string origin = sitedata::WebOriginOfUrl(tab.url); !origin.empty()) tab_sites.push_back(std::move(origin));
  }
  auto scan = [browser, profile_dir, tab_sites, result, done] {
    const std::filesystem::path profile = PathFromUtf8(profile_dir);
    bool complete = true;
    std::set<std::string> keys = sitedata::CollectWebStorageKeys(profile, profile / "Veyra" / "sitedata-scan", &complete);
    std::error_code ec;
    std::filesystem::remove_all(profile / "Veyra" / "sitedata-scan", ec);
    keys.insert(tab_sites.begin(), tab_sites.end());
    PostToUi([browser, keys = std::vector<std::string>(keys.begin(), keys.end()), complete, result, done] {
      ClearSiteStorage(browser, keys, [result, complete, done](int cleared, int failed) {
        result->cleared = cleared;
        result->complete = complete && failed == 0;
        if (failed > 0) LOG(WARNING) << "settings: site data of " << failed << " sites waits for the next start";
        done();
      });
    });
  };
  CefPostTask(TID_FILE_USER_BLOCKING, base::BindOnce([](std::function<void()> task) { task(); }, std::function<void()>(scan)));
}

// HIS-003 (partial): cookies and the HTTP cache of this profile (its own
// request context). Private windows keep their own in-memory data.
// PRIV-022 follow-up: "Cookies" also takes site storage (now through
// ClearSiteDataNow, and what is left at the next start: RequestSiteDataClear,
// app/core/profile_files.h) and the per-site state sites set in Preferences
// (sitedata::SiteStatePrefs, live).
// PRIV-022: either one also asks the next start to remove Chromium's hidden
// lists of visited sites (app/core/profile_files.h: HTTP/3 hints, NEL, HSTS,
// DIPS, ...), which CEF cannot clear while the profile runs; the reply says
// so ("restartPending"). Cookies also take the HTTP auth logins (Chrome
// clears them with cookies).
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
  const std::string profile_dir = ProfileDirOfDataDir(host_->DataDir());
  const int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::system_clock::now().time_since_epoch())
                             .count();
  const bool restart_pending = RequestHostListsClear(profile_dir, now_ms);
  if (!restart_pending) LOG(WARNING) << "settings: cannot ask for the host lists clear";
  auto deleted = std::make_shared<int>(0);
  auto site = std::make_shared<SiteDataResult>();
  auto barrier = std::make_shared<Barrier>(
      (cookies ? 2 : 0) + (cache ? 1 : 0), [callback, deleted, site, cookies, restart_pending] {
        CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
        out->SetBool("ok", true);
        out->SetBool("restartPending", restart_pending);
        if (cookies) {
          out->SetInt("cookiesDeleted", *deleted);
          // Sites whose storage Chromium cleared now; the rest goes at the next start.
          out->SetInt("siteDataCleared", site->cleared);
          out->SetBool("siteDataComplete", site->complete);
        }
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
    context->ClearHttpAuthCredentials(new NoopCompletion());
    if (!RequestSiteDataClear(profile_dir, now_ms)) LOG(WARNING) << "settings: cannot ask for the site data clear";
    ClearPrefs(context, sitedata::SiteStatePrefs());
    ClearSiteDataNow(request.tab_id, profile_dir, site, [barrier] { barrier->Done(); });
  }
  if (cache) {
    context->ClearHttpCache(new CompletionCallback([barrier] { barrier->Done(); }));
  }
}

VEYRA_REGISTER_FEATURE(SettingsFeature);

}  // namespace veyra
