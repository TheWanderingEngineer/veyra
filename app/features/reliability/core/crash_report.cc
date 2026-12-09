// Covers: REL-011

#include "app/features/reliability/core/crash_report.h"

#include <cstdint>
#include <cstdio>
#include <ctime>

namespace veyra::reliability {

namespace {

void Put16(std::string* out, uint32_t v) {
  out->push_back(static_cast<char>(v & 0xFF));
  out->push_back(static_cast<char>((v >> 8) & 0xFF));
}
void Put32(std::string* out, uint32_t v) {
  Put16(out, v & 0xFFFF);
  Put16(out, v >> 16);
}
uint32_t Get16(std::string_view d, size_t at) {
  return static_cast<uint8_t>(d[at]) | (static_cast<uint32_t>(static_cast<uint8_t>(d[at + 1])) << 8);
}
uint32_t Get32(std::string_view d, size_t at) { return Get16(d, at) | (Get16(d, at + 2) << 16); }

bool LocalTm(int64_t time_ms, std::tm* out) {
  const std::time_t t = static_cast<std::time_t>(time_ms / 1000);
#if defined(_WIN32)
  return localtime_s(out, &t) == 0;
#else
  return localtime_r(&t, out) != nullptr;
#endif
}
bool UtcTm(int64_t time_ms, std::tm* out) {
  const std::time_t t = static_cast<std::time_t>(time_ms / 1000);
#if defined(_WIN32)
  return gmtime_s(out, &t) == 0;
#else
  return gmtime_r(&t, out) != nullptr;
#endif
}

// MS-DOS date and time of a zip entry (local time, 2 s resolution).
void DosTime(int64_t time_ms, uint32_t* time, uint32_t* date) {
  std::tm tm{};
  if (time_ms <= 0 || !LocalTm(time_ms, &tm) || tm.tm_year < 80) {
    *time = 0;
    *date = (1 << 5) | 1;  // 1980-01-01
    return;
  }
  *time = static_cast<uint32_t>((tm.tm_hour << 11) | (tm.tm_min << 5) | (tm.tm_sec / 2));
  *date = static_cast<uint32_t>(((tm.tm_year - 80) << 9) | ((tm.tm_mon + 1) << 5) | tm.tm_mday);
}

std::string Hex(uint64_t v) {
  char buf[24];
  std::snprintf(buf, sizeof(buf), "0x%llX", static_cast<unsigned long long>(v));
  return buf;
}

bool IsSchemeChar(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '+' ||
         c == '-' || c == '.';
}
bool EndsUrl(char c) {
  return c == ' ' || c == '\t' || c == '"' || c == '\'' || c == '<' || c == '>' || c == '\r' ||
         c == '\n' || c == ')' || c == ']' || c == ',';
}

}  // namespace

uint32_t Crc32(std::string_view data, uint32_t crc) {
  static uint32_t table[256];
  static const bool ready = [] {
    for (uint32_t i = 0; i < 256; ++i) {
      uint32_t c = i;
      for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
      table[i] = c;
    }
    return true;
  }();
  (void)ready;
  crc = ~crc;
  for (unsigned char b : data) crc = table[(crc ^ b) & 0xFF] ^ (crc >> 8);
  return ~crc;
}

std::string BuildZip(const std::vector<ZipEntry>& entries) {
  std::string out;
  std::string central;
  for (const ZipEntry& e : entries) {
    uint32_t time = 0, date = 0;
    DosTime(e.time_ms, &time, &date);
    const uint32_t crc = Crc32(e.data);
    const uint32_t size = static_cast<uint32_t>(e.data.size());
    const uint32_t offset = static_cast<uint32_t>(out.size());
    Put32(&out, 0x04034b50);
    Put16(&out, 20);       // Version needed: 2.0.
    Put16(&out, 0x0800);   // UTF-8 names.
    Put16(&out, 0);        // Stored.
    Put16(&out, time);
    Put16(&out, date);
    Put32(&out, crc);
    Put32(&out, size);
    Put32(&out, size);
    Put16(&out, static_cast<uint32_t>(e.name.size()));
    Put16(&out, 0);
    out += e.name;
    out += e.data;

    Put32(&central, 0x02014b50);
    Put16(&central, 20);  // Made by: MS-DOS / 2.0.
    Put16(&central, 20);
    Put16(&central, 0x0800);
    Put16(&central, 0);
    Put16(&central, time);
    Put16(&central, date);
    Put32(&central, crc);
    Put32(&central, size);
    Put32(&central, size);
    Put16(&central, static_cast<uint32_t>(e.name.size()));
    Put16(&central, 0);  // Extra.
    Put16(&central, 0);  // Comment.
    Put16(&central, 0);  // Disk.
    Put16(&central, 0);  // Internal attributes.
    Put32(&central, 0);  // External attributes.
    Put32(&central, offset);
    central += e.name;
  }
  const uint32_t central_offset = static_cast<uint32_t>(out.size());
  out += central;
  Put32(&out, 0x06054b50);
  Put16(&out, 0);
  Put16(&out, 0);
  Put16(&out, static_cast<uint32_t>(entries.size()));
  Put16(&out, static_cast<uint32_t>(entries.size()));
  Put32(&out, static_cast<uint32_t>(central.size()));
  Put32(&out, central_offset);
  Put16(&out, 0);
  return out;
}

bool ReadZip(std::string_view zip, std::vector<ZipEntry>* out) {
  out->clear();
  if (zip.size() < 22) return false;
  const size_t eocd = zip.size() - 22;  // BuildZip writes no comment.
  if (Get32(zip, eocd) != 0x06054b50) return false;
  const uint32_t count = Get16(zip, eocd + 10);
  const uint32_t cd_size = Get32(zip, eocd + 12);
  size_t at = Get32(zip, eocd + 16);
  if (at > eocd || cd_size > eocd - at) return false;
  for (uint32_t i = 0; i < count; ++i) {
    if (at + 46 > eocd || Get32(zip, at) != 0x02014b50) return false;
    const uint32_t method = Get16(zip, at + 10);
    const uint32_t crc = Get32(zip, at + 16);
    const uint32_t csize = Get32(zip, at + 20);
    const uint32_t usize = Get32(zip, at + 24);
    const uint32_t name_len = Get16(zip, at + 28);
    const uint32_t extra = Get16(zip, at + 30);
    const uint32_t comment = Get16(zip, at + 32);
    const size_t local = Get32(zip, at + 42);
    if (method != 0 || csize != usize || at + 46 + name_len > eocd) return false;
    ZipEntry e;
    e.name = std::string(zip.substr(at + 46, name_len));
    if (local + 30 > zip.size() || Get32(zip, local) != 0x04034b50) return false;
    const size_t data = local + 30 + Get16(zip, local + 26) + Get16(zip, local + 28);
    if (data > zip.size() || usize > zip.size() - data) return false;
    e.data = std::string(zip.substr(data, usize));
    if (Crc32(e.data) != crc) return false;
    out->push_back(std::move(e));
    at += 46 + name_len + extra + comment;
  }
  return true;
}

std::string RedactLogLine(std::string_view line, std::string_view home) {
  std::string out;
  out.reserve(line.size());
  size_t i = 0;
  while (i < line.size()) {
    // "scheme://": walk back over the scheme already copied.
    if (line.compare(i, 3, "://") == 0) {
      size_t s = out.size();
      while (s > 0 && IsSchemeChar(out[s - 1])) --s;
      if (s < out.size()) {
        out += "://\xE2\x80\xA6";  // "://…"
        i += 3;
        while (i < line.size() && !EndsUrl(line[i])) ++i;
        continue;
      }
    }
    out.push_back(line[i++]);
  }
  if (home.size() > 3) {
    // Either slash style; compare case-sensitively (paths are logged as given).
    std::string alt(home);
    for (char& c : alt) c = c == '\\' ? '/' : c == '/' ? '\\' : c;
    for (const std::string& h : {std::string(home), alt}) {
      for (size_t p = out.find(h); p != std::string::npos; p = out.find(h, p + 1)) {
        out.replace(p, h.size(), "~");
      }
    }
  }
  return out;
}

std::string RedactedLogTail(std::string_view log, std::string_view home, size_t max_lines) {
  if (max_lines == 0) return {};
  std::string_view body = log;
  if (!body.empty() && body.back() == '\n') body.remove_suffix(1);
  // Walk back over newlines: after the n-th one from the end start the last n lines.
  size_t start = 0;
  size_t found = 0;
  size_t pos = body.size();
  while (pos > 0) {
    const size_t nl = body.rfind('\n', pos - 1);
    if (nl == std::string_view::npos) break;
    if (++found == max_lines) {
      start = nl + 1;
      break;
    }
    pos = nl;
  }
  std::string out;
  std::string_view rest = body.substr(start);
  while (!rest.empty()) {
    const size_t nl = rest.find('\n');
    std::string_view line = rest.substr(0, nl);
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    out += RedactLogLine(line, home);
    out += '\n';
    if (nl == std::string_view::npos) break;
    rest.remove_prefix(nl + 1);
  }
  return out;
}

std::string FormatLocalTime(int64_t time_ms) {
  std::tm local{}, utc{};
  if (time_ms <= 0 || !LocalTm(time_ms, &local) || !UtcTm(time_ms, &utc)) return "unknown";
  char buf[96];
  std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d:%02d (UTC %04d-%02d-%02d %02d:%02d:%02d)",
                local.tm_year + 1900, local.tm_mon + 1, local.tm_mday, local.tm_hour, local.tm_min,
                local.tm_sec, utc.tm_year + 1900, utc.tm_mon + 1, utc.tm_mday, utc.tm_hour,
                utc.tm_min, utc.tm_sec);
  return buf;
}

