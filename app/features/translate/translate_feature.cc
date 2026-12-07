// "translate" feature (Veyra Translation; bridge: docs/bridge/translate.md). One instance per profile; it ties
// together the page script (renderer/content.js, "veyra.trn" messages), the engines and the settings:
//
//  - Engines (TRN-002), tried in the order of Settings -> Translation, the next one being the fallback:
//    "local" = TranslateEngine (Bergamot in a hidden browser, models from TranslationModels), "ai" = the user's AI
//    provider (ai_client.h, prompts core/ai_prompt.h), off by default, never for private windows (TRN-010).
//  - Quick translate (TRN-006): the page script reports a selection; this side detects its language (with the
//    sentence around it), decides whether it is the language the user chose, and answers with what the bubble
//    shows. A word or short phrase is translated inside its sentence with the words marked (<b>), so the bubble
//    shows the word's meaning in this sentence, the whole sentence, and the word alone as an alternative.
//  - Page translation (TRN-001/004/005/007/011): language from the page script's sample, offer to the sidebar
//    (translate.state), segments translated as the page script sends them (visible first), cached for the
//    session per (engine, languages, text) (normal windows only).
//  - Settings (TRN-003): one JSON pref (core/translate_config.h), device-local (not synced). API keys live in the
//    OS keystore only ("translate.ai.<provider>.<profile dir>"); the pref "translate.aiKeys" only says which
//    providers have one.
// UI thread.
//
// Covers: TRN-001..TRN-011 (see docs/STATUS.md)

#include <algorithm>
#include <cctype>
#include <chrono>
#include <deque>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "app/features/feature.h"
#include "app/features/settings/core/palette_spec.h"
#include "app/features/settings/core/settings_schema.h"
#include "app/features/translate/ai_client.h"
#include "app/features/translate/core/ai_prompt.h"
#include "app/features/translate/core/headword.h"
#include "app/features/translate/core/languages.h"
#include "app/features/translate/core/model_catalog.h"
#include "app/features/translate/core/text_markup.h"
#include "app/features/translate/core/translate_config.h"
#include "app/features/translate/translate_engine.h"
#include "app/features/translate/translate_renderer.h"
#include "app/features/translate/translation_models.h"
#include "app/features/vault/clipboard.h"
#include "app/services/crypto/crypto.h"
#include "app/services/prefs/prefs.h"
#include "app/services/util/utf8_path.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_command_line.h"
#include "include/cef_parser.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"
#include "veyra_build_config.h"  // VEYRA_TEST_HOOKS

namespace veyra {
namespace {

using translate::Config;

constexpr char kKeysPref[] = "translate.aiKeys";  // "anthropic,openai": providers with a key in the keystore
constexpr int kSelectionAiTimeoutMs = 30 * 1000;
constexpr int kPageAiTimeoutMs = 90 * 1000;
constexpr size_t kMaxSelectionBytes = 2000;
constexpr size_t kMaxContextBytes = 400;
constexpr size_t kMaxBatchItems = 40;
constexpr size_t kMaxItemBytes = 8000;
constexpr size_t kMaxBatchBytes = 64 * 1024;
constexpr int kSelectionsPerWindow = 20;  // per tab per 10 s
constexpr int kAiSelectionsPerMinute = 30;
constexpr int kMaxAiInFlight = 4;

int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

bool IsWebUrl(const std::string& url) { return url.rfind("http://", 0) == 0 || url.rfind("https://", 0) == 0; }

std::string HostOf(const std::string& url) {
  CefURLParts parts;
  if (!CefParseURL(url, parts)) return "";
  return CefString(&parts.host).ToString();
}

// At most |max_bytes| of UTF-8, never cutting a sequence.
std::string Cut(const std::string& s, size_t max_bytes) {
  if (s.size() <= max_bytes) return s;
  std::string out = s.substr(0, max_bytes);
  while (!out.empty() && (static_cast<unsigned char>(out.back()) & 0xC0) == 0x80) out.pop_back();
  if (!out.empty() && static_cast<unsigned char>(out.back()) >= 0xC0) out.pop_back();
  return out;
}
std::string CutEnd(const std::string& s, size_t max_bytes) {  // the last |max_bytes|
  if (s.size() <= max_bytes) return s;
  size_t start = s.size() - max_bytes;
  while (start < s.size() && (static_cast<unsigned char>(s[start]) & 0xC0) == 0x80) ++start;
  return s.substr(start);
}

std::string SizeText(double bytes) {
  const int mb = static_cast<int>(bytes / (1024 * 1024) + 0.5);
  return std::to_string(std::max(1, mb)) + " MB";
}

CefRefPtr<CefDictionaryValue> ParseDict(const std::string& json) {
  CefRefPtr<CefValue> v = CefParseJSON(json, JSON_PARSER_RFC);
  if (!v || v->GetType() != VTYPE_DICTIONARY) return nullptr;
  return v->GetDictionary();
}
std::string ToJson(CefRefPtr<CefDictionaryValue> d) {
  CefRefPtr<CefValue> v = CefValue::Create();
  v->SetDictionary(d);
  return CefWriteJSON(v, JSON_WRITER_DEFAULT).ToString();
}
std::string Str(CefRefPtr<CefDictionaryValue> d, const char* key) {
  return d && d->GetType(key) == VTYPE_STRING ? d->GetString(key).ToString() : std::string();
}
int Int(CefRefPtr<CefDictionaryValue> d, const char* key) {
  if (!d) return 0;
  if (d->GetType(key) == VTYPE_INT) return d->GetInt(key);
  if (d->GetType(key) == VTYPE_DOUBLE) return static_cast<int>(d->GetDouble(key));
  return 0;
}
CefRefPtr<CefListValue> StringList(const std::vector<std::string>& items) {
  CefRefPtr<CefListValue> l = CefListValue::Create();
  for (const std::string& s : items) l->SetString(l->GetSize(), s);
  return l;
}

// The script a language is written in, to match a selection whose language detection could not name (one word).
std::string ScriptOfLanguage(const std::string& code) {
  static const std::map<std::string, std::string> m = {{"ar", "Arab"}, {"fa", "Arab"}, {"ur", "Arab"},
                                                       {"he", "Hebr"}, {"ru", "Cyrl"}, {"uk", "Cyrl"},
                                                       {"bg", "Cyrl"}, {"zh", "Hani"}, {"ja", "Jpan"},
                                                       {"ko", "Kore"}, {"el", "Grek"}};
  auto it = m.find(code);
  return it == m.end() ? "Latn" : it->second;
}

std::string KeystoreName(const std::string& provider, const std::string& profile_dir) {
  std::string out = "translate.ai." + provider + ".";
  for (char c : profile_dir) {
    const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' ||
                    c == '_' || c == '-';
    out.push_back(ok ? c : '_');
  }
  return out.substr(0, 128);
}

bool ValidKey(const std::string& key) {
  if (key.size() < 8 || key.size() > 512) return false;
  for (char c : key)
    if (c <= ' ' || c > '~') return false;
  return true;
}

}  // namespace

class TranslateFeature : public Feature, public TranslationModels::Listener {
 public:
  std::string_view name() const override { return "translate"; }

  void Start(FeatureHost& host) override {
    host_ = &host;
    prefs::Prefs& prefs = host.Prefs();
    prefs.Register(translate::kConfigPref, std::string());
    prefs.Register(kKeysPref, std::string());
    config_ = translate::ParseConfig(prefs.GetString(translate::kConfigPref));
    pref_observer_ = prefs.AddObserver([this](const std::string& key) {
      if (key == translate::kConfigPref) {
        config_ = translate::ParseConfig(host_->Prefs().GetString(translate::kConfigPref));
        ConfigChanged();
      } else if (key == settings::kThemeKey || key == settings::kFinishKey || key == settings::kPaletteKey) {
        SendConfigToTabs();
      }
    });
    const std::string dir = host.DataDir();
    if (!dir.empty()) {
      const std::u8string profile = PathFromUtf8(dir).parent_path().filename().u8string();
      profile_dir_.assign(profile.begin(), profile.end());
    }
#if VEYRA_TEST_HOOKS
    verbose_ = CefCommandLine::GetGlobalCommandLine()->HasSwitch("veyra-translate-verbose-test");
#endif
    TranslationModels::Get().AddListener(this);
    TranslateEngine::Get().AddUser();
  }

