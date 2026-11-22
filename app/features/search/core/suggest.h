// Remote search suggestions (OMN-003, OMN-007, INC-005): when a request may be
// sent, how its URL is built, and how the engine's reply is read. Pure C++
// (no CEF): unit tested in tests/unit/search_suggest_test.cc. The fetch itself
// (CefURLRequest, debounce, cancel) is app/features/search/suggest_fetcher.h.
//
// Privacy rules (docs/NETWORK_ENDPOINTS.md R4):
//  - Nothing is sent unless suggestions are enabled for the window kind
//    (search.suggest for normal windows, search.suggestPrivate for private
//    windows: off by default, INC-005) and the engine has a suggestion URL.
//  - Text that is a navigation (a URL, a host, localhost, an IP, ...) is never
//    sent: typed addresses, intranet names included, stay on the device. Nor
//    is a calculation starting with "=" (answered locally, OMN-010).
//  - Requests carry no cookies or stored credentials and skip the HTTP cache
//    (the fetcher's request flags).

#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace veyra::search {

inline constexpr size_t kMaxSuggestQueryBytes = 256;
inline constexpr size_t kMaxSuggestBodyBytes = 64 * 1024;
inline constexpr size_t kMaxSuggestions = 6;
inline constexpr size_t kMaxSuggestionBytes = 256;
// Wait for a pause in typing before asking the engine (each keystroke
// restarts the wait and cancels the request in flight).
inline constexpr int kSuggestDebounceMs = 150;
inline constexpr int kSuggestTimeoutMs = 3000;

enum class SuggestGate {
  kAllowed,
  kDisabled,     // search.suggest off (normal window).
  kPrivate,      // Private window and search.suggestPrivate off.
  kNoEndpoint,   // The engine has no suggestion URL.
  kEmpty,        // Blank text.
  kTooLong,      // More than kMaxSuggestQueryBytes.
  kNavigation,   // Looks like a URL or host: never sent.
  kLocal,        // "=2^10": a quick answer computed on the device (OMN-010).
};

// "allowed", "disabled", "private", ... (bridge replies, logs).
const char* SuggestGateName(SuggestGate gate);

struct SuggestContext {
  bool enabled = true;          // search.suggest
  bool private_enabled = false; // search.suggestPrivate
  bool is_private = false;      // The asking window is private.
  std::string suggest_template; // The engine's suggestion URL ("" = none).
};

// May |query| (already without a keyword) be sent? URL-like queries are
// held back in keyword mode too ("yt localhost:3000").
SuggestGate CheckSuggest(std::string_view query, const SuggestContext& context);

// The request URL: the template with "{q}"/"%s" replaced by the encoded,
// trimmed query. Empty if the template is not a valid search template.
std::string BuildSuggestUrl(std::string_view suggest_template, std::string_view query);

// Reads an OpenSearch suggestions reply: a JSON array whose second element
// is an array of strings (["cats", ["cats videos", "cat facts"], ...]).
// Returns at most kMaxSuggestions distinct suggestions (case-insensitive),
// each non-empty, at most kMaxSuggestionBytes of valid UTF-8 without
// control characters, and not equal to |query|. Malformed JSON: empty.
std::vector<std::string> ParseSuggestResponse(std::string_view body, std::string_view query);

}  // namespace veyra::search
