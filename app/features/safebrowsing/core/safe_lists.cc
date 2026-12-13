#include "app/features/safebrowsing/core/safe_lists.h"

#include <algorithm>
#include <array>

#include "app/features/passwords/core/public_suffix.h"
#include "app/services/shields/filter_lists.h"

namespace veyra::safebrowsing {
namespace {

constexpr char kHex[] = "0123456789ABCDEF";

char Lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

std::string LowerCopy(std::string_view s) {
  std::string out(s);
  for (char& c : out) c = Lower(c);
  return out;
}

bool StartsWith(std::string_view s, std::string_view prefix) { return s.substr(0, prefix.size()) == prefix; }

bool EndsWith(std::string_view s, std::string_view suffix) {
  return s.size() >= suffix.size() && s.substr(s.size() - suffix.size()) == suffix;
}

// Host characters the lists use: letters, digits, '-', '.', '_' (seen in real entries) and the brackets and
// colons of IPv6 literals.
bool ValidHost(std::string_view host) {
  if (host.empty() || host.size() > 253 || host.front() == '.' || host.find("..") != std::string_view::npos) {
    return false;
  }
  if (host.front() == '[') return host.back() == ']' && host.size() > 2;
  return std::all_of(host.begin(), host.end(), [](char c) {
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_';
  });
}

// "host" or "host:port" (port digits) -> host; false if invalid.
bool SplitAuthority(std::string_view authority, std::string_view* host, std::string_view* port) {
  *port = {};
  if (!authority.empty() && authority.front() == '[') {
    const size_t close = authority.find(']');
    if (close == std::string_view::npos) return false;
    *host = authority.substr(0, close + 1);
    std::string_view rest = authority.substr(close + 1);
    if (!rest.empty()) {
      if (rest.front() != ':') return false;
      *port = rest.substr(1);
    }
  } else {
    const size_t colon = authority.rfind(':');
    *host = authority.substr(0, colon);
    if (colon != std::string_view::npos) *port = authority.substr(colon + 1);
  }
  if (!port->empty() && (port->size() > 5 || !std::all_of(port->begin(), port->end(), [](char c) {
                           return c >= '0' && c <= '9';
                         }))) {
    return false;
  }
  if (!port->empty() && std::stoi(std::string(*port)) > 65535) return false;
  return true;
}

// Big services where every subdomain is the same service (documents, files, sites of many users): a host
// entry for any of them would flag everyone's pages. Only address entries apply there.
constexpr std::string_view kSharedTrees[] = {
    "google.com", "googleusercontent.com", "googleapis.com", "gstatic.com", "goo.gl", "g.page",
    "youtube.com", "youtu.be", "blogspot.com", "blogger.com",
    "github.com", "githubusercontent.com", "gitlab.com", "bitbucket.org", "sourceforge.net",
    "microsoft.com", "live.com", "office.com", "office.net", "microsoftonline.com", "sharepoint.com",
    "onedrive.com", "1drv.ms", "outlook.com", "windows.net", "msn.com", "bing.com",
    "apple.com", "icloud.com", "amazon.com", "dropbox.com",
    "dropboxusercontent.com", "box.com", "mediafire.com", "mega.nz", "wetransfer.com",
    "facebook.com", "fbcdn.net", "instagram.com", "whatsapp.com", "whatsapp.net", "messenger.com",
    "x.com", "twitter.com", "t.co", "linkedin.com", "reddit.com", "discord.com", "discordapp.com",
    "discord.gg", "telegram.org", "t.me", "wikipedia.org", "archive.org", "cloudflare.com",
    "yahoo.com", "duckduckgo.com", "mozilla.org", "adobe.com", "canva.com", "notion.so", "zoom.us",
    "paypal.com", "bit.ly", "tinyurl.com", "wordpress.com", "medium.com", "akamaihd.net",
};

// Hosting roots: the root itself is never one site, but each subdomain belongs to one user, so host
// entries for subdomains stay. (Most are in the Public Suffix List's private section too; listed here so
// the rule holds whatever the list says.)
constexpr std::string_view kSharedRoots[] = {
    "github.io", "gitlab.io", "pages.dev", "workers.dev", "r2.dev", "web.app", "firebaseapp.com",
    "vercel.app", "netlify.app", "herokuapp.com", "glitch.me", "repl.co", "replit.app", "onrender.com",
    "fly.dev", "weebly.com", "weeblysite.com", "wixsite.com", "wixstudio.com", "square.site",
    "godaddysites.com", "webflow.io", "gitbook.io", "framer.app", "framer.website", "myportfolio.com",
    "hsforms.com", "start.page", "w3spaces.com", "webwave.dev", "teemill.com", "bolt.host", "lovable.app",
    "azurewebsites.net", "translate.goog", "myqcloud.com", "aliyuncs.com", "duckdns.org", "ngrok.io",
    "ngrok-free.app", "ngrok.app", "trycloudflare.com", "surge.sh", "000webhostapp.com", "jimdosite.com",
    "carrd.co", "typedream.app", "teachable.com", "jetadmin.io", "supabase.co", "s3.amazonaws.com",
    "blob.core.windows.net", "web.core.windows.net", "storage.googleapis.com", "firebasestorage.app",
    // Per-customer hosts of cloud services (buckets, instances, distributions; Public Suffix List entries under
    // amazonaws.com cover the rest of AWS: s3.<region>.amazonaws.com, *.compute.amazonaws.com, ...).
    "appspot.com", "cloudfront.net", "azureedge.net",
};

bool Contains(const std::string_view* begin, const std::string_view* end, std::string_view host) {
  return std::find(begin, end, host) != end;
}

void AppendEncoded(std::string* out, std::string_view value) {
  for (unsigned char c : value) {
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '.' ||
        c == '_' || c == '~') {
      out->push_back(static_cast<char>(c));
    } else {
      out->push_back('%');
      out->push_back(kHex[c >> 4]);
      out->push_back(kHex[c & 15]);
    }
  }
}

int HexValue(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  c = Lower(c);
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  return -1;
}

std::string Decode(std::string_view value) {
  std::string out;
  out.reserve(value.size());
  for (size_t i = 0; i < value.size(); ++i) {
    if (value[i] == '%' && i + 2 < value.size()) {
      const int hi = HexValue(value[i + 1]);
      const int lo = HexValue(value[i + 2]);
      if (hi >= 0 && lo >= 0) {
        out.push_back(static_cast<char>(hi * 16 + lo));
        i += 2;
        continue;
      }
    }
    out.push_back(value[i] == '+' ? ' ' : value[i]);
  }
  return out;
}

void SortUnique(std::vector<uint64_t>* v) {
  std::sort(v->begin(), v->end());
  v->erase(std::unique(v->begin(), v->end()), v->end());
  v->shrink_to_fit();
}

bool Has(const std::vector<uint64_t>& v, uint64_t h) { return std::binary_search(v.begin(), v.end(), h); }

}  // namespace