  void Shutdown() override {
    *alive_ = false;
    alive_ = std::make_shared<bool>(true);
    for (auto& [id, tab] : tabs_) CancelJobs(tab);
    tabs_.clear();
    if (host_ && pref_observer_) host_->Prefs().RemoveObserver(pref_observer_);
    pref_observer_ = 0;
    for (auto& [provider, key] : keys_) crypto::Wipe(key);
    keys_.clear();
    TranslationModels::Get().RemoveListener(this);
    TranslateEngine::Get().RemoveUser();
    host_ = nullptr;
  }

  // ------------------------------------------------------------------------------------------------- tab events

  void OnTabNavigated(const TabInfo& info, NavigationKind) override {
    auto it = tabs_.find(info.tab_id);
    if (it == tabs_.end()) return;
    TabState& tab = it->second;
    CancelJobs(tab);
    const bool was_active = tab.page.active || tab.page.waiting_models;
    CefRefPtr<CefBrowser> browser = tab.browser;
    tab = TabState();
    tab.browser = browser;
    tab.window_id = info.window_id;
    tab.is_private = info.is_private;
    tab.url = info.url;
    if (was_active) BroadcastState(info.tab_id);
  }

  void OnTabClosed(const TabInfo& info, bool) override {
    auto it = tabs_.find(info.tab_id);
    if (it == tabs_.end()) return;
    CancelJobs(it->second);
    tabs_.erase(it);
  }

  void OnTabActivated(const TabInfo& info) override {
    if (tabs_.count(info.tab_id)) BroadcastState(info.tab_id);
  }

  bool OnFrameMessage(const TabInfo& info, CefRefPtr<CefFrame> frame,
                      CefRefPtr<CefProcessMessage> message) override {
    if (message->GetName().ToString() != kTranslateMessage) return false;
    if (!frame || !frame->IsMain()) return true;
    const std::string url = frame->GetURL().ToString();
    if (!IsWebUrl(url)) return true;
    CefRefPtr<CefListValue> args = message->GetArgumentList();
    if (args->GetSize() < 1 || args->GetType(0) != VTYPE_STRING) return true;
    CefRefPtr<CefDictionaryValue> m = ParseDict(args->GetString(0).ToString());
    if (!m) return true;
    TabState& tab = tabs_[info.tab_id];
    tab.browser = frame->GetBrowser();
    tab.window_id = info.window_id;
    tab.is_private = info.is_private;
    tab.url = url;
    tab.title = Cut(info.title, 200);
    const std::string t = Str(m, "t");
    if (t == "hello") {
      Send(info.tab_id, ConfigMessage(tab.is_private));
    } else if (t == "sample") {
      OnSample(info.tab_id, m);
    } else if (t == "sel") {
      OnSelection(info.tab_id, m);
    } else if (t == "act") {
      OnAction(info.tab_id, m);
    } else if (t == "seg") {
      OnSegments(info.tab_id, m);
    } else if (t == "pstate") {
      OnPageProgress(info.tab_id, m);
    }
    return true;
  }

  // ----------------------------------------------------------------------------------------- commands and menus

  std::vector<commands::CommandSpec> Commands() const override {
    return {{.id = "translate.page", .title = "Translate page / show original", .category = "Page",
             .keywords = "translation language arabic english", .keys = {"Mod+Shift+Y"}},
            {.id = "translate.selection", .title = "Translate selection", .category = "Page",
             .keywords = "translation word meaning", .keys = {"Mod+Shift+U"}}};
  }

  bool RunCommand(std::string_view id, const TabInfo& active) override {
    if (id != "translate.page" && id != "translate.selection") return false;
    if (!host_ || !active.tab_id || !IsWebUrl(active.url)) return true;
    if (id == "translate.page") {
      TogglePage(active.tab_id);
    } else {
      CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
      d->SetString("t", "menu");
      Send(active.tab_id, d);
    }
    return true;
  }

  void PageMenuItems(const TabInfo& tab, const std::string& selection, std::vector<PageMenuItem>* items) override {
    if (!host_ || !IsWebUrl(tab.url)) return;
    const int tab_id = tab.tab_id;
    std::weak_ptr<bool> alive = alive_;
    const std::string sel = translate::TrimSpace(selection);
    if (!sel.empty()) {
      std::string shown = Cut(sel, 28);
      if (shown.size() < sel.size()) shown += "\xE2\x80\xA6";
      PageMenuItem item;
      item.label = "Translate \xE2\x80\x9C" + shown + "\xE2\x80\x9D";
      item.for_selection = true;
      item.run = [this, alive, tab_id] {
        if (alive.expired() || !host_) return;
        CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
        d->SetString("t", "menu");
        Send(tab_id, d);
      };
      items->push_back(std::move(item));
    }
    auto it = tabs_.find(tab_id);
    const bool active = it != tabs_.end() && (it->second.page.active || it->second.page.waiting_models);
    PageMenuItem page;
    page.label = active ? "Show original" : "Translate page to " + translate::LanguageName(PageTarget(tab_id));
    page.run = [this, alive, tab_id] {
      if (!alive.expired() && host_) TogglePage(tab_id);
    };
    items->push_back(std::move(page));
  }

  // ------------------------------------------------------------------------------------------------- bridge

  bool AllowCommandFromPage(std::string_view page_host, std::string_view cmd) const override {
    if (page_host != "settings") return false;
    static const std::set<std::string, std::less<>> allowed = {
        "translate.getConfig", "translate.setConfig",     "translate.setKey",       "translate.clearKey",
        "translate.testAi",    "translate.downloadModel", "translate.deleteModel", "translate.models"};
    return allowed.count(cmd) > 0;
  }

  void HandleCommand(const BridgeRequest& request, BridgeCallback callback) override {
    CEF_REQUIRE_UI_THREAD();
    if (!host_) return ReplyError(callback, 503, "not started");
    const std::string& cmd = request.cmd;
    CefRefPtr<CefDictionaryValue> args = request.args;
    if (cmd == "translate.getConfig") {
      ReplyDictionary(callback, ConfigReply());
    } else if (cmd == "translate.setConfig") {
      if (args->GetType("patch") != VTYPE_DICTIONARY) return ReplyError(callback, 400, "patch missing");
      if (auto error = Patch(ToJson(args->GetDictionary("patch")))) return ReplyError(callback, 400, *error);
      ReplyDictionary(callback, ConfigReply());
    } else if (cmd == "translate.models") {
      ReplyDictionary(callback, TranslationModels::Get().List());
    } else if (cmd == "translate.downloadModel" || cmd == "translate.deleteModel") {
      std::string why;
      const std::string id = Str(args, "id");
      const bool ok = cmd == "translate.downloadModel" ? TranslationModels::Get().Download(id, &why)
                                                       : TranslationModels::Get().Remove(id, &why);
      if (!ok) return ReplyError(callback, 400, why);
      ReplyDictionary(callback, TranslationModels::Get().List());
    } else if (cmd == "translate.setKey" || cmd == "translate.clearKey") {
      SetKey(Str(args, "provider"), cmd == "translate.setKey" ? Str(args, "key") : std::string(),
             cmd == "translate.clearKey", callback);
    } else if (cmd == "translate.testAi") {
      TestAi(callback);
    } else if (cmd == "translate.tabState") {
      ReplyDictionary(callback, StateOf(Int(args, "tabId")));
    } else if (cmd == "translate.translatePage") {
      const int tab_id = Int(args, "tabId");
      const std::string to = translate::NormalizeLanguageCode(Str(args, "to"));
      if (!tabs_.count(tab_id)) return ReplyError(callback, 404, "this page cannot be translated");
      StartPage(tab_id, to);
      ReplyDictionary(callback, StateOf(tab_id));
    } else if (cmd == "translate.showOriginal") {
      const int tab_id = Int(args, "tabId");
      StopPage(tab_id, true);
      ReplyDictionary(callback, StateOf(tab_id));
    } else if (cmd == "translate.neverSite") {
      const int tab_id = Int(args, "tabId");
      auto it = tabs_.find(tab_id);
      if (it == tabs_.end()) return ReplyError(callback, 404, "unknown tab");
      const std::string site = translate::NormalizeSite(HostOf(it->second.url));
      if (site.empty()) return ReplyError(callback, 400, "no site");
      std::vector<std::string> sites = config_.never_sites;
      if (std::find(sites.begin(), sites.end(), site) == sites.end()) sites.push_back(site);
      StopPage(tab_id, true);
      PatchList("neverSites", sites, callback, tab_id);
    } else if (cmd == "translate.neverLanguage" || cmd == "translate.alwaysLanguage") {
      const std::string lang = translate::NormalizeLanguageCode(Str(args, "lang"));
      if (!translate::FindLanguage(lang)) return ReplyError(callback, 400, "unknown language");
      const bool never = cmd == "translate.neverLanguage";
      std::vector<std::string> list = never ? config_.never : config_.always;
      std::vector<std::string> other = never ? config_.always : config_.never;
      if (std::find(list.begin(), list.end(), lang) == list.end()) list.push_back(lang);
      other.erase(std::remove(other.begin(), other.end(), lang), other.end());
      CefRefPtr<CefDictionaryValue> page = CefDictionaryValue::Create();
      page->SetList(never ? "never" : "always", StringList(list));
      page->SetList(never ? "always" : "never", StringList(other));
      CefRefPtr<CefDictionaryValue> patch = CefDictionaryValue::Create();
      patch->SetDictionary("page", page);
      if (auto error = Patch(ToJson(patch))) return ReplyError(callback, 400, *error);
      ReplyDictionary(callback, StateOf(Int(args, "tabId")));
    } else {
      ReplyError(callback, 404, "unknown command");
    }
  }

