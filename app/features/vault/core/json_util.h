// Small JSON helpers for the Vault's own local records (outbox intents, transfer records in index.db): a flat
// object builder and typed getters over app/services/update/json.h. That parser caps strings at 64 KiB and arrays
// at 1024 entries, so large payloads (note text, chunk checksums) travel next to the JSON as a "blob":
// Pack(json, blob) = json + '\n' + blob (the JSON itself never contains a raw newline). No CEF.

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "app/services/update/json.h"

namespace veyra::vault::jsonu {

class Obj {
 public:
  Obj& S(std::string_view key, std::string_view v);
  Obj& I(std::string_view key, int64_t v);
  Obj& U(std::string_view key, uint64_t v) { return I(key, static_cast<int64_t>(v)); }
  Obj& B(std::string_view key, bool v);
  Obj& A(std::string_view key, const std::vector<std::string>& v);
  std::string Str() const { return "{" + body_ + "}"; }

 private:
  void Key(std::string_view key);
  std::string body_;
};

std::string Pack(const std::string& json, std::string_view blob);
// Splits a packed value; |blob| is empty when there is none.
void Unpack(std::string_view packed, std::string* json, std::string* blob);

std::optional<update::json::Value> Parse(std::string_view json);
std::string GetS(const update::json::Value& v, std::string_view key);
int64_t GetI(const update::json::Value& v, std::string_view key);
bool GetB(const update::json::Value& v, std::string_view key);
std::vector<std::string> GetA(const update::json::Value& v, std::string_view key);

}  // namespace veyra::vault::jsonu
