#include "app/core/private_browsing.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <system_error>

#include "app/services/util/utf8_path.h"

namespace veyra {
namespace {

bool StartsWithHtmlTag(std::string_view s) {
  // "<html" followed by whitespace, '>' or '/'; case-insensitive.
  static constexpr std::string_view kTag = "<html";
  if (s.size() <= kTag.size()) return false;
  for (size_t i = 0; i < kTag.size(); ++i) {
    if (std::tolower(static_cast<unsigned char>(s[i])) != kTag[i]) return false;
  }
  const char next = s[kTag.size()];
  return next == '>' || next == '/' || std::isspace(static_cast<unsigned char>(next));
}

}  // namespace

std::string MarkHtmlPrivate(std::string html) {
  for (size_t pos = html.find('<'); pos != std::string::npos;
       pos = html.find('<', pos + 1)) {
    if (!StartsWithHtmlTag(std::string_view(html).substr(pos))) continue;
    const size_t end = html.find('>', pos);
    if (end == std::string::npos) return html;
    const std::string_view tag = std::string_view(html).substr(pos, end - pos);
    if (tag.find("data-private") != std::string_view::npos) return html;
    html.insert(pos + 5, " data-private");
    return html;
  }
  return html;
}

std::string WindowTitle(std::string_view tab_title, bool is_private) {
  std::string title;
  if (!tab_title.empty()) {
    title.append(tab_title);
    title.append(" - ");
  }
  title.append("Veyra");
  if (is_private) title.append(" (Private)");
  return title;
}

DirSnapshot SnapshotDirectory(const std::filesystem::path& root,
                              const std::vector<std::string>& exclude) {
  namespace fs = std::filesystem;
  DirSnapshot out;
  std::error_code ec;
  fs::recursive_directory_iterator it(
      root, fs::directory_options::skip_permission_denied, ec);
  for (; !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
    std::error_code fec;
    if (!it->is_regular_file(fec) || fec) continue;
    const std::u8string rel8 = it->path().lexically_relative(root).generic_u8string();
    const std::string rel(rel8.begin(), rel8.end());
    if (std::find(exclude.begin(), exclude.end(), rel) != exclude.end()) continue;
    // Size and time from the file itself, not the directory entry: on Windows
    // the entry is a copy in the folder's index (what FindNextFile returns)
    // that NTFS may refresh late, when some handle to the file is closed.
    // Seen 2026-12-14: newtab.db-wal, written at startup and kept open by its
    // SQLite connection, looked "modified" during the private window test
    // although its own write time never changed; the live background
    // cleanup's read-only open/close 20 s after start refreshed the entry.
    FileStamp stamp;
    stamp.size = fs::file_size(it->path(), fec);
    if (fec) continue;
    const auto time = fs::last_write_time(it->path(), fec);
    if (fec) continue;
    stamp.mtime = static_cast<int64_t>(time.time_since_epoch().count());
    out.emplace(rel, stamp);
  }
  return out;
}

SnapshotDiff DiffSnapshots(const DirSnapshot& before, const DirSnapshot& after) {
  SnapshotDiff diff;
  for (const auto& [path, stamp] : after) {
    auto it = before.find(path);
    if (it == before.end()) {
      diff.added.push_back(path);
    } else if (!(it->second == stamp)) {
      diff.modified.push_back(path);
    }
  }
  for (const auto& [path, stamp] : before) {
    if (!after.count(path)) diff.removed.push_back(path);
  }
  return diff;
}

bool FileContainsToken(const std::filesystem::path& file,
                       std::string_view token,
                       uint64_t max_bytes) {
  if (token.empty()) return false;
  std::error_code ec;
  const uint64_t size = std::filesystem::file_size(file, ec);
  if (ec || size > max_bytes) return false;
  std::ifstream in(file, std::ios::binary);
  if (!in) return false;

  std::string wide;  // UTF-16LE form of the ASCII token.
  for (char c : token) {
    wide.push_back(c);
    wide.push_back('\0');
  }
  // Chunked scan; the overlap keeps matches that straddle two chunks.
  const size_t overlap = wide.size();
  constexpr size_t kChunk = 1 << 20;
  std::string buffer;
  std::string chunk(kChunk, '\0');
  while (in) {
    in.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
    const std::streamsize got = in.gcount();
    if (got <= 0) break;
    buffer.append(chunk.data(), static_cast<size_t>(got));
    if (buffer.find(token) != std::string::npos ||
        buffer.find(wide) != std::string::npos) {
      return true;
    }
    if (buffer.size() > overlap) buffer.erase(0, buffer.size() - overlap);
  }
  return false;
}

std::vector<std::string> FindToken(const std::filesystem::path& root,
                                   std::string_view token,
                                   const std::vector<std::string>& exclude) {
  std::vector<std::string> hits;
  for (const auto& [rel, stamp] : SnapshotDirectory(root, exclude)) {
    if (FileContainsToken(root / veyra::PathFromUtf8(rel), token)) {
      hits.push_back(rel);
    }
  }
  return hits;
}

bool IsKnownIdleWrite(std::string_view path) {
  static constexpr std::string_view kIdleWrites[] = {
      // Disk cache index of the normal profile's service worker scripts,
      // flushed on a timer.
      "Default/Service Worker/ScriptCache/index-dir/the-real-index",
      // Storage quota bookkeeping of the normal profile.
      "Default/WebStorage/QuotaManager",
      "Default/WebStorage/QuotaManager-journal",
      // Network quality estimate of the normal profile's network context.
      "Default/Network/Network Persistent State",
      // Installation-wide extension download cache metadata.
      "extensions_crx_cache/metadata.json",
  };
  // Installation-wide cache of compiled GPU shaders (Skia Ganesh). It holds
  // shader programs only, no URLs, page content or cookies, is shared by every
  // window, and Chrome's Incognito writes it the same way. Keeping it lets
  // windows draw sooner (round 7, docs/KNOWN_GAPS.md "GPU shader cache").
  static constexpr std::string_view kShaderCacheDir = "GrShaderCache/";
  if (path.substr(0, kShaderCacheDir.size()) == kShaderCacheDir &&
      path.find('/', kShaderCacheDir.size()) == std::string_view::npos) {
    return true;
  }
  for (std::string_view p : kIdleWrites) {
    if (p == path) return true;
    // Chromium writes these files atomically through "<name><guid>.tmp",
    // which a snapshot can catch mid-write.
    if (path.size() > p.size() + 4 && path.substr(0, p.size()) == p &&
        path.substr(path.size() - 4) == ".tmp" &&
        path.find('/', p.size()) == std::string_view::npos) {
      return true;
    }
  }
  return false;
}

std::vector<std::string> ChangedKeys(const FlatJson& before, const FlatJson& after) {
  std::vector<std::string> keys;
  for (const auto& [key, value] : after) {
    auto it = before.find(key);
    if (it == before.end() || it->second != value) keys.push_back(key);
  }
  for (const auto& [key, value] : before) {
    if (!after.count(key)) keys.push_back(key);
  }
  std::sort(keys.begin(), keys.end());
  return keys;
}

bool IsAllowedLocalStateChange(std::string_view key_path) {
  const size_t dot = key_path.rfind('.');
  const std::string_view leaf =
      dot == std::string_view::npos ? key_path : key_path.substr(dot + 1);
  static constexpr std::string_view kAllowedLeaves[] = {
      "session_id_generator_last_value",  // Tab/window id counter.
      "total_tab_count_max",              // Browser statistics.
      "window_count_max",
      "enterprise_label",  // Profile attribute, filled in lazily.
      // Windows: when the OS account password last changed, read from the OS
      // by Chromium's password manager on a delayed startup task (seen in
      // the 2026-11-25 audit runs); nothing from any window.
      "os_password_last_changed",
  };
  for (std::string_view allowed : kAllowedLeaves) {
    if (leaf == allowed) return true;
  }
  return false;
}

}  // namespace veyra
