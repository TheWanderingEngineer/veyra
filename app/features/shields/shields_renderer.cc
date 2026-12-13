#include "app/features/shields/shields_renderer.h"

#include <chrono>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "app/features/shields/core/fingerprint.h"
#include "app/features/shields/core/site_policy.h"
#include "app/services/shields/engine.h"
#include "app/services/shields/filter_lists.h"
#include "app/services/shields/scriptlet_payload.h"
#include "app/services/shields/shields_service.h"
#include "include/base/cef_logging.h"
#include "veyra_build_config.h"

namespace veyra {
namespace {

using shields::Level;

constexpr char kGpcSwitch[] = "veyra-gpc";
// Agent messages larger than this are dropped (a page cannot flood the
// browser through the agent: it only ever sends class/id names).
constexpr size_t kMaxAgentMessage = 512 * 1024;

// Accessor property on Navigator.prototype, like a native attribute.
constexpr char kGpcScript[] = R"JS((() => {
  try {
    const d = Object.getOwnPropertyDescriptor(Navigator.prototype, 'globalPrivacyControl');
    if (d && !d.configurable) return;
    Object.defineProperty(Navigator.prototype, 'globalPrivacyControl', {
      get: Object.getOwnPropertyDescriptor({ get globalPrivacyControl() { return true; } },
                                           'globalPrivacyControl').get,
      enumerable: true,
      configurable: true,
    });
  } catch (e) {}
})();)JS";

bool IsWebFrameUrl(const std::string& url) {
  return url.rfind("http://", 0) == 0 || url.rfind("https://", 0) == 0 ||
         url == "about:blank" || url == "about:srcdoc";
}

bool IsHttpUrl(const std::string& url) {
  return url.rfind("http://", 0) == 0 || url.rfind("https://", 0) == 0;
}

// ---------------------------------------------------------------- store

struct Policy {
  double gen = 0;
  Level global = Level::kStandard;
  bool is_private = false;
  shields::SiteSettings sites;  // allow + levels (no blocklist: browser only)
  std::string custom_scriptlets;
  // PRIV-018 fingerprint protection.
  bool fp = false;
  std::string fp_key;  // 64 hex chars
  std::set<std::string, std::less<>> fp_allow;
};

std::shared_ptr<const Policy> ParsePolicy(CefRefPtr<CefDictionaryValue> d) {
  if (!d) return nullptr;
  auto p = std::make_shared<Policy>();
  p->gen = d->GetType("gen") == VTYPE_DOUBLE ? d->GetDouble("gen")
                                               : (d->GetType("gen") == VTYPE_INT ? d->GetInt("gen") : 0);
  p->global = shields::ParseLevel(d->GetString("global").ToString()).value_or(Level::kStandard);
  p->is_private = d->GetType("private") == VTYPE_BOOL && d->GetBool("private");
  if (CefRefPtr<CefListValue> allow = d->GetType("allow") == VTYPE_LIST ? d->GetList("allow") : nullptr) {
    for (size_t i = 0; i < allow->GetSize(); ++i) {
      if (allow->GetType(i) == VTYPE_STRING) p->sites.allow.insert(allow->GetString(i).ToString());
    }
  }
  if (CefRefPtr<CefDictionaryValue> levels =
          d->GetType("levels") == VTYPE_DICTIONARY ? d->GetDictionary("levels") : nullptr) {
    CefDictionaryValue::KeyList keys;
    levels->GetKeys(keys);
    for (const CefString& k : keys) {
      if (std::optional<Level> l = shields::ParseLevel(levels->GetString(k).ToString())) {
        p->sites.levels[k.ToString()] = *l;
      }
    }
  }
  p->custom_scriptlets = d->GetString("customScriptlets").ToString();
  p->fp = d->GetType("fp") == VTYPE_BOOL && d->GetBool("fp");
  p->fp_key = d->GetString("fpKey").ToString();
  if (!fingerprint::KeyFromHex(p->fp_key)) p->fp = false;
  if (CefRefPtr<CefListValue> l = d->GetType("fpAllow") == VTYPE_LIST ? d->GetList("fpAllow") : nullptr) {
    for (size_t i = 0; i < l->GetSize(); ++i) {
      if (l->GetType(i) == VTYPE_STRING) p->fp_allow.insert(l->GetString(i).ToString());
    }
  }
  return p;
}

