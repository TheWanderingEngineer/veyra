#include "app/core/internal_pages.h"

#include <algorithm>

namespace veyra {
namespace {

constexpr std::string_view kVeyraPrefix = "veyra://";

}  // namespace

bool IsVeyraUrl(std::string_view url) {
  if (url.size() < kVeyraPrefix.size()) return false;
  // Scheme comparison is case-insensitive.
  for (size_t i = 0; i < kVeyraPrefix.size(); ++i) {
    char c = url[i];
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    if (c != kVeyraPrefix[i]) return false;
  }
  return true;
}

bool IsForeignInternalSubresource(std::string_view url, bool is_navigation,
                                  std::string_view initiator) {
  if (is_navigation || !IsVeyraUrl(url)) return false;
  // Unknown or opaque initiators ("", "null") are foreign too.
  return !IsVeyraUrl(initiator);
}

std::string InternalPageHost(std::string_view url) {
  if (!IsVeyraUrl(url)) return {};
  std::string_view rest = url.substr(kVeyraPrefix.size());
  const size_t end = rest.find_first_of("/?#");
  const std::string_view host = rest.substr(0, end);
  // Exact, case-sensitive match (Chromium lowercases hosts of standard
  // schemes before we ever see them).
  for (std::string_view known : kInternalPageHosts) {
    if (host == known) return std::string(host);
  }
  return {};
}

bool IsNewTabPageUrl(std::string_view url) {
  return InternalPageHost(url) == "newtab";
}

std::string InternalPageFile(std::string_view host, std::string_view path) {
  const bool known = std::find(std::begin(kInternalPageHosts),
                               std::end(kInternalPageHosts),
                               host) != std::end(kInternalPageHosts);
  if (!known) return {};
  if (!path.empty() && path.front() == '/') path.remove_prefix(1);
  // SAFE-003: the dangerous-site warning is part of the error page bundle (a page bundle of its own
  // would split the shared UI chunks and push other pages over their size budgets).
  const std::string page = host == "dangerous" ? std::string("error.html") : std::string(host) + ".html";
  if (path.empty() || path == page) return page;
  if (path.rfind("assets/", 0) == 0) return std::string(path);
  if (path == kFinishStylesheet) return std::string(path);  // THM-013.
  if (path == kPaletteStylesheet) return std::string(path);  // THM-014.
  // PERM-003: veyra://settings/site/ and veyra://settings/site/<origin> are
  // the settings page (it routes on its path). The bundle's relative asset
  // URLs resolve below the last "/" of such a path ("site/assets/x.js",
  // "site/https://assets/x.js"): serve the shared assets for those.
  if (host == "settings" && (path == "site" || path.rfind("site/", 0) == 0)) {
    const size_t assets = path.rfind("/assets/");
    if (assets != std::string_view::npos) {
      const std::string_view file = path.substr(assets + 8);
      if (file.empty() || file.find('/') != std::string_view::npos) return {};
      return "assets/" + std::string(file);
    }
    return page;
  }
  return {};
}

std::string MarkHtmlFinish(std::string html, const FinishMarkup& finish) {
  // The bundle's own markup: lowercase "<html" followed by '>' or a space.
  size_t tag = html.find("<html");
  while (tag != std::string::npos && tag + 5 < html.size() && html[tag + 5] != '>' &&
         html[tag + 5] != ' ') {
    tag = html.find("<html", tag + 5);
  }
  if (tag == std::string::npos || tag + 5 >= html.size()) return html;
  const size_t end = html.find('>', tag);
  if (end == std::string::npos ||
      std::string_view(html).substr(tag, end - tag).find("data-finish") != std::string_view::npos) {
    return html;
  }
  const auto plain_name = [](std::string_view s) {
    return !s.empty() && s.size() <= 16 &&
           std::all_of(s.begin(), s.end(), [](char c) { return c >= 'a' && c <= 'z'; });
  };
  std::string attrs = " data-finish=\"";
  attrs += plain_name(finish.name) ? finish.name : std::string("matte");
  attrs += '"';
  for (const auto& [name, value] : finish.params) {
    if (!plain_name(name)) continue;
    attrs += " data-fx-" + name + "=\"" + std::to_string(std::clamp(value, 0, 100)) + "\"";
  }
  for (const auto& [name, value] : finish.palette) {
    const bool plain_value = !value.empty() && value.size() <= 24 &&
                             std::all_of(value.begin(), value.end(), [](char c) {
                               return c == '#' || (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z');
                             });
    if (!plain_name(name) || !plain_value) continue;
    attrs += " data-fx-" + name + "=\"" + value + "\"";
  }
  html.insert(tag + 5, attrs);
  const size_t head_end = html.find("</head>");
  if (head_end != std::string::npos) {
    html.insert(head_end, std::string("<link rel=\"stylesheet\" href=\"/") + kFinishStylesheet +
                              "\" id=\"veyra-finish\"><link rel=\"stylesheet\" href=\"/" + kPaletteStylesheet +
                              "\" id=\"veyra-palette\">");
  }
  return html;
}

bool IsOverlayOnlyPage(std::string_view host) {
  return host == "palette" || host == "findbar" || host == "wheel" || host == "screenshot" || host == "preview";
}

bool IsWorkspaceHost(std::string_view host) {
  return std::find(std::begin(kWorkspaceHosts), std::end(kWorkspaceHosts), host) !=
         std::end(kWorkspaceHosts);
}

bool IsWorkspaceDocUrl(std::string_view url) {
  if (url.size() > 64 || !IsVeyraUrl(url)) return false;
  std::string_view rest = url.substr(kVeyraPrefix.size());
  const size_t slash = rest.find('/');
  if (slash == std::string_view::npos || !IsWorkspaceHost(rest.substr(0, slash))) return false;
  rest = rest.substr(slash + 1);
  if (const size_t hash = rest.find('#'); hash != std::string_view::npos) rest = rest.substr(0, hash);
  constexpr std::string_view kQuery = "?id=";
  if (rest.size() != kQuery.size() + 16 || rest.substr(0, kQuery.size()) != kQuery) return false;
  rest = rest.substr(kQuery.size());
  return std::all_of(rest.begin(), rest.end(),
                     [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

bool IsVaultFileUrl(std::string_view url) {
  static constexpr std::string_view kPrefix = "veyra://vault-file/";
  if (url.size() < kPrefix.size() || !IsVeyraUrl(url)) return false;
  for (size_t i = 8; i < kPrefix.size(); ++i) {
    char c = url[i];
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    if (c != kPrefix[i]) return false;
  }
  return true;
}

bool IsTrustedInternalNavigation(unsigned transition_type) {
  if (transition_type & kTransitionClientRedirectFlag) return false;
  if (transition_type & kTransitionForwardBackFlag) return true;
  switch (transition_type & kTransitionSourceMask) {
    case kTransitionExplicit:
    case kTransitionReload:
      return true;
    default:
      return false;  // Links, forms, subframes, everything else.
  }
}

bool IsTabPageOpenableUrl(std::string_view url) {
  if (url.empty()) return false;
  std::string scheme;
  const size_t colon = url.find(':');
  if (colon != std::string_view::npos) {
    for (char c : url.substr(0, colon)) scheme.push_back(c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c);
  }
  if (scheme == "devtools") return false;
  if (IsVeyraUrl(url)) {
    const std::string host = InternalPageHost(url);
    return !host.empty() && !IsOverlayOnlyPage(host);
  }
  return true;
}

PageEventDelivery PageEventDeliveryFor(std::string_view page_host, std::string_view event) {
  if (event == "settings.changed") return PageEventDelivery::kFull;
  if (page_host == "settings") return PageEventDelivery::kFull;
  struct Rule {
    std::string_view host;
    std::string_view prefix;  // Event name prefix, with its dot.
    PageEventDelivery delivery;
  };
  // What each page's code listens for (ui/src/pages/<host>/): keep in step with it.
  static constexpr Rule kRules[] = {
      {"newtab", "newtab.", PageEventDelivery::kFull},
      {"newtab", "history.", PageEventDelivery::kFull},
      {"newtab", "session.", PageEventDelivery::kFull},
      {"history", "history.", PageEventDelivery::kFull},
      {"bookmarks", "bookmarks.", PageEventDelivery::kFull},
      {"downloads", "downloads.", PageEventDelivery::kFull},
      {"profiles", "profiles.", PageEventDelivery::kFull},
      {"vault", "vault.", PageEventDelivery::kFull},
      {"vault", "stash.", PageEventDelivery::kFull},
      {"reader", "readinglist.", PageEventDelivery::kFull},
      // The kill switch page (VPN-004) reloads its address once the VPN is back: vpn.changed holds the same
      // status it may already read with vpn.status (no keys or configs).
      {"error", "vpn.", PageEventDelivery::kFull},
      // Diagnostics: it reloads with sync.status / sync.devices, which hold no secrets for it.
      {"sync-internals", "sync.", PageEventDelivery::kSignal},
  };
  if (IsWorkspaceHost(page_host)) {
    return event.substr(0, 10) == "workspace." ? PageEventDelivery::kFull : PageEventDelivery::kNone;
  }
  for (const Rule& r : kRules) {
    if (r.host == page_host && event.substr(0, r.prefix.size()) == r.prefix) return r.delivery;
  }
  return PageEventDelivery::kNone;
}

}  // namespace veyra
