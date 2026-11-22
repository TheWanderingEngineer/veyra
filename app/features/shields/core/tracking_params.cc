#include "app/features/shields/core/tracking_params.h"

#include <algorithm>
#include <array>
#include <cctype>

namespace veyra::shields {
namespace {

// Sorted (binary search). Sources: Brave's and Firefox's query-parameter
// stripping lists, uBO's "ClearURLs"-style removeparam rules.
constexpr std::array<std::string_view, 37> kParams = {
    "__hsfp",      "__hssc",   "__hstc",     "_branch_match_id", "_gl",
    "_hsenc",      "_hsmi",    "_openstat",  "dclid",            "ef_id",
    "fbclid",      "gbraid",   "gclid",      "gclsrc",           "hsCtaTracking",
    "igsh",        "igshid",   "irclickid",  "li_fat_id",        "mc_cid",
    "mc_eid",      "mkt_tok",  "msclkid",    "oly_anon_id",      "oly_enc_id",
    "rb_clickid",  "s_cid",    "srsltid",    "ss_email_id",      "ttclid",
    "twclid",      "vero_conv", "vero_id",   "wbraid",           "wickedid",
    "yclid",       "ymclid",
};

bool IsHttpUrl(std::string_view url) {
  auto starts = [&](std::string_view p) {
    if (url.size() < p.size()) return false;
    for (size_t i = 0; i < p.size(); ++i) {
      if (std::tolower(static_cast<unsigned char>(url[i])) != p[i]) return false;
    }
    return true;
  };
  return starts("http://") || starts("https://");
}

}  // namespace

bool IsTrackingParam(std::string_view name) {
  if (name.size() > 4 && name.substr(0, 4) == "utm_") return true;
  return std::binary_search(kParams.begin(), kParams.end(), name);
}

std::optional<std::string> StripTrackingParams(std::string_view url) {
  if (!IsHttpUrl(url)) return std::nullopt;
  const size_t hash = url.find('#');
  const std::string_view before_fragment = url.substr(0, hash);
  const std::string_view fragment =
      hash == std::string_view::npos ? std::string_view() : url.substr(hash);
  const size_t q = before_fragment.find('?');
  if (q == std::string_view::npos) return std::nullopt;
  const std::string_view base = before_fragment.substr(0, q);
  const std::string_view query = before_fragment.substr(q + 1);

  std::string kept;
  bool removed = false;
  size_t pos = 0;
  while (pos <= query.size()) {
    size_t end = query.find('&', pos);
    if (end == std::string_view::npos) end = query.size();
    const std::string_view part = query.substr(pos, end - pos);
    pos = end + 1;
    if (part.empty()) {
      if (end == query.size()) break;
      continue;
    }
    const std::string_view name = part.substr(0, part.find('='));
    if (IsTrackingParam(name)) {
      removed = true;
      continue;
    }
    if (!kept.empty()) kept.push_back('&');
    kept.append(part);
  }
  if (!removed) return std::nullopt;
  std::string out(base);
  if (!kept.empty()) {
    out.push_back('?');
    out.append(kept);
  }
  out.append(fragment);
  return out;
}

}  // namespace veyra::shields
