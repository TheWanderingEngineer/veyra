#include "app/features/shields/shields_feature.h"

#include <chrono>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "app/core/ui_scheme.h"
#include "app/features/shields/core/tracking_params.h"
#include "app/features/shields/list_updater.h"
#include "app/services/prefs/prefs.h"
#include "app/services/shields/shields_service.h"
#include "app/services/util/utf8_path.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_command_line.h"
#include "include/cef_parser.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"
#include "veyra_build_config.h"

namespace veyra {
namespace {

using shields::Level;
using shields::ShieldsService;

constexpr char kLevelKey[] = "shields.level";
constexpr char kStripKey[] = "shields.stripTrackingParams";
constexpr char kGpcKey[] = "shields.gpc";
constexpr size_t kMaxImportBytes = 1024 * 1024;
// shields.changed at most every 250 ms per tab (SHLD-004: <= 4/s).
constexpr int64_t kCounterFlushMs = 250;

#if VEYRA_TEST_HOOKS  // Test builds only (audit F7).
constexpr char kTestSwitch[] = "veyra-shields-test";
constexpr char kNoUpdateSwitch[] = "veyra-shields-no-update";

// Rules compiled into the standard engine for --veyra-shields-test only.
constexpr char kTestRules[] =
    "||tracker.engine-rule.test^\n"
    "||cdn.redirect-rule.test^$script,redirect=noop.js\n"
    "||site.shields.test/ads/\n"
    "site.shields.test##.veyra-test-ad\n";
#endif

int g_instances = 0;

int64_t WallNow() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

void PostDelayedToUi(std::function<void()> task, int64_t delay_ms) {
  CefPostDelayedTask(TID_UI,
                     base::BindOnce([](std::function<void()> t) { t(); }, std::move(task)),
                     delay_ms);
}

CefRefPtr<CefListValue> ToList(const std::set<std::string, std::less<>>& items) {
  CefRefPtr<CefListValue> list = CefListValue::Create();
  size_t i = 0;
  for (const std::string& item : items) list->SetString(i++, item);
  return list;
}

CefRefPtr<CefListValue> SiteLevelsList(const shields::SiteSettings& sites) {
  CefRefPtr<CefListValue> list = CefListValue::Create();
  size_t i = 0;
  for (const auto& [host, level] : sites.levels) {
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetString("host", host);
    d->SetString("level", std::string(shields::LevelName(level)));
    list->SetDictionary(i++, d);
  }
  return list;
}

// Reads a list of strings (non-strings are kept as "" so they are rejected).
bool StringList(CefRefPtr<CefListValue> list, size_t max, std::vector<std::string>* out) {
  if (!list || list->GetSize() > max) return false;
  for (size_t i = 0; i < list->GetSize(); ++i) {
    out->push_back(list->GetType(i) == VTYPE_STRING ? list->GetString(i).ToString()
                                                    : std::string());
  }
  return true;
}

double Ms(int64_t v) {
  return static_cast<double>(v);  // JSON numbers (exact below 2^53).
}

}  // namespace

ShieldsFeature::ShieldsFeature() : state_(std::make_shared<ShieldsState>()) {}
ShieldsFeature::~ShieldsFeature() = default;

void ShieldsFeature::Start(FeatureHost& host) {
  CEF_REQUIRE_UI_THREAD();
  host_ = &host;
  alive_ = std::make_shared<bool>(true);
  ++g_instances;
  prefs::Prefs& prefs = host.Prefs();
  prefs.Register(kLevelKey, std::string("standard"));
  prefs.Register(kStripKey, true);
  prefs.Register(kGpcKey, true);

#if VEYRA_TEST_HOOKS
  CefRefPtr<CefCommandLine> cl = CefCommandLine::GetGlobalCommandLine();
  test_mode_ = cl->HasSwitch(kTestSwitch);
#endif

  ShieldsService& service = ShieldsService::Get();
  if (!service.initialized()) {
    service.SetLogger([](const std::string& message) { LOG(WARNING) << message; });
#if VEYRA_TEST_HOOKS
    if (test_mode_) service.SetExtraRulesForTesting(kTestRules);
#endif
    // Process-wide folder next to the profiles: <user data root>/Shields.
    std::string data_dir;
    if (!host.DataDir().empty()) {
      const auto u8 = (veyra::PathFromUtf8(host.DataDir()).parent_path().parent_path() /
                       "Shields")
                          .u8string();
      data_dir.assign(u8.begin(), u8.end());
    }
    service.Init(AppResourceDir() + "/shields", data_dir, WallNow());
  }
  service_observer_ = service.AddObserver([alive = alive_, this] {
    PostToUi([alive, this] {
      if (*alive) BroadcastSettings();
    });
  });

  if (!host.DataDir().empty()) {
    worker_ = std::make_unique<db::DbWorker>(
        host.DataDir() + "/shields.db", shields::ShieldsDbMigrations(),
        [](const std::string& error) { LOG(ERROR) << "shields.db: " << error; });
    shields::SiteSettings loaded;
    // Tiny tables, read once at startup (like the prefs store).
    worker_->Post([&loaded](db::Database& db) { loaded = shields::LoadSiteSettings(db); });
    worker_->Flush();
    sites_ = std::move(loaded);
  }
  if (test_mode_) {
    persist_ = false;
    sites_.block.insert("custom-block.test");
  }
  RebuildPolicy();

  prefs_observer_ = prefs.AddObserver([this](const std::string& key) {
    if (key.rfind("shields.", 0) != 0) return;
    RebuildPolicy();
    BroadcastSettings();
    BroadcastAllTabs();
  });
  state_->SetDirtyCallback([alive = alive_, this] {
    PostDelayedToUi(
        [alive, this] {
          if (*alive) FlushCounts();
        },
        kCounterFlushMs);
  });
  handler_ = new ShieldsRequestHandler(state_, test_mode_);

#if VEYRA_TEST_HOOKS
  ListUpdater::Get().Start(!cl->HasSwitch(kNoUpdateSwitch) && !test_mode_);
  // Manual check of the update path (downloads every enabled list once).
  if (cl->HasSwitch("veyra-shields-update-now")) {
    PostDelayedToUi([] { ListUpdater::Get().UpdateNow(); }, 3000);
  }

  if (test_mode_) {
    LOG(WARNING) << "SHIELDSTEST start";
    PostDelayedToUi(
        [alive = alive_, this] {
          if (*alive) TestStep(0);
        },
        1000);
  }
#else
  ListUpdater::Get().Start(true);
#endif
}

void ShieldsFeature::Shutdown() {
  if (alive_) *alive_ = false;
  state_->SetDirtyCallback(nullptr);
  if (host_ && prefs_observer_) host_->Prefs().RemoveObserver(prefs_observer_);
  prefs_observer_ = 0;
  if (service_observer_) ShieldsService::Get().RemoveObserver(service_observer_);
  service_observer_ = 0;
  if (worker_) worker_->Shutdown();
  if (g_instances > 0 && --g_instances == 0) {
    ListUpdater::Get().Stop();
    ShieldsService::Get().Shutdown();
  }
  host_ = nullptr;
}

CefRefPtr<CefResourceRequestHandler> ShieldsFeature::GetResourceRequestHandler() {
  return handler_;
}

// ------------------------------------------------------------------ policy

void ShieldsFeature::RebuildPolicy() {
  if (!host_) return;
  prefs::Prefs& prefs = host_->Prefs();
  auto policy = std::make_shared<ShieldsPolicy>();
  policy->global = shields::ParseLevel(prefs.GetString(kLevelKey)).value_or(Level::kStandard);
  policy->strip_params = prefs.GetBool(kStripKey);
  policy->gpc = prefs.GetBool(kGpcKey);
  policy->normal = std::make_shared<const shields::SiteSettings>(sites_);
  if (private_sites_) {
    policy->private_overlay = std::make_shared<const shields::SiteSettings>(*private_sites_);
  }
  ShieldsService::Get().SetRendererGpc(policy->gpc);
  state_->SetPolicy(std::move(policy));
}

void ShieldsFeature::SaveSites() {
  if (!persist_ || !worker_) return;
  worker_->Post([copy = sites_](db::Database& db) {
    if (!shields::SaveSiteSettings(db, copy)) LOG(ERROR) << "shields: saving sites failed";
  });
}

shields::SiteSettings& ShieldsFeature::EditableSites(bool is_private) {
  if (!is_private) return sites_;
  if (!private_sites_) private_sites_ = std::make_unique<shields::SiteSettings>(sites_);
  return *private_sites_;
}

// -------------------------------------------------------------------- tabs

void ShieldsFeature::Track(const TabInfo& info) {
  state_->TrackTab(info.browser_id, info.tab_id, info.is_private);
}

void ShieldsFeature::OnTabCreated(const TabInfo& info) {
  if (info.is_private) private_tabs_.insert(info.tab_id);
  Track(info);
}

void ShieldsFeature::OnTabClosed(const TabInfo& info, bool window_closing) {
  state_->ForgetBrowser(info.browser_id);
  if (info.is_private && private_tabs_.erase(info.tab_id) && private_tabs_.empty() &&
      private_sites_) {
    private_sites_.reset();  // INC-002: forgotten with the last private tab.
    RebuildPolicy();
  }
}

void ShieldsFeature::OnTabActivated(const TabInfo& info) {
  Track(info);
}

void ShieldsFeature::OnTabNavigated(const TabInfo& info, NavigationKind kind) {
  Track(info);
  const bool counter_reset = state_->NoteCommittedNavigation(info.browser_id, info.url);
#if VEYRA_TEST_HOOKS
  if (counter_reset && test_mode_) {
    LOG(WARNING) << "SHIELDSTEST counter reset at commit " << info.url;
  }
#else
  (void)counter_reset;
#endif
  BroadcastTab(info);
}

void ShieldsFeature::OnTabTitleChanged(const TabInfo& info) {
  Track(info);
#if VEYRA_TEST_HOOKS
  if (test_mode_ && !test_done_ && info.title.rfind("SHIELDSTEST ", 0) == 0) {
    FinishTest(info);
  }
#endif
}

void ShieldsFeature::OnFrameLoadStart(const TabInfo& info, CefRefPtr<CefFrame> frame) {
  if (!frame) return;
  const std::string frame_url = frame->GetURL().ToString();
  if (frame_url.rfind("http://", 0) != 0 && frame_url.rfind("https://", 0) != 0) return;
  const std::shared_ptr<const ShieldsPolicy> policy = state_->policy();
  const std::string page_url = frame->IsMain() ? frame_url : info.url;
  const Level level = policy->LevelFor(shields::SiteKeyForUrl(page_url), info.is_private);
  if (level == Level::kOff) return;
  const shields::CosmeticResult cosmetic = ShieldsService::Get().Cosmetic(frame_url, level);
  if (cosmetic.selectors.empty()) return;
  // One rule per selector: the CSS parser drops an invalid selector's rule
  // only, instead of the whole selector list.
  std::string css;
  for (const std::string& selector : cosmetic.selectors) {
    css.append(selector);
    css.append("{display:none!important}\n");
  }
  CefRefPtr<CefValue> value = CefValue::Create();
  value->SetString(css);
  const std::string js =
      "(()=>{try{const s=new CSSStyleSheet();s.replaceSync(" +
      CefWriteJSON(value, JSON_WRITER_DEFAULT).ToString() +
      ");document.adoptedStyleSheets=[...document.adoptedStyleSheets,s];}catch(e){}})();";
  frame->ExecuteJavaScript(js, frame_url, 0);
}

// ------------------------------------------------------------------ events

CefRefPtr<CefDictionaryValue> ShieldsFeature::TabDict(const TabInfo& info) const {
  const std::shared_ptr<const ShieldsPolicy> policy = state_->policy();
  const std::string site = shields::SiteKeyForUrl(info.url);
  const shields::SiteSettings& sites = policy->Sites(info.is_private);
  const bool applicable = !site.empty();
  const std::optional<Level> site_level = applicable ? sites.SiteLevel(site) : std::nullopt;
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  d->SetInt("tabId", info.tab_id);
  d->SetString("host", site);
  d->SetBool("applicable", applicable);
  d->SetInt("blocked", state_->Count(info.browser_id));
  d->SetBool("siteEnabled", !applicable || sites.SiteEnabled(site));
  d->SetString("siteLevel", site_level ? std::string(shields::LevelName(*site_level))
                                       : std::string("default"));
  d->SetString("level", std::string(shields::LevelName(
                            applicable ? policy->LevelFor(site, info.is_private) : Level::kOff)));
  d->SetString("globalLevel", std::string(shields::LevelName(policy->global)));
  d->SetBool("private", info.is_private);
  return d;
}

void ShieldsFeature::BroadcastTab(const TabInfo& info) {
  if (host_) host_->Broadcast("shields.changed", TabDict(info));
}

void ShieldsFeature::BroadcastAllTabs() {
  if (!host_) return;
  for (const TabInfo& info : host_->AllTabs()) BroadcastTab(info);
}

void ShieldsFeature::FlushCounts() {
  if (!host_) return;
  for (int browser_id : state_->TakeDirty()) {
    TabInfo info;
    if (host_->FindTabByBrowserId(browser_id, &info)) BroadcastTab(info);
  }
}

CefRefPtr<CefDictionaryValue> ShieldsFeature::SettingsDict() const {
  ShieldsService& service = ShieldsService::Get();
  const std::shared_ptr<const ShieldsPolicy> policy = state_->policy();
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  d->SetString("level", std::string(shields::LevelName(policy->global)));
  d->SetBool("stripTrackingParams", policy->strip_params);
  d->SetBool("gpc", policy->gpc);
  d->SetBool("autoUpdate", service.auto_update());
  d->SetBool("updating", service.updating());
  d->SetDouble("lastCheck", Ms(service.last_check()));
  CefRefPtr<CefListValue> lists = CefListValue::Create();
  size_t i = 0;
  for (const shields::ListInfo& info : service.Lists()) {
    CefRefPtr<CefDictionaryValue> l = CefDictionaryValue::Create();
    l->SetString("id", info.id);
    l->SetString("name", info.name);
    l->SetString("homepage", info.homepage);
    l->SetString("license", info.license);
    l->SetString("level", std::string(shields::LevelName(info.level)));
    l->SetBool("enabled", info.enabled);
    l->SetString("source", info.downloaded ? "downloaded" : "bundled");
    l->SetDouble("updated", Ms(info.updated));
    l->SetString("status", info.updating ? "updating" : (info.error.empty() ? "ok" : "error"));
    l->SetString("error", info.error);
    lists->SetDictionary(i++, l);
  }
  d->SetList("lists", lists);
  d->SetList("allowlist", ToList(sites_.allow));
  d->SetList("blocklist", ToList(sites_.block));
  d->SetList("siteLevels", SiteLevelsList(sites_));
  return d;
}

void ShieldsFeature::BroadcastSettings() {
  if (host_) host_->Broadcast("shields.settingsChanged", SettingsDict());
}

// ---------------------------------------------------------------- commands

bool ShieldsFeature::AllowCommandFromPage(std::string_view page_host,
                                          std::string_view cmd) const {
  if (page_host != "settings") return false;
  return cmd == "shields.getSettings" || cmd == "shields.setSettings" ||
         cmd == "shields.setList" || cmd == "shields.updateLists" ||
         cmd == "shields.setSiteList" || cmd == "shields.setSite" ||
         cmd == "shields.export" || cmd == "shields.import";
}

bool ShieldsFeature::ResolveTab(const BridgeRequest& request, TabInfo* out) const {
  if (!host_) return false;
  const int tab_id = request.args->GetType("tabId") == VTYPE_INT
                         ? request.args->GetInt("tabId")
                         : (request.args->GetType("tabId") == VTYPE_DOUBLE
                                ? static_cast<int>(request.args->GetDouble("tabId"))
                                : 0);
  for (const TabInfo& info : host_->AllTabs()) {
    if (tab_id > 0 ? info.tab_id == tab_id
                   : (info.window_id == request.window_id && info.active)) {
      // A private caller may only look at its own window's tabs, and a
      // normal caller never at a private tab (INC-001).
      if (info.is_private != request.is_private) return false;
      *out = info;
      return true;
    }
  }
  return false;
}

void ShieldsFeature::HandleCommand(const BridgeRequest& request, BridgeCallback callback) {
  CEF_REQUIRE_UI_THREAD();
  const std::string& cmd = request.cmd;
  if (cmd == "shields.get") {
    TabInfo info;
    if (!ResolveTab(request, &info)) return ReplyError(callback, 404, "no such tab");
    return ReplyDictionary(callback, TabDict(info));
  }
  if (cmd == "shields.setSite") return SetSite(request, callback);
  if (cmd == "shields.getSettings") return ReplyDictionary(callback, SettingsDict());
  if (cmd == "shields.setSettings") return SetSettings(request, callback);
  if (cmd == "shields.setList") {
    if (request.args->GetType("id") != VTYPE_STRING ||
        request.args->GetType("enabled") != VTYPE_BOOL) {
      return ReplyError(callback, 400, "id and enabled required");
    }
    if (!ShieldsService::Get().SetListEnabled(request.args->GetString("id").ToString(),
                                              request.args->GetBool("enabled"))) {
      return ReplyError(callback, 404, "unknown list");
    }
    return ReplyDictionary(callback, SettingsDict());
  }
  if (cmd == "shields.updateLists") {
    ListUpdater::Get().UpdateNow();
    return ReplyOk(callback);
  }
  if (cmd == "shields.setSiteList") return SetSiteList(request, callback);
  if (cmd == "shields.export") {
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetString("text", ExportText());
    return ReplyDictionary(callback, d);
  }
  if (cmd == "shields.import") return Import(request, callback);
  ReplyError(callback, 404, "unknown command");
}

void ShieldsFeature::SetSite(const BridgeRequest& request, BridgeCallback callback) {
  const CefRefPtr<CefDictionaryValue>& args = request.args;
  TabInfo tab;
  bool for_tab = false;
  std::string site;
  if (args->GetType("host") == VTYPE_STRING) {
    std::optional<std::string> host =
        shields::NormalizeHost(args->GetString("host").ToString(), /*strip_www=*/true);
    if (!host) return ReplyError(callback, 400, "invalid host");
    site = *host;
  } else {
    if (!ResolveTab(request, &tab)) return ReplyError(callback, 404, "no such tab");
    site = shields::SiteKeyForUrl(tab.url);
    if (site.empty()) return ReplyError(callback, 409, "Shields do not apply to this page");
    for_tab = true;
  }
  std::optional<bool> enabled;
  if (args->GetType("enabled") == VTYPE_BOOL) enabled = args->GetBool("enabled");
  std::optional<std::optional<Level>> level;  // nullopt: unchanged; inner nullopt: default
  if (args->GetType("level") == VTYPE_STRING) {
    const std::string name = args->GetString("level").ToString();
    if (name == "default") {
      level = std::optional<Level>();
    } else if (name == "standard" || name == "aggressive") {
      level = shields::ParseLevel(name);
    } else {
      return ReplyError(callback, 400, "invalid level");
    }
  }
  if (!enabled && !level) return ReplyError(callback, 400, "nothing to change");

  const bool is_private = for_tab ? tab.is_private : request.is_private;
  shields::SiteSettings& sites = EditableSites(is_private);
  if (enabled) {
    if (*enabled) {
      // Turn on: remove the site and every parent domain that covers it.
      std::string_view key = site;
      for (;;) {
        sites.allow.erase(std::string(key));
        const size_t dot = key.find('.');
        if (dot == std::string_view::npos) break;
        key.remove_prefix(dot + 1);
      }
    } else if (sites.allow.size() < shields::kMaxHostListEntries) {
      sites.allow.insert(site);
    }
  }
  if (level) {
    if (*level) {
      sites.levels[site] = **level;
    } else {
      sites.levels.erase(site);
    }
  }
  if (!is_private) SaveSites();
  RebuildPolicy();
  if (!is_private) BroadcastSettings();
  BroadcastAllTabs();
  if (for_tab) {
    TabInfo fresh;
    if (!host_->FindTabByBrowserId(tab.browser_id, &fresh)) fresh = tab;
    return ReplyDictionary(callback, TabDict(fresh));
  }
  ReplyDictionary(callback, SettingsDict());
}

void ShieldsFeature::SetSettings(const BridgeRequest& request, BridgeCallback callback) {
  const CefRefPtr<CefDictionaryValue>& args = request.args;
  prefs::Prefs& prefs = host_->Prefs();
  if (args->HasKey("level")) {
    if (args->GetType("level") != VTYPE_STRING ||
        !shields::ParseLevel(args->GetString("level").ToString())) {
      return ReplyError(callback, 400, "invalid level");
    }
  }
  for (const char* key : {"stripTrackingParams", "gpc", "autoUpdate"}) {
    if (args->HasKey(key) && args->GetType(key) != VTYPE_BOOL) {
      return ReplyError(callback, 400, std::string(key) + " must be a boolean");
    }
  }
  if (args->HasKey("level")) prefs.Set(kLevelKey, args->GetString("level").ToString());
  if (args->HasKey("stripTrackingParams")) {
    prefs.Set(kStripKey, args->GetBool("stripTrackingParams"));
  }
  if (args->HasKey("gpc")) prefs.Set(kGpcKey, args->GetBool("gpc"));
  if (args->HasKey("autoUpdate")) ShieldsService::Get().SetAutoUpdate(args->GetBool("autoUpdate"));
  ReplyDictionary(callback, SettingsDict());
}

void ShieldsFeature::SetSiteList(const BridgeRequest& request, BridgeCallback callback) {
  if (request.is_private) {
    return ReplyError(callback, 403, "not available in private windows");
  }
  const CefRefPtr<CefDictionaryValue>& args = request.args;
  const std::string list = args->GetType("list") == VTYPE_STRING
                               ? args->GetString("list").ToString()
                               : std::string();
  if (list != "allow" && list != "block") return ReplyError(callback, 400, "invalid list");
  std::vector<std::string> input;
  if (args->GetType("hosts") != VTYPE_LIST ||
      !StringList(args->GetList("hosts"), shields::kMaxHostListEntries, &input)) {
    return ReplyError(callback, 400, "hosts must be a list of at most 5000 strings");
  }
  const shields::HostListResult result = shields::NormalizeHostList(
      input, /*strip_www=*/list == "allow", shields::kMaxHostListEntries);
  auto& target = list == "allow" ? sites_.allow : sites_.block;
  target = std::set<std::string, std::less<>>(result.hosts.begin(), result.hosts.end());
  SaveSites();
  RebuildPolicy();
  BroadcastSettings();
  BroadcastAllTabs();
  CefRefPtr<CefDictionaryValue> reply = SettingsDict();
  CefRefPtr<CefListValue> rejected = CefListValue::Create();
  for (size_t i = 0; i < result.rejected.size(); ++i) rejected->SetString(i, result.rejected[i]);
  reply->SetList("rejected", rejected);
  ReplyDictionary(callback, reply);
}

std::string ShieldsFeature::ExportText() const {
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  d->SetString("format", "veyra-shields");
  d->SetInt("version", 1);
  d->SetList("allowlist", ToList(sites_.allow));
  d->SetList("blocklist", ToList(sites_.block));
  d->SetList("siteLevels", SiteLevelsList(sites_));
  CefRefPtr<CefValue> v = CefValue::Create();
  v->SetDictionary(d);
  return CefWriteJSON(v, JSON_WRITER_PRETTY_PRINT).ToString();
}

void ShieldsFeature::Import(const BridgeRequest& request, BridgeCallback callback) {
  if (request.is_private) {
    return ReplyError(callback, 403, "not available in private windows");
  }
  if (request.args->GetType("text") != VTYPE_STRING) {
    return ReplyError(callback, 400, "text required");
  }
  const std::string text = request.args->GetString("text").ToString();
  if (text.size() > kMaxImportBytes) return ReplyError(callback, 400, "too large");
  CefRefPtr<CefValue> value = CefParseJSON(text, JSON_PARSER_RFC);
  CefRefPtr<CefDictionaryValue> d =
      value && value->GetType() == VTYPE_DICTIONARY ? value->GetDictionary() : nullptr;
  if (!d || d->GetType("format") != VTYPE_STRING ||
      d->GetString("format").ToString() != "veyra-shields") {
    return ReplyError(callback, 400, "not a Veyra Shields export");
  }
  int imported_allow = 0;
  int imported_block = 0;
  int imported_sites = 0;
  auto merge = [&](const char* key, bool strip_www,
                   std::set<std::string, std::less<>>& target, int* count) {
    std::vector<std::string> input;
    if (d->GetType(key) != VTYPE_LIST ||
        !StringList(d->GetList(key), shields::kMaxHostListEntries, &input)) {
      return;
    }
    for (const std::string& host :
         shields::NormalizeHostList(input, strip_www, shields::kMaxHostListEntries).hosts) {
      if (target.size() >= shields::kMaxHostListEntries) break;
      if (target.insert(host).second) ++*count;
    }
  };
  merge("allowlist", true, sites_.allow, &imported_allow);
  merge("blocklist", false, sites_.block, &imported_block);
  if (d->GetType("siteLevels") == VTYPE_LIST) {
    CefRefPtr<CefListValue> levels = d->GetList("siteLevels");
    for (size_t i = 0; i < levels->GetSize() && i < shields::kMaxHostListEntries; ++i) {
      if (levels->GetType(i) != VTYPE_DICTIONARY) continue;
      CefRefPtr<CefDictionaryValue> e = levels->GetDictionary(i);
      if (e->GetType("host") != VTYPE_STRING || e->GetType("level") != VTYPE_STRING) continue;
      const std::optional<std::string> host =
          shields::NormalizeHost(e->GetString("host").ToString(), true);
      const std::optional<Level> level = shields::ParseLevel(e->GetString("level").ToString());
      if (!host || !level || *level == Level::kOff) continue;
      sites_.levels[*host] = *level;
      ++imported_sites;
    }
  }
  SaveSites();
  RebuildPolicy();
  BroadcastSettings();
  BroadcastAllTabs();
  CefRefPtr<CefDictionaryValue> reply = SettingsDict();
  CefRefPtr<CefDictionaryValue> counts = CefDictionaryValue::Create();
  counts->SetInt("allow", imported_allow);
  counts->SetInt("block", imported_block);
  counts->SetInt("sites", imported_sites);
  reply->SetDictionary("imported", counts);
  ReplyDictionary(callback, reply);
}

// -------------------------------------------------------- end-to-end test
#if VEYRA_TEST_HOOKS  // --veyra-shields-test (test builds only).

void ShieldsFeature::TestStep(int attempt) {
  if (!host_ || test_done_) return;
  constexpr int kMaxAttempts = 120;  // 60 s for the engine to compile/load.
  if (!ShieldsService::Get().standard_ready() || host_->AllTabs().empty()) {
    if (attempt >= kMaxAttempts) {
      LOG(WARNING) << "SHIELDSTEST engine not ready";
      LOG(WARNING) << "SHIELDSTEST RESULT FAIL";
      test_done_ = true;
      for (const TabInfo& t : host_->AllTabs()) host_->CloseTab(t.tab_id);
      return;
    }
    PostDelayedToUi(
        [alive = alive_, this, attempt] {
          if (*alive) TestStep(attempt + 1);
        },
        500);
    return;
  }
  for (const shields::EngineLoadStats& s : ShieldsService::Get().load_stats()) {
    LOG(WARNING) << "SHIELDSTEST engine " << s.kind << (s.from_cache ? " cache" : " compile")
                 << " ms=" << s.millis << " serialized=" << s.serialized_bytes
                 << " listBytes=" << s.list_bytes;
  }
  // Tracking parameters must be gone when the page reads location.search.
  host_->OpenUrl(std::string(kShieldsTestOrigin) + "/?utm_source=veyra&keep=1&fbclid=abc",
                 OpenDisposition::kForegroundTab);
  // Overall timeout.
  PostDelayedToUi(
      [alive = alive_, this] {
        if (!*alive || test_done_) return;
        LOG(WARNING) << "SHIELDSTEST timeout";
        LOG(WARNING) << "SHIELDSTEST RESULT FAIL";
        test_done_ = true;
        for (const TabInfo& t : host_->AllTabs()) host_->CloseTab(t.tab_id);
      },
      60000);
}

void ShieldsFeature::FinishTest(const TabInfo& info) {
  test_done_ = true;
  bool ok = true;
  const std::string results = info.title.substr(12);
  for (const char* key : {"custom", "engine", "redirect", "firstparty", "allowed", "cosmetic",
                          "gpcjs", "gpcheader", "gpccors", "strip"}) {
    const bool pass = results.find(std::string(key) + "=1") != std::string::npos;
    LOG(WARNING) << "SHIELDSTEST " << key << (pass ? " PASS" : " FAIL");
    ok = ok && pass;
  }
  // custom blocklist + engine rule + redirect = 3 blocked requests.
  const int blocked = state_->Count(info.browser_id);
  const bool counted = blocked >= 3;
  LOG(WARNING) << "SHIELDSTEST counter " << (counted ? "PASS" : "FAIL") << " blocked=" << blocked;
  ok = ok && counted;
  LOG(WARNING) << "SHIELDSTEST RESULT " << (ok ? "PASS" : "FAIL");
  // --veyra-shields-test=keep leaves the browser open (screenshots, manual checks).
  if (CefCommandLine::GetGlobalCommandLine()->GetSwitchValue(kTestSwitch).ToString() == "keep") {
    return;
  }
  PostDelayedToUi(
      [alive = alive_, this] {
        if (!*alive || !host_) return;
        for (const TabInfo& t : host_->AllTabs()) host_->CloseTab(t.tab_id);
      },
      500);
}
#endif  // VEYRA_TEST_HOOKS

VEYRA_REGISTER_FEATURE(ShieldsFeature);

}  // namespace veyra
