#include "app/features/shields/shields_feature.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <string>
#include <vector>

#include "app/core/ui_scheme.h"
#include "app/features/shields/core/tracking_params.h"
#include "app/features/shields/list_updater.h"
#include "app/features/shields/shields_renderer.h"
#include "app/services/shields/engine.h"
#include "app/services/shields/filter_lists.h"
#include "include/cef_process_message.h"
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
// SHLD-007: the profile's own filter rules (Settings > Shields > Custom
// rules) and the element picker's rules ("site##selector", one per line).
// Both are synced with the other settings (prefix "shields.", SHLD-010).
constexpr char kCustomRulesKey[] = "shields.customRules";
constexpr char kPickerRulesKey[] = "shields.pickerRules";
constexpr size_t kMaxCustomRulesBytes = 128 * 1024;
constexpr size_t kMaxPickerRulesBytes = 64 * 1024;
constexpr size_t kMaxSelectorBytes = 1000;
// Agent "ids" messages: at most this many names per message.
constexpr size_t kMaxIdsPerMessage = 5000;
// A picker session ends after this long without a pick.
constexpr int64_t kPickerTimeoutMs = 30 * 60 * 1000;
constexpr size_t kMaxImportBytes = 1024 * 1024;
// shields.changed at most every 250 ms per tab (SHLD-004: <= 4/s).
constexpr int64_t kCounterFlushMs = 250;

#if VEYRA_TEST_HOOKS  // Test builds only (audit F7).
constexpr char kTestSwitch[] = "veyra-shields-test";
constexpr char kNoUpdateSwitch[] = "veyra-shields-no-update";
// --veyra-test-shields-rules=<file>: extra rules (UTF-8 filter list text)
// compiled into the standard engine (tests/shields/shields_v2_e2e.ps1).
constexpr char kTestRulesSwitch[] = "veyra-test-shields-rules";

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

