#include "app/features/search/search_feature.h"

#include <algorithm>
#include <map>
#include <utility>

#include "app/core/url_input.h"
#include "app/features/search/core/suggest.h"
#include "app/services/prefs/prefs.h"
#include "include/base/cef_logging.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra {
namespace {

using search::Engine;

constexpr size_t kMaxTextBytes = 512;
constexpr size_t kMaxArgBytes = 4096;

// Optional string argument: absent/null -> |*out| = "", true; wrong type or
// longer than |max| -> false.
bool OptString(CefRefPtr<CefDictionaryValue> args, const char* key, size_t max, std::string* out) {
  out->clear();
  const cef_value_type_t type = args->GetType(key);
  if (type == VTYPE_INVALID || type == VTYPE_NULL) return true;
  if (type != VTYPE_STRING) return false;
  *out = args->GetString(key).ToString();
  return out->size() <= max;
}

bool ReqString(CefRefPtr<CefDictionaryValue> args, const char* key, size_t max, std::string* out) {
  return args->GetType(key) == VTYPE_STRING && OptString(args, key, max, out) && !out->empty();
}

CefRefPtr<CefDictionaryValue> EngineDict(const Engine& e, bool is_default) {
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  d->SetString("id", e.id);
  d->SetString("name", e.name);
  d->SetString("keyword", e.keyword);
  d->SetString("url", e.url_template);
  d->SetString("suggestUrl", e.suggest_template);
  d->SetBool("builtin", e.builtin);
  d->SetBool("siteSearch", e.site_search);
  d->SetBool("isDefault", is_default);
  return d;
}

}  // namespace

SearchFeature::SearchFeature() = default;
SearchFeature::~SearchFeature() = default;

void SearchFeature::Start(FeatureHost& host) {
  CEF_REQUIRE_UI_THREAD();
  host_ = &host;
  prefs::Prefs& prefs = host.Prefs();
  prefs.Register(search::kEngineKey, std::string(search::kDefaultEngine));
  prefs.Register(search::kSuggestKey, search::kDefaultSuggest);
  prefs.Register(search::kSuggestPrivateKey, search::kDefaultSuggestPrivate);
  prefs.Register(search::kCustomEnginesKey, std::string());
  prefs.Register(search::kKeywordOverridesKey, std::string());
  // Before the first window opens: its first search uses the chosen engine.
  Apply();
  observer_id_ = prefs.AddObserver([this](const std::string& key) { OnPrefChanged(key); });
}

void SearchFeature::Shutdown() {
  fetcher_.CancelAll();
  if (observer_id_ && host_) host_->Prefs().RemoveObserver(observer_id_);
  observer_id_ = 0;
  host_ = nullptr;
}

std::vector<Engine> SearchFeature::Engines() const {
  return search::AllEngines(host_->Prefs().GetString(search::kCustomEnginesKey),
                            host_->Prefs().GetString(search::kKeywordOverridesKey));
}

std::vector<Engine> SearchFeature::CustomEngines() const {
  return search::ParseCustomEngines(host_->Prefs().GetString(search::kCustomEnginesKey));
}

std::string SearchFeature::DefaultId(const std::vector<Engine>& engines) const {
  const std::string id = host_->Prefs().GetString(search::kEngineKey);
  // A removed custom engine falls back to the built-in default.
  return search::FindEngine(engines, id) ? id : std::string(search::kDefaultEngine);
}

void SearchFeature::Apply() {
  const std::vector<Engine> engines = Engines();
  host_->SetSearchTemplate(search::DefaultTemplate(engines, DefaultId(engines)));
  host_->SetSearchKeywords("engines", search::KeywordsFor(engines));
}

void SearchFeature::OnPrefChanged(const std::string& key) {
  if (!host_ || key.rfind("search.", 0) != 0) return;
  Apply();
  host_->Broadcast("search.changed", CefDictionaryValue::Create());
}