struct Store {
  std::map<int, std::shared_ptr<const Policy>> policies;  // by browser id
  // The newest policy seen, [0] normal and [1] private tabs. CEF calls
  // OnBrowserCreated again, with the tab's original extra_info, for later
  // documents of the tab: an older generation never replaces a newer one.
  // (A renderer process serves one profile, so one generation counter.)
  std::shared_ptr<const Policy> latest[2];
  double payload_gen = -1;
  std::string payload;  // zstd (scriptlet_payload.h)
  bool built = false;
  std::unique_ptr<shields::Engine> standard;
  std::unique_ptr<shields::Engine> aggressive;
  std::string aggressive_text_trusted;
  std::string aggressive_text;
  bool aggressive_built = false;
  // The profiles' own +js rules (untrusted), by text.
  std::map<std::string, std::unique_ptr<shields::Engine>> custom;
  int64_t last_build_ms = -1;
};

Store& S() {
  static Store* store = new Store();  // Renderer main thread only.
  return *store;
}

// Stores |p| for |browser_id|, or the newer policy of the same kind seen before.
void SetPolicy(int browser_id, std::shared_ptr<const Policy> p) {
  if (!p) return;
  Store& s = S();
  std::shared_ptr<const Policy>& latest = s.latest[p->is_private ? 1 : 0];
  if (latest && latest->gen > p->gen) {
    p = latest;
  } else {
    latest = p;
  }
  s.policies[browser_id] = std::move(p);
}

int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

void SetPayload(double gen, CefRefPtr<CefBinaryValue> bin) {
  Store& s = S();
  if (!bin || gen <= s.payload_gen) return;
  std::string data(bin->GetSize(), '\0');
  if (!data.empty()) bin->GetData(data.data(), data.size(), 0);
  s.payload_gen = gen;
  s.payload = std::move(data);
  s.built = false;
  s.standard.reset();
  s.aggressive.reset();
  s.aggressive_built = false;
  s.aggressive_text.clear();
  s.aggressive_text_trusted.clear();
}

void BuildEngines() {
  Store& s = S();
  if (s.built) return;
  s.built = true;
  const int64_t start = NowMs();
  std::optional<std::vector<shields::ScriptletSection>> sections =
      shields::DecodeScriptletPayload(s.payload);
  if (!sections) {
    LOG(ERROR) << "shields: corrupt scriptlet payload";
    return;
  }
  std::vector<shields::ListInput> standard;
  for (const shields::ScriptletSection& section : *sections) {
    if (section.level == 1) {
      standard.push_back({section.text, section.trusted});
    } else if (section.trusted) {
      s.aggressive_text_trusted += section.text;
    } else {
      s.aggressive_text += section.text;
    }
  }
  if (!standard.empty()) s.standard = shields::Engine::FromLists(standard);
  s.payload.clear();
  s.payload.shrink_to_fit();
  s.last_build_ms = NowMs() - start;
}

const shields::Engine* AggressiveEngine() {
  Store& s = S();
  if (!s.aggressive_built) {
    s.aggressive_built = true;
    std::vector<shields::ListInput> lists;
    if (!s.aggressive_text_trusted.empty()) lists.push_back({s.aggressive_text_trusted, true});
    if (!s.aggressive_text.empty()) lists.push_back({s.aggressive_text, false});
    if (!lists.empty()) s.aggressive = shields::Engine::FromLists(lists);
  }
  return s.aggressive.get();
}

const shields::Engine* CustomEngine(const std::string& text) {
  if (text.empty()) return nullptr;
  Store& s = S();
  auto it = s.custom.find(text);
  if (it == s.custom.end()) {
    if (s.custom.size() > 8) s.custom.clear();
    it = s.custom.emplace(text, shields::Engine::FromLists(std::vector<shields::ListInput>{{text, false}}))
             .first;
  }
  return it->second.get();
}

std::string TopUrl(CefRefPtr<CefFrame> frame, CefRefPtr<CefV8Context> context) {
  return ShieldsTopUrl(frame, context);
}

// The policy of |browser_id|'s tab; else the newest one this process has (a
// renderer process serves one profile; a browser without extra_info is one
// Chromium made by itself).
std::shared_ptr<const Policy> PolicyFor(int browser_id) {
  Store& s = S();
  auto it = s.policies.find(browser_id);
  if (it != s.policies.end() && it->second) return it->second;
  return s.latest[0] ? s.latest[0] : s.latest[1];
}

