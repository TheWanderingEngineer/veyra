// Small helpers shared by the Veyra-feature tool groups (tools_bookmarks.cc ... tools_other.cc). Not part of the
// tool contract (agent_tool.h); UI thread only.

#pragma once

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "app/features/agent/agent_tool.h"
#include "app/features/agent/core/json_write.h"

namespace veyra::agent::tools {

// The bridge reply as a json::Value (tooljson reader: no size limits beyond the reply's). Null value if not JSON.
json::Value ValueOf(const BridgeResult& r);
// A tool result from a json::Value (JSON text + structuredContent for objects).
ToolResult JsonResult(const json::Value& v);
// Arguments for a bridge command from JSON text ("{\"id\":1}").
CefRefPtr<CefDictionaryValue> ArgsFromJson(const std::string& json_text);

// The failure as a sentence for the agent: "<what> failed: <message>." plus a hint for common reasons
// (Vault signed out, offline, unknown id).
std::string FailureText(const std::string& what, const BridgeResult& r);
inline void FailWith(const std::shared_ptr<ToolCall>& call, const std::string& what, const BridgeResult& r) {
  call->Fail(FailureText(what, r));
}

// ms since the epoch -> "2026-12-11T09:30:00Z" ("" for 0).
std::string IsoTime(double ms);

// The tab a page-scoped tool acts on: |tab_id| if given, else the agent's working tab (ResolveTab). False after
// replying with the error.
bool TabFor(const std::shared_ptr<ToolCall>& call, TabInfo* tab);

// json helpers
const json::Value* Get(const json::Value& v, const char* key);
std::string GetString(const json::Value& v, const char* key);
double GetNumber(const json::Value& v, const char* key, double fallback = 0);
bool GetBool(const json::Value& v, const char* key, bool fallback = false);
// Copies |keys| of |from| (when present) into a new object; renames with "from:to".
json::Value Pick(const json::Value& from, const std::vector<std::string>& keys);

// "a, b, c" of up to |max| items and "and N more".
std::string ListText(const std::vector<std::string>& items, size_t max = 5);

// A JSON array of ints from a tool argument list.
std::string IntArrayJson(const std::vector<int>& ids);
std::string StringArrayJson(const std::vector<std::string>& items);

}  // namespace veyra::agent::tools
