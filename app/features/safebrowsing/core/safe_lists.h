// Dangerous-site warnings from local lists (SAFE-001..003, docs/adr/0016-local-safe-browsing-lists.md).
// No CEF dependency (unit tested: tests/unit/safebrowsing_lists_test.cc).
//
// Veyra downloads public lists of known phishing and malware addresses (the catalog below), keeps them on
// the computer and checks every navigation against them here, in memory. Nothing about the visited address
// ever leaves the computer: no lookups, no hash prefixes, no Google.
//
// List format (uBlock Origin / hosts style, as published by the malware-filter project):
//   example.com                     host entry: the host and its subdomains
//   ||example.com^  ||example.com^$all  0.0.0.0 example.com   the same
//   ||docs.google.com/forms/d/abc^$all   address entry: exactly that address (query optional when the entry
//                                        has none), on exactly that host
//   ! comment   # comment   [Adblock Plus 2.0]   ignored
// Cosmetic rules, exceptions (@@), wildcards and regular expressions are not supported and skipped.
//
// False alarms are kept low:
//   - an address entry matches only that address (never a path prefix, never another host);
//   - a host entry never covers a whole shared host: public suffixes (com, co.uk, github.io, web.app, ...:
//     the Public Suffix List, private section included), Veyra's own list of hosting roots (IsSharedRoot)
//     and big services where every subdomain is part of the same service (google.com with docs./drive./
//     sites., blogspot.com, github.com, microsoft.com, ...: IsSharedTree) are dropped as host entries;
//     on those only address entries apply. User subdomains of hosting roots (someone.github.io) stay
//     host entries: each belongs to one person.
//
// Entries are kept as 64-bit hashes in sorted vectors (8 bytes each, a few MB for every list), looked up
// with binary searches: a check costs a few microseconds.

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>
#include <string>
#include <string_view>
#include <vector>

#include "app/services/shields/list_update.h"

namespace veyra::safebrowsing {

enum class Threat : uint8_t { kNone = 0, kPhishing = 1, kMalware = 2 };
// "phishing" | "malware" | "".
std::string_view ThreatName(Threat threat);
Threat ParseThreat(std::string_view name);

struct ListSpec {
  std::string_view id;        // File name stem and stable key.
  std::string_view name;      // Shown in settings.
  std::string_view url;       // Update source (docs/NETWORK_ENDPOINTS.md R21).
  std::string_view homepage;
  std::string_view license;
  std::string_view sources;   // Where the list's data comes from (shown in settings).
  Threat threat;
  size_t max_bytes;           // A bigger download is refused (the last good copy stays).
  size_t min_entries;         // A smaller one is refused as implausible.
};

// Every built-in list, in display order.
const std::vector<ListSpec>& BuiltinLists();
const ListSpec* FindList(std::string_view id);

// ---------------------------------------------------------------- addresses

// The parts of an http(s) address the lists compare, lowercase: |host| (no port, no trailing dot),
// |full| = host[:port] + path + ["?" query] and |no_query| = host[:port] + path (path "/" when empty;
// never the fragment, user name or password). False for anything that is not http(s) with a host.
struct UrlKeys {
  std::string host;
  std::string full;
  std::string no_query;
};
bool MakeUrlKeys(std::string_view url, UrlKeys* out);

// True for an IPv4 address or a bracketed IPv6 address.
bool IsIpHost(std::string_view host);

// Shared hosts (see the file comment). |host| lowercase, no trailing dot.
bool IsSharedRoot(std::string_view host);   // Exactly a hosting root such as github.io.
bool IsSharedTree(std::string_view host);   // google.com or any subdomain of it, ...
bool BelowSharedRoot(std::string_view host); // A user site on a hosting root (someone.github.io).
// What the parser applies to a host entry: IsSharedRoot, IsSharedTree, or a public suffix.
bool IsTooBroadForHostEntry(std::string_view host);

// ---------------------------------------------------------------- lists

struct ParseStats {
  size_t hosts = 0;        // Host entries kept.
  size_t urls = 0;         // Address entries kept.
  size_t shared = 0;       // Host entries dropped as too broad (IsTooBroadForHostEntry).
  size_t unsupported = 0;  // Lines skipped (cosmetic, exceptions, wildcards, invalid).
};

// One parsed list: sorted, unique hashes.
struct ListIndex {
  std::vector<uint64_t> hosts;
  std::vector<uint64_t> urls;
  size_t entries() const { return hosts.size() + urls.size(); }
  size_t MemoryBytes() const { return (hosts.capacity() + urls.capacity()) * sizeof(uint64_t); }
};

ListIndex ParseList(std::string_view text, ParseStats* stats = nullptr);

// The hash used for entries (exposed for tests).
uint64_t HashKey(std::string_view key);

struct Match {
  Threat threat = Threat::kNone;
  bool by_url = false;  // An address entry matched (else a host entry).
  std::string host;     // The visited host (UrlKeys::host).
  explicit operator bool() const { return threat != Threat::kNone; }
};

// Every loaded list. Immutable once built: the service swaps a whole new Matcher in after an update.
class Matcher {
 public:
  // The index is shared, not copied (the service keeps the same lists per id).
  void Add(Threat threat, std::shared_ptr<const ListIndex> index);
  void Add(Threat threat, ListIndex index) { Add(threat, std::make_shared<const ListIndex>(std::move(index))); }
  // The first list (phishing before malware) that names |url|. kNone for anything else, including
  // non-http(s) addresses.
  Match Check(std::string_view url) const;
  size_t entries() const;
  size_t MemoryBytes() const;
  bool empty() const { return lists_.empty(); }

