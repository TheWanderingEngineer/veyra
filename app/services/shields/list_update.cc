#include "app/services/shields/list_update.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>

#include "app/services/shields/filter_lists.h"

namespace veyra::shields {
namespace {

std::string Clean(std::string_view value) {
  std::string out(value.substr(0, 4096));
  for (char& c : out) {
    if (c == '\t' || c == '\r' || c == '\n') c = ' ';
  }
  return out;
}

int64_t ToInt(std::string_view s) {
  if (s.empty()) return 0;
  const std::string tmp(s);
  char* end = nullptr;
  const long long v = std::strtoll(tmp.c_str(), &end, 10);
  return end && *end == '\0' ? static_cast<int64_t>(v) : 0;
}

}  // namespace

int64_t NextCheckDelay(const UpdateState& state, int64_t now, int64_t startup) {
  if (!state.auto_update) return -1;
  int64_t due = startup + kFirstCheckDelay;
  if (state.last_check > 0) due = std::max(due, state.last_check + kUpdateInterval);
  if (state.last_attempt > state.last_check) {
    due = std::max(due, state.last_attempt + kRetryInterval);
  }
  // A clock that jumped backwards must not postpone updates for years.
  if (state.last_check > now + kUpdateInterval) due = startup + kFirstCheckDelay;
  return std::max<int64_t>(0, due - now);
}

std::vector<std::pair<std::string, std::string>> ConditionalHeaders(
    const ListUpdateState& list) {
  std::vector<std::pair<std::string, std::string>> headers;
  if (!list.downloaded) return headers;
  if (!list.etag.empty()) headers.emplace_back("If-None-Match", list.etag);
  if (!list.last_modified.empty()) {
    headers.emplace_back("If-Modified-Since", list.last_modified);
  }
  return headers;
}

FetchDecision EvaluateFetch(int status, std::string_view body,
                            std::string_view network_error) {
  FetchDecision d;
  if (!network_error.empty() || status == 0) {
    d.error = network_error.empty() ? std::string("network error")
                                    : std::string(network_error.substr(0, 200));
    return d;
  }
  if (status == 304) {
    d.outcome = FetchOutcome::kNotModified;
    return d;
  }
  if (status != 200) {
    d.error = "HTTP " + std::to_string(status);
    return d;
  }
  if (body.size() > kMaxListBytes) {
    d.error = "list too large";
    return d;
  }
  if (!LooksLikeFilterList(body)) {
    d.error = "not a filter list";
    return d;
  }
  d.outcome = FetchOutcome::kUpdated;
  return d;
}

bool IsUserListId(std::string_view id) {
  return id.substr(0, sizeof(kUserListPrefix) - 1) == kUserListPrefix;
}

FetchDecision EvaluateUserListFetch(int status, std::string_view body,
                                    std::string_view network_error) {
  FetchDecision d;
  if (!network_error.empty() || status == 0) {
    d.error = network_error.empty() ? std::string("network error")
                                    : std::string(network_error.substr(0, 200));
    return d;
  }
  if (status == 304) {
    d.outcome = FetchOutcome::kNotModified;
    return d;
  }
  if (status != 200) {
    d.error = "HTTP " + std::to_string(status);
    return d;
  }
  if (body.size() > kMaxUserListBytes) {
    d.error = "list too large (the limit is 10 MB)";
    return d;
  }
  if (!LooksLikeFilterList(body, 1)) {
    d.error = "not a filter list";
    return d;
  }
  if (CountRules(body) > kMaxUserListRules) {
    d.error = "too many rules (the limit is 300,000)";
    return d;
  }
  d.outcome = FetchOutcome::kUpdated;
  return d;
}

std::optional<std::string> NormalizeListUrl(std::string_view url, bool allow_http) {
  while (!url.empty() && (url.front() == ' ' || url.front() == '\t')) url.remove_prefix(1);
  while (!url.empty() && (url.back() == ' ' || url.back() == '\t' || url.back() == '\r' ||
                          url.back() == '\n')) {
    url.remove_suffix(1);
  }
  if (url.empty() || url.size() > 2048) return std::nullopt;
  for (char c : url) {
    const unsigned char u = static_cast<unsigned char>(c);
    if (u <= 0x20 || u == 0x7f || c == '\\') return std::nullopt;
  }
  std::string lower_scheme;
  size_t colon = url.find("://");
  if (colon == std::string_view::npos) return std::nullopt;
  for (char c : url.substr(0, colon)) {
    lower_scheme.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
  }
  if (lower_scheme != "https" && !(allow_http && lower_scheme == "http")) return std::nullopt;
  std::string_view rest = url.substr(colon + 3);
  const size_t hash = rest.find('#');
  if (hash != std::string_view::npos) rest = rest.substr(0, hash);
  const size_t path = rest.find_first_of("/?");
  std::string_view authority = rest.substr(0, path);
  if (authority.empty() || authority.find('@') != std::string_view::npos) return std::nullopt;
  std::string host;
  for (char c : authority) host.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
  // Host and optional port: letters, digits, '-', '.', ':' and IPv6 brackets.
  for (char c : host) {
    if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '.' || c == ':' ||
          c == '[' || c == ']')) {
      return std::nullopt;
    }
  }
  if (host.front() == '.' || host.front() == ':') return std::nullopt;
  std::string out = lower_scheme + "://" + host;
  if (path == std::string_view::npos) {
    out.push_back('/');
  } else {
    if (rest[path] == '?') out.push_back('/');
    out.append(rest.substr(path));
  }
  return out;
}