bool SearchFeature::AllowCommandFromPage(std::string_view page_host, std::string_view cmd) const {
  // veyra://settings edits engines, keywords and the suggestion switches.
  return page_host == "settings" &&
         (cmd == "search.getEngines" || cmd == "search.setDefault" ||
          cmd == "search.setKeyword" || cmd == "search.addEngine" ||
          cmd == "search.updateEngine" || cmd == "search.removeEngine" ||
          cmd == "search.setSuggest");
}

std::vector<commands::CommandSpec> SearchFeature::Commands() const {
  return {
      {.id = "search.manage",
       .title = "Manage search engines",
       .category = "Pages",
       .keywords = "settings keyword shortcut default engine suggestions omnibox address bar"},
  };
}

bool SearchFeature::RunCommand(std::string_view id, const TabInfo& active) {
  if (!host_ || id != "search.manage") return false;
  host_->OpenUrl("veyra://settings/#search-engines", OpenDisposition::kForegroundTab,
                 active.tab_id);
  return true;
}

void SearchFeature::HandleCommand(const BridgeRequest& request, BridgeCallback callback) {
  CEF_REQUIRE_UI_THREAD();
  if (!host_) {
    ReplyError(callback, 503, "not available");
    return;
  }
  const std::string& cmd = request.cmd;
  if (cmd == "search.suggest") {
    Suggest(request, callback);
  } else if (cmd == "search.keywords") {
    GetKeywords(callback);
  } else if (cmd == "search.getEngines") {
    GetEngines(callback);
  } else if (cmd == "search.setDefault") {
    SetDefault(request, callback);
  } else if (cmd == "search.setKeyword") {
    SetKeyword(request, callback);
  } else if (cmd == "search.addEngine") {
    AddOrUpdateEngine(request, callback, /*add=*/true);
  } else if (cmd == "search.updateEngine") {
    AddOrUpdateEngine(request, callback, /*add=*/false);
  } else if (cmd == "search.removeEngine") {
    RemoveEngine(request, callback);
  } else if (cmd == "search.setSuggest") {
    SetSuggest(request, callback);
  } else {
    ReplyError(callback, 404, "unknown command");
  }
}

void SearchFeature::GetEngines(BridgeCallback callback) {
  const std::vector<Engine> engines = Engines();
  const std::string default_id = DefaultId(engines);
  CefRefPtr<CefListValue> list = CefListValue::Create();
  for (const Engine& e : engines) {
    list->SetDictionary(list->GetSize(), EngineDict(e, e.id == default_id));
  }
  CefRefPtr<CefDictionaryValue> suggest = CefDictionaryValue::Create();
  suggest->SetBool("enabled", host_->Prefs().GetBool(search::kSuggestKey));
  suggest->SetBool("private", host_->Prefs().GetBool(search::kSuggestPrivateKey));
  CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
  out->SetString("defaultId", default_id);
  out->SetList("engines", list);
  out->SetDictionary("suggest", suggest);
  out->SetInt("maxCustom", static_cast<int>(search::kMaxCustomEngines));
  ReplyDictionary(callback, out);
}

void SearchFeature::GetKeywords(BridgeCallback callback) {
  // Engines and bookmarks, in matching order (what Enter will use).
  CefRefPtr<CefListValue> list = CefListValue::Create();
  for (const SearchKeyword& k : host_->SearchKeywords()) {
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetString("keyword", k.keyword);
    d->SetString("name", k.name);
    d->SetBool("search", k.is_search());
    d->SetString("source", k.source);
    list->SetDictionary(list->GetSize(), d);
  }
  CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
  out->SetList("keywords", list);
  ReplyDictionary(callback, out);
}

void SearchFeature::SetDefault(const BridgeRequest& request, BridgeCallback callback) {
  std::string id;
  if (!ReqString(request.args, "id", 64, &id)) {
    ReplyError(callback, 400, "id: expected an engine id");
    return;
  }
  if (!search::FindEngine(Engines(), id)) {
    ReplyError(callback, 400, "id: unknown engine");
    return;
  }
  host_->Prefs().Set(search::kEngineKey, id);  // Applied by OnPrefChanged.
  GetEngines(callback);
}