// PRIV-018: fingerprint protection for a page whose top-level page is |top|.
bool FingerprintOn(const Policy& policy, const std::string& top) {
  return policy.fp && fingerprint::ProtectionApplies(true, policy.sites, policy.fp_allow, shields::SiteKeyForUrl(top));
}

void RunScript(CefRefPtr<CefV8Context> context, const std::string& script, const char* label) {
  if (script.empty()) return;
  // One function scope: the helpers and scriptlets never become page globals.
  const std::string wrapped = "(function() {\n'use strict';\n" + script + "\n})();";
  CefRefPtr<CefV8Value> v;
  CefRefPtr<CefV8Exception> e;
  if (!context->Eval(wrapped, label, 1, v, e) && e) {
    // Each scriptlet call is wrapped in try/catch: only a syntax error gets here.
    LOG(WARNING) << "shields: " << label << " failed: " << e->GetMessage().ToString();
  }
}

// ---------------------------------------------------------------- agent

class Agent : public CefV8Handler {
 public:
  Agent(CefRefPtr<CefFrame> frame, CefRefPtr<CefV8Context> context, double policy_gen,
        std::string custom_hash, bool fingerprint)
      : frame_(frame),
        context_(context),
        policy_gen_(policy_gen),
        custom_hash_(std::move(custom_hash)),
        fingerprint_(fingerprint) {}

  bool Install() {
    const std::string_view js = shields::AgentScript();
    if (js.empty()) return false;
    CefRefPtr<CefV8Value> fn;
    CefRefPtr<CefV8Exception> e;
    if (!context_->Eval(std::string(js), "veyra://shields-agent", 1, fn, e) || !fn ||
        !fn->IsFunction()) {
      LOG(ERROR) << "shields: agent failed: " << (e ? e->GetMessage().ToString() : "?");
      return false;
    }
    send_ = CefV8Value::CreateFunction("send", this);
    api_ = fn->ExecuteFunctionWithContext(context_, nullptr, {send_});
    if (!api_ || !api_->IsObject()) return false;
    receive_ = api_->GetValue("receive");
    picker_api_ = api_->GetValue("picker");
    return receive_ && receive_->IsFunction();
  }

  bool IsFor(CefRefPtr<CefV8Context> context) const { return context_ && context_->IsSame(context); }

  void Detach() {
    if (picker_ && picker_->IsObject() && context_ && context_->IsValid() && context_->Enter()) {
      CefRefPtr<CefV8Value> close = picker_->GetValue("close");
      if (close && close->IsFunction()) close->ExecuteFunction(picker_, {});
      context_->Exit();
    }
    send_ = nullptr;
    api_ = nullptr;
    receive_ = nullptr;
    picker_api_ = nullptr;
    picker_ = nullptr;
    context_ = nullptr;
    frame_ = nullptr;
  }

  bool Execute(const CefString& name, CefRefPtr<CefV8Value> object, const CefV8ValueList& arguments,
               CefRefPtr<CefV8Value>& retval, CefString& exception) override {
    if (name != "send" || arguments.empty() || !arguments[0]->IsString()) return true;
    if (!frame_ || !frame_->IsValid()) return true;
    const std::string json = arguments[0]->GetStringValue().ToString();
    if (json.size() > kMaxAgentMessage) return true;
    CefRefPtr<CefProcessMessage> m = CefProcessMessage::Create(kShieldsAgentMessage);
    CefRefPtr<CefListValue> args = m->GetArgumentList();
    args->SetString(0, json);
    args->SetDouble(1, S().payload_gen);
    args->SetDouble(2, policy_gen_);
    args->SetString(3, custom_hash_);
    args->SetBool(4, fingerprint_);
    frame_->SendProcessMessage(PID_BROWSER, m);
    return true;
  }

  void Receive(const std::string& json) {
    if (!receive_ || !Enter()) return;
    receive_->ExecuteFunction(api_, {CefV8Value::CreateString(json)});
    context_->Exit();
  }

  void StartPicker() {
    if (!picker_api_ || !Enter()) return;
    const std::string_view js = shields::PickerScript();
    CefRefPtr<CefV8Value> fn;
    CefRefPtr<CefV8Exception> e;
    // Eval runs regardless of the page's Content Security Policy.
    if (context_->Eval(std::string(js), "veyra://shields-picker", 1, fn, e) && fn && fn->IsFunction()) {
      if (picker_ && picker_->IsObject()) {
        CefRefPtr<CefV8Value> close = picker_->GetValue("close");
        if (close && close->IsFunction()) close->ExecuteFunction(picker_, {});
      }
      picker_ = fn->ExecuteFunction(nullptr, {picker_api_});
    } else {
      LOG(ERROR) << "shields: picker failed: " << (e ? e->GetMessage().ToString() : "?");
    }
    context_->Exit();
  }