// Per-line problems of a custom rules text: [{line, text, message}] (at most
// 200). Comments and empty lines are fine.
CefRefPtr<CefListValue> RuleErrors(const std::string& text) {
  CefRefPtr<CefListValue> list = CefListValue::Create();
  size_t pos = 0;
  int number = 0;
  size_t n = 0;
  while (pos < text.size() && n < 200) {
    size_t end = text.find('\n', pos);
    if (end == std::string::npos) end = text.size();
    std::string line = text.substr(pos, end - pos);
    pos = end + 1;
    ++number;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    const shields::RuleCheck check = shields::ValidateRule(line);
    std::string message;
    if (check.kind == shields::RuleKind::kInvalid) {
      message = check.error.empty() ? "not a valid rule" : check.error;
    }
    if (message.empty()) continue;
    CefRefPtr<CefDictionaryValue> e = CefDictionaryValue::Create();
    e->SetInt("line", number);
    e->SetString("text", line.substr(0, 200));
    e->SetString("message", message);
    list->SetDictionary(n++, e);
  }
  return list;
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
  prefs.Register(kCustomRulesKey, std::string());
  prefs.Register(kPickerRulesKey, std::string());

#if VEYRA_TEST_HOOKS
  CefRefPtr<CefCommandLine> cl = CefCommandLine::GetGlobalCommandLine();
  test_mode_ = cl->HasSwitch(kTestSwitch);
#endif

  ShieldsService& service = ShieldsService::Get();
  if (!service.initialized()) {
    service.SetLogger([](const std::string& message) { LOG(WARNING) << message; });
#if VEYRA_TEST_HOOKS
    std::string extra = test_mode_ ? std::string(kTestRules) : std::string();
    const std::string rules_file = cl->GetSwitchValue(kTestRulesSwitch).ToString();
    if (!rules_file.empty()) {
      std::ifstream in(veyra::PathFromUtf8(rules_file), std::ios::binary);
      extra.append(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
      extra.push_back('\n');
    }
    if (!extra.empty()) service.SetExtraRulesForTesting(std::move(extra));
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
  RebuildCustom();
  RebuildPolicy();

  prefs_observer_ = prefs.AddObserver([this](const std::string& key) {
    if (key.rfind("shields.", 0) != 0) return;
    if (key == kCustomRulesKey || key == kPickerRulesKey) RebuildCustom();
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
  policy->custom = custom_engine_;
  policy->custom_allow = custom_allow_engine_;
  policy->custom_scriptlets = custom_scriptlets_;
  ShieldsService::Get().SetRendererGpc(policy->gpc);
  state_->SetPolicy(std::move(policy));
  ++policy_gen_;
  PushPolicy();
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
  browsers_.erase(info.browser_id);
  pickers_.erase(info.browser_id);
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

// ------------------------------------------- renderer data and agent (v2)

CefRefPtr<CefDictionaryValue> ShieldsFeature::RendererPolicy(bool is_private) const {
  const std::shared_ptr<const ShieldsPolicy> policy = state_->policy();
  const shields::SiteSettings& sites = policy->Sites(is_private);
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  d->SetDouble("gen", policy_gen_);
  d->SetString("global", std::string(shields::LevelName(policy->global)));
  d->SetBool("private", is_private);
  d->SetList("allow", ToList(sites.allow));
  CefRefPtr<CefDictionaryValue> levels = CefDictionaryValue::Create();
  for (const auto& [host, level] : sites.levels) {
    levels->SetString(host, std::string(shields::LevelName(level)));
  }
  d->SetDictionary("levels", levels);
  d->SetString("customScriptlets", policy->custom_scriptlets);
  return d;
}

void ShieldsFeature::AddTabExtraInfo(bool is_private, CefRefPtr<CefDictionaryValue> extra_info) {
  if (!extra_info) return;
  extra_info->SetDictionary(kShieldsPolicyKey, RendererPolicy(is_private));
  const shields::ScriptletPayloadInfo p = ShieldsService::Get().scriptlet_payload();
  if (p.data && !p.data->empty()) {
    extra_info->SetBinary(kShieldsPayloadKey, CefBinaryValue::Create(p.data->data(), p.data->size()));
    extra_info->SetDouble(kShieldsPayloadGenKey, static_cast<double>(p.generation));
  }
}

void ShieldsFeature::PushPolicy() {
  if (!host_) return;
  for (auto it = browsers_.begin(); it != browsers_.end();) {
    CefRefPtr<CefBrowser> browser = it->second;
    TabInfo info;
    if (!browser || !browser->IsValid() || !host_->FindTabByBrowserId(it->first, &info)) {
      it = browsers_.erase(it);
      continue;
    }
    CefRefPtr<CefDictionaryValue> policy = RendererPolicy(info.is_private);
    std::vector<CefString> ids;
    browser->GetFrameIdentifiers(ids);
    for (const CefString& id : ids) {
      CefRefPtr<CefFrame> f = browser->GetFrameByIdentifier(id);
      if (!f || !f->IsValid()) continue;
      CefRefPtr<CefProcessMessage> m = CefProcessMessage::Create(kShieldsPolicyMessage);
      m->GetArgumentList()->SetDictionary(0, policy->Copy(false));
      f->SendProcessMessage(PID_RENDERER, m);
    }
    ++it;
  }
}

void ShieldsFeature::PushPayloadIfStale(CefRefPtr<CefFrame> frame, double renderer_gen) {
  const shields::ScriptletPayloadInfo p = ShieldsService::Get().scriptlet_payload();
  if (!p.data || p.data->empty() || renderer_gen >= static_cast<double>(p.generation)) return;
  CefRefPtr<CefProcessMessage> m = CefProcessMessage::Create(kShieldsPayloadMessage);
  m->GetArgumentList()->SetDouble(0, static_cast<double>(p.generation));
  m->GetArgumentList()->SetBinary(1, CefBinaryValue::Create(p.data->data(), p.data->size()));
  frame->SendProcessMessage(PID_RENDERER, m);
}

void ShieldsFeature::SendToAgent(CefRefPtr<CefFrame> frame, const std::string& json) {
  if (!frame || !frame->IsValid()) return;
  CefRefPtr<CefProcessMessage> m = CefProcessMessage::Create(kShieldsAgentMessage);
  m->GetArgumentList()->SetString(0, json);
  frame->SendProcessMessage(PID_RENDERER, m);
}

Level ShieldsFeature::FrameLevel(const TabInfo& info, CefRefPtr<CefFrame> frame) const {
  const std::string page_url = frame->IsMain() ? frame->GetURL().ToString() : info.url;
  return state_->policy()->LevelFor(shields::SiteKeyForUrl(page_url), info.is_private);
}

bool ShieldsFeature::OnFrameMessage(const TabInfo& info, CefRefPtr<CefFrame> frame,
                                    CefRefPtr<CefProcessMessage> message) {
  if (message->GetName().ToString() != kShieldsAgentMessage) return false;
  if (!frame) return true;
  CefRefPtr<CefListValue> args = message->GetArgumentList();
  if (args->GetSize() < 3 || args->GetType(0) != VTYPE_STRING) return true;
  const double payload_gen = args->GetType(1) == VTYPE_DOUBLE ? args->GetDouble(1) : 0;
  const double policy_gen = args->GetType(2) == VTYPE_DOUBLE ? args->GetDouble(2) : 0;
  const std::string json = args->GetString(0).ToString();
  // Untrusted input (a renderer): parsed, checked field by field.
  CefRefPtr<CefValue> v = CefParseJSON(json, JSON_PARSER_RFC);
  if (!v || v->GetType() != VTYPE_DICTIONARY) return true;
  CefRefPtr<CefDictionaryValue> m = v->GetDictionary();
  const std::string t = m->GetString("t").ToString();
  if (CefRefPtr<CefBrowser> browser = frame->GetBrowser()) browsers_[info.browser_id] = browser;
  if (t == "hello") {
    const std::string custom_hash =
        args->GetSize() > 3 && args->GetType(3) == VTYPE_STRING ? args->GetString(3).ToString() : "";
    OnAgentHello(info, frame, m->GetType("off") == VTYPE_BOOL && m->GetBool("off"), payload_gen,
                 policy_gen, custom_hash);
  } else if (t == "ids") {
    OnAgentIds(info, frame, m);
  } else if (t == "pick") {
    OnPick(info, frame, m);
  } else if (t == "pickerClosed") {
    auto it = pickers_.find(info.browser_id);
    if (it != pickers_.end() && it->second.frame_id == frame->GetIdentifier().ToString()) {
      pickers_.erase(it);
    }
#if VEYRA_TEST_HOOKS
    if (test_mode_) LOG(WARNING) << "SHIELDSTEST picker closed " << m->GetString("reason").ToString();
#endif
  } else if (t == "perf") {
    last_perf_ = json;
#if VEYRA_TEST_HOOKS
    LOG(WARNING) << "SHIELDSTEST perf " << frame->GetURL().ToString() << " " << json;
#endif
  }
  return true;
}

void ShieldsFeature::OnAgentHello(const TabInfo& info, CefRefPtr<CefFrame> frame, bool off,
                                  double payload_gen, double policy_gen,
                                  const std::string& custom_hash) {
  const Level level = FrameLevel(info, frame);
  const std::string frame_id = frame->GetIdentifier().ToString();
  auto reload_once = [&](const char* why) {
    const std::string key = std::to_string(info.browser_id) + "|" + frame->GetURL().ToString();
    const int64_t now = WallNow();
    auto it = self_reloads_.find(key);
    if (it != self_reloads_.end() && now - it->second < 30000) return false;
    if (self_reloads_.size() > 200) self_reloads_.clear();
    self_reloads_[key] = now;
    LOG(WARNING) << "shields: reloading a frame that ran with stale Shields data (" << why << ")";
    if (frame->IsMain()) {
      if (CefRefPtr<CefBrowser> b = frame->GetBrowser()) b->Reload();
    } else {
      frame->LoadURL(frame->GetURL());
    }
    return true;
  };
  // The renderer decided with older settings (a renderer process started
  // from a tab created before the change): bring it up to date, and load the
  // frame again if that decision (Shields on or off here) was wrong.
  if (policy_gen < policy_gen_) {
    if (CefRefPtr<CefBrowser> browser = frame->GetBrowser()) {
      CefRefPtr<CefDictionaryValue> policy = RendererPolicy(info.is_private);
      std::vector<CefString> ids;
      browser->GetFrameIdentifiers(ids);
      for (const CefString& id : ids) {
        CefRefPtr<CefFrame> f = browser->GetFrameByIdentifier(id);
        if (!f || !f->IsValid()) continue;
        CefRefPtr<CefProcessMessage> msg = CefProcessMessage::Create(kShieldsPolicyMessage);
        msg->GetArgumentList()->SetDictionary(0, policy->Copy(false));
        f->SendProcessMessage(PID_RENDERER, msg);
      }
    }
    if (off != (level == Level::kOff) && reload_once("policy")) return;
  }
  PushPayloadIfStale(frame, payload_gen);
  if (off) return;
  if (level == Level::kOff) {
    SendToAgent(frame, R"({"t":"off"})");
    return;
  }
  // The renderer had no scriptlet rules at all (the engines were still
  // loading when the tab was created, e.g. the first start): load it again
  // so the page's scriptlets run from the start.
  // Only when some scriptlet rule names the host (else nothing was missed).
  CefURLParts parts;
  const std::string host =
      CefParseURL(frame->GetURL(), parts) ? CefString(&parts.host).ToString() : std::string();
  if (payload_gen <= 0 && frame->IsMain() && !host.empty()) {
    const shields::ScriptletPayloadInfo p = ShieldsService::Get().scriptlet_payload();
    if (p.data && !p.data->empty() && ShieldsService::Get().HasScriptletsFor(host) &&
        reload_once("scriptlets")) {
      return;
    }
  }
  // The same for the profile's own +js rules (they travel with the policy).
  if (frame->IsMain() && !host.empty() && !custom_scriptlets_.empty() &&
      custom_hash != ShieldsTextHash(custom_scriptlets_)) {
    std::set<std::string, std::less<>> hosts;
    shields::CollectScriptletHosts(custom_scriptlets_, &hosts);
    if (shields::ScriptletHostMatch(hosts, host) && reload_once("custom scriptlets")) return;
  }
  const std::string url = frame->GetURL().ToString();
  std::vector<std::string> payloads = ShieldsService::Get().CosmeticJson(url, level);
  if (const std::shared_ptr<const shields::Engine> custom = state_->policy()->custom) {
    payloads.push_back(custom->CosmeticJson(url));
  }
  for (const std::string& json : payloads) {
    if (json.size() > 2 && json[0] == '{') SendToAgent(frame, "{\"t\":\"cosmetic\"," + json.substr(1));
  }
}

void ShieldsFeature::OnAgentIds(const TabInfo& info, CefRefPtr<CefFrame> frame,
                                CefRefPtr<CefDictionaryValue> m) {
  const Level level = FrameLevel(info, frame);
  if (level == Level::kOff) return;
  auto read = [&](const char* key, std::vector<std::string>* out) {
    if (m->GetType(key) != VTYPE_LIST) return;
    CefRefPtr<CefListValue> list = m->GetList(key);
    for (size_t i = 0; i < list->GetSize() && out->size() < kMaxIdsPerMessage; ++i) {
      if (list->GetType(i) != VTYPE_STRING) continue;
      std::string s = list->GetString(i).ToString();
      if (!s.empty() && s.size() <= 256) out->push_back(std::move(s));
    }
  };
  std::vector<std::string> classes;
  std::vector<std::string> ids;
  std::vector<std::string> exceptions;
  read("classes", &classes);
  read("ids", &ids);
  read("exceptions", &exceptions);
  std::vector<std::string> selectors =
      ShieldsService::Get().HiddenClassId(classes, ids, exceptions, level);
  if (const std::shared_ptr<const shields::Engine> custom = state_->policy()->custom) {
    std::vector<std::string> more = custom->HiddenClassIdSelectors(classes, ids, exceptions);
    selectors.insert(selectors.end(), more.begin(), more.end());
  }
  if (selectors.empty()) return;
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  d->SetString("t", "hide");
  CefRefPtr<CefListValue> list = CefListValue::Create();
  for (size_t i = 0; i < selectors.size(); ++i) list->SetString(i, selectors[i]);
  d->SetList("selectors", list);
  CefRefPtr<CefValue> v = CefValue::Create();
  v->SetDictionary(d);
  SendToAgent(frame, CefWriteJSON(v, JSON_WRITER_DEFAULT).ToString());
}

// ----------------------------------------------------------- element picker

void ShieldsFeature::PageContextItems(const TabInfo& tab, const std::string& link_url,
                                      std::vector<PageMenuItem>* items) {
  if (tab.is_private || browsers_.find(tab.browser_id) == browsers_.end()) return;
  const std::string site = shields::SiteKeyForUrl(tab.url);
  if (site.empty() || state_->policy()->LevelFor(site, false) == Level::kOff) return;
  PageMenuItem item;
  item.label = "Hide element\xE2\x80\xA6";  // "Hide element…" (SHLD-007)
  item.run = [alive = alive_, this, tab] {
    if (*alive) StartPicker(tab);
  };
  items->push_back(std::move(item));
}

bool ShieldsFeature::StartPicker(const TabInfo& tab) {
  if (tab.is_private) return false;  // Picker rules are stored: never from private windows.
  const std::string site = shields::SiteKeyForUrl(tab.url);
  if (site.empty() || state_->policy()->LevelFor(site, false) == Level::kOff) return false;
  auto it = browsers_.find(tab.browser_id);
  if (it == browsers_.end() || !it->second || !it->second->IsValid()) return false;
  CefRefPtr<CefFrame> main = it->second->GetMainFrame();
  if (!main || !main->IsValid()) return false;
  pickers_[tab.browser_id] = PickerSession{main->GetIdentifier().ToString(), site, WallNow()};
  CefRefPtr<CefProcessMessage> m = CefProcessMessage::Create(kShieldsPickerMessage);
  main->SendProcessMessage(PID_RENDERER, m);
#if VEYRA_TEST_HOOKS
  if (test_mode_) LOG(WARNING) << "SHIELDSTEST picker started " << site;
#endif
  return true;
}

void ShieldsFeature::OnPick(const TabInfo& info, CefRefPtr<CefFrame> frame,
                            CefRefPtr<CefDictionaryValue> m) {
  auto it = pickers_.find(info.browser_id);
  // Only during a picker session the user started, from the frame it runs in.
  if (it == pickers_.end() || it->second.frame_id != frame->GetIdentifier().ToString() ||
      WallNow() - it->second.started > kPickerTimeoutMs || info.is_private) {
    return;
  }
  const std::string site = it->second.site;
  pickers_.erase(it);
  // The site comes from the browser's own view of the tab, never the page.
  if (shields::SiteKeyForUrl(frame->GetURL().ToString()) != site) return;
  std::string selector = m->GetString("selector").ToString();
  while (!selector.empty() && (selector.back() == ' ' || selector.back() == '\t')) selector.pop_back();
  while (!selector.empty() && (selector.front() == ' ' || selector.front() == '\t')) selector.erase(0, 1);
  if (selector.empty() || selector.size() > kMaxSelectorBytes ||
      selector.find_first_of("\r\n") != std::string::npos) {
    return;
  }
  const std::string rule = site + "##" + selector;
  const shields::RuleCheck check = shields::ValidateRule(rule);
  if (check.kind != shields::RuleKind::kCosmeticSite) {
    LOG(WARNING) << "shields: picked selector rejected: " << check.error;
    return;
  }
  prefs::Prefs& prefs = host_->Prefs();
  std::string rules = prefs.GetString(kPickerRulesKey);
  bool present = false;
  size_t pos = 0;
  while (pos < rules.size()) {
    size_t end = rules.find('\n', pos);
    if (end == std::string::npos) end = rules.size();
    if (rules.compare(pos, end - pos, rule) == 0) present = true;
    pos = end + 1;
  }
  if (!present) {
    if (rules.size() + rule.size() + 1 > kMaxPickerRulesBytes) {
      LOG(WARNING) << "shields: picker rules full";
      return;
    }
    if (!rules.empty() && rules.back() != '\n') rules.push_back('\n');
    rules += rule + "\n";
    prefs.Set(kPickerRulesKey, rules);  // Observer: RebuildCustom + RebuildPolicy.
  }
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  d->SetString("t", "addHide");
  d->SetString("selector", selector);
  CefRefPtr<CefValue> v = CefValue::Create();
  v->SetDictionary(d);
  SendToAgent(frame, CefWriteJSON(v, JSON_WRITER_DEFAULT).ToString());
#if VEYRA_TEST_HOOKS
  if (test_mode_) LOG(WARNING) << "SHIELDSTEST picker hid " << rule;
#endif
  if (host_) host_->Broadcast("shields.rulesChanged", RulesDict());
}

// ----------------------------------------------------------- custom rules

void ShieldsFeature::RebuildCustom() {
  if (!host_) return;
  prefs::Prefs& prefs = host_->Prefs();
  std::string rest;
  std::string scriptlets;
  // The prefs may also come from sync (no size check there): cut oversized
  // texts at the limit (the last, partial line is dropped by the cut).
  auto capped = [&prefs](const char* key, size_t max) {
    std::string text = prefs.GetString(key);
    if (text.size() > max) text.resize(text.rfind('\n', max) == std::string::npos ? 0 : text.rfind('\n', max));
    return text;
  };
  shields::SplitScriptletRules(capped(kCustomRulesKey, kMaxCustomRulesBytes), &rest, &scriptlets);
  shields::SplitScriptletRules(capped(kPickerRulesKey, kMaxPickerRulesBytes), &rest, &scriptlets);
  custom_scriptlets_ = std::move(scriptlets);
  // The user's network exceptions (@@...) must also beat the lists' rules.
  // adblock-rust reports an exception only together with a matching block
  // rule, so they get their own engine with a rule that matches every URL.
  std::string allow;
  size_t pos = 0;
  while (pos < rest.size()) {
    size_t end = rest.find('\n', pos);
    if (end == std::string::npos) end = rest.size();
    if (rest.compare(pos, 2, "@@") == 0) allow.append(rest, pos, end - pos).push_back('\n');
    pos = end + 1;
  }
  custom_allow_engine_.reset();
  if (!allow.empty()) {
    allow += "|http\n|ws\n";
    custom_allow_engine_ = shields::Engine::FromLists(std::vector<std::string_view>{allow});
  }
  if (shields::CountRules(rest) == 0) {
    custom_engine_.reset();
    return;
  }
  std::shared_ptr<const shields::Engine> engine =
      shields::Engine::FromLists(std::vector<std::string_view>{rest});
  custom_engine_ = std::move(engine);
}

CefRefPtr<CefDictionaryValue> ShieldsFeature::RulesDict() const {
  prefs::Prefs& prefs = host_->Prefs();
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  const std::string custom = prefs.GetString(kCustomRulesKey);
  d->SetString("customRules", custom);
  d->SetList("errors", RuleErrors(custom));
  CefRefPtr<CefListValue> picked = CefListValue::Create();
  const std::string rules = prefs.GetString(kPickerRulesKey);
  size_t pos = 0;
  size_t i = 0;
  while (pos < rules.size()) {
    size_t end = rules.find('\n', pos);
    if (end == std::string::npos) end = rules.size();
    const std::string line = rules.substr(pos, end - pos);
    pos = end + 1;
    const size_t sep = line.find("##");
    if (sep == std::string::npos || sep == 0) continue;
    CefRefPtr<CefDictionaryValue> e = CefDictionaryValue::Create();
    e->SetString("rule", line);
    e->SetString("site", line.substr(0, sep));
    e->SetString("selector", line.substr(sep + 2));
    picked->SetDictionary(i++, e);
  }
  d->SetList("pickerRules", picked);
  d->SetInt("maxCustomBytes", static_cast<int>(kMaxCustomRulesBytes));
  return d;
}

void ShieldsFeature::SetCustomRules(const BridgeRequest& request, BridgeCallback callback) {
  if (request.is_private) return ReplyError(callback, 403, "not available in private windows");
  if (request.args->GetType("text") != VTYPE_STRING) return ReplyError(callback, 400, "text required");
  std::string text = request.args->GetString("text").ToString();
  if (text.size() > kMaxCustomRulesBytes) return ReplyError(callback, 400, "too large");
  // Normalized line ends; invalid lines are kept (the user fixes them) and
  // reported, the engine skips them.
  std::string clean;
  clean.reserve(text.size());
  for (char c : text) {
    if (c != '\r') clean.push_back(c);
  }
  host_->Prefs().Set(kCustomRulesKey, clean);
  host_->Broadcast("shields.rulesChanged", RulesDict());  // Other open settings pages.
  ReplyDictionary(callback, RulesDict());
}

void ShieldsFeature::RemovePickerRule(const BridgeRequest& request, BridgeCallback callback) {
  if (request.is_private) return ReplyError(callback, 403, "not available in private windows");
  if (request.args->GetType("rule") != VTYPE_STRING) return ReplyError(callback, 400, "rule required");
  const std::string rule = request.args->GetString("rule").ToString();
  prefs::Prefs& prefs = host_->Prefs();
  const std::string rules = prefs.GetString(kPickerRulesKey);
  std::string kept;
  bool removed = false;
  size_t pos = 0;
  while (pos < rules.size()) {
    size_t end = rules.find('\n', pos);
    if (end == std::string::npos) end = rules.size();
    const std::string line = rules.substr(pos, end - pos);
    pos = end + 1;
    if (line.empty()) continue;
    if (line == rule) {
      removed = true;
      continue;
    }
    kept += line + "\n";
  }
  if (!removed) return ReplyError(callback, 404, "no such rule");
  prefs.Set(kPickerRulesKey, kept);
  // Undo at once in open tabs of that site.
  const size_t sep = rule.find("##");
  if (sep != std::string::npos) {
    const std::string site = rule.substr(0, sep);
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetString("t", "removeHide");
    d->SetString("selector", rule.substr(sep + 2));
    CefRefPtr<CefValue> v = CefValue::Create();
    v->SetDictionary(d);
    const std::string json = CefWriteJSON(v, JSON_WRITER_DEFAULT).ToString();
    for (const auto& [browser_id, browser] : browsers_) {
      if (!browser || !browser->IsValid()) continue;
      CefRefPtr<CefFrame> main = browser->GetMainFrame();
      if (!main) continue;
      const std::string key = shields::SiteKeyForUrl(main->GetURL().ToString());
      if (key == site || (key.size() > site.size() &&
                          key.compare(key.size() - site.size() - 1, std::string::npos, "." + site) == 0)) {
        SendToAgent(main, json);
      }
    }
  }
  host_->Broadcast("shields.rulesChanged", RulesDict());
  ReplyDictionary(callback, RulesDict());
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
         cmd == "shields.export" || cmd == "shields.import" ||
         cmd == "shields.getRules" || cmd == "shields.setCustomRules" ||
         cmd == "shields.validateRules" || cmd == "shields.removePickerRule";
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
  // ---- v2 (SHLD-007) ----
  if (cmd == "shields.startPicker") {
    TabInfo info;
    if (!ResolveTab(request, &info)) return ReplyError(callback, 404, "no such tab");
    if (info.is_private) return ReplyError(callback, 403, "not available in private windows");
    if (!StartPicker(info)) return ReplyError(callback, 409, "the element picker is not available here");
    return ReplyOk(callback);
  }
  if (cmd == "shields.getRules") return ReplyDictionary(callback, RulesDict());
  if (cmd == "shields.validateRules") {
    if (request.args->GetType("text") != VTYPE_STRING) return ReplyError(callback, 400, "text required");
    const std::string text = request.args->GetString("text").ToString();
    if (text.size() > kMaxCustomRulesBytes) return ReplyError(callback, 400, "too large");
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetList("errors", RuleErrors(text));
    return ReplyDictionary(callback, d);
  }
  if (cmd == "shields.setCustomRules") return SetCustomRules(request, callback);
  if (cmd == "shields.removePickerRule") return RemovePickerRule(request, callback);
#if VEYRA_TEST_HOOKS
  // Test builds: asks the active tab's content agent for its timings and
  // replies with the last report received (call twice).
  if (cmd == "shields.testPerf") {
    TabInfo info;
    if (ResolveTab(request, &info)) {
      auto it = browsers_.find(info.browser_id);
      if (it != browsers_.end() && it->second && it->second->IsValid()) {
        SendToAgent(it->second->GetMainFrame(), R"({"t":"perf"})");
      }
    }
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetString("perf", last_perf_);
    return ReplyDictionary(callback, d);
  }
#endif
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