std::string_view ThreatName(Threat threat) {
  switch (threat) {
    case Threat::kPhishing:
      return "phishing";
    case Threat::kMalware:
      return "malware";
    case Threat::kNone:
      break;
  }
  return "";
}

Threat ParseThreat(std::string_view name) {
  if (name == "phishing") return Threat::kPhishing;
  if (name == "malware") return Threat::kMalware;
  return Threat::kNone;
}

const std::vector<ListSpec>& BuiltinLists() {
  static const std::vector<ListSpec> lists = {
      {"phishing", "Phishing sites", "https://malware-filter.gitlab.io/malware-filter/phishing-filter.txt",
       "https://gitlab.com/malware-filter/phishing-filter", "CC BY-SA 4.0",
       "OpenPhish, PhishTank and IPThreat, via the malware-filter project", Threat::kPhishing,
       16u * 1024 * 1024, 100},
      {"malware", "Malware sites", "https://malware-filter.gitlab.io/malware-filter/urlhaus-filter-online.txt",
       "https://gitlab.com/malware-filter/urlhaus-filter", "CC0 / MIT",
       "abuse.ch URLhaus (addresses online now), via the malware-filter project", Threat::kMalware,
       64u * 1024 * 1024, 100},
  };
  return lists;
}

const ListSpec* FindList(std::string_view id) {
  for (const ListSpec& spec : BuiltinLists()) {
    if (spec.id == id) return &spec;
  }
  return nullptr;
}

bool IsIpHost(std::string_view host) {
  if (host.size() >= 2 && host.front() == '[' && host.back() == ']') return true;
  int dots = 0;
  size_t digits = 0;
  for (char c : host) {
    if (c == '.') {
      if (digits == 0) return false;
      ++dots;
      digits = 0;
    } else if (c >= '0' && c <= '9') {
      if (++digits > 3) return false;
    } else {
      return false;
    }
  }
  return dots == 3 && digits > 0;
}