 private:
  struct Entry {
    Threat threat;
    std::shared_ptr<const ListIndex> index;
  };
  std::vector<Entry> lists_;
};

// ---------------------------------------------------------------- updates

inline constexpr int64_t kMinute = 60 * 1000;
inline constexpr int64_t kHour = 60 * kMinute;
// Same rule as Shields (SHLD-003): no list download sooner than 5 minutes after startup, so short runs and
// the idle privacy capture stay quiet.
inline constexpr int64_t kFirstCheckDelay = 5 * kMinute;
// The lists are rebuilt twice a day; phishing sites live for hours, so check as often.
inline constexpr int64_t kUpdateInterval = 12 * kHour;
inline constexpr int64_t kRetryInterval = 1 * kHour;
// Spread of the random extra wait added to each scheduled check (not every Veyra at the same minute).
inline constexpr int64_t kMaxJitter = 30 * kMinute;

// Milliseconds until the next automatic check (>= 0), or -1 when automatic updates are off. |startup|:
// when the process started; |jitter| in [0, kMaxJitter], fixed for a process (it is added to the due time,
// so repeated calls agree).
int64_t NextCheckDelay(const shields::UpdateState& state, int64_t now, int64_t startup, int64_t jitter);

// What to do with a download (|status| 0 + |network_error| for a transport failure). Uses the Shields
// outcome type: kUpdated, kNotModified, or kFailed with a short reason.
shields::FetchDecision EvaluateFetch(const ListSpec& spec, int status, std::string_view body,
                                     std::string_view network_error, size_t min_entries);

// ---------------------------------------------------------------- warning page

inline constexpr char kWarningPageHost[] = "dangerous";
inline constexpr char kWarningPageUrlPrefix[] = "veyra://dangerous/";
// Longest address the warning page carries; longer ones are cut (the page shows the host anyway).
inline constexpr size_t kMaxWarningTargetUrl = 4096;

struct WarningInfo {
  std::string url;   // The blocked address (http(s)).
  Threat threat = Threat::kNone;
  bool by_url = false;
};
// veyra://dangerous/?url=<enc>&threat=<phishing|malware>&match=<host|url>.
std::string BuildWarningPageUrl(const WarningInfo& info);
// False if |url| is not a warning page address or its target is not http(s).
bool ParseWarningPageUrl(std::string_view url, WarningInfo* out);

}  // namespace veyra::safebrowsing
