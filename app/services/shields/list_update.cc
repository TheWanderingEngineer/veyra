#include "app/services/shields/list_update.h"

#include <algorithm>
#include <cstdlib>

#include "app/services/shields/filter_lists.h"

namespace veyra::shields {
namespace {

std::string Clean(std::string_view value) {
  std::string out(value.substr(0, 1024));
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
      }
    }
  }
  return state;
}

}  // namespace veyra::shields
