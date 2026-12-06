// The scriptlet rules the browser hands to renderer processes (SHLD-006).
// No CEF dependency (unit tested: tests/unit/shields_scriptlet_payload_test.cc).
//
// Scriptlet rules ("##+js(...)") must run before any page script, so the
// renderer compiles them itself into a small adblock engine (renderer side:
// app/features/shields/shields_renderer.cc). The browser sends their text,
// grouped by level and trust, zstd-compressed: in each tab's CEF extra_info
// (delivered before the tab's first document in every renderer process of
// the tab) and in a process message when the lists change.
//
// Format (before compression): per section, 1 byte level (1 standard,
// 2 aggressive), 1 byte trusted (0/1), 4 bytes little-endian length, text.

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace veyra::shields {

struct ScriptletSection {
  uint8_t level = 1;  // 1 standard, 2 aggressive (filter_lists.h Level values)
  bool trusted = false;
  std::string text;
};

// zstd-compressed sections; "" when there is nothing to send.
std::string EncodeScriptletPayload(const std::vector<ScriptletSection>& sections);
// nullopt if |payload| is corrupt (or decompresses to more than 64 MB).
std::optional<std::vector<ScriptletSection>> DecodeScriptletPayload(std::string_view payload);

}  // namespace veyra::shields
