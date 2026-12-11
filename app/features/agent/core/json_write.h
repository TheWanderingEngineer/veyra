// JSON output for the agent connector (CEF-free): serializes the strict parser's values
// (app/services/update/json.h) and builds small objects by hand.

#pragma once

#include <string>
#include <string_view>

#include "app/services/update/json.h"

namespace veyra::agent::json {

using Value = update::json::Value;
using update::json::Parse;
using update::json::Quote;

// Compact JSON text of |v| (numbers: integers exactly, others with up to 17 significant digits; NaN/Inf as null).
std::string Write(const Value& v);

// Cuts |s| to at most |max_bytes| bytes without splitting a UTF-8 sequence. True if it was cut.
bool TruncateUtf8(std::string* s, size_t max_bytes);

}  // namespace veyra::agent::json