std::string CrashReportFileName(int64_t time_ms) {
  std::tm tm{};
  if (time_ms <= 0 || !LocalTm(time_ms, &tm)) return "Veyra crash report.zip";
  char buf[64];
  std::snprintf(buf, sizeof(buf), "Veyra crash report %04d-%02d-%02d %02d-%02d.zip",
                tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min);
  return buf;
}

std::string CrashReportText(const CrashReportInput& in) {
  const MinidumpInfo& d = in.dump;
  const int64_t when = d.time_ms > 0 ? d.time_ms : in.dump_time_ms;
  std::string t;
  t += "Veyra crash report\n";
  t += "==================\n";
  t += "Nothing in this file was sent anywhere. It holds no passwords, cookies or page contents\n";
  t += "beyond what the crashed process had in memory (the .dmp file); URLs in the log are cut\n";
  t += "to their scheme.\n\n";
  t += "Veyra version: " + in.veyra_version + "\n";
  if (!in.engine.empty()) t += "Engine:        " + in.engine + "\n";
  t += "OS (now):      " + in.host_os + "\n";
  t += "OS (crash):    " + (d.os.empty() ? std::string("unknown") : d.os) +
       (d.cpu.empty() ? std::string() : ", " + d.cpu) + "\n";
  t += "Crash time:    " + FormatLocalTime(when) + "\n";
  t += "Process:       " + ProcessTypeLabel(d.process_type) +
       (d.process_type.empty() ? std::string() : " [" + d.process_type + "]") +
       (d.pid ? ", pid " + std::to_string(d.pid) : std::string()) + "\n";
  if (d.has_exception) {
    t += "Exception:     code " + Hex(d.exception_code) + " at " + Hex(d.exception_address) + "\n";
  }
  t += "Dump file:     " + in.dump_name + " (" + std::to_string(in.dump_bytes) + " bytes)" +
       (in.dump_parsed ? "" : " - could not be read") + "\n";
  for (const std::string& n : in.notes) t += n + "\n";
  if (!d.annotations.empty()) {
    t += "\nCrash keys\n----------\n";
    for (const auto& [k, v] : d.annotations) {
      // Crash keys may hold URLs (e.g. "url-chunk"): cut them like the log.
      t += k + " = " + RedactLogLine(v, "") + "\n";
    }
  }
  if (!d.modules.empty()) {
    t += "\nModules (base, size, debug file, debug id, path)\n";
    t += "------------------------------------------------\n";
    for (const MinidumpModule& m : d.modules) {
      std::string path = m.path;
      const size_t slash = path.find_last_of("/\\");
      if (slash != std::string::npos) path = path.substr(slash + 1);  // No user folders.
      t += Hex(m.base) + " " + Hex(m.size) + " " +
           (m.debug_file.empty() ? std::string("-") : m.debug_file) + " " +
           (m.debug_id.empty() ? std::string("-") : m.debug_id) + " " + path + "\n";
    }
  }
  return t;
}

