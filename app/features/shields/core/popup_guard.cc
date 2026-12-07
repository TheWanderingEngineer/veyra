#include "app/features/shields/core/popup_guard.h"

#include <chrono>
#include <utility>

#include "app/core/link_open_rules.h"

namespace veyra::shields {
namespace {

bool StartsWith(std::string_view s, std::string_view prefix) {
  return s.substr(0, prefix.size()) == prefix;
}

bool SameUrl(std::string_view a, std::string_view b) {
  return !a.empty() && !b.empty() && link_open::WithoutFragment(a) == link_open::WithoutFragment(b);
}

// A pop-up that can never show anything: Veyra opens pop-ups without an
// opener, so an empty / about: / javascript: tab would stay blank.
bool IsBlankTarget(std::string_view url) {
  return url.empty() || StartsWith(url, "about:") || StartsWith(url, "javascript:");
}

bool IsThirdPartyFrame(const PopupRequest& r) {
  return !r.main_frame && !PopupSameSite(r.frame_url, r.top_url);
}

}  // namespace

ClickKind ParseClickKind(std::string_view name) {
  if (name == "link") return ClickKind::kLink;
  if (name == "control") return ClickKind::kControl;
  if (name == "plain") return ClickKind::kPlain;
  if (name == "overlay") return ClickKind::kOverlay;
  return ClickKind::kNone;
}

std::string_view ClickKindName(ClickKind kind) {
  switch (kind) {
    case ClickKind::kLink:
      return "link";
    case ClickKind::kControl:
      return "control";
    case ClickKind::kPlain:
      return "plain";
    case ClickKind::kOverlay:
      return "overlay";
    case ClickKind::kNone:
      break;
  }
  return "none";
}

int64_t PopupClockMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

bool PopupSameSite(std::string_view a, std::string_view b) {
  if (StartsWith(a, "blob:")) a.remove_prefix(5);
  if (StartsWith(b, "blob:")) b.remove_prefix(5);
  if (!link_open::IsWebUrl(a) || !link_open::IsWebUrl(b)) return false;
  return link_open::IsSameSite(a, b);
}

void PopupGuard::NoteClick(ClickReport click) {
  const bool same = click_.time > 0 && click.frame_id == click_.frame_id && click.seq == click_.seq &&
                    click.time - click_.time <= kPopupClickWindowMs;
  if (same) {
    // The click of the press we already have: keep its press-time href and
    // its count, take the rest (the page may have changed the element).
    if (click_.kind == ClickKind::kOverlay) click.kind = ClickKind::kOverlay;
    if (click.href_press.empty()) click.href_press = click_.href_press;
    click.opened = click_.opened;
    click.time = click_.time;
  } else if (click.href_press.empty()) {
    click.href_press = click.href;
  }
  click_ = std::move(click);
}

void PopupGuard::NoteOpen(OpenReport open) {
  opens_.push_back(std::move(open));
  if (opens_.size() > 8) opens_.erase(opens_.begin());
}

const ClickReport* PopupGuard::RecentClick(int64_t now) const {
  if (click_.time <= 0 || now - click_.time > kPopupClickWindowMs || now < click_.time) return nullptr;
  return &click_;
}

PopupVerdict PopupGuard::Decide(const PopupRequest& r) {
  PopupVerdict v;
  auto block = [&](std::string_view reason) {
    v.block = true;
    v.reason = reason;
    return v;
  };
  if (r.list_match) return block("list");
  if (IsBlankTarget(r.url)) return block("blank");
  if (!r.user_gesture) return block("no-gesture");
  if (!RecentClick(r.now)) return block("no-click");
  ClickReport& c = click_;
  if (c.kind == ClickKind::kOverlay) return block("overlay");
  if (c.kind == ClickKind::kNone) return block("no-click");
  if (c.opened >= 1) return block("repeat");
  const bool known = IsKnownSignInOrPayment(r.url);
  // A frame that was not clicked: only the clicked frame (and its parents)
  // get the user's activation; an ad frame elsewhere does not count.
  if (c.frame_id != r.frame_id && IsThirdPartyFrame(r) && !known) return block("third-party-frame");
  auto allow = [&](std::string_view reason) {
    ++c.opened;
    v.block = false;
    v.reason = reason;
    return v;
  };

  if (c.kind == ClickKind::kLink) {
    if (SameUrl(r.url, c.href_press)) return allow("link");
    // The page swapped the link's address between press and click (not a
    // placeholder "#" / javascript: link that gets its real address late).
    if (link_open::IsWebUrl(c.href_press) && !SameUrl(c.href_press, r.top_url) &&
        !SameUrl(c.href, c.href_press) && !PopupSameSite(r.url, c.href_press) &&
        !PopupSameSite(r.url, r.top_url) && !known) {
      if (c.new_tab) v.open_instead = c.href_press;
      if (!v.open_instead.empty()) ++c.opened;
      return block("link-swap");
    }
    if (SameUrl(r.url, c.href)) return allow("link");
  }
  if (c.kind == ClickKind::kLink || c.kind == ClickKind::kControl) {
    // A script opened it from the user's click on a link or button.
    const OpenReport* open = nullptr;
    for (auto it = opens_.rbegin(); it != opens_.rend(); ++it) {
      if (r.now - it->time <= kPopupClickWindowMs && it->time + 1 >= c.time && SameUrl(it->url, r.url)) {
        open = &*it;
        break;
      }
    }
    if (open && open->delegated && !PopupSameSite(r.url, r.top_url) && !known) return block("page-wide-handler");
    if (IsThirdPartyFrame(r) && !PopupSameSite(r.url, r.frame_url) && !known) return block("third-party-frame");
    return allow(c.kind == ClickKind::kLink ? "script-on-link" : "control");
  }
  // A click on page content that is neither a link nor a control.
  if (PopupSameSite(r.url, r.top_url) || known) return allow("plain-same-site");
  if (IsThirdPartyFrame(r) && PopupSameSite(r.url, r.frame_url)) return allow("plain-frame-site");
  return block("plain-click");
}

bool IsKnownSignInOrPayment(std::string_view url) {
  if (!link_open::IsWebUrl(url)) return false;
  const std::string host = link_open::HostOf(url);
  std::string_view path;
  {
    const size_t scheme = url.find("://");
    const size_t slash = url.find('/', scheme == std::string_view::npos ? 0 : scheme + 3);
    if (slash != std::string_view::npos) path = url.substr(slash);
  }
  struct Entry {
    std::string_view host;  // Exact host, or ".suffix" for any subdomain.
    std::string_view path;  // Path prefix ("" = any).
  };
  static constexpr Entry kEntries[] = {
      {"accounts.google.com", ""},      {"login.microsoftonline.com", ""}, {"login.live.com", ""},
      {"login.microsoft.com", ""},      {"appleid.apple.com", ""},         {"idmsa.apple.com", ""},
      {"www.facebook.com", "/dialog"},  {"www.facebook.com", "/v"},        {"m.facebook.com", "/dialog"},
      {"github.com", "/login"},         {"api.twitter.com", "/oauth"},     {"twitter.com", "/i/oauth2"},
      {"x.com", "/i/oauth2"},           {"www.paypal.com", ""},            {"paypal.com", ""},
      {"www.sandbox.paypal.com", ""},   {"checkout.stripe.com", ""},       {"pay.google.com", ""},
      {"discord.com", "/oauth2"},       {"discord.com", "/api/oauth2"},    {"id.twitch.tv", ""},
      {"www.linkedin.com", "/oauth"},   {"slack.com", "/oauth"},           {"login.yahoo.com", ""},
      {"steamcommunity.com", "/openid"}, {"gitlab.com", "/oauth"},         {"bitbucket.org", "/site/oauth2"},
      {".okta.com", ""},                {".auth0.com", ""},                {"auth.atlassian.com", ""},
      {"id.atlassian.com", ""},         {"www.dropbox.com", "/oauth2"},    {"zoom.us", "/oauth"},
      // Share buttons.
      {"twitter.com", "/intent"},       {"x.com", "/intent"},              {"www.facebook.com", "/sharer"},
      {"www.linkedin.com", "/shar"},    {"www.reddit.com", "/submit"},     {"reddit.com", "/submit"},
      {"www.pinterest.com", "/pin/create"}, {"api.whatsapp.com", "/send"}, {"wa.me", ""},
      {"t.me", "/share"},               {"bsky.app", "/intent"},
  };
  for (const Entry& e : kEntries) {
    const bool host_ok = e.host.front() == '.'
                             ? host.size() > e.host.size() &&
                                   std::string_view(host).substr(host.size() - e.host.size()) == e.host
                             : host == e.host;
    if (host_ok && StartsWith(path, e.path)) return true;
  }
  return false;
}

bool IsTabUnder(std::string_view nav_url, std::string_view page_url, std::string_view clicked_href,
                int64_t guard_until, int64_t now, bool link_transition) {
  if (!link_transition || guard_until <= 0 || now > guard_until) return false;
  if (!link_open::IsWebUrl(nav_url) || !link_open::IsWebUrl(page_url)) return false;
  if (PopupSameSite(nav_url, page_url)) return false;
  if (SameUrl(nav_url, clicked_href)) return false;  // The link the user clicked.
  return true;
}

}  // namespace veyra::shields