std::string UserListId(std::string_view normalized_url) {
  uint64_t h = 1469598103934665603ull;
  for (unsigned char c : normalized_url) {
    h ^= c;
    h *= 1099511628211ull;
  }
  static constexpr char kHex[] = "0123456789abcdef";
  std::string out(kUserListPrefix);
  for (int i = 15; i >= 0; --i) out.push_back(kHex[(h >> (i * 4)) & 15]);
  return out;
}

std::string SerializeUpdateState(const UpdateState& state) {
  std::string out = "# Veyra Shields list state (process-wide)\n";
  auto line = [&](std::string_view key, std::string_view value) {
    out.append(key);
    out.push_back('\t');
    out.append(Clean(value));
    out.push_back('\n');
  };
  line("autoUpdate", state.auto_update ? "1" : "0");
  line("lastCheck", std::to_string(state.last_check));
  line("lastAttempt", std::to_string(state.last_attempt));
  for (const auto& [id, list] : state.lists) {
    const std::string p = "list." + id + ".";
    line(p + "enabled", list.enabled ? "1" : "0");
    line(p + "downloaded", list.downloaded ? "1" : "0");
    if (!list.etag.empty()) line(p + "etag", list.etag);
    if (!list.last_modified.empty()) line(p + "lastModified", list.last_modified);
    line(p + "updated", std::to_string(list.updated));
    if (!list.error.empty()) line(p + "error", list.error);
    if (!list.url.empty()) line(p + "url", list.url);
    if (!list.title.empty()) line(p + "title", list.title);
    if (list.rules > 0) line(p + "rules", std::to_string(list.rules));
  }
  return out;
}

UpdateState ParseUpdateState(std::string_view text) {
  UpdateState state;
  size_t pos = 0;
  while (pos < text.size()) {
    size_t end = text.find('\n', pos);
    if (end == std::string_view::npos) end = text.size();
    std::string_view line = text.substr(pos, end - pos);
    pos = end + 1;
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    if (line.empty() || line[0] == '#') continue;
    const size_t tab = line.find('\t');
    if (tab == std::string_view::npos) continue;
    const std::string_view key = line.substr(0, tab);
    const std::string_view value = line.substr(tab + 1);
    if (key == "autoUpdate") {
      state.auto_update = value != "0";
    } else if (key == "lastCheck") {
      state.last_check = ToInt(value);
    } else if (key == "lastAttempt") {
      state.last_attempt = ToInt(value);
    } else if (key.substr(0, 5) == "list.") {
      const std::string_view rest = key.substr(5);
      const size_t dot = rest.rfind('.');
      if (dot == std::string_view::npos || dot == 0) continue;
      const std::string id(rest.substr(0, dot));
      const std::string_view field = rest.substr(dot + 1);
      ListUpdateState& list = state.lists[id];
      if (field == "enabled") {
        list.enabled = value != "0";
      } else if (field == "downloaded") {
        list.downloaded = value == "1";
      } else if (field == "etag") {
        list.etag = std::string(value);
      } else if (field == "lastModified") {
        list.last_modified = std::string(value);
      } else if (field == "updated") {
        list.updated = ToInt(value);
      } else if (field == "error") {
        list.error = std::string(value);
      } else if (field == "url") {
        list.url = std::string(value);
      } else if (field == "title") {
        list.title = std::string(value);
      } else if (field == "rules") {
        list.rules = ToInt(value);
      }
    }
  }
  return state;
}

}  // namespace veyra::shields