 private:
  bool Enter() {
    if (!context_ || !context_->IsValid() || !frame_ || !frame_->IsValid()) return false;
    return context_->Enter();
  }

  CefRefPtr<CefFrame> frame_;
  CefRefPtr<CefV8Context> context_;
  double policy_gen_;
  std::string custom_hash_;
  bool fingerprint_;
  CefRefPtr<CefV8Value> send_;
  CefRefPtr<CefV8Value> api_;
  CefRefPtr<CefV8Value> receive_;
  CefRefPtr<CefV8Value> picker_api_;
  CefRefPtr<CefV8Value> picker_;
  IMPLEMENT_REFCOUNTING(Agent);
};

std::map<std::string, CefRefPtr<Agent>>& Agents() {
  static std::map<std::string, CefRefPtr<Agent>> agents;
  return agents;
}

void InstallScriptletsAndAgent(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                               CefRefPtr<CefV8Context> context) {
  const std::string url = frame->GetURL().ToString();
  if (!IsHttpUrl(url)) return;
  CefRefPtr<CefV8Context> main_world = frame->GetV8Context();
  if (!main_world || !main_world->IsSame(context)) return;  // Not the page's world.
  Store& s = S();
  auto it = s.policies.find(browser->GetIdentifier());
  if (it == s.policies.end() || !it->second) return;  // Not a tab (find bar, popups...).
  const Policy& policy = *it->second;
  const std::string top = TopUrl(frame, context);
  const Level level = shields::EffectiveLevel(policy.global, policy.sites,
                                              shields::SiteKeyForUrl(top), policy.is_private);
  const bool fingerprint = FingerprintOn(policy, top);
  if (level == Level::kOff) {
    // No agent here; still tell the browser which data this was decided
    // with (it corrects a decision made with stale settings).
    CefRefPtr<CefProcessMessage> m = CefProcessMessage::Create(kShieldsAgentMessage);
    m->GetArgumentList()->SetString(0, R"({"t":"hello","off":true})");
    m->GetArgumentList()->SetDouble(1, s.payload_gen);
    m->GetArgumentList()->SetDouble(2, policy.gen);
    m->GetArgumentList()->SetString(3, ShieldsTextHash(policy.custom_scriptlets));
    m->GetArgumentList()->SetBool(4, fingerprint);
    frame->SendProcessMessage(PID_BROWSER, m);
    return;
  }

  // Scriptlets first: before the agent, before any page script.
  // One script per engine: each carries its own copy of the helpers it
  // needs, which must not collide in one scope.
  BuildEngines();
  if (s.standard) RunScript(context, s.standard->Scriptlets(url), "veyra://shields-scriptlets");
  if (level == Level::kAggressive) {
    if (const shields::Engine* aggressive = AggressiveEngine()) {
      RunScript(context, aggressive->Scriptlets(url), "veyra://shields-scriptlets-aggressive");
    }
  }
  if (const shields::Engine* custom = CustomEngine(policy.custom_scriptlets)) {
    RunScript(context, custom->Scriptlets(url), "veyra://shields-scriptlets-custom");
  }
#if VEYRA_TEST_HOOKS
  // Without the query: private-window test URLs carry a token the offline
  // self-test (TST-004) must not find in the log.
  LOG(WARNING) << "SHIELDSTEST renderer " << url.substr(0, url.find_first_of("?#"))
               << " policy gen=" << policy.gen
               << " custom=" << policy.custom_scriptlets.size() << " payload gen=" << s.payload_gen;
#endif

  const std::string id = frame->GetIdentifier().ToString();
  auto& agents = Agents();
  if (auto old = agents.find(id); old != agents.end()) {
    old->second->Detach();
    agents.erase(old);
  }
  CefRefPtr<Agent> agent = new Agent(frame, context, policy.gen, ShieldsTextHash(policy.custom_scriptlets), fingerprint);
  if (agent->Install()) {
    agents[id] = agent;
  } else {
    agent->Detach();
  }
}

}  // namespace

