// Agent tools: Veyra's settings (get_settings, search_settings, set_setting). What an agent may see and change
// is the catalog in core/settings_catalog.* (no secrets, never the agent connector's own settings). Values come
// from the prefs or from the feature's own getter (only the catalog's field of that reply is used: a raw reply
// such as sync.status, which also carries recovery data, never reaches the agent). Changes go through the same
// bridge command the Settings page uses, so the feature validates them exactly as for the page.

#include <map>
#include <set>
#include <string>
#include <variant>

#include "app/features/agent/agent_tool.h"
#include "app/features/agent/core/settings_catalog.h"
#include "app/features/agent/core/tool_json.h"
#include "app/features/agent/tools_util.h"
#include "app/features/feature.h"
#include "app/features/sync/collections/core/settings_sync.h"
#include "app/services/prefs/prefs.h"

namespace veyra::agent {
namespace {

using json::Value;
namespace sc = settings_catalog;

#if defined(__APPLE__)
constexpr char kPlatform[] = "mac";
#else
constexpr char kPlatform[] = "windows";
#endif

bool OnThisPlatform(const sc::Def& d) { return d.platform.empty() || d.platform == kPlatform; }

Value Make(Value::Type t) {
  Value v;
  v.type = t;
  return v;
}
Value Str(std::string s) {
  Value v = Make(Value::Type::kString);
  v.string = std::move(s);
  return v;
}
Value Int(int64_t n) {
  Value v = Make(Value::Type::kNumber);
  v.number = static_cast<double>(n);
  v.integer = n;
  return v;
}
Value Bool(bool b) {
  Value v = Make(Value::Type::kBool);
  v.boolean = b;
  return v;
}

Value FromPref(const prefs::Prefs& p, const std::string& key) {
  const prefs::Value* v = p.Find(key);
  if (!v) v = p.Default(key);
  if (!v) return {};
  if (const bool* b = std::get_if<bool>(v)) return Bool(*b);
  if (const int64_t* i = std::get_if<int64_t>(v)) return Int(*i);
  return Str(std::get<std::string>(*v));
}

bool Synced(const sc::Def& d) { return d.pref.empty() ? d.synced_explicit : sync::IsSyncedSettingKey(d.pref); }

const char* TypeName(sc::Type t) {
  switch (t) {
    case sc::Type::kBool: return "boolean";
    case sc::Type::kInt: return "integer";
    case sc::Type::kChoice: return "choice";
    case sc::Type::kText: return "text";
    case sc::Type::kList: return "list";
  }
  return "text";
}

// One setting as the tools show it.
Value View(const sc::Def& d, const Value& value, const std::string& unavailable) {
  Value v = Make(Value::Type::kObject);
  auto add = [&](const char* k, Value x) { v.object.emplace_back(k, std::move(x)); };
  add("key", Str(d.key));
  const sc::Section* s = sc::FindSection(d.section);
  add("section", Str(s ? s->title : d.section));
  add("label", Str(d.label));
  add("description", Str(d.description));
  add("type", Str(TypeName(d.type)));
  if (unavailable.empty()) {
    add("value", value);
  } else {
    add("value", Value());
    add("unavailable", Str(unavailable));
  }
  if (!d.choices.empty()) {
    Value c = Make(Value::Type::kArray);
    for (const std::string& x : d.choices) c.array.push_back(Str(x));
    add("allowed", std::move(c));
  } else if (!d.int_choices.empty()) {
    Value c = Make(Value::Type::kArray);
    for (int64_t x : d.int_choices) c.array.push_back(Int(x));
    add("allowed", std::move(c));
  } else if (d.type == sc::Type::kInt) {
    add("min", Int(d.min));
    add("max", Int(d.max));
  } else if (d.type == sc::Type::kText && d.max_length) {
    add("max_length", Int(static_cast<int64_t>(d.max_length)));
  }
  add("synced", Bool(Synced(d)));
  if (d.writer == sc::Writer::kNone) add("read_only", Str(d.read_only.empty() ? "Read only." : d.read_only));
  return v;
}

// Current values of |defs|: prefs directly, getter-backed ones with one call per getter (in parallel).
// |done(values, unavailable)| by index of |defs|.
void ReadValues(const std::shared_ptr<ToolCall>& call, std::vector<const sc::Def*> defs,
                std::function<void(std::vector<Value>, std::vector<std::string>)> done) {
  std::vector<Value> values(defs.size());
  std::vector<std::string> unavailable(defs.size());
  std::vector<std::string> getters;
  std::map<std::string, size_t> getter_index;
  prefs::Prefs& prefs = call->ctx()->host().Prefs();
  for (size_t i = 0; i < defs.size(); ++i) {
    if (!defs[i]->pref.empty()) {
      values[i] = FromPref(prefs, defs[i]->pref);
    } else if (!defs[i]->getter.empty() && !getter_index.count(defs[i]->getter)) {
      getter_index[defs[i]->getter] = getters.size();
      getters.push_back(defs[i]->getter);
    }
  }
  std::vector<std::pair<std::string, std::string>> asks;
  for (const std::string& g : getters) asks.emplace_back(g, "{}");
  tools::BridgeAll(call, std::move(asks),
                   [defs, values = std::move(values), unavailable = std::move(unavailable), getter_index,
                    done](std::vector<BridgeResult> results) mutable {
                     std::vector<std::optional<Value>> replies(results.size());
                     for (size_t g = 0; g < results.size(); ++g) {
                       if (results[g].ok) replies[g] = tooljson::Parse(results[g].json);
                     }
                     for (size_t i = 0; i < defs.size(); ++i) {
                       if (!defs[i]->pref.empty() || defs[i]->getter.empty()) continue;
                       const size_t g = getter_index.at(defs[i]->getter);
                       if (!replies[g]) {
                         unavailable[i] = results[g].error.empty() ? "unavailable" : results[g].error;
                         continue;
                       }
                       values[i] = sc::ReadFromReply(*defs[i], *replies[g]);
                     }
                     done(std::move(values), std::move(unavailable));
                   });
}

void ReplyViews(const std::shared_ptr<ToolCall>& call, std::vector<const sc::Def*> defs, Value extra = {}) {
  ReadValues(call, defs, [call, defs, extra](std::vector<Value> values, std::vector<std::string> unavailable) {
    Value list = Make(Value::Type::kArray);
    for (size_t i = 0; i < defs.size(); ++i) list.array.push_back(View(*defs[i], values[i], unavailable[i]));
    Value out = extra.is_object() ? extra : Make(Value::Type::kObject);
    out.object.emplace_back("settings", std::move(list));
    call->Reply(tools::JsonResult(out));
  });
}

// The "value" argument as a json::Value.
Value ValueArg(const ToolCall& call) {
  std::optional<Value> args = tooljson::Parse(ToJsonText(call.args()));
  if (args && args->is_object()) {
    if (const Value* v = args->Find("value")) return *v;
  }
  return {};
}

// The def a set_setting call names, or the reason it cannot be set.
const sc::Def* SettableDef(const ToolCall& call, std::string* error) {
  const std::string key = call.String("key");
  const sc::Def* d = sc::Find(key);
  if (!d || !OnThisPlatform(*d)) {
    std::string hint;
    for (const sc::Def* m : sc::Search(key, 3)) hint += (hint.empty() ? "" : ", ") + m->key;
    *error = "Unknown setting \"" + key + "\"." + (hint.empty() ? "" : " Did you mean: " + hint + "?") +
             " Use search_settings to find keys.";
    return nullptr;
  }
  if (d->writer == sc::Writer::kNone) {
    *error = d->label + " cannot be changed by an agent. " + d->read_only;
    return nullptr;
  }
  *error = sc::Validate(*d, ValueArg(call));
  return error->empty() ? d : nullptr;
}

ApprovalAsk SetAsk(const sc::Def& d, const Value& value, const std::string& current) {
  const sc::Section* s = sc::FindSection(d.section);
  ApprovalAsk ask;
  ask.title = "Change a setting";
  ask.detail = (s ? s->title + " > " : std::string()) + d.label + ": " +
               (current.empty() ? std::string() : current + " -> ") + sc::Display(value) + ".";
  if (sc::IsWeaker(d, value)) ask.detail += " This turns a protection down.";
  if (Synced(d)) ask.detail += " Synced to the user's other devices.";
  return ask;
}

void RegisterSettingsTools(ToolRegistry& r) {
  std::string sections = "[";
  for (const sc::Section& s : sc::Sections()) sections += (sections.size() > 1 ? "," : "") + json::Quote(s.id);
  sections += "]";

  r.Add({
      .name = "get_settings",
      .title = "Get Veyra settings",
      .description =
          "Veyra's user-facing settings with their current values. Each: key (use it with set_setting), section, "
          "label, description, type (boolean | integer | choice | text | list), value, allowed values (or min/max), "
          "synced (true: the value follows the user's Sync account to their other devices), read_only (why, and "
          "where the user changes it) when an agent cannot change it. Filter by section and/or keys; without "
          "filters: every setting (long; prefer search_settings).",
      .input_schema = std::string(R"({"type":"object","properties":{"section":{"type":"string","enum":)") + sections +
                      R"(},"keys":{"type":"array","items":{"type":"string","minLength":1,"maxLength":128},"maxItems":100}}})",
      .risk = Risk::kRead,
      .group = "settings",
      .run =
          [](std::shared_ptr<ToolCall> call) {
            const std::string section = call->String("section");
            const std::vector<std::string> keys = call->StringList("keys");
            std::vector<const sc::Def*> defs;
            std::vector<std::string> unknown;
            if (!keys.empty()) {
              for (const std::string& k : keys) {
                const sc::Def* d = sc::Find(k);
                if (d && OnThisPlatform(*d) && (section.empty() || d->section == section)) {
                  defs.push_back(d);
                } else {
                  unknown.push_back(k);
                }
              }
            } else {
              for (const sc::Def& d : sc::All()) {
                if (OnThisPlatform(d) && (section.empty() || d.section == section)) defs.push_back(&d);
              }
            }
            Value extra = Make(Value::Type::kObject);
            if (!unknown.empty()) {
              Value u = Make(Value::Type::kArray);
              for (const std::string& k : unknown) u.array.push_back(Str(k));
              extra.object.emplace_back("unknown_keys", std::move(u));
            }
            ReplyViews(call, std::move(defs), std::move(extra));
          },
      .idempotent = true,
  });

  r.Add({
      .name = "search_settings",
      .title = "Search Veyra settings",
      .description = "Finds settings by words (\"dark mode\", \"tracking\", \"sleep tabs\", \"download folder\"), best "
                     "match first, with their current values (same fields as get_settings).",
      .input_schema = R"({"type":"object","properties":{"query":{"type":"string","minLength":1,"maxLength":200},
          "limit":{"type":"integer","minimum":1,"maximum":50,"description":"Default 10."}},"required":["query"]})",
      .risk = Risk::kRead,
      .group = "settings",
      .run =
          [](std::shared_ptr<ToolCall> call) {
            std::vector<const sc::Def*> defs;
            for (const sc::Def* d : sc::Search(call->String("query"), 200)) {
              if (OnThisPlatform(*d)) defs.push_back(d);
              if (defs.size() >= static_cast<size_t>(call->Int("limit", 10))) break;
            }
            ReplyViews(call, std::move(defs));
          },
      .idempotent = true,
  });

  r.Add({
      .name = "set_setting",
      .title = "Change a Veyra setting",
      .description =
          "Changes one setting (key from get_settings / search_settings) to value (boolean, integer or string as "
          "its type says; one of its allowed values). Checked exactly like the Settings page. The user approves "
          "first. Returns the old and new value.",
      .input_schema = R"({"type":"object","properties":{"key":{"type":"string","minLength":1,"maxLength":128},
          "value":{"type":["boolean","integer","string"],"maxLength":4096}},"required":["key","value"]})",
      .risk = Risk::kSensitive,
      .group = "settings",
      // A call that will be refused (unknown key, read-only, bad value) fails in run without asking the user.
      .risk_of =
          [](const ToolCall& c) {
            std::string error;
            return SettableDef(c, &error) ? Risk::kSensitive : Risk::kRead;
          },
      .describe =
          [](const ToolCall& c) {
            std::string error;
            const sc::Def* d = SettableDef(c, &error);
            if (!d) return ApprovalAsk{"Change a setting", c.String("key") + " (will be refused: " + error + ")"};
            return SetAsk(*d, ValueArg(c), {});
          },
      // The card shows the current value too.
      .prepare =
          [](std::shared_ptr<ToolCall> call, std::function<void(ApprovalAsk)> ready) {
            std::string error;
            const sc::Def* d = SettableDef(*call, &error);
            if (!d) return ready(ApprovalAsk{});
            ReadValues(call, {d}, [d, call, ready](std::vector<Value> v, std::vector<std::string> unavailable) {
              ready(SetAsk(*d, ValueArg(*call), unavailable.front().empty() ? sc::Display(v.front()) : ""));
            });
          },
      .run =
          [](std::shared_ptr<ToolCall> call) {
            std::string error;
            const sc::Def* d = SettableDef(*call, &error);
            if (!d) return call->Fail(error);
            const Value value = ValueArg(*call);
            ReadValues(call, {d}, [call, d, value](std::vector<Value> old, std::vector<std::string>) {
              call->Bridge(d->setter, DictFromJson(sc::SetterArgs(*d, value)), [call, d, value, old](BridgeResult res) {
                if (!res.ok) return tools::FailWith(call, "Changing " + d->label, res);
                Value out = Make(Value::Type::kObject);
                out.object.emplace_back("key", Str(d->key));
                out.object.emplace_back("old_value", old.front());
                out.object.emplace_back("value", value);
                out.object.emplace_back("synced", Bool(Synced(*d)));
                if (sc::IsWeaker(*d, value)) out.object.emplace_back("note", Str("This lowered a protection."));
                call->Reply(tools::JsonResult(out));
              });
            });
          },
      .idempotent = true,
  });
}

VEYRA_AGENT_TOOLS(180, RegisterSettingsTools);

}  // namespace
}  // namespace veyra::agent
