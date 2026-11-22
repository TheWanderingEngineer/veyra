// Per-profile Shields policy: host normalization, the custom allowlist
// (sites with Shields off) and blocklist (hosts always blocked), per-site
// levels and the effective level of a page (SHLD-004, SHLD-005, SHLD-011,
// INC-007), plus storage in <profile>/Veyra/shields.db. No CEF dependency
// (unit tested: tests/unit/shields_site_policy_test.cc).

#pragma once

#include <cstddef>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "app/services/db/database.h"
#include "app/services/shields/filter_lists.h"

namespace veyra::shields {

// Lowercased host of an http(s) URL ("" for any other scheme or no host).
// IPv6 literals keep their brackets.
std::string HostOfUrl(std::string_view url);
// The site key of a page: HostOfUrl() without a leading "www.".
std::string SiteKeyForUrl(std::string_view url);

// Validates user input for a host list: trims, lowercases, accepts a full
// URL ("https://x.example/path" -> "x.example"), removes a trailing dot and,
// with |strip_www|, a leading "www.". Only [a-z0-9-_.] labels of 1..63 chars,
// <= 253 chars in total, or a bracketed IPv6 literal. nullopt if invalid.
std::optional<std::string> NormalizeHost(std::string_view input, bool strip_www);

// True if |host| or one of its parent domains is in |set|.
bool HostMatches(const std::set<std::string, std::less<>>& set, std::string_view host);

struct HostListResult {
  std::vector<std::string> hosts;     // Normalized, sorted, unique.
  std::vector<std::string> rejected;  // Input entries that are not hosts.
};
HostListResult NormalizeHostList(const std::vector<std::string>& input,
                                 bool strip_www, size_t max_entries);

inline constexpr size_t kMaxHostListEntries = 5000;

struct SiteSettings {
  // Site keys with Shields off (subdomains included).
  std::set<std::string, std::less<>> allow;
  // Hosts whose requests are always blocked (subdomains included).
  std::set<std::string, std::less<>> block;
  // Per-site level (kStandard or kAggressive) by site key; the most specific
  // matching key wins.
  std::map<std::string, Level, std::less<>> levels;

  bool SiteEnabled(std::string_view site_key) const;
  std::optional<Level> SiteLevel(std::string_view site_key) const;
  bool IsBlockedHost(std::string_view host) const { return HostMatches(block, host); }
};

// The level that applies to a page of |site_key| (SHLD-005, INC-007):
// "off" if Shields are off for the site, else the per-site level, else the
// global level; in a private window a global "off" becomes "standard".
Level EffectiveLevel(Level global, const SiteSettings& settings,
                     std::string_view site_key, bool is_private);

// shields.db: the normal profile's SiteSettings (private-window changes are
// never stored). Database work runs on the feature's DbWorker thread.
const std::vector<db::Migration>& ShieldsDbMigrations();
SiteSettings LoadSiteSettings(db::Database& db);
// Replaces everything stored with |settings| (small tables, one transaction).
bool SaveSiteSettings(db::Database& db, const SiteSettings& settings);

}  // namespace veyra::shields