void AppendShieldsChildSwitches(CefRefPtr<CefCommandLine> command_line) {
  if (!command_line) return;
  if (command_line->GetSwitchValue("type").ToString() != "renderer") return;
  if (shields::ShieldsService::Get().renderer_gpc()) command_line->AppendSwitch(kGpcSwitch);
}

void ShieldsBrowserCreated(CefRefPtr<CefBrowser> browser,
                           CefRefPtr<CefDictionaryValue> extra_info) {
  if (!browser || !extra_info) return;
  if (extra_info->GetType(kShieldsPolicyKey) == VTYPE_DICTIONARY) {
    SetPolicy(browser->GetIdentifier(), ParsePolicy(extra_info->GetDictionary(kShieldsPolicyKey)));
  }
  if (extra_info->GetType(kShieldsPayloadKey) == VTYPE_BINARY &&
      extra_info->GetType(kShieldsPayloadGenKey) == VTYPE_DOUBLE) {
    SetPayload(extra_info->GetDouble(kShieldsPayloadGenKey), extra_info->GetBinary(kShieldsPayloadKey));
  }
}

void ShieldsBrowserDestroyed(CefRefPtr<CefBrowser> browser) {
  if (browser) S().policies.erase(browser->GetIdentifier());
}

void InstallShieldsRendererHooks(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                                 CefRefPtr<CefV8Context> context) {
  if (!browser || !frame || !context) return;
  static const bool gpc = CefCommandLine::GetGlobalCommandLine()->HasSwitch(kGpcSwitch);
  if (gpc && IsWebFrameUrl(frame->GetURL().ToString())) {
    CefRefPtr<CefV8Value> result;
    CefRefPtr<CefV8Exception> exception;
    context->Eval(kGpcScript, CefString(), 0, result, exception);
  }
  InstallScriptletsAndAgent(browser, frame, context);
}

void ReleaseShieldsRendererHooks(CefRefPtr<CefFrame> frame, CefRefPtr<CefV8Context> context) {
  if (!frame) return;
  auto& agents = Agents();
  auto it = agents.find(frame->GetIdentifier().ToString());
  if (it == agents.end() || !it->second->IsFor(context)) return;
  it->second->Detach();
  agents.erase(it);
}

bool HandleShieldsRendererMessage(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                                  CefRefPtr<CefProcessMessage> message) {
  const std::string name = message->GetName().ToString();
  CefRefPtr<CefListValue> args = message->GetArgumentList();
  if (name == kShieldsPolicyMessage) {
    if (browser && args->GetSize() >= 1 && args->GetType(0) == VTYPE_DICTIONARY) {
      SetPolicy(browser->GetIdentifier(), ParsePolicy(args->GetDictionary(0)));
    }
    return true;
  }
  if (name == kShieldsPayloadMessage) {
    if (args->GetSize() >= 2 && args->GetType(0) == VTYPE_DOUBLE && args->GetType(1) == VTYPE_BINARY) {
      SetPayload(args->GetDouble(0), args->GetBinary(1));
    }
    return true;
  }
  if (name == kShieldsAgentMessage || name == kShieldsPickerMessage) {
    if (!frame) return true;
    auto it = Agents().find(frame->GetIdentifier().ToString());
    if (it == Agents().end()) return true;
    if (name == kShieldsPickerMessage) {
      it->second->StartPicker();
    } else if (args->GetSize() >= 1 && args->GetType(0) == VTYPE_STRING) {
      it->second->Receive(args->GetString(0).ToString());
    }
    return true;
  }
  return false;
}

std::string ShieldsTopUrl(CefRefPtr<CefFrame> frame, CefRefPtr<CefV8Context> context) {
  if (!frame) return {};
  if (frame->IsMain()) return frame->GetURL().ToString();
  if (!context) return {};
  CefRefPtr<CefV8Value> v;
  CefRefPtr<CefV8Exception> e;
  if (context->Eval("(() => { try { const a = location.ancestorOrigins; return a.length ? a[a.length - 1] : ''; } catch (e) { return ''; } })()",
                    CefString(), 0, v, e) &&
      v && v->IsString()) {
    return v->GetStringValue().ToString() + "/";
  }
  return {};
}

bool ShieldsFingerprintKey(int browser_id, const std::string& top_url, std::string* key_hex) {
  const std::shared_ptr<const Policy> policy = PolicyFor(browser_id);
  if (!policy || !FingerprintOn(*policy, top_url)) return false;
  if (key_hex) *key_hex = policy->fp_key;
  return true;
}

}  // namespace veyra
