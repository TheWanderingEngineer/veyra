#include "app/features/reliability/core/maintenance.h"

#include <algorithm>
#include <charconv>

namespace veyra::reliability {
namespace {

bool EndsWith(std::string_view s, std::string_view suffix) {
  return s.size() >= suffix.size() && s.substr(s.size() - suffix.size()) == suffix;
}

bool ParseInt(std::string_view s, int64_t* out) {
  int64_t v = 0;
  const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
  if (ec != std::errc() || ptr != s.data() + s.size()) return false;
  *out = v;
  return true;
}

}  // namespace

bool IsProtectedDatabaseName(std::string_view name) {
  if (!EndsWith(name, ".db") || name.size() <= 3 || name.size() > 64) return false;
  for (char c : name.substr(0, name.size() - 3)) {
    const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                    c == '_' || c == '-';
    if (!ok) return false;
  }
  return true;
}

bool BackupDue(int64_t now_ms, int64_t newest_backup_ms) {
  if (newest_backup_ms <= 0) return true;
  if (newest_backup_ms > now_ms + kHourMs) return true;  // Clock went back.
  return now_ms - newest_backup_ms >= kDayMs - kBackupSlackMs;
}

bool CheckDue(int64_t now_ms, int64_t last_check_ms) {
  return BackupDue(now_ms, last_check_ms);
}

int64_t NextRunDelay(int64_t now_ms, int64_t last_check_ms,
                     const std::vector<int64_t>& newest_backups) {
  int64_t due = (last_check_ms > 0 && last_check_ms <= now_ms) ? last_check_ms + kDayMs : now_ms;
  for (int64_t newest : newest_backups) {
    const int64_t at = (newest > 0 && newest <= now_ms + kHourMs) ? newest + kDayMs : now_ms;
    due = std::min(due, at);
  }
  return std::clamp<int64_t>(due - now_ms, kMinIntervalMs, kDayMs);
}

bool EnoughSpaceForBackup(uint64_t available_bytes, uint64_t db_bytes) {
  return available_bytes >= db_bytes && available_bytes - db_bytes >= kBackupReserveBytes;
}

std::string SerializeState(const State& state) {
  return "lastRun=" + std::to_string(state.last_run_ms) + "\n" +
         "lastCheck=" + std::to_string(state.last_check_ms) + "\n" +
         "lastCheckOk=" + (state.last_check_ok ? "1" : "0") + "\n" +
         "running=" + (state.running ? "1" : "0") + "\n";
}

State ParseState(std::string_view text) {
  State state;
  while (!text.empty()) {
    const size_t nl = text.find('\n');
    std::string_view line = text.substr(0, nl);
    text = nl == std::string_view::npos ? std::string_view() : text.substr(nl + 1);
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    const size_t eq = line.find('=');
    if (eq == std::string_view::npos) continue;
    const std::string_view key = line.substr(0, eq);
    int64_t v = 0;
    if (!ParseInt(line.substr(eq + 1), &v)) continue;
    if (key == "lastRun") state.last_run_ms = std::max<int64_t>(v, 0);
    else if (key == "lastCheck") state.last_check_ms = std::max<int64_t>(v, 0);
    else if (key == "lastCheckOk") state.last_check_ok = v != 0;
    else if (key == "running") state.running = v != 0;
  }
  return state;
}

std::string DatabaseLabel(std::string_view stem) {
  static constexpr struct {
    const char* stem;
    const char* label;
  } kLabels[] = {
      {"bookmarks", "bookmarks"},
      {"history", "history"},
      {"session", "open tabs and windows"},
      {"prefs", "settings"},
      {"newtab", "new tab page settings"},
      {"shields", "Shields site settings"},
      {"downloads", "downloads list"},
      {"profiles", "profile list"},
      {"workspace", "workspace boards and timers"},
  };
  for (const auto& l : kLabels) {
    if (stem == l.stem) return l.label;
  }
  return std::string(stem);
}

std::string DescribeAge(int64_t now_ms, int64_t then_ms) {
  const int64_t age = now_ms - then_ms;
  if (then_ms <= 0) return "at an unknown time";
  if (age < kHourMs) return "less than an hour ago";
  if (age < kDayMs) {
    const int64_t hours = age / kHourMs;
    return hours == 1 ? "1 hour ago" : std::to_string(hours) + " hours ago";
  }
  const int64_t days = age / kDayMs;
  if (days == 1) return "yesterday";
  return std::to_string(days) + " days ago";
}

bool IsCrashDumpName(std::string_view name) { return EndsWith(name, ".dmp") && name.size() > 4; }

}  // namespace veyra::reliability