  // ------------------------------------------------------------------------------------------------- models

  void OnModelsChanged() override {
    if (!host_) return;
    host_->Broadcast("translate.models", TranslationModels::Get().List());
    std::vector<int> ids;
    for (const auto& [id, tab] : tabs_) ids.push_back(id);
    for (int tab_id : ids) {
      auto it = tabs_.find(tab_id);
      if (it == tabs_.end()) continue;
      TabState& tab = it->second;
      if (tab.waiting_sel) {
        const std::vector<std::string> pairs = RoutePairs(tab.waiting_sel->from, tab.waiting_sel->to);
        if (PairsReady(pairs)) {
          std::shared_ptr<SelJob> job = std::move(tab.waiting_sel);
          tab.waiting_sel.reset();
          TrySelection(tab_id, job, 0, "");
        } else if (tab.waiting_sel->downloading) {
          ShowModelsBubble(tab_id, *tab.waiting_sel, pairs);
        }
      }
      if (tab.page.waiting_models) {
        const std::vector<std::string> pairs = RoutePairs(tab.page.from, tab.page.to);
        if (PairsReady(pairs)) {
          tab.page.waiting_models = false;
          StartPage(tab_id, tab.page.to);
        } else {
          if (std::string error; PairsFailed(pairs, &error)) {
            tab.page.waiting_models = false;
            tab.page.error = "The translation files could not be downloaded: " + error;
          }
          BroadcastState(tab_id);
        }
      }
    }
  }

 private:
  struct SelJob {
    int id = 0;
    std::string text, before, after, from, to;
    bool is_private = false;
    bool short_sel = false;
    bool downloading = false;
    int64_t start_ms = 0;
  };
  struct PageState {
    int job = 0;
    bool active = false;
    bool waiting_models = false;  // the pair is being downloaded; starts when ready
    bool pending_sample = false;  // asked before the page reported its language
    std::string from, to, engine;
    bool remote = false;
    int total = 0, done = 0, failed = 0;
    std::string error;
  };
  struct TabState {
    CefRefPtr<CefBrowser> browser;
    int window_id = 0;
    bool is_private = false;
    std::string url;
    std::string title;
    std::string lang;
    bool reliable = false;
    bool sampled = false;
    bool auto_tried = false;
    PageState page;
    std::set<int> engine_jobs;
    int64_t sel_window = 0;
    int sel_count = 0;
    std::shared_ptr<SelJob> waiting_sel;  // waits for its language pair (download offered or running)
  };

  // ------------------------------------------------------------------------------------------- config

  std::string PageTarget(int tab_id) const {
    std::string to = config_.page_target;
    auto it = tabs_.find(tab_id);
    if (it != tabs_.end() && it->second.lang == to) to = to == config_.sel_from ? config_.sel_to : config_.sel_from;
    return to;
  }

  bool HasKey(const std::string& provider) const {
    const std::string keys = host_ ? host_->Prefs().GetString(kKeysPref) : std::string();
    return ("," + keys + ",").find("," + provider + ",") != std::string::npos;
  }
  bool AiReady() const { return translate::AiConfigured(config_, HasKey(config_.ai_provider)); }
  std::vector<std::string> Engines(bool is_private) const {
    return translate::EnginesFor(config_, is_private, AiReady());
  }
  std::string AiName() const {
    if (config_.ai_provider == "anthropic") return "Claude";
    return config_.openai_model.empty() ? std::string("AI") : Cut(config_.openai_model, 24);
  }
  bool AiRemote() const {
    return config_.ai_provider == "anthropic" || !translate::IsLoopbackUrl(config_.openai_base);
  }

  std::optional<std::string> Patch(const std::string& patch_json) {
    Config next = config_;
    if (auto error = translate::ApplyConfigPatch(next, patch_json)) return error;
    host_->Prefs().Set(translate::kConfigPref, translate::ConfigToJson(next));  // the observer applies it
    return std::nullopt;
  }

  void PatchList(const char* key, const std::vector<std::string>& list, BridgeCallback callback, int tab_id) {
    CefRefPtr<CefDictionaryValue> page = CefDictionaryValue::Create();
    page->SetList(key, StringList(list));
    CefRefPtr<CefDictionaryValue> patch = CefDictionaryValue::Create();
    patch->SetDictionary("page", page);
    if (auto error = Patch(ToJson(patch))) return ReplyError(callback, 400, *error);
    ReplyDictionary(callback, StateOf(tab_id));
  }

  void ConfigChanged() {
    SendConfigToTabs();
    if (host_) host_->Broadcast("translate.config", ConfigReply());
    // A private window never uses the AI provider; a page whose engine is gone stops.
    for (auto& [tab_id, tab] : tabs_) {
      if (tab.page.active && tab.page.engine == "ai" && !AiReady()) StopPage(tab_id, true);
    }
  }

  CefRefPtr<CefDictionaryValue> ConfigReply() {
    CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
    CefRefPtr<CefDictionaryValue> config = ParseDict(translate::ConfigToJson(config_));
    out->SetDictionary("config", config ? config : CefDictionaryValue::Create());
    CefRefPtr<CefListValue> langs = CefListValue::Create();
    const translate::ModelCatalog& catalog = TranslationModels::Get().Catalog();
    for (const translate::Language& l : translate::KnownLanguages()) {
      CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
      d->SetString("code", std::string(l.code));
      d->SetString("name", std::string(l.name));
      d->SetString("native", std::string(l.native));
      d->SetBool("rtl", l.rtl);
      // Can be translated on this device to or from English.
      d->SetBool("local", l.code == "en" || translate::FindPair(catalog, l.code, "en") ||
                              translate::FindPair(catalog, "en", l.code));
      langs->SetDictionary(langs->GetSize(), d);
    }
    out->SetList("languages", langs);
    CefRefPtr<CefDictionaryValue> keys = CefDictionaryValue::Create();
    for (const char* p : {"anthropic", "openai"}) keys->SetBool(p, HasKey(p));
    out->SetDictionary("keys", keys);
    out->SetBool("aiReady", AiReady());
    out->SetDictionary("models", TranslationModels::Get().List());
    return out;
  }