void SearchFeature::SetKeyword(const BridgeRequest& request, BridgeCallback callback) {
  std::string id, keyword, error, normalized;
  if (!ReqString(request.args, "id", 64, &id) ||
      !OptString(request.args, "keyword", 64, &keyword)) {
    ReplyError(callback, 400, "id/keyword: expected strings");
    return;
  }
  const std::vector<Engine> engines = Engines();
  const Engine* engine = search::FindEngine(engines, id);
  if (!engine) {
    ReplyError(callback, 400, "id: unknown engine");
    return;
  }
  if (!search::ValidateKeywordChange(keyword, engines, id, &normalized, &error)) {
    ReplyError(callback, 400, error);
    return;
  }
  prefs::Prefs& prefs = host_->Prefs();
  if (engine->builtin) {
    std::map<std::string, std::string> overrides =
        search::ParseKeywordOverrides(prefs.GetString(search::kKeywordOverridesKey));
    const Engine* builtin = search::FindEngine(search::BuiltinEngines(), id);
    if (builtin && builtin->keyword == normalized) {
      overrides.erase(id);  // Back to the default.
    } else {
      overrides[id] = normalized;
    }
    prefs.Set(search::kKeywordOverridesKey, search::SerializeKeywordOverrides(overrides));
  } else {
    std::vector<Engine> custom = CustomEngines();
    for (Engine& e : custom) {
      if (e.id == id) e.keyword = normalized;
    }
    prefs.Set(search::kCustomEnginesKey, search::SerializeCustomEngines(custom));
  }
  GetEngines(callback);
}

void SearchFeature::AddOrUpdateEngine(const BridgeRequest& request, BridgeCallback callback,
                                      bool add) {
  search::EngineInput input;
  std::string id;
  if (!ReqString(request.args, "name", kMaxArgBytes, &input.name) ||
      !OptString(request.args, "keyword", kMaxArgBytes, &input.keyword) ||
      !ReqString(request.args, "url", kMaxArgBytes, &input.url_template) ||
      !OptString(request.args, "suggestUrl", kMaxArgBytes, &input.suggest_template) ||
      (!add && !ReqString(request.args, "id", 64, &id))) {
    ReplyError(callback, 400, add ? "name/url: expected strings"
                                  : "id/name/url: expected strings");
    return;
  }
  std::vector<Engine> custom = CustomEngines();
  if (add) {
    if (custom.size() >= search::kMaxCustomEngines) {
      ReplyError(callback, 400, "too many custom search engines");
      return;
    }
    id = search::NextCustomId(custom);
  } else if (!search::FindEngine(custom, id)) {
    ReplyError(callback, 400, "id: not a custom engine");
    return;
  }
  search::EngineCheck check = search::ValidateEngine(input, Engines(), id);
  if (!check.ok) {
    ReplyError(callback, 400, check.error);
    return;
  }
  if (add) {
    custom.push_back(check.engine);
  } else {
    for (Engine& e : custom) {
      if (e.id == id) e = check.engine;
    }
  }
  host_->Prefs().Set(search::kCustomEnginesKey, search::SerializeCustomEngines(custom));
  CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
  out->SetDictionary("engine", EngineDict(check.engine, DefaultId(Engines()) == id));
  ReplyDictionary(callback, out);
}

void SearchFeature::RemoveEngine(const BridgeRequest& request, BridgeCallback callback) {
  std::string id;
  if (!ReqString(request.args, "id", 64, &id)) {
    ReplyError(callback, 400, "id: expected an engine id");
    return;
  }
  std::vector<Engine> custom = CustomEngines();
  const size_t before = custom.size();
  custom.erase(std::remove_if(custom.begin(), custom.end(),
                              [&](const Engine& e) { return e.id == id; }),
               custom.end());
  if (custom.size() == before) {
    ReplyError(callback, 400, "id: not a custom engine");  // Built-ins stay.
    return;
  }
  prefs::Prefs& prefs = host_->Prefs();
  if (prefs.GetString(search::kEngineKey) == id) prefs.Reset(search::kEngineKey);
  prefs.Set(search::kCustomEnginesKey, search::SerializeCustomEngines(custom));
  GetEngines(callback);
}

