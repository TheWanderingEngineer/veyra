// One HTTPS request to the AI translation provider (TRN-002 engine 2; what is sent: core/ai_prompt.h). Through
// Chromium's network stack on the global request context, without cookies, stored credentials or HTTP cache;
// redirects are refused. The API key travels only in its header (x-api-key / Authorization), never in a URL, a
// log line or an error message. A request that takes longer than |timeout_ms| is cancelled. UI thread.
//
// Covers: TRN-002 (AI provider engine), TRN-010 (never called for private windows: translate_feature.cc)

#pragma once

#include <functional>
#include <string>

#include "app/features/translate/core/ai_prompt.h"

namespace veyra {

// |status| 0 and |error| set when the request did not complete (network, timeout).
using AiDone = std::function<void(int status, std::string body, std::string error)>;

void AiFetch(const translate::AiRequest& request, const std::pair<std::string, std::string>& auth, int timeout_ms,
             AiDone done);

}  // namespace veyra