  CefRefPtr<CefDictionaryValue> ConfigMessage(bool is_private) {
    CefRefPtr<CefDictionaryValue> cfg = CefDictionaryValue::Create();
    cfg->SetString("mode", config_.sel_mode);
    cfg->SetInt("delay", config_.sel_delay_ms);
    cfg->SetString("modifier", config_.sel_modifier);
    cfg->SetBool("speak", config_.sel_speak);
    cfg->SetBool("page", true);
    cfg->SetBool("private", is_private);
    std::string theme = "system";
    if (host_ && host_->Prefs().IsRegistered(settings::kThemeKey)) {
      theme = std::string(settings::ThemeName(settings::ParseTheme(host_->Prefs().GetString(settings::kThemeKey))));
    }
    cfg->SetString("theme", theme);
    // TRN-006 (0.2.9): the card follows Veyra's finish and color palette (THM-013, THM-014); a private window keeps
    // Veyra's own colors, as its frame does.
    CefRefPtr<CefDictionaryValue> look = CefDictionaryValue::Create();
    if (host_ && host_->Prefs().IsRegistered(settings::kFinishKey)) {
      look->SetString("finish",
                      std::string(settings::FinishName(settings::ParseFinish(host_->Prefs().GetString(settings::kFinishKey)))));
    }
    if (host_ && !is_private && host_->Prefs().IsRegistered(settings::kPaletteKey)) {
      const auto attrs = settings::PaletteAttributes(host_->Prefs().GetString(settings::kPaletteKey));
      auto get = [&](std::string_view k) {
        for (const auto& [name, value] : attrs) {
          if (name == k) return value;
        }
        return std::string();
      };
      const std::pair<const char*, const char*> colors[] = {
          {"accent", "pal"}, {"accentDark", "pad"}, {"card", "prl"}, {"cardDark", "ptd"}};
      for (const auto& [field, attr] : colors) {
        if (const std::string v = get(attr); !v.empty()) look->SetString(field, v);
      }
      if (get("pgx") == "1") {
        if (const std::string v = get("pglb"); !v.empty()) look->SetString("accent2", v);
        if (const std::string v = get("pgdb"); !v.empty()) look->SetString("accent2Dark", v);
      }
    }
    cfg->SetDictionary("look", look);
    CefRefPtr<CefDictionaryValue> labels = CefDictionaryValue::Create();
    labels->SetString("title", "Translation");
    labels->SetString("translate", "Translate");
    labels->SetString("close", "Close");
    labels->SetString("copy", "Copy");
    labels->SetString("copied", "Copied");
    labels->SetString("listen", "Listen");
    labels->SetString("page", "Translate page");
    labels->SetString("local", "Translated on this device");
    labels->SetString("remote", "Sent to your AI provider");
    cfg->SetDictionary("labels", labels);
    CefRefPtr<CefDictionaryValue> m = CefDictionaryValue::Create();
    m->SetString("t", "cfg");
    m->SetDictionary("cfg", cfg);
    return m;
  }

  void SendConfigToTabs() {
    for (const auto& [tab_id, tab] : tabs_) Send(tab_id, ConfigMessage(tab.is_private));
  }

  // ------------------------------------------------------------------------------------------- messaging

  void Send(int tab_id, CefRefPtr<CefDictionaryValue> message) {
    auto it = tabs_.find(tab_id);
    if (it == tabs_.end() || !it->second.browser) return;
    CefRefPtr<CefFrame> frame = it->second.browser->GetMainFrame();
    if (!frame || !frame->IsValid()) return;
    CefRefPtr<CefProcessMessage> m = CefProcessMessage::Create(kTranslateMessage);
    m->GetArgumentList()->SetString(0, ToJson(message));
    frame->SendProcessMessage(PID_RENDERER, m);
  }

  void CancelJobs(TabState& tab) {
    if (!tab.engine_jobs.empty()) {
      TranslateEngine::Get().Cancel(std::vector<int>(tab.engine_jobs.begin(), tab.engine_jobs.end()));
      tab.engine_jobs.clear();
    }
  }

  void Trace(const std::string& line) {
    if (verbose_) LOG(WARNING) << "TRNTIME " << line;
  }

  // ------------------------------------------------------------------------------------------- languages

  // Pair ids of the local route from -> to (empty: no local route).
  std::vector<std::string> RoutePairs(const std::string& from, const std::string& to) {
    std::vector<std::string> ids;
    const translate::Route route = translate::RouteFor(TranslationModels::Get().Catalog(), from, to);
    for (const translate::ModelPair* p : route.pairs) ids.push_back(p->id());
    return ids;
  }
  bool PairsReady(const std::vector<std::string>& ids) {
    if (ids.empty()) return false;
    for (const std::string& id : ids)
      if (!TranslationModels::Get().PairReady(id)) return false;
    return true;
  }
  bool PairsFailed(const std::vector<std::string>& ids, std::string* error) {
    CefRefPtr<CefDictionaryValue> list = TranslationModels::Get().List();
    CefRefPtr<CefListValue> pairs = list->GetList("pairs");
    for (size_t i = 0; pairs && i < pairs->GetSize(); ++i) {
      CefRefPtr<CefDictionaryValue> p = pairs->GetDictionary(i);
      if (std::find(ids.begin(), ids.end(), Str(p, "id")) == ids.end()) continue;
      if (Str(p, "state") == "failed") {
        *error = Str(p, "error");
        return true;
      }
    }
    return false;
  }
  // Downloaded fraction (0..1) of the pairs plus the engine.
  double PairsProgress(const std::vector<std::string>& ids, double* total_bytes) {
    CefRefPtr<CefDictionaryValue> list = TranslationModels::Get().List();
    double total = 0, received = 0;
    if (CefRefPtr<CefDictionaryValue> engine = list->GetDictionary("engine")) {
      total += engine->GetDouble("bytes");
      received += Str(engine, "state") == "ready" ? engine->GetDouble("bytes") : engine->GetDouble("received");
    }
    CefRefPtr<CefListValue> pairs = list->GetList("pairs");
    for (size_t i = 0; pairs && i < pairs->GetSize(); ++i) {
      CefRefPtr<CefDictionaryValue> p = pairs->GetDictionary(i);
      if (std::find(ids.begin(), ids.end(), Str(p, "id")) == ids.end()) continue;
      total += p->GetDouble("bytes");
      received += Str(p, "state") == "ready" ? p->GetDouble("bytes") : p->GetDouble("received");
    }
    if (total_bytes) *total_bytes = total;
    return total > 0 ? std::min(1.0, received / total) : 0;
  }
  std::string PairName(const std::string& from, const std::string& to) {
    return translate::LanguageName(from) + " \xE2\x86\x92 " + translate::LanguageName(to);
  }

  // ------------------------------------------------------------------------------------------- selection

  void OnSelection(int tab_id, CefRefPtr<CefDictionaryValue> m) {
    TabState& tab = tabs_[tab_id];
    const int64_t now = NowMs();
    if (now - tab.sel_window > 10000) {
      tab.sel_window = now;
      tab.sel_count = 0;
    }
    if (++tab.sel_count > kSelectionsPerWindow) return;
    const std::string trigger = Str(m, "trigger");
    if (trigger != "auto" && trigger != "probe" && trigger != "button" && trigger != "modifier" && trigger != "menu")
      return;
    if (trigger != "menu" && config_.sel_mode == "off") return;
    if (trigger != "menu" && IsNeverSite(tab)) return;
    auto job = std::make_shared<SelJob>();
    job->id = Int(m, "id");
    job->text = translate::TrimSpace(Str(m, "text"));
    if (job->text.empty() || job->text.size() > kMaxSelectionBytes) return;
    job->before = CutEnd(Str(m, "before"), kMaxContextBytes);
    job->after = Cut(Str(m, "after"), kMaxContextBytes);
    job->is_private = tab.is_private;
    job->start_ms = now;
    job->short_sel = translate::IsShortSelection(job->text);

    // Its language: the selection's script decides between the sentence's language and its own.
    const std::string hint = translate::NormalizeLanguageCode(Str(m, "lang"));
    const translate::Detection own = translate::DetectLanguage(job->text, hint);
    const translate::Detection ctx = translate::DetectLanguage(job->before + job->text + job->after, hint);
    std::string from;
    if (own.reliable && !own.code.empty()) from = own.code;
    else if (!ctx.code.empty() && ctx.script == own.script) from = ctx.code;
    else if (!own.code.empty()) from = own.code;
    if (from.empty() || (!own.reliable && !own.script.empty() && ScriptOfLanguage(from) != own.script)) {
      // One word the detector cannot name: the chosen language written in its script.
      if (!own.script.empty() && ScriptOfLanguage(config_.sel_from) == own.script) from = config_.sel_from;
      else if (!own.script.empty() && ScriptOfLanguage(config_.sel_to) == own.script) from = config_.sel_to;
    }
    // Where it goes.
    std::string to;
    if (trigger == "menu") {
      to = from == config_.sel_to ? config_.sel_from : config_.sel_to;
      if (from.empty()) return ShowError(tab_id, *job, "Veyra could not tell which language this is.");
      if (from == to) return ShowError(tab_id, *job, "This is already " + translate::LanguageName(to) + ".");
    } else if (from == config_.sel_from) {
      to = config_.sel_to;
    } else if (config_.sel_both && from == config_.sel_to) {
      to = config_.sel_from;
    } else {
      return;  // not a language the user asked for: nothing happens
    }
    job->from = from;
    job->to = to;
    if (trigger == "probe") {
      CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
      d->SetString("t", "probe");
      d->SetInt("id", job->id);
      d->SetBool("ok", true);
      Send(tab_id, d);
      return;
    }
    tab.waiting_sel.reset();
    SendBubble(tab_id, Bubble(*job, "loading"));
    TrySelection(tab_id, job, 0, "");
  }