bool IsSharedRoot(std::string_view host) {
  return Contains(std::begin(kSharedRoots), std::end(kSharedRoots), host);
}

bool BelowSharedRoot(std::string_view host) {
  for (std::string_view root : kSharedRoots) {
    if (host.size() > root.size() && EndsWith(host, root) && host[host.size() - root.size() - 1] == '.') return true;
  }
  return false;
}

bool IsSharedTree(std::string_view host) {
  // A user subdomain of a hosting root is that user's site, even inside a big service (bucket.storage.googleapis.com).
  if (BelowSharedRoot(host)) return false;
  for (std::string_view root : kSharedTrees) {
    if (host == root) return true;
    if (host.size() > root.size() && EndsWith(host, root) && host[host.size() - root.size() - 1] == '.') {
      return true;
    }
  }
  return false;
}

bool IsTooBroadForHostEntry(std::string_view host) {
  if (IsIpHost(host)) return false;
  if (IsSharedRoot(host) || IsSharedTree(host)) return true;
  // A public suffix ("com", "co.uk", "github.io") or a name the list cannot place.
  return passwords::PslRegistrableDomain(host, /*include_private=*/true).empty();
}

uint64_t HashKey(std::string_view key) {
  uint64_t h = 1469598103934665603ull;  // FNV-1a 64 ...
  for (unsigned char c : key) {
    h ^= c;
    h *= 1099511628211ull;
  }
  // ... with splitmix64's finalizer for a better spread of the low bits.
  h ^= h >> 30;
  h *= 0xbf58476d1ce4e5b9ull;
  h ^= h >> 27;
  h *= 0x94d049bb133111ebull;
  h ^= h >> 31;
  return h;
}

bool MakeUrlKeys(std::string_view url, UrlKeys* out) {
  const size_t colon = url.find("://");
  if (colon == std::string_view::npos) return false;
  const std::string scheme = LowerCopy(url.substr(0, colon));
  if (scheme != "http" && scheme != "https") return false;
  std::string_view rest = url.substr(colon + 3);
  if (const size_t hash = rest.find('#'); hash != std::string_view::npos) rest = rest.substr(0, hash);
  const size_t path_start = rest.find_first_of("/?");
  std::string_view authority = rest.substr(0, path_start);
  std::string_view tail = path_start == std::string_view::npos ? std::string_view() : rest.substr(path_start);
  if (const size_t at = authority.rfind('@'); at != std::string_view::npos) authority = authority.substr(at + 1);
  std::string_view host_part, port;
  if (!SplitAuthority(authority, &host_part, &port)) return false;
  std::string host = LowerCopy(host_part);
  if (!host.empty() && host.back() == '.') host.pop_back();
  if (!ValidHost(host)) return false;
  if ((scheme == "http" && port == "80") || (scheme == "https" && port == "443")) port = {};
  std::string_view path = tail.substr(0, tail.find('?'));
  std::string_view query;
  if (const size_t q = tail.find('?'); q != std::string_view::npos) query = tail.substr(q + 1);
  std::string base = host;
  if (!port.empty()) {
    base.push_back(':');
    base.append(port);
  }
  base.append(path.empty() ? std::string_view("/") : path);
  for (char& c : base) c = Lower(c);
  out->host = std::move(host);
  out->no_query = base;
  out->full = std::move(base);
  if (!query.empty()) {
    out->full.push_back('?');
    for (char c : query) out->full.push_back(Lower(c));
  }
  return true;
}

