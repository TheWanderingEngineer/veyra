// The AI translation engine's requests and answers (TRN-002 engine 2): what Veyra sends to Anthropic's Messages
// API or to an OpenAI-compatible chat-completions endpoint (OpenAI, a local Ollama / llama.cpp / LM Studio
// server, ...), and how it reads the answers. CEF-free, unit tested (tests/unit/translate_ai_test.cc); the HTTP
// itself is app/features/translate/ai_client.cc.
//
// Quality: the model always gets context. A selection is sent with the whole sentence it sits in and the
// model returns the sentence's translation, the selected words' meaning in that sentence and up to two
// alternatives. Page text is sent as neighbouring paragraphs of one page in one request, so terms stay consistent.
// The prompts ask for a natural, faithful translation by a skilled native translator: nothing added, left out or
// explained; names, numbers, formatting and inline tags kept.
//
// Strict output: Anthropic requests use structured outputs (output_config.format, a JSON schema); OpenAI-compatible
// ones ask for a JSON object (response_format json_object, which local servers support) and the parser accepts
// only an object of the right shape (code fences tolerated). A wrong number of segments, a missing field, a
// refusal or a cut-off answer is an error: the caller falls back to the local engine.
//
// The API key is never part of these strings: the HTTP layer adds it as a header (AuthHeader).
//
// Covers: TRN-002 (LLM provider engine), TRN-006 (contextual selection translation)

#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "app/features/translate/core/translate_config.h"

namespace veyra::translate {

struct AiRequest {
  std::string url;
  std::vector<std::pair<std::string, std::string>> headers;  // without the key
  std::string body;
  bool remote = true;  // leaves this computer (false for a loopback OpenAI-compatible server)
};

struct SelectionInput {
  std::string from;       // language codes
  std::string to;
  std::string sentence;   // the sentence (or paragraph part) around the selection
  std::string selection;  // the selected words; equal to |sentence| for a long selection
};

struct SelectionResult {
  std::string translation;                // the whole sentence
  std::string meaning;                    // the selection's meaning in this sentence ("" for a whole sentence)
  std::vector<std::string> alternatives;  // at most 2
  std::string dictionary;                 // the dictionary headword (base form) in this sense; may be ""
  std::string pos;                        // its part of speech ("noun", "verb"...), "" if unknown
};

inline constexpr char kAnthropicUrl[] = "https://api.anthropic.com/v1/messages";
inline constexpr char kAnthropicVersion[] = "2026-10-21";
inline constexpr size_t kMaxSegmentsPerRequest = 40;
inline constexpr size_t kMaxRequestTextBytes = 24 * 1024;

// The provider is usable with this config (and a key, except for a loopback server, which may need none).
bool AiConfigured(const Config& config, bool has_key);

AiRequest BuildSelectionRequest(const Config& config, const SelectionInput& input);
// |segments| are HTML fragments (text with inline <span id="N">...</span> placeholders); |title| the page title
// (context only).
AiRequest BuildSegmentsRequest(const Config& config, std::string_view from, std::string_view to,
                               const std::vector<std::string>& segments, std::string_view title);

// The header carrying the key: x-api-key (Anthropic) or Authorization: Bearer (OpenAI-compatible).
std::pair<std::string, std::string> AuthHeader(const Config& config, std::string_view key);

// Reads an HTTP answer. nullopt and |error| (a short message for the user, never echoing the request) on failure.
std::optional<SelectionResult> ParseSelectionResponse(const Config& config, int status, std::string_view body,
                                                      std::string* error);
std::optional<std::vector<std::string>> ParseSegmentsResponse(const Config& config, int status, std::string_view body,
                                                              size_t expected, std::string* error);

// The text of the answer (Anthropic: the text blocks; OpenAI: choices[0].message.content), for tests.
std::optional<std::string> ExtractAnswerText(const Config& config, std::string_view body, std::string* error);

}  // namespace veyra::translate