  bool IsNeverSite(const TabState& tab) const { return translate::IsNeverSite(config_, HostOf(tab.url)); }

  CefRefPtr<CefDictionaryValue> Bubble(const SelJob& job, const std::string& state) {
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetString("t", "bubble");
    d->SetInt("id", job.id);
    d->SetString("state", state);
    d->SetString("from", job.from);
    d->SetString("to", job.to);
    d->SetString("fromName", translate::LanguageName(job.from));
    d->SetString("toName", translate::LanguageName(job.to));
    d->SetBool("rtlFrom", translate::IsRtlLanguage(job.from));
    d->SetBool("rtlTo", translate::IsRtlLanguage(job.to));
    return d;
  }
  void SendBubble(int tab_id, CefRefPtr<CefDictionaryValue> d) { Send(tab_id, d); }

  void ShowError(int tab_id, const SelJob& job, const std::string& message) {
    CefRefPtr<CefDictionaryValue> d = Bubble(job, "error");
    d->SetString("message", message);
    SendBubble(tab_id, d);
  }

  void ShowModelsBubble(int tab_id, const SelJob& job, const std::vector<std::string>& pairs) {
    bool busy = false;
    for (const std::string& id : pairs) busy = busy || TranslationModels::Get().PairBusy(id);
    double bytes = 0;
    const double progress = PairsProgress(pairs, &bytes);
    std::string error;
    if (!busy && PairsFailed(pairs, &error) && job.downloading) {
      CefRefPtr<CefDictionaryValue> d = Bubble(job, "models");
      d->SetString("message", "The download did not finish (" + Cut(error, 120) + ").");
      d->SetString("action", "Try again");
      SendBubble(tab_id, d);
      return;
    }
    CefRefPtr<CefDictionaryValue> d = Bubble(job, busy ? "downloading" : "models");
    if (busy) {
      d->SetString("message", "Downloading " + PairName(job.from, job.to) + " for this device\xE2\x80\xA6 " +
                                  std::to_string(static_cast<int>(progress * 100)) + "%");
      d->SetDouble("progress", progress);
    } else {
      d->SetString("message", PairName(job.from, job.to) + " runs on this device after a one-time download (" +
                                  SizeText(bytes) + "). Your text never leaves your computer.");
      d->SetString("action", "Download");
    }
    SendBubble(tab_id, d);
  }

  // Tries engine |index| of the selection's engines; the next one is the fallback.
  void TrySelection(int tab_id, std::shared_ptr<SelJob> job, size_t index, const std::string& last_error) {
    auto it = tabs_.find(tab_id);
    if (it == tabs_.end()) return;
    const std::vector<std::string> engines = Engines(job->is_private);
    if (index >= engines.size()) {
      std::string message = last_error;
      if (message.empty()) {
        message = PairName(job->from, job->to) + " cannot be translated on this device yet." +
                  (job->is_private ? "" : " An AI provider can be set up in Settings \xE2\x86\x92 Translation.");
      }
      return ShowError(tab_id, *job, message);
    }
    if (engines[index] == "local") {
      const std::vector<std::string> pairs = RoutePairs(job->from, job->to);
      if (pairs.empty()) return TrySelection(tab_id, job, index + 1, last_error);
      if (!PairsReady(pairs)) {
        if (index + 1 < engines.size()) return TrySelection(tab_id, job, index + 1, last_error);
        it->second.waiting_sel = job;
        return ShowModelsBubble(tab_id, *job, pairs);
      }
      return LocalSelection(tab_id, job, pairs, index);
    }
    AiSelection(tab_id, job, index);
  }

  void LocalSelection(int tab_id, std::shared_ptr<SelJob> job, const std::vector<std::string>& pairs, size_t index) {
    const bool with_context = job->short_sel && (!job->before.empty() || !job->after.empty());
    std::vector<std::string> texts;
    if (with_context) {
      texts.push_back(translate::MarkSelection(job->before, job->text, job->after));
      texts.push_back(translate::EscapeHtml(job->text));
    } else {
      texts.push_back(translate::EscapeHtml(job->text));
    }
    // TRN-006: an Arabic word is also translated without its proclitics ("والكتابة" -> "كتابة"), for the headline.
    size_t stripped_at = 0;
    if (job->short_sel && job->from == "ar") {
      const std::string stripped = translate::StripArabicProclitics(translate::TrimSpace(job->text));
      if (stripped != translate::TrimSpace(job->text)) {
        stripped_at = texts.size();
        texts.push_back(translate::EscapeHtml(stripped));
      }
    }
    std::weak_ptr<bool> alive = alive_;
    auto engine_id = std::make_shared<int>(0);
    const int engine_job = TranslateEngine::Get().Translate(
        pairs, texts, true, TranslateEngine::kSelection,
        [this, alive, tab_id, job, index, with_context, stripped_at, engine_id](std::vector<std::string> out,
                                                                                 std::string error, int ms) {
          if (alive.expired() || !host_) return;
          auto it = tabs_.find(tab_id);
          if (it == tabs_.end()) return;
          it->second.engine_jobs.erase(*engine_id);
          if (!error.empty() || out.empty()) {
            if (error == "cancelled") return;
            return TrySelection(tab_id, job, index + 1, "Translation failed: " + Cut(error, 160));
          }
          CefRefPtr<CefDictionaryValue> d = Bubble(*job, "done");
          std::vector<translate::MarkedPart> parts = translate::ParseMarked(out[0]);
          auto plain = [&](size_t i) {
            return i < out.size() ? translate::TrimSpace(translate::PlainText(translate::ParseMarked(out[i]))) : "";
          };
          if (job->short_sel) {
            // The headline: the word's dictionary meaning in base form; the sentence only picks the sense
            // (core/headword.h). The sentence below keeps the in-context words marked.
            translate::HeadwordInput hw;
            hw.from = job->from;
            hw.to = job->to;
            hw.word = job->text;
            hw.before = job->before;
            hw.after = job->after;
            hw.alone = with_context ? plain(1) : plain(0);
            if (stripped_at) hw.stripped = plain(stripped_at);
            if (with_context) hw.context = translate::ContextMeaning(translate::MarkedText(parts), hw.alone);
            const translate::Headword head = translate::ChooseHeadword(hw);
            d->SetString("word", job->text);
            d->SetString("meaning", head.headline.empty() ? plain(0) : head.headline);
            d->SetList("alternatives", StringList(head.alternatives));
          }
          FinishBubble(tab_id, *job, d, parts, "local", "On device", false, ms);
        });
    *engine_id = engine_job;
    tabs_[tab_id].engine_jobs.insert(engine_job);
  }