ListIndex ParseList(std::string_view text, ParseStats* stats) {
  ParseStats local;
  ParseStats& st = stats ? *stats : local;
  st = ParseStats();
  ListIndex index;
  if (StartsWith(text, "\xEF\xBB\xBF")) text.remove_prefix(3);
  size_t pos = 0;
  std::string entry;
  while (pos < text.size()) {
    size_t end = text.find('\n', pos);
    if (end == std::string_view::npos) end = text.size();
    std::string_view line = text.substr(pos, end - pos);
    pos = end + 1;
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) {
      line.remove_suffix(1);
    }
    while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) line.remove_prefix(1);
    if (line.empty() || line.front() == '!' || line.front() == '#' || line.front() == '[') continue;
    // Not supported (and never in the malware-filter lists): exceptions, cosmetic rules, regular
    // expressions, wildcards.
    if (StartsWith(line, "@@") || line.find("##") != std::string_view::npos ||
        line.find("#@#") != std::string_view::npos || line.find("#?#") != std::string_view::npos ||
        line.front() == '/' || line.find('*') != std::string_view::npos) {
      ++st.unsupported;
      continue;
    }
    // Hosts file lines.
    if (StartsWith(line, "0.0.0.0 ") || StartsWith(line, "127.0.0.1 ")) {
      line = line.substr(line.find(' ') + 1);
      while (!line.empty() && line.front() == ' ') line.remove_prefix(1);
      if (const size_t sp = line.find_first_of(" \t"); sp != std::string_view::npos) line = line.substr(0, sp);
    }
    if (StartsWith(line, "||")) {
      line.remove_prefix(2);
    } else if (StartsWith(line, "|")) {
      line.remove_prefix(1);
    }
    if (const size_t opts = line.find('$'); opts != std::string_view::npos) line = line.substr(0, opts);
    while (!line.empty() && (line.back() == '^' || line.back() == '|')) line.remove_suffix(1);
    entry = LowerCopy(line);
    if (StartsWith(entry, "http://")) {
      entry.erase(0, 7);
    } else if (StartsWith(entry, "https://")) {
      entry.erase(0, 8);
    }
    // PhishTank addresses arrive HTML-escaped ("&amp;", even "&amp;amp;").
    for (size_t amp = entry.find("&amp;"); amp != std::string::npos; amp = entry.find("&amp;", amp)) {
      entry.erase(amp + 1, 4);
    }
    if (entry.empty() || entry.find_first_of(" \t\"<>\\") != std::string::npos) {
      ++st.unsupported;
      continue;
    }
    const size_t path_start = entry.find_first_of("/?");
    std::string_view host_part, port;
    if (!SplitAuthority(std::string_view(entry).substr(0, path_start), &host_part, &port)) {
      ++st.unsupported;
      continue;
    }
    std::string host(host_part);
    if (!host.empty() && host.back() == '.') host.pop_back();
    if (!ValidHost(host)) {
      ++st.unsupported;
      continue;
    }
    if (path_start == std::string::npos || entry.substr(path_start) == "/") {
      // A host entry ("host/" too: the whole site). A port is dropped (the host is listed).
      if (IsTooBroadForHostEntry(host)) {
        ++st.shared;
        continue;
      }
      index.hosts.push_back(HashKey(host));
      ++st.hosts;
      continue;
    }
    // An address entry: the same form as UrlKeys (a '/' before a bare query).
    std::string key = host;
    if (!port.empty()) {
      key.push_back(':');
      key.append(port);
    }
    if (entry[path_start] == '?') key.push_back('/');
    key.append(entry, path_start, std::string::npos);
    index.urls.push_back(HashKey(key));
    ++st.urls;
  }
  SortUnique(&index.hosts);
  SortUnique(&index.urls);
  st.hosts = index.hosts.size();
  st.urls = index.urls.size();
  return index;
}

void Matcher::Add(Threat threat, std::shared_ptr<const ListIndex> index) {
  if (!index) return;
  lists_.push_back({threat, std::move(index)});
  std::stable_sort(lists_.begin(), lists_.end(),
                   [](const Entry& a, const Entry& b) { return a.threat < b.threat; });
}

Match Matcher::Check(std::string_view url) const {
  Match match;
  if (lists_.empty()) return match;
  UrlKeys keys;
  if (!MakeUrlKeys(url, &keys)) return match;
  const uint64_t full = HashKey(keys.full);
  const uint64_t no_query = keys.full.size() == keys.no_query.size() ? full : HashKey(keys.no_query);
  // The host and its parent domains ("a.b.example.com", "b.example.com", "example.com", "com"); an IP
  // address only as it is.
  std::array<uint64_t, 12> host_hashes{};
  size_t host_count = 0;
  if (IsIpHost(keys.host)) {
    host_hashes[host_count++] = HashKey(keys.host);
  } else {
    std::string_view h = keys.host;
    while (!h.empty() && host_count < host_hashes.size()) {
      host_hashes[host_count++] = HashKey(h);
      const size_t dot = h.find('.');
      if (dot == std::string_view::npos) break;
      h.remove_prefix(dot + 1);
    }
  }
  for (const Entry& list : lists_) {
    bool hit = false;
    bool by_url = false;
    if (Has(list.index->urls, full) || Has(list.index->urls, no_query)) {
      hit = by_url = true;
    } else {
      for (size_t i = 0; i < host_count && !hit; ++i) hit = Has(list.index->hosts, host_hashes[i]);
    }
    if (hit) {
      match.threat = list.threat;
      match.by_url = by_url;
      match.host = keys.host;
      return match;
    }
  }
  return match;
}

