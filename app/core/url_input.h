// Resolves text typed into the address field into a URL to load.
// Pure C++ (no CEF dependency) so it can be unit-tested in isolation.
// Covers: OMN-001, OMN-005 (default engine), OMN-015, SEC-020 (https default)

#pragma once

#include <string>
#include <string_view>

namespace veyra {

// Default search engine template (OMN-005: Brave Search). "{q}" is replaced by
// the URL-encoded query.
inline constexpr std::string_view kDefaultSearchTemplate =
    "https://search.brave.com/search?q={q}";

// Returns the URL to navigate to, or an empty string for empty input.
//  - Explicit URLs with an allowed scheme are returned unchanged.
//  - localhost, IP addresses and .local/.test/.internal/.localhost hosts are
//    treated as navigations over http:// (OMN-015).
//  - Other host-like input gets https:// (SEC-020).
//  - Everything else becomes a search using |search_template|
//    (CurrentSearchTemplate() when omitted).
std::string ResolveNavigationInput(std::string_view text);
std::string ResolveNavigationInput(std::string_view text,
                                   std::string_view search_template);

// The process-wide search template used by the one-argument
// ResolveNavigationInput() (address bar, nav.go, tabs.new, start URLs). The
// settings feature sets it from the "search.engine" pref (OMN-005); an empty
// template restores kDefaultSearchTemplate. Thread-safe.
void SetSearchTemplate(std::string_view search_template);
std::string CurrentSearchTemplate();

// application/x-www-form-urlencoded style encoding of a query component.
std::string EncodeQueryComponent(std::string_view text);

}  // namespace veyra
