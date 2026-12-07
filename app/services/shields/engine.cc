#include "app/services/shields/engine.h"

#include "app/services/shields/filter_lists.h"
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

std::vector<std::string> SplitLines(const std::string& joined) {
  std::vector<std::string> out;
  size_t pos = 0;
  while (pos < joined.size()) {
    size_t end = joined.find('\n', pos);
    if (end == std::string::npos) end = joined.size();
    if (end > pos) out.emplace_back(joined, pos, end - pos);
    pos = end + 1;
  }
  return out;
}

std::string Join(const std::vector<std::string>& items) {
  std::string out;
  for (const std::string& s : items) {
    if (s.find('\n') != std::string::npos) continue;
    out += s;
    out += '\n';
  }
  return out;
}

}  // namespace

RuleCheck ValidateRule(std::string_view line) {
  VeyraShieldsBytes error{};
  RuleCheck r;
  // $popup rules (adblock-rust drops them) are checked in their document form.
  const std::string popup = PopupRuleAsDocument(line);
  const int32_t kind = veyra_shields_validate_rule(Str(popup.empty() ? line : std::string_view(popup)), &error);
  r.error = Take(error);
  r.kind = kind >= 0 && kind <= 7 ? static_cast<RuleKind>(kind) : RuleKind::kInvalid;
  return r;
}

std::string_view AgentScript() {
  const VeyraShieldsStr s = veyra_shields_static_text(0);
  return std::string_view(reinterpret_cast<const char*>(s.data), s.len);
}

std::string_view PickerScript() {
  const VeyraShieldsStr s = veyra_shields_static_text(1);
  return std::string_view(reinterpret_cast<const char*>(s.data), s.len);
}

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
std::unique_ptr<Engine> Engine::FromLists(const std::vector<ListInput>& lists) {
  std::vector<VeyraShieldsList> in;
  in.reserve(lists.size());
  for (const ListInput& l : lists) {
    in.push_back(VeyraShieldsList{Str(l.text),
                                  static_cast<uint8_t>(l.trusted ? VEYRA_SHIELDS_TRUSTED : 0)});
  }
  VeyraShieldsEngine* raw =
      veyra_shields_engine_from_lists2(in.empty() ? nullptr : in.data(), in.size());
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
  r.selectors = SplitLines(joined);
  return r;
}

MatchResult Engine::CheckWithRewrite(std::string_view url, std::string_view source_url,
                                     std::string_view type, std::string* rewritten) const {
  VeyraShieldsBytes redirect{};
  VeyraShieldsBytes rewrite{};
  const VeyraShieldsMatch m =
      veyra_shields_check2(raw_, Str(url), Str(source_url), Str(type), &redirect, &rewrite);
  MatchResult r;
  r.valid = m.valid;
  r.matched = m.matched;
  r.block = m.block;
  r.exception = m.exception;
  r.important = m.important;
  r.third_party = m.third_party;
  r.redirect = Take(redirect);
  if (!m.redirect) r.redirect.clear();
  std::string u = Take(rewrite);
  if (rewritten) *rewritten = std::move(u);
  return r;
}

std::string Engine::Csp(std::string_view url, std::string_view source_url,
                        std::string_view type) const {
  VeyraShieldsBytes out{};
  veyra_shields_csp(raw_, Str(url), Str(source_url), Str(type), &out);
  return Take(out);
}

std::string Engine::CosmeticJson(std::string_view url) const {
  VeyraShieldsBytes out{};
  veyra_shields_cosmetic_json(raw_, Str(url), &out);
  return Take(out);
}

std::string Engine::Scriptlets(std::string_view url) const {
  VeyraShieldsBytes out{};
  veyra_shields_scriptlets(raw_, Str(url), &out);
  return Take(out);
}

std::vector<std::string> Engine::HiddenClassIdSelectors(
    const std::vector<std::string>& classes, const std::vector<std::string>& ids,
    const std::vector<std::string>& exceptions) const {
  const std::string c = Join(classes);
  const std::string i = Join(ids);
  const std::string e = Join(exceptions);
  VeyraShieldsBytes out{};
  veyra_shields_hidden_class_id(raw_, Str(c), Str(i), Str(e), &out);
  return SplitLines(Take(out));
}

}  // namespace veyra::shields