size_t Matcher::entries() const {
  size_t n = 0;
  for (const Entry& e : lists_) n += e.index->entries();
  return n;
}

size_t Matcher::MemoryBytes() const {
  size_t n = sizeof(*this) + lists_.capacity() * sizeof(Entry);
  for (const Entry& e : lists_) n += e.index->MemoryBytes();
  return n;
}

int64_t NextCheckDelay(const shields::UpdateState& state, int64_t now, int64_t startup, int64_t jitter) {
  if (!state.auto_update) return -1;
  jitter = std::clamp<int64_t>(jitter, 0, kMaxJitter);
  int64_t due = startup + kFirstCheckDelay;
  if (state.last_check > 0) due = std::max(due, state.last_check + kUpdateInterval + jitter);
  if (state.last_attempt > state.last_check) {
    due = std::max(due, state.last_attempt + kRetryInterval + jitter / 4);
  }
  // A clock that jumped backwards must not postpone updates for years.
  if (state.last_check > now + kUpdateInterval || state.last_attempt > now + kUpdateInterval) {
    due = startup + kFirstCheckDelay;
  }
  return std::max<int64_t>(0, due - now);
}

shields::FetchDecision EvaluateFetch(const ListSpec& spec, int status, std::string_view body,
                                     std::string_view network_error, size_t min_entries) {
  shields::FetchDecision d;
  if (!network_error.empty() || status == 0) {
    d.error = network_error.empty() ? std::string("network error") : std::string(network_error.substr(0, 200));
    return d;
  }
  if (status == 304) {
    d.outcome = shields::FetchOutcome::kNotModified;
    return d;
  }
  if (status != 200) {
    d.error = "HTTP " + std::to_string(status);
    return d;
  }
  if (body.size() > spec.max_bytes) {
    d.error = "list too large";
    return d;
  }
  // Not HTML, not binary, enough entries (Shields' check for a plausible list, on the first MB: it refuses
  // texts over its own 16 MB limit, and the first MB of a real list holds thousands of entries).
  if (!shields::LooksLikeFilterList(body.substr(0, 1024 * 1024), std::max<size_t>(1, min_entries))) {
    d.error = "not a list of sites";
    return d;
  }
  d.outcome = shields::FetchOutcome::kUpdated;
  return d;
}

std::string BuildWarningPageUrl(const WarningInfo& info) {
  std::string target = info.url.substr(0, kMaxWarningTargetUrl);
  std::string url = kWarningPageUrlPrefix;
  url += "?url=";
  AppendEncoded(&url, target);
  url += "&threat=";
  url += ThreatName(info.threat);
  url += info.by_url ? "&match=url" : "&match=host";
  return url;
}

bool ParseWarningPageUrl(std::string_view url, WarningInfo* out) {
  constexpr std::string_view kPrefix = kWarningPageUrlPrefix;
  if (url.size() < kPrefix.size() || LowerCopy(url.substr(0, kPrefix.size())) != kPrefix) return false;
  std::string_view rest = url.substr(kPrefix.size());
  if (rest.empty() || rest.front() != '?') return false;
  rest.remove_prefix(1);
  if (const size_t hash = rest.find('#'); hash != std::string_view::npos) rest = rest.substr(0, hash);
  WarningInfo info;
  while (!rest.empty()) {
    const size_t amp = rest.find('&');
    const std::string_view pair = rest.substr(0, amp);
    rest = amp == std::string_view::npos ? std::string_view() : rest.substr(amp + 1);
    const size_t eq = pair.find('=');
    if (eq == std::string_view::npos) continue;
    const std::string_view key = pair.substr(0, eq);
    const std::string value = Decode(pair.substr(eq + 1));
    if (key == "url") {
      info.url = value;
    } else if (key == "threat") {
      info.threat = ParseThreat(value);
    } else if (key == "match") {
      info.by_url = value == "url";
    }
  }
  UrlKeys keys;
  if (info.url.empty() || info.url.size() > kMaxWarningTargetUrl || !MakeUrlKeys(info.url, &keys)) return false;
  for (unsigned char c : info.url) {
    if (c < 0x20 || c == 0x7f) return false;
  }
  *out = std::move(info);
  return true;
}

}  // namespace veyra::safebrowsing
