#include "app/services/update/update_policy.h"

#include <algorithm>
#include <filesystem>

#include "app/services/update/package.h"
#include "app/services/util/utf8_path.h"

namespace veyra::update {
namespace {

std::string Clean(std::string_view value) {
  std::string out(value);
  for (char& c : out) {
    if (c == '\t' || c == '\r' || c == '\n') c = ' ';
  }
  return out;
}

int64_t ParseInt(std::string_view s) {
  if (s.empty() || s.size() > 18) return 0;
  int64_t v = 0;
  for (char c : s) {
    if (c < '0' || c > '9') return 0;
    v = v * 10 + (c - '0');
  }
  return v;
}

}  // namespace

std::string SerializeClientState(const ClientState& s) {
  std::string out;
  out += "feed_url\t" + Clean(s.feed_url) + "\n";
  out += "channel\t" + std::string(ChannelName(s.channel)) + "\n";
  out += std::string("auto_check\t") + (s.auto_check ? "1" : "0") + "\n";
  out += "last_check\t" + std::to_string(s.last_check) + "\n";
  out += "last_attempt\t" + std::to_string(s.last_attempt) + "\n";
  out += "failures\t" + std::to_string(s.failures) + "\n";
  out += "last_error\t" + Clean(s.last_error) + "\n";
  return out;
}

ClientState ParseClientState(std::string_view text) {
  ClientState s;
  while (!text.empty()) {
    const size_t nl = text.find('\n');
    std::string_view line = text.substr(0, nl);
    text = nl == std::string_view::npos ? std::string_view() : text.substr(nl + 1);
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    const size_t tab = line.find('\t');
    if (tab == std::string_view::npos) continue;
    const std::string_view key = line.substr(0, tab);
    const std::string_view value = line.substr(tab + 1);
    if (key == "feed_url") {
      if (IsValidFeedUrl(value)) s.feed_url = std::string(value);
    } else if (key == "channel") {
      s.channel = ParseChannel(value).value_or(Channel::kStable);
    } else if (key == "auto_check") {
      s.auto_check = value != "0";
    } else if (key == "last_check") {
      s.last_check = ParseInt(value);
    } else if (key == "last_attempt") {
      s.last_attempt = ParseInt(value);
    } else if (key == "failures") {
      s.failures = static_cast<int>(std::min<int64_t>(ParseInt(value), 1000));
    } else if (key == "last_error") {
      s.last_error = std::string(value.substr(0, 300));
    }
  }
  return s;
}

int64_t RetryDelay(const Schedule& schedule, int failures) {
  int64_t delay = schedule.retry_base;
  for (int i = 1; i < failures && delay < schedule.retry_max; ++i) delay *= 2;
  return std::min(delay, schedule.retry_max);
}

int64_t NextCheckDelay(const ClientState& state, const Schedule& schedule, int64_t now,
                       int64_t startup) {
  if (!state.auto_check) return -1;
  const int64_t earliest = startup + schedule.first_delay;
  int64_t due;
  // The launch check: nothing tried in this run yet (an attempt "after now" is
  // a clock set back, not one of this run's).
  const bool tried_this_run = state.last_attempt >= startup && state.last_attempt <= now;
  if (state.last_attempt <= 0 || !tried_this_run) {
    due = earliest;
  } else if (state.failures > 0) {
    due = state.last_attempt + RetryDelay(schedule, state.failures);
  } else {
    due = std::max(state.last_check, state.last_attempt) + schedule.interval;
  }
  // A clock set back (last check "in the future") must not stall checks for
  // longer than one interval.
  if (state.last_attempt > now) due = std::min(due, now + schedule.interval);
  due = std::max(due, earliest);
  return std::max<int64_t>(0, due - now);
}

std::string_view OffReasonName(OffReason reason) {
  switch (reason) {
    case OffReason::kNone: return "";
    case OffReason::kNotInstalled: return "not-installed";
    case OffReason::kNoFeed: return "no-feed";
    case OffReason::kNoKey: return "no-key";
    case OffReason::kUnsupported: return "unsupported";
    case OffReason::kTranslocated: return "translocated";
    case OffReason::kNotWritable: return "not-writable";
  }
  return "";
}

OffReason ComputeOffReason(bool supported, bool installed, bool has_keys,
                           std::string_view feed_url, OffReason not_installed) {
  if (!supported) return OffReason::kUnsupported;
  if (!installed) {
    return not_installed == OffReason::kTranslocated || not_installed == OffReason::kNotWritable
               ? not_installed
               : OffReason::kNotInstalled;
  }
  if (!has_keys) return OffReason::kNoKey;
  if (feed_url.empty()) return OffReason::kNoFeed;
  return OffReason::kNone;
}

std::string OffMessage(OffReason reason) {
  switch (reason) {
    case OffReason::kNone: return "";
    case OffReason::kNotInstalled:
      return "Updates are off: this copy runs from a build folder, not an installation";
    case OffReason::kNoFeed: return "Update server not configured";
    case OffReason::kNoKey: return "Updates are off: this build has no update signing key";
    case OffReason::kUnsupported: return "Automatic updates are not available on this platform yet";
    case OffReason::kTranslocated:
      return "Updates are off: Veyra runs from a temporary or read-only place (move it to Applications)";
    case OffReason::kNotWritable:
      return "Updates are off: Veyra cannot replace itself in the folder it runs from";
  }
  return "";
}

std::string RunningVersion(std::string_view compiled, const std::string& exe_path,
                           bool allow_override) {
  if (allow_override && !exe_path.empty()) {
    const std::filesystem::path file =
        veyra::PathFromUtf8(exe_path).parent_path() / kVersionOverrideFile;
    std::string text;
    if (ReadSmallFile(Utf8Path(file), &text, 64)) {
      while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' ')) {
        text.pop_back();
      }
      if (IsVersion(text)) return text;
    }
  }
  return std::string(compiled);
}

Offer EvaluateOffer(const Version& offered, const Version& running,
                    const std::vector<std::string>& skipped, std::string_view staged) {
  if (!(offered > running)) return Offer::kUpToDate;
  const std::string v = offered.ToString();
  if (std::find(skipped.begin(), skipped.end(), v) != skipped.end()) return Offer::kSkipped;
  if (staged == v) return Offer::kAlreadyStaged;
  return Offer::kInstall;
}

}  // namespace veyra::update
