#include "app/services/shields/engine.h"

#include "app/services/shields/shields_ffi.h"

namespace veyra::shields {
namespace {

VeyraShieldsStr Str(std::string_view s) {
  return VeyraShieldsStr{reinterpret_cast<const uint8_t*>(s.data()), s.size()};
}

// Takes ownership of a Rust buffer and returns its content.
std::string Take(VeyraShieldsBytes bytes) {
  std::string out;
  if (bytes.data && bytes.len) {
    out.assign(reinterpret_cast<const char*>(bytes.data), bytes.len);
  }
  veyra_shields_bytes_free(bytes);
  return out;
}

}  // namespace

Engine::~Engine() {
  veyra_shields_engine_free(raw_);
}

// static
std::unique_ptr<Engine> Engine::FromLists(
    const std::vector<std::string_view>& lists) {
  std::vector<VeyraShieldsStr> strs;
  strs.reserve(lists.size());
  for (std::string_view list : lists) strs.push_back(Str(list));
  VeyraShieldsEngine* raw =
      veyra_shields_engine_from_lists(strs.empty() ? nullptr : strs.data(), strs.size());
  if (!raw) return nullptr;
  return std::unique_ptr<Engine>(new Engine(raw));
}

// static
std::unique_ptr<Engine> Engine::Deserialize(std::string_view bytes) {
  VeyraShieldsEngine* raw = veyra_shields_engine_deserialize(
      reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size());
  if (!raw) return nullptr;
  return std::unique_ptr<Engine>(new Engine(raw));
}

std::string Engine::Serialize() const {
  VeyraShieldsBytes out{};
  if (!veyra_shields_engine_serialize(raw_, &out)) {
    veyra_shields_bytes_free(out);
    return {};
  }
  return Take(out);
}

MatchResult Engine::Check(std::string_view url, std::string_view source_url,
                          std::string_view type, bool want_redirect) const {
  VeyraShieldsBytes redirect{};
  const VeyraShieldsMatch m = veyra_shields_check(
      raw_, Str(url), Str(source_url), Str(type), want_redirect ? &redirect : nullptr);
  MatchResult r;
  r.valid = m.valid;
  r.matched = m.matched;
  r.block = m.block;
  r.exception = m.exception;
  r.important = m.important;
  r.third_party = m.third_party;
  if (want_redirect) {
    r.redirect = Take(redirect);
    if (!m.redirect) r.redirect.clear();
  }
  return r;
}

CosmeticResult Engine::Cosmetic(std::string_view url) const {
  VeyraShieldsBytes selectors{};
  VeyraShieldsBytes script{};
  CosmeticResult r;
  r.generichide = veyra_shields_cosmetic(raw_, Str(url), &selectors, &script);
  const std::string joined = Take(selectors);
  r.script = Take(script);
  size_t pos = 0;
  while (pos < joined.size()) {
    size_t end = joined.find('\n', pos);
    if (end == std::string::npos) end = joined.size();
    if (end > pos) r.selectors.emplace_back(joined, pos, end - pos);
    pos = end + 1;
  }
  return r;
}

}  // namespace veyra::shields