  void FinishBubble(int tab_id, const SelJob& job, CefRefPtr<CefDictionaryValue> d,
                    const std::vector<translate::MarkedPart>& parts, const std::string& engine,
                    const std::string& engine_name, bool remote, int engine_ms) {
    CefRefPtr<CefListValue> list = CefListValue::Create();
    if (!(job.short_sel && job.before.empty() && job.after.empty())) {
      for (const translate::MarkedPart& p : parts) {
        CefRefPtr<CefDictionaryValue> part = CefDictionaryValue::Create();
        part->SetString("text", p.text);
        part->SetBool("mark", p.mark);
        list->SetDictionary(list->GetSize(), part);
      }
    }
    d->SetList("parts", list);
    d->SetString("plain", translate::TrimSpace(translate::PlainText(parts)));
    d->SetString("engine", engine);
    d->SetString("engineName", engine_name);
    d->SetBool("remote", remote);
    const int total = static_cast<int>(NowMs() - job.start_ms);
    d->SetInt("ms", total);
    Trace("kind=selection engine=" + engine + " total_ms=" + std::to_string(total) +
          " engine_ms=" + std::to_string(engine_ms) + " bytes=" + std::to_string(job.text.size()));
    SendBubble(tab_id, d);
  }

  void AiSelection(int tab_id, std::shared_ptr<SelJob> job, size_t index) {
    const int64_t now = NowMs();
    if (now - ai_minute_ > 60000) {
      ai_minute_ = now;
      ai_count_ = 0;
    }
    if (++ai_count_ > kAiSelectionsPerMinute) {
      return TrySelection(tab_id, job, index + 1, "Too many translations in a minute; try again shortly.");
    }
    translate::SelectionInput input;
    input.from = job->from;
    input.to = job->to;
    input.sentence = job->short_sel ? job->before + job->text + job->after : job->text;
    input.selection = job->text;
    translate::AiRequest request = translate::BuildSelectionRequest(config_, input);
    TestEndpoint(request);
    const Config config = config_;
    const std::string ai_name = AiName();
    std::weak_ptr<bool> alive = alive_;
    RunAi(request, kSelectionAiTimeoutMs,
          [this, alive, tab_id, job, index, config, ai_name, remote = request.remote](int status, std::string body,
                                                                                   std::string error) {
            if (alive.expired() || !host_ || !tabs_.count(tab_id)) return;
            std::optional<translate::SelectionResult> result;
            if (error.empty()) result = translate::ParseSelectionResponse(config, status, body, &error);
            if (!result) return TrySelection(tab_id, job, index + 1, "Translation failed: " + Cut(error, 200));
            CefRefPtr<CefDictionaryValue> d = Bubble(*job, "done");
            std::vector<translate::MarkedPart> parts;
            const std::string& tr = result->translation;
            const size_t at = result->meaning.empty() ? std::string::npos : tr.find(result->meaning);
            if (job->short_sel && at != std::string::npos) {
              if (at > 0) parts.push_back({tr.substr(0, at), false});
              parts.push_back({result->meaning, true});
              if (at + result->meaning.size() < tr.size()) parts.push_back({tr.substr(at + result->meaning.size()), false});
            } else {
              parts.push_back({tr, false});
            }
            if (job->short_sel) {
              // TRN-006: the model's dictionary headword leads; its in-sentence meaning (marked in the sentence)
              // becomes an alternative when it differs.
              const std::string head = translate::DictionaryHeadline(result->dictionary, job->to);
              std::vector<std::string> alternatives;
              if (!head.empty() && !result->meaning.empty() && result->meaning != head) alternatives.push_back(result->meaning);
              for (const std::string& a : result->alternatives) {
                if (alternatives.size() < 2 && a != head &&
                    std::find(alternatives.begin(), alternatives.end(), a) == alternatives.end()) {
                  alternatives.push_back(a);
                }
              }
              d->SetString("word", job->text);
              d->SetString("meaning", !head.empty() ? head : result->meaning.empty() ? tr : result->meaning);
              if (!head.empty() && !result->pos.empty()) d->SetString("pos", result->pos);
              d->SetList("alternatives", StringList(alternatives));
            }
            FinishBubble(tab_id, *job, d, parts, "ai", ai_name, remote, 0);
          });
  }

  void OnAction(int tab_id, CefRefPtr<CefDictionaryValue> m) {
    const std::string a = Str(m, "a");
    TabState& tab = tabs_[tab_id];
    if (a == "translatePage") {
      StartPage(tab_id, "");
    } else if (a == "download") {
      if (!tab.waiting_sel || tab.waiting_sel->id != Int(m, "id")) return;
      const std::vector<std::string> pairs = RoutePairs(tab.waiting_sel->from, tab.waiting_sel->to);
      for (const std::string& id : pairs) {
        std::string why;
        if (!TranslationModels::Get().PairReady(id) && !TranslationModels::Get().Download(id, &why)) {
          return ShowError(tab_id, *tab.waiting_sel, "The download could not start: " + why);
        }
      }
      tab.waiting_sel->downloading = true;
      ShowModelsBubble(tab_id, *tab.waiting_sel, pairs);
    } else if (a == "copy") {
      // The page's clipboard API was not available (an http page): the user clicked Copy in the bubble.
      const std::string text = Cut(Str(m, "text"), 16 * 1024);
      if (!text.empty()) vault::clipboard::WriteText(text);
    }
  }

  // ------------------------------------------------------------------------------------------- AI

  void RunAi(const translate::AiRequest& request, int timeout_ms, AiDone done) {
    const std::string provider = config_.ai_provider;
    std::weak_ptr<bool> alive = alive_;
    WithKey(provider, [this, alive, request, timeout_ms, done = std::move(done)](std::string key,
                                                                                        std::string error) mutable {
      if (alive.expired() || !host_) return;
      if (!error.empty()) return done(0, "", error);
      const std::pair<std::string, std::string> auth = translate::AuthHeader(config_, key);
      crypto::Wipe(key);
      ai_queue_.push_back([this, alive, request, timeout_ms, auth, done = std::move(done)]() mutable {
        ++ai_in_flight_;
        AiFetch(request, auth, timeout_ms,
                [this, alive, done = std::move(done)](int status, std::string body, std::string error) {
                  if (alive.expired()) return;
                  --ai_in_flight_;
                  done(status, std::move(body), std::move(error));
                  PumpAi();
                });
      });
      PumpAi();
    });
  }

  // Test builds: --veyra-translate-anthropic-url-test=<url> sends Anthropic requests to a local mock instead.
  void TestEndpoint(translate::AiRequest& request) const {
#if VEYRA_TEST_HOOKS
    CefRefPtr<CefCommandLine> line = CefCommandLine::GetGlobalCommandLine();
    if (config_.ai_provider == "anthropic" && line->HasSwitch("veyra-translate-anthropic-url-test")) {
      request.url = line->GetSwitchValue("veyra-translate-anthropic-url-test").ToString();
    }
#else
    (void)request;
#endif
  }

  void PumpAi() {
    while (ai_in_flight_ < kMaxAiInFlight && !ai_queue_.empty()) {
      std::function<void()> next = std::move(ai_queue_.front());
      ai_queue_.pop_front();
      next();
    }
  }

  // The provider's key (from memory, else the keystore on a file thread). A loopback OpenAI-compatible server may
  // need none.
  void WithKey(const std::string& provider, std::function<void(std::string key, std::string error)> done) {
    auto it = keys_.find(provider);
    if (it != keys_.end()) return done(it->second, "");
    if (!HasKey(provider)) {
      if (provider == "openai" && translate::IsLoopbackUrl(config_.openai_base)) return done("", "");
      return done("", "No API key is set for the AI provider (Settings \xE2\x86\x92 Translation).");
    }
    if (profile_dir_.empty()) return done("", "No keystore for this profile.");
    const std::string item = KeystoreName(provider, profile_dir_);
    std::weak_ptr<bool> alive = alive_;
    CefPostTask(TID_FILE_USER_BLOCKING,
                base::BindOnce(
                    [](std::string item_name, std::weak_ptr<bool> alive, std::string provider, TranslateFeature* self,
                       std::function<void(std::string, std::string)> done) {
                      crypto::KeystoreItem read = crypto::KeystoreRead(item_name);
                      const bool ok = read.ok();
                      std::string key(read.value.begin(), read.value.end());
                      crypto::Wipe(read.value);
                      PostToUi([alive, provider, self, ok, key, done]() mutable {
                        if (alive.expired()) return;
                        if (!ok) return done("", "The API key could not be read from this computer's keystore.");
                        self->keys_[provider] = key;
                        done(key, "");
                        crypto::Wipe(key);
                      });
                    },
                    item, alive, provider, this, std::move(done)));
  }

