#include "app/features/agent/tools_util.h"

#include <cmath>
#include <ctime>

#include "app/features/agent/core/tool_json.h"
#include "include/cef_parser.h"

namespace veyra::agent::tools {

json::Value ValueOf(const BridgeResult& r) {
  if (!r.ok || r.json.empty()) return {};
  std::optional<json::Value> v = tooljson::Parse(r.json);
  return v ? std::move(*v) : json::Value();
}

ToolResult JsonResult(const json::Value& v) { return ToolResult::JsonText(json::Write(v)); }

CefRefPtr<CefDictionaryValue> ArgsFromJson(const std::string& json_text) { return DictFromJson(json_text); }

std::string FailureText(const std::string& what, const BridgeResult& r) {
  std::string msg = r.error.empty() ? std::string("error") : r.error;
  std::string hint;
  const auto starts = [&](const char* w) { return msg.rfind(w, 0) == 0; };
  if (starts("signed_out")) {
    hint = " Veyra Vault and Stash need the user's Veyra Sync account: ask the user to sign in to Sync in Veyra "
           "(Settings > Sync); the Vault uses the same account.";
  } else if (starts("unavailable")) {
    hint = " The user's sync server has no Vault.";
  } else if (starts("offline")) {
    hint = " The server is not reachable right now; try again later.";
  } else if (r.code == 404) {
    hint = " Check the id (list or search again for current ids).";
  } else if (r.code == 403 && starts("forbidden")) {
    hint = " Not available to agents.";
  } else if (r.code == 499) {
    hint = " The call was cancelled.";
  }
  if (!msg.empty() && msg.back() != '.') msg += ".";
  return what + " failed: " + msg + hint;
}

std::string IsoTime(double ms) {
  if (!(ms > 0) || !std::isfinite(ms)) return {};
  const std::time_t t = static_cast<std::time_t>(ms / 1000);
  std::tm tm{};
#if defined(_WIN32)
  if (gmtime_s(&tm, &t) != 0) return {};
#else
  if (!gmtime_r(&t, &tm)) return {};
#endif
  char buf[32];
  std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &tm);
  return buf;
}

bool TabFor(const std::shared_ptr<ToolCall>& call, TabInfo* tab) {
  std::string error;
  if (!call->ctx()->ResolveTab(*call, tab, &error)) {
    call->Fail(error.empty() ? std::string("No tab to act on: pass tab_id from list_tabs.") : error);
    return false;
  }
  return true;
}

const json::Value* Get(const json::Value& v, const char* key) { return v.is_object() ? v.Find(key) : nullptr; }

std::string GetString(const json::Value& v, const char* key) {
  const json::Value* x = Get(v, key);
  return x && x->is_string() ? x->string : std::string();
}

double GetNumber(const json::Value& v, const char* key, double fallback) {
  const json::Value* x = Get(v, key);
  return x && x->type == json::Value::Type::kNumber ? x->number : fallback;
}

bool GetBool(const json::Value& v, const char* key, bool fallback) {
  const json::Value* x = Get(v, key);
  return x && x->is_bool() ? x->boolean : fallback;
}

json::Value Pick(const json::Value& from, const std::vector<std::string>& keys) {
  json::Value out;
  out.type = json::Value::Type::kObject;
  for (const std::string& spec : keys) {
    const size_t colon = spec.find(':');
    const std::string src = spec.substr(0, colon);
    const std::string dst = colon == std::string::npos ? src : spec.substr(colon + 1);
    if (const json::Value* v = from.is_object() ? from.Find(src) : nullptr) out.object.emplace_back(dst, *v);
  }
  return out;
}

std::string ListText(const std::vector<std::string>& items, size_t max) {
  std::string out;
  for (size_t i = 0; i < items.size() && i < max; ++i) {
    if (i) out += ", ";
    out += items[i];
  }
  if (items.size() > max) out += " and " + std::to_string(items.size() - max) + " more";
  return out;
}

std::string IntArrayJson(const std::vector<int>& ids) {
  std::string out = "[";
  for (size_t i = 0; i < ids.size(); ++i) out += (i ? "," : "") + std::to_string(ids[i]);
  return out + "]";
}

std::string StringArrayJson(const std::vector<std::string>& items) {
  std::string out = "[";
  for (size_t i = 0; i < items.size(); ++i) out += (i ? "," : "") + json::Quote(items[i]);
  return out + "]";
}

void BridgeAll(const std::shared_ptr<ToolCall>& call, std::vector<std::pair<std::string, std::string>> requests,
               std::function<void(std::vector<BridgeResult>)> done) {
  struct State {
    std::vector<BridgeResult> results;
    size_t left = 0;
    std::function<void(std::vector<BridgeResult>)> done;
  };
  auto state = std::make_shared<State>();
  state->results.resize(requests.size());
  state->left = requests.size();
  state->done = std::move(done);
  if (requests.empty()) return state->done({});
  for (size_t i = 0; i < requests.size(); ++i) {
    call->Bridge(requests[i].first, ArgsFromJson(requests[i].second), [state, i](BridgeResult r) {
      state->results[i] = std::move(r);
      if (--state->left == 0) state->done(std::move(state->results));
    });
  }
}

std::string HostOf(const std::string& url) {
  size_t start = 0;
  if (url.rfind("https://", 0) == 0) {
    start = 8;
  } else if (url.rfind("http://", 0) == 0) {
    start = 7;
  } else {
    return {};
  }
  const size_t end = url.find_first_of("/?#", start);
  std::string host = url.substr(start, end == std::string::npos ? std::string::npos : end - start);
  if (const size_t at = host.rfind('@'); at != std::string::npos) host = host.substr(at + 1);
  if (!host.empty() && host.front() != '[') {
    if (const size_t colon = host.find(':'); colon != std::string::npos) host.resize(colon);
  }
  return host;
}

std::string CardName(const std::string& name) {
  std::string one;
  for (char c : name) one.push_back(c == '\n' || c == '\r' || c == '\t' ? ' ' : c);
  if (one.size() > 80) {
    json::TruncateUtf8(&one, 77);
    one += "...";
  }
  return "\"" + one + "\"";
}

}  // namespace veyra::agent::tools