void SearchFeature::SetSuggest(const BridgeRequest& request, BridgeCallback callback) {
  const cef_value_type_t normal = request.args->GetType("enabled");
  const cef_value_type_t priv = request.args->GetType("private");
  const bool has_normal = normal == VTYPE_BOOL;
  const bool has_private = priv == VTYPE_BOOL;
  if ((!has_normal && normal != VTYPE_INVALID) || (!has_private && priv != VTYPE_INVALID) ||
      (!has_normal && !has_private)) {
    ReplyError(callback, 400, "enabled/private: expected booleans");
    return;
  }
  if (has_normal) host_->Prefs().Set(search::kSuggestKey, request.args->GetBool("enabled"));
  if (has_private) {
    host_->Prefs().Set(search::kSuggestPrivateKey, request.args->GetBool("private"));
  }
  GetEngines(callback);
}

void SearchFeature::Suggest(const BridgeRequest& request, BridgeCallback callback) {
  std::string text, keyword;
  if (!ReqString(request.args, "text", kMaxTextBytes, &text) ||
      !OptString(request.args, "keyword", 64, &keyword)) {
    ReplyError(callback, 400, "text: 1-512 bytes; keyword: a string");
    return;
  }
  auto reply = [callback](const std::vector<std::string>& items, const std::string& status,
                          const std::string& engine) {
    CefRefPtr<CefListValue> list = CefListValue::Create();
    for (const std::string& s : items) list->SetString(list->GetSize(), s);
    CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
    out->SetList("items", list);
    out->SetString("status", status);
    out->SetString("engine", engine);
    ReplyDictionary(callback, out);
  };
  const std::vector<Engine> engines = Engines();
  const Engine* engine = nullptr;
  std::string query = text;
  const std::vector<SearchKeyword> all_keywords = host_->SearchKeywords();
  if (!keyword.empty()) {
    // Keyword mode (the chip): |text| is the query for that engine.
    engine = search::FindEngineByKeyword(engines, NormalizeKeyword(keyword));
  } else if (const KeywordMatch m = MatchKeyword(text, all_keywords); m.keyword) {
    // "yt cats" typed without the chip: Enter will search YouTube, so the
    // suggestions come from YouTube's engine too (and only "cats" is sent).
    // A bookmark keyword search ("mdn flexbox") has no suggestion endpoint:
    // nothing goes to the default engine either.
    engine = m.keyword->source.rfind("engine:", 0) == 0
                 ? search::FindEngine(engines, m.keyword->source.substr(7))
                 : nullptr;
    query = m.query;
    if (!engine) {
      fetcher_.Cancel(request.window_id);
      reply({}, "no-endpoint", m.keyword->name);
      return;
    }
  } else {
    engine = search::FindEngine(engines, DefaultId(engines));
  }
  if (!engine) {
    fetcher_.Cancel(request.window_id);
    reply({}, "no-engine", "");
    return;
  }
  search::SuggestContext context;
  context.enabled = host_->Prefs().GetBool(search::kSuggestKey);
  context.private_enabled = host_->Prefs().GetBool(search::kSuggestPrivateKey);
  context.is_private = request.is_private;
  context.suggest_template = engine->suggest_template;
  const search::SuggestGate gate = search::CheckSuggest(query, context);
  CefRefPtr<CefRequestContext> request_context =
      request.is_private ? host_->PrivateRequestContext() : host_->RequestContext();
  if (gate != search::SuggestGate::kAllowed || !request_context) {
    // Whatever was in flight for this window is stale now.
    fetcher_.Cancel(request.window_id);
    reply({}, gate != search::SuggestGate::kAllowed ? search::SuggestGateName(gate) : "private",
          engine->name);
    return;
  }
  fetcher_.Request(request.window_id, search::BuildSuggestUrl(engine->suggest_template, query),
                   query, request_context,
                   [reply, name = engine->name](std::vector<std::string> items,
                                                const std::string& status) {
                     reply(items, status, name);
                   });
}

VEYRA_REGISTER_FEATURE(SearchFeature);

}  // namespace veyra
