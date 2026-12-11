// A JSON reader for Veyra's own data that agent tools edit or reshape (workspace documents, settings replies).
// The update manifest reader (app/services/update/json.h) is deliberately small (256 members, 64 KB strings,
// depth 8); a Kanban board has up to 5000 cards and a Pomodoro document carries a sound file, so the tools use
// this one: the same Value type, RFC 8259, depth up to 64, sizes bounded only by the input (callers pass at most
// the 9 MiB a workspace bridge reply can be). Duplicate keys: the last one wins (like JSON.parse). CEF-free; unit
// tested in tests/unit/agent_tools_test.cc.

#pragma once

#include <optional>
#include <string>
#include <string_view>

#include "app/features/agent/core/json_write.h"

namespace veyra::agent::tooljson {

std::optional<json::Value> Parse(std::string_view text, std::string* error = nullptr);

}  // namespace veyra::agent::tooljson