  void SetKey(const std::string& provider, std::string key, bool clear, BridgeCallback callback) {
    if (provider != "anthropic" && provider != "openai") return ReplyError(callback, 400, "unknown provider");
    if (!clear && !ValidKey(key)) return ReplyError(callback, 400, "That does not look like an API key.");
    if (profile_dir_.empty()) return ReplyError(callback, 503, "no keystore for this profile");
    const std::string item = KeystoreName(provider, profile_dir_);
    std::weak_ptr<bool> alive = alive_;
    if (auto it = keys_.find(provider); it != keys_.end()) {
      crypto::Wipe(it->second);
      keys_.erase(it);
    }
    CefPostTask(TID_FILE_USER_BLOCKING,
                base::BindOnce(
                    [](std::string item_name, std::string key, bool clear, std::weak_ptr<bool> alive,
                       std::string provider, TranslateFeature* self, BridgeCallback callback) {
                      crypto::Bytes bytes(key.begin(), key.end());
                      crypto::Wipe(key);
                      const bool ok = clear ? crypto::KeystoreDelete(item_name) : crypto::KeystorePut(item_name, bytes);
                      crypto::Wipe(bytes);
                      PostToUi([alive, provider, self, ok, clear, callback] {
                        if (alive.expired() || !self->host_) return ReplyError(callback, 503, "closed");
                        if (!ok) return ReplyError(callback, 500, "This computer's keystore refused the key.");
                        self->SetKeyFlag(provider, !clear);
                        ReplyDictionary(callback, self->ConfigReply());
                      });
                    },
                    item, std::move(key), clear, alive, provider, this, callback));
  }

  void SetKeyFlag(const std::string& provider, bool on) {
    std::set<std::string> set;
    for (const char* p : {"anthropic", "openai"})
      if (HasKey(p)) set.insert(p);
    if (on) set.insert(provider);
    else set.erase(provider);
    std::string out;
    for (const std::string& p : set) out += (out.empty() ? "" : ",") + p;
    host_->Prefs().Set(kKeysPref, out);
    ConfigChanged();
  }

  void TestAi(BridgeCallback callback) {
    if (!AiReady()) return ReplyError(callback, 400, "The AI provider is not set up yet.");
    translate::SelectionInput input;
    input.from = "en";
    input.to = config_.sel_to == "en" ? config_.sel_from : config_.sel_to;
    if (input.to == "en") input.to = "ar";
    input.sentence = "The bank raised interest rates again this morning.";
    input.selection = "bank";
    translate::AiRequest request = translate::BuildSelectionRequest(config_, input);
    TestEndpoint(request);
    const Config config = config_;
    const int64_t start = NowMs();
    std::weak_ptr<bool> alive = alive_;
    RunAi(request, kSelectionAiTimeoutMs,
          [alive, callback, config, start, remote = request.remote](int status, std::string body, std::string error) {
            if (alive.expired()) return ReplyError(callback, 503, "closed");
            std::optional<translate::SelectionResult> result;
            if (error.empty()) result = translate::ParseSelectionResponse(config, status, body, &error);
            if (!result) return ReplyError(callback, 502, error);
            CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
            d->SetString("translation", result->translation);
            d->SetString("meaning", result->meaning);
            d->SetInt("ms", static_cast<int>(NowMs() - start));
            d->SetBool("remote", remote);
            ReplyDictionary(callback, d);
          });
  }

  // ------------------------------------------------------------------------------------------- page

  void OnSample(int tab_id, CefRefPtr<CefDictionaryValue> m) {
    TabState& tab = tabs_[tab_id];
    const std::string hint = translate::NormalizeLanguageCode(Str(m, "lang"));
    const std::string text = Cut(Str(m, "title"), 400) + "\n" + Cut(Str(m, "text"), 4000);
    const translate::Detection d = translate::DetectLanguage(text, hint);
    tab.lang = d.code;
    tab.reliable = d.reliable;
    tab.sampled = true;
    if (tab.page.pending_sample) {
      tab.page.pending_sample = false;
      StartPage(tab_id, tab.page.to);
      return;
    }
    // Always translate this language (TRN-005), once per page.
    if (!tab.auto_tried && d.reliable && !tab.page.active && !IsNeverSite(tab) &&
        std::find(config_.always.begin(), config_.always.end(), d.code) != config_.always.end() &&
        d.code != config_.page_target) {
      tab.auto_tried = true;
      StartPage(tab_id, config_.page_target);
      return;
    }
    BroadcastState(tab_id);
  }

  void TogglePage(int tab_id) {
    auto it = tabs_.find(tab_id);
    if (it != tabs_.end() && (it->second.page.active || it->second.page.waiting_models)) StopPage(tab_id, true);
    else StartPage(tab_id, "");
  }

  void StartPage(int tab_id, std::string to) {
    auto it = tabs_.find(tab_id);
    if (it == tabs_.end() || !it->second.browser) return;
    TabState& tab = it->second;
    if (to.empty()) to = PageTarget(tab_id);
    if (!tab.sampled) {
      // The page has not reported its language yet: ask now, start when it answers.
      tab.page.pending_sample = true;
      tab.page.to = to;
      CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
      d->SetString("t", "sample");
      Send(tab_id, d);
      return;
    }
    CancelJobs(tab);
    PageState page;
    page.from = tab.lang;
    page.to = to;
    if (page.from.empty()) {
      page.error = "Veyra could not tell which language this page is in.";
    } else if (page.from == page.to) {
      page.error = "This page is already in " + translate::LanguageName(to) + ".";
    } else {
      const std::vector<std::string> engines = Engines(tab.is_private);
      const std::vector<std::string> pairs = RoutePairs(page.from, page.to);
      for (size_t i = 0; i < engines.size() && page.engine.empty(); ++i) {
        if (engines[i] == "local" && !pairs.empty()) {
          if (PairsReady(pairs)) {
            page.engine = "local";
          } else if (i + 1 >= engines.size()) {
            // Last choice: download the pair, start when it is there.
            for (const std::string& id : pairs) {
              std::string why;
              if (!TranslationModels::Get().PairReady(id) && !TranslationModels::Get().Download(id, &why)) {
                page.error = "The translation files could not be downloaded: " + why;
              }
            }
            if (page.error.empty()) page.waiting_models = true;
            tab.page = page;
            BroadcastState(tab_id);
            return;
          }
        } else if (engines[i] == "ai") {
          page.engine = "ai";
          page.remote = AiRemote();
        }
      }
      if (page.engine.empty() && page.error.empty()) {
        page.error = PairName(page.from, page.to) + " cannot be translated on this device yet." +
                     (tab.is_private ? "" : " An AI provider can be set up in Settings \xE2\x86\x92 Translation.");
      }
    }
    if (!page.error.empty()) {
      tab.page = page;
      BroadcastState(tab_id);
      return;
    }
    page.job = next_job_++;
    page.active = true;
    tab.page = page;
    page_start_ms_[page.job] = NowMs();
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetString("t", "page");
    d->SetString("cmd", "start");
    d->SetInt("job", page.job);
    d->SetString("from", page.from);
    d->SetString("to", page.to);
    d->SetBool("rtl", translate::IsRtlLanguage(page.to));
    Send(tab_id, d);
    BroadcastState(tab_id);
  }

  void StopPage(int tab_id, bool revert) {
    auto it = tabs_.find(tab_id);
    if (it == tabs_.end()) return;
    CancelJobs(it->second);
    const bool was = it->second.page.active;
    it->second.page = PageState();
    if (revert && was) {
      CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
      d->SetString("t", "page");
      d->SetString("cmd", "revert");
      Send(tab_id, d);
    }
    BroadcastState(tab_id);
  }

