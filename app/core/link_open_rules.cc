#include "app/core/link_open_rules.h"

#include <algorithm>
#include <cctype>
#include <iterator>

#include "app/features/passwords/core/public_suffix.h"

namespace veyra::link_open {
namespace {

// cef_transition_type_t bits (duplicated so this file stays CEF-free).
constexpr unsigned kSourceMask = 0xFF;
constexpr unsigned kSourceLink = 0;           // TT_LINK
constexpr unsigned kQualifierMask = 0xFFFFFF00;
// The only qualifiers a plain link click may carry: TT_CHAIN_START_FLAG and
// TT_CHAIN_END_FLAG. Every other one (back/forward, direct load, home page,
// from API, blocked, client or server redirect) keeps the navigation.
constexpr unsigned kAllowedQualifiers = 0x10000000 | 0x20000000;

bool StartsWithNoCase(std::string_view s, std::string_view prefix) {
  if (s.size() < prefix.size()) return false;
  for (size_t i = 0; i < prefix.size(); ++i) {
    if (std::tolower(static_cast<unsigned char>(s[i])) != prefix[i]) return false;
  }
  return true;
}

bool IsIpLiteral(std::string_view host) {
  if (host.find(':') != std::string_view::npos) return true;  // IPv6 (brackets removed).
  if (host.empty()) return false;
  for (char c : host) {
    if (!(std::isdigit(static_cast<unsigned char>(c)) || c == '.')) return false;
  }
  return true;  // Dotted digits: Chromium treats them as IPv4.
}

}  // namespace

Mode ParseMode(std::string_view name) {
  if (name == "same-tab") return Mode::kSameTab;
  if (name == "other-sites") return Mode::kOtherSites;
  return Mode::kNewTab;
}

std::string_view ModeName(Mode mode) {
  switch (mode) {
    case Mode::kSameTab: return "same-tab";
    case Mode::kOtherSites: return "other-sites";
    case Mode::kNewTab: break;
  }
  return "new-tab";
}

bool ShouldReport(const Click& click) {
  if (!click.trusted || !click.main_frame) return false;
  if (click.button != 0 || click.ctrl || click.shift || click.alt || click.meta) return false;
  if (click.download || click.href.empty() || click.href.size() > kMaxReportedUrlLength) return false;
  if (!IsWebUrl(click.href)) return false;
  // Only links that navigate this tab: in the top frame _top and _parent are
  // the frame itself. Named targets and _blank open or reuse another window.
  std::string target;
  for (char c : click.target) target += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return target.empty() || target == "_self" || target == "_top" || target == "_parent";
}

void NoteClick(RecentClicks& clicks, std::string url, int64_t now_ms) {
  if (url.empty() || url.size() > kMaxReportedUrlLength) return;
  std::erase_if(clicks, [now_ms](const auto& c) { return now_ms - c.second > kClickWindowMs; });
  clicks.emplace_back(std::move(url), now_ms);
  if (clicks.size() > kMaxRecentClicks) clicks.erase(clicks.begin());
}

bool MatchClick(RecentClicks& clicks, std::string_view url, int64_t now_ms, bool consume) {
  const std::string_view want = WithoutFragment(url);
  for (auto it = clicks.rbegin(); it != clicks.rend(); ++it) {
    const int64_t age = now_ms - it->second;
    if (age < 0 || age > kClickWindowMs) continue;
    if (WithoutFragment(it->first) != want) continue;
    if (consume) clicks.erase(std::next(it).base());
    return true;
  }
  return false;
}

Result Decide(Mode mode, const Navigation& nav) {
  if (mode == Mode::kSameTab) return {Decision::kKeep, "same-tab"};
  if (!nav.main_frame) return {Decision::kKeep, "subframe"};
  if (nav.is_redirect) return {Decision::kKeep, "redirect"};
  if ((nav.transition & kSourceMask) != kSourceLink) return {Decision::kKeep, "not-a-link"};
  if ((nav.transition & kQualifierMask & ~kAllowedQualifiers) != 0) return {Decision::kKeep, "qualified"};
  if (!nav.user_gesture) return {Decision::kKeep, "no-gesture"};
  if (nav.method != "GET") return {Decision::kKeep, "not-get"};
  if (!IsWebUrl(nav.url)) return {Decision::kKeep, "not-web-target"};
  if (!IsWebUrl(nav.source_url)) return {Decision::kKeep, "not-web-page"};
  if (!nav.clicked) return {Decision::kKeep, "no-click"};
  if (WithoutFragment(nav.url) == WithoutFragment(nav.source_url)) return {Decision::kKeep, "same-document"};
  if (mode == Mode::kOtherSites && IsSameSite(nav.url, nav.source_url)) return {Decision::kKeep, "same-site"};
  return {Decision::kNewTab, "new-tab"};
}

bool IsWebUrl(std::string_view url) {
  return StartsWithNoCase(url, "https://") || StartsWithNoCase(url, "http://");
}

std::string_view WithoutFragment(std::string_view url) {
  const size_t hash = url.find('#');
  return hash == std::string_view::npos ? url : url.substr(0, hash);
}

std::string HostOf(std::string_view url) {
  if (!IsWebUrl(url)) return {};
  std::string_view rest = url.substr(url.find("//") + 2);
  rest = rest.substr(0, rest.find_first_of("/?#\\"));
  if (const size_t at = rest.rfind('@'); at != std::string_view::npos) rest = rest.substr(at + 1);
  std::string_view host;
  if (!rest.empty() && rest.front() == '[') {
    const size_t close = rest.find(']');
    if (close == std::string_view::npos) return {};
    host = rest.substr(1, close - 1);
  } else {
    host = rest.substr(0, rest.find(':'));
  }
  std::string out(host);
  for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  if (!out.empty() && out.back() == '.') out.pop_back();
  return out;
}

bool IsSameSite(std::string_view a, std::string_view b) {
  const std::string ha = HostOf(a);
  const std::string hb = HostOf(b);
  if (ha.empty() || hb.empty()) return false;
  if (ha == hb) return true;
  if (IsIpLiteral(ha) || IsIpLiteral(hb)) return false;
  const std::string ra = passwords::PslRegistrableDomain(ha, /*include_private=*/true);
  return !ra.empty() && ra == passwords::PslRegistrableDomain(hb, /*include_private=*/true);
}

bool IsRepeatOpen(std::string_view last_url, int64_t last_ms, std::string_view url, int64_t now_ms) {
  if (last_url.empty() || now_ms - last_ms < 0 || now_ms - last_ms > kRepeatWindowMs) return false;
  return WithoutFragment(last_url) == WithoutFragment(url);
}

}  // namespace veyra::link_open
