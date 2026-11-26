// Server-Sent Events parsing for GET /v1/events (docs/SYNC_PROTOCOL.md 10): feed body chunks, get
// complete events. Comments (": ping") count as keep-alives. No CEF dependency.

#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace veyra::sync {

struct SseEvent {
  std::string name;  // "hello", "change", "pairing", "devices", "keys", "revoked", ...
  std::string data;  // JSON text
};

class SseParser {
 public:
  // Returns the events completed by |chunk|. |*keepalive| is set when a comment line arrived.
  std::vector<SseEvent> Feed(std::string_view chunk, bool* keepalive = nullptr);

 private:
  std::string buffer_;
  std::string name_;
  std::string data_;
};

// Event payloads (JSON). False if the data does not parse.
bool ParseHelloEvent(std::string_view json, std::map<std::string, uint64_t>* heads);
bool ParseChangeEvent(std::string_view json, std::string* collection, uint64_t* seq);
bool ParsePairingEvent(std::string_view json, std::string* pairing_id, std::string* state);

}  // namespace veyra::sync