  void OnSegments(int tab_id, CefRefPtr<CefDictionaryValue> m) {
    TabState& tab = tabs_[tab_id];
    const int job = Int(m, "job");
    const int batch = Int(m, "batch");
    if (!tab.page.active || job != tab.page.job || batch < 0) return;
    CefRefPtr<CefListValue> list = m->GetList("items");
    if (!list || list->GetSize() == 0 || list->GetSize() > kMaxBatchItems) return;
    std::vector<std::string> items;
    size_t bytes = 0;
    for (size_t i = 0; i < list->GetSize(); ++i) {
      std::string s = list->GetType(i) == VTYPE_STRING ? list->GetString(i).ToString() : std::string();
      if (s.size() > kMaxItemBytes) s.clear();
      bytes += s.size();
      items.push_back(std::move(s));
    }
    if (bytes > kMaxBatchBytes) return;
    const PageState page = tab.page;
    const std::string scope = translate::TranslationCache::Scope(page.engine, page.from, page.to);
    auto results = std::make_shared<std::vector<std::string>>(items.size());
    std::vector<size_t> missing;
    for (size_t i = 0; i < items.size(); ++i) {
      if (items[i].empty()) continue;
      if (!tab.is_private) {
        if (std::optional<std::string> hit = cache_.Get(scope, items[i])) {
          (*results)[i] = std::move(*hit);
          continue;
        }
      }
      missing.push_back(i);
    }
    if (missing.empty()) return ReplySegments(tab_id, job, batch, *results, "");
    std::vector<std::string> texts;
    for (size_t i : missing) texts.push_back(items[i]);
    const bool is_private = tab.is_private;
    std::weak_ptr<bool> alive = alive_;
    auto finish = [this, alive, tab_id, job, batch, results, missing, texts, scope, is_private](
                      std::vector<std::string> out, std::string error) {
      if (alive.expired() || !host_) return;
      auto it = tabs_.find(tab_id);
      if (it == tabs_.end() || it->second.page.job != job || !it->second.page.active) return;
      if (error.empty() && out.size() != missing.size()) error = "the engine answered with the wrong count";
      if (!error.empty()) return ReplySegments(tab_id, job, batch, {}, error);
      for (size_t k = 0; k < missing.size(); ++k) {
        if (!is_private) cache_.Put(scope, texts[k], out[k]);
        (*results)[missing[k]] = std::move(out[k]);
      }
      ReplySegments(tab_id, job, batch, *results, "");
    };
    if (page.engine == "local") {
      const std::vector<std::string> pairs = RoutePairs(page.from, page.to);
      const TranslateEngine::Priority prio =
          batch == 0 || Int(m, "prio") <= 1 ? TranslateEngine::kVisible : TranslateEngine::kBackground;
      auto engine_id = std::make_shared<int>(0);
      const int engine_job = TranslateEngine::Get().Translate(
          pairs, texts, true, prio, [this, alive, tab_id, finish, engine_id, n = texts.size()](std::vector<std::string> out,
                                                                                std::string error, int ms) {
            if (alive.expired()) return;
            if (error == "cancelled") return;
            Trace("kind=segments engine=local count=" + std::to_string(n) + " engine_ms=" + std::to_string(ms));
            if (auto it = tabs_.find(tab_id); it != tabs_.end()) it->second.engine_jobs.erase(*engine_id);
            finish(std::move(out), std::move(error));
          });
      *engine_id = engine_job;
      tab.engine_jobs.insert(engine_job);
    } else {
      translate::AiRequest request =
          translate::BuildSegmentsRequest(config_, page.from, page.to, texts, tab.title);
      TestEndpoint(request);
      const Config config = config_;
      const size_t expected = texts.size();
      RunAi(request, kPageAiTimeoutMs,
            [finish, config, expected](int status, std::string body, std::string error) {
              std::optional<std::vector<std::string>> out;
              if (error.empty()) out = translate::ParseSegmentsResponse(config, status, body, expected, &error);
              finish(out ? std::move(*out) : std::vector<std::string>(), out ? std::string() : error);
            });
    }
  }

  void ReplySegments(int tab_id, int job, int batch, const std::vector<std::string>& items, const std::string& error) {
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetString("t", "done");
    d->SetInt("job", job);
    d->SetInt("batch", batch);
    if (!error.empty()) {
      d->SetString("error", Cut(error, 200));
      tabs_[tab_id].page.error = Cut(error, 200);
    } else {
      d->SetList("items", StringList(items));
    }
    Send(tab_id, d);
  }

  void OnPageProgress(int tab_id, CefRefPtr<CefDictionaryValue> m) {
    TabState& tab = tabs_[tab_id];
    if (Int(m, "job") != tab.page.job || !tab.page.job) return;
    if (m->GetType("reverted") == VTYPE_BOOL && m->GetBool("reverted")) return;
    tab.page.total = std::max(0, Int(m, "total"));
    tab.page.done = std::max(0, Int(m, "done"));
    tab.page.failed = std::max(0, Int(m, "failed"));
    auto start = page_start_ms_.find(tab.page.job);
    if (start != page_start_ms_.end() && tab.page.done > 0 && !first_paint_logged_.count(tab.page.job)) {
      first_paint_logged_.insert(tab.page.job);
      Trace("kind=page-first engine=" + tab.page.engine + " ms=" + std::to_string(NowMs() - start->second) +
            " done=" + std::to_string(tab.page.done) + " total=" + std::to_string(tab.page.total));
    }
    BroadcastState(tab_id);
  }

  CefRefPtr<CefDictionaryValue> StateOf(int tab_id) {
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetInt("tabId", tab_id);
    auto it = tabs_.find(tab_id);
    if (it == tabs_.end()) {
      d->SetString("status", "unavailable");
      return d;
    }
    const TabState& tab = it->second;
    const PageState& page = tab.page;
    d->SetInt("windowId", tab.window_id);
    d->SetString("lang", tab.lang);
    d->SetString("langName", tab.lang.empty() ? std::string() : translate::LanguageName(tab.lang));
    d->SetBool("rtl", translate::IsRtlLanguage(tab.lang));
    const std::string target = PageTarget(tab_id);
    d->SetString("target", target);
    d->SetString("targetName", translate::LanguageName(target));
    const bool never_lang =
        std::find(config_.never.begin(), config_.never.end(), tab.lang) != config_.never.end();
    const bool offer = config_.page_offer && tab.reliable && !tab.lang.empty() && tab.lang != config_.page_target &&
                       !never_lang && !IsNeverSite(tab);
    d->SetBool("offer", offer);
    d->SetBool("always", std::find(config_.always.begin(), config_.always.end(), tab.lang) != config_.always.end());
    std::string status = offer ? "offer" : "idle";
    if (page.waiting_models) {
      status = "downloading";
      d->SetDouble("progress", PairsProgress(RoutePairs(page.from, page.to), nullptr));
    } else if (!page.error.empty() && !page.active) {
      status = "error";
    } else if (page.active) {
      status = page.total > 0 && page.done + page.failed >= page.total ? "done" : "translating";
    }
    d->SetString("status", status);
    d->SetBool("active", page.active);
    d->SetString("from", page.from);
    d->SetString("to", page.to);
    d->SetString("fromName", page.from.empty() ? std::string() : translate::LanguageName(page.from));
    d->SetString("toName", page.to.empty() ? std::string() : translate::LanguageName(page.to));
    d->SetString("engine", page.engine);
    d->SetString("engineName", page.engine == "ai" ? AiName() : page.engine == "local" ? "On device" : "");
    d->SetBool("remote", page.remote);
    d->SetInt("total", page.total);
    d->SetInt("done", page.done);
    d->SetInt("failed", page.failed);
    d->SetString("error", page.error);
    d->SetBool("private", tab.is_private);
    return d;
  }

  void BroadcastState(int tab_id) {
    auto it = tabs_.find(tab_id);
    if (!host_ || it == tabs_.end()) return;
    host_->SendToWindow(it->second.window_id, "translate.state", StateOf(tab_id));
  }

  FeatureHost* host_ = nullptr;
  Config config_;
  int pref_observer_ = 0;
  std::string profile_dir_;
  bool verbose_ = false;
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
  std::map<int, TabState> tabs_;
  std::map<std::string, std::string> keys_;  // provider -> API key read from the keystore this session
  translate::TranslationCache cache_;
  int next_job_ = 1;
  std::map<int, int64_t> page_start_ms_;
  std::set<int> first_paint_logged_;
  int64_t ai_minute_ = 0;
  int ai_count_ = 0;
  int ai_in_flight_ = 0;
  std::deque<std::function<void()>> ai_queue_;
};

VEYRA_REGISTER_FEATURE(TranslateFeature);

}  // namespace veyra