int64_t ParseSeenMarker(std::string_view text) {
  if (text.compare(0, 5, "seen ") != 0) return 0;
  int64_t v = 0;
  for (size_t i = 5; i < text.size() && text[i] >= '0' && text[i] <= '9'; ++i) {
    if (v > (INT64_MAX - 9) / 10) return 0;
    v = v * 10 + (text[i] - '0');
  }
  return v;
}

std::string SerializeSeenMarker(int64_t seen_ms) { return "seen " + std::to_string(seen_ms) + "\n"; }

int PickCrashLog(int64_t crash_ms, bool browser, int64_t run_start_ms,
                 const std::vector<int64_t>& log_mtimes_ms) {
  if (crash_ms >= run_start_ms) return log_mtimes_ms.empty() || log_mtimes_ms[0] <= 0 ? -1 : 0;
  // After Veyra itself crashed, its other processes may still log a line or
  // two; file times have a coarse resolution on some file systems.
  constexpr int64_t kSlackMs = 5000;
  int best = -1;
  for (size_t i = 1; i < log_mtimes_ms.size(); ++i) {
    const int64_t t = log_mtimes_ms[i];
    if (t <= 0) continue;
    const int64_t best_t = best < 0 ? 0 : log_mtimes_ms[static_cast<size_t>(best)];
    if (browser) {
      if (t <= crash_ms + kSlackMs && (best < 0 || t > best_t)) best = static_cast<int>(i);
    } else if (t >= crash_ms && (best < 0 || t < best_t)) {
      best = static_cast<int>(i);
    }
  }
  return best;
}

}  // namespace veyra::reliability
