#include "app/services/update/version.h"

namespace veyra::update {
namespace {

constexpr uint32_t kMaxPart = 99999;

bool ParsePart(std::string_view s, uint32_t* out) {
  if (s.empty() || s.size() > 5) return false;
  if (s.size() > 1 && s[0] == '0') return false;  // "01" is ambiguous.
  uint32_t v = 0;
  for (char c : s) {
    if (c < '0' || c > '9') return false;
    v = v * 10 + static_cast<uint32_t>(c - '0');
  }
  if (v > kMaxPart) return false;
  *out = v;
  return true;
}

}  // namespace

std::string Version::ToString() const {
  return std::to_string(major) + "." + std::to_string(minor) + "." + std::to_string(patch);
}

std::optional<Version> ParseVersion(std::string_view text) {
  const size_t a = text.find('.');
  if (a == std::string_view::npos) return std::nullopt;
  const size_t b = text.find('.', a + 1);
  if (b == std::string_view::npos) return std::nullopt;
  if (text.find('.', b + 1) != std::string_view::npos) return std::nullopt;
  Version v;
  if (!ParsePart(text.substr(0, a), &v.major) ||
      !ParsePart(text.substr(a + 1, b - a - 1), &v.minor) ||
      !ParsePart(text.substr(b + 1), &v.patch)) {
    return std::nullopt;
  }
  return v;
}

}  // namespace veyra::update
