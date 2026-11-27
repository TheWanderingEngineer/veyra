#include "app/features/vault/core/name_rules.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <set>

#include "app/features/sync/core/protocol_crypto.h"

namespace veyra::vault {

namespace {

constexpr char kForbidden[] = "/\\:*?\"<>|";

// Byte length of the UTF-8 sequence starting at s[i] (0 if invalid).
size_t SeqLen(std::string_view s, size_t i) {
  const unsigned char c = static_cast<unsigned char>(s[i]);
  size_t n = 0;
  uint32_t cp = 0;
  if (c < 0x80) return 1;
  if ((c & 0xE0) == 0xC0) {
    n = 2;
    cp = c & 0x1F;
  } else if ((c & 0xF0) == 0xE0) {
    n = 3;
    cp = c & 0x0F;
  } else if ((c & 0xF8) == 0xF0) {
    n = 4;
    cp = c & 0x07;
  } else {
    return 0;
  }
  if (i + n > s.size()) return 0;
  for (size_t k = 1; k < n; ++k) {
    const unsigned char cc = static_cast<unsigned char>(s[i + k]);
    if ((cc & 0xC0) != 0x80) return 0;
    cp = (cp << 6) | (cc & 0x3F);
  }
  // Overlong forms, surrogates and values above U+10FFFF are invalid.
  if ((n == 2 && cp < 0x80) || (n == 3 && cp < 0x800) || (n == 4 && cp < 0x10000) || cp > 0x10FFFF ||
      (cp >= 0xD800 && cp <= 0xDFFF)) {
    return 0;
  }
  return n;
}

bool ValidUtf8(std::string_view s) {
  for (size_t i = 0; i < s.size();) {
    const size_t n = SeqLen(s, i);
    if (!n) return false;
    i += n;
  }
  return true;
}

// Invalid bytes become '_'.
std::string SanitizeUtf8(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  for (size_t i = 0; i < s.size();) {
    const size_t n = SeqLen(s, i);
    if (!n) {
      out += '_';
      ++i;
    } else {
      out.append(s.substr(i, n));
      i += n;
    }
  }
  return out;
}

size_t CodePoints(std::string_view s) {
  size_t n = 0;
  for (unsigned char c : s) {
    if ((c & 0xC0) != 0x80) ++n;
  }
  return n;
}

// The first |max| code points of |s| (valid UTF-8).
std::string CutChars(std::string_view s, size_t max) {
  size_t count = 0;
  for (size_t i = 0; i < s.size(); ++i) {
    if ((static_cast<unsigned char>(s[i]) & 0xC0) != 0x80) {
      if (count == max) return std::string(s.substr(0, i));
      ++count;
    }
  }
  return std::string(s);
}

// At most |max| bytes, cut on a character boundary.
std::string CutBytes(std::string_view s, size_t max) {
  if (s.size() <= max) return std::string(s);
  size_t end = max;
  while (end > 0 && (static_cast<unsigned char>(s[end]) & 0xC0) == 0x80) --end;
  return std::string(s.substr(0, end));
}

bool IsControl(unsigned char c) { return c < 0x20 || c == 0x7F; }

std::string AsciiLower(std::string s) {
  for (char& c : s) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return s;
}

std::string Nfc(std::string_view s) {
  auto n = sync::NormalizeNfc(s);
  return n ? *n : std::string(s);
}

// "CON", "com1", "LPT9" ... (the part before the first dot, case-insensitive).
bool IsReservedWindowsName(std::string_view name) {
  const size_t dot = name.find('.');
  std::string base = AsciiLower(std::string(name.substr(0, dot)));
  while (!base.empty() && base.back() == ' ') base.pop_back();
  static const std::set<std::string> kReserved = {"con", "prn", "aux", "nul"};
  if (kReserved.count(base)) return true;
  if (base.size() == 4 && (base.rfind("com", 0) == 0 || base.rfind("lpt", 0) == 0) && base[3] >= '1' &&
      base[3] <= '9') {
    return true;
  }
  return false;
}

std::string TrimSpaces(std::string_view s) {
  while (!s.empty() && s.front() == ' ') s.remove_prefix(1);
  while (!s.empty() && s.back() == ' ') s.remove_suffix(1);
  return std::string(s);
}

std::string TrimWhite(std::string_view s) {
  auto white = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v'; };
  while (!s.empty() && white(s.front())) s.remove_prefix(1);
  while (!s.empty() && white(s.back())) s.remove_suffix(1);
  return std::string(s);
}

// Trailing spaces and dots go (Windows drops them).
std::string StripTail(std::string s) {
  while (!s.empty() && (s.back() == ' ' || s.back() == '.')) s.pop_back();
  return s;
}

std::string_view ExtOf(std::string_view name) {
  const size_t dot = name.rfind('.');
  if (dot == std::string_view::npos || dot == 0) return {};
  const std::string_view ext = name.substr(dot + 1);
  const size_t chars = CodePoints(ext);
  if (chars < 1 || chars > 10) return {};
  return name.substr(dot);
}

struct MimeExt {
  const char* ext;
  const char* mime;
};

constexpr MimeExt kMimes[] = {
    {"png", "image/png"}, {"jpg", "image/jpeg"}, {"jpeg", "image/jpeg"}, {"jfif", "image/jpeg"},
    {"gif", "image/gif"}, {"webp", "image/webp"}, {"avif", "image/avif"}, {"bmp", "image/bmp"},
    {"ico", "image/x-icon"}, {"svg", "image/svg+xml"}, {"heic", "image/heic"}, {"heif", "image/heif"},
    {"tif", "image/tiff"}, {"tiff", "image/tiff"},
    {"mp4", "video/mp4"}, {"m4v", "video/mp4"}, {"webm", "video/webm"}, {"ogv", "video/ogg"},
    {"mov", "video/quicktime"}, {"mkv", "video/x-matroska"}, {"avi", "video/x-msvideo"},
    {"mp3", "audio/mpeg"}, {"m4a", "audio/mp4"}, {"aac", "audio/aac"}, {"ogg", "audio/ogg"},
    {"oga", "audio/ogg"}, {"opus", "audio/ogg"}, {"wav", "audio/wav"}, {"flac", "audio/flac"},
    {"weba", "audio/webm"},
    {"pdf", "application/pdf"}, {"txt", "text/plain"}, {"log", "text/plain"}, {"md", "text/markdown"},
    {"markdown", "text/markdown"}, {"csv", "text/csv"}, {"tsv", "text/tab-separated-values"},
    {"json", "application/json"}, {"xml", "application/xml"}, {"html", "text/html"}, {"htm", "text/html"},
    {"css", "text/css"}, {"js", "text/javascript"}, {"mjs", "text/javascript"}, {"ts", "text/x-typescript"},
    {"py", "text/x-python"}, {"c", "text/x-c"}, {"h", "text/x-c"}, {"cc", "text/x-c++"}, {"cpp", "text/x-c++"},
    {"hpp", "text/x-c++"}, {"java", "text/x-java"}, {"go", "text/x-go"}, {"rs", "text/x-rust"},
    {"sh", "text/x-shellscript"}, {"ps1", "text/x-powershell"}, {"yml", "text/yaml"}, {"yaml", "text/yaml"},
    {"toml", "text/x-toml"}, {"ini", "text/plain"}, {"sql", "text/x-sql"}, {"svelte", "text/plain"},
    {"zip", "application/zip"}, {"rar", "application/vnd.rar"}, {"7z", "application/x-7z-compressed"},
    {"tar", "application/x-tar"}, {"gz", "application/gzip"}, {"tgz", "application/gzip"},
    {"bz2", "application/x-bzip2"}, {"xz", "application/x-xz"}, {"zst", "application/zstd"},
    {"doc", "application/msword"},
    {"docx", "application/vnd.openxmlformats-officedocument.wordprocessingml.document"},
    {"xls", "application/vnd.ms-excel"},
    {"xlsx", "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet"},
    {"ppt", "application/vnd.ms-powerpoint"},
    {"pptx", "application/vnd.openxmlformats-officedocument.presentationml.presentation"},
    {"odt", "application/vnd.oasis.opendocument.text"}, {"ods", "application/vnd.oasis.opendocument.spreadsheet"},
    {"odp", "application/vnd.oasis.opendocument.presentation"}, {"rtf", "application/rtf"},
    {"epub", "application/epub+zip"},
};

const std::set<std::string>& CodeExts() {
  static const std::set<std::string> s = {"js", "mjs", "ts", "tsx", "jsx", "py", "c", "h", "cc", "cpp", "hpp",
                                          "java", "go", "rs", "sh", "ps1", "json", "xml", "html", "htm", "css",
                                          "yml", "yaml", "toml", "sql", "svelte", "kt", "swift", "rb", "php",
                                          "cs", "lua", "ini", "cmake", "mm", "m"};
  return s;
}
const std::set<std::string>& ArchiveExts() {
  static const std::set<std::string> s = {"zip", "rar", "7z", "tar", "gz", "tgz", "bz2", "xz", "zst", "iso", "dmg"};
  return s;
}
const std::set<std::string>& DocumentExts() {
  static const std::set<std::string> s = {"pdf", "doc", "docx", "xls", "xlsx", "ppt", "pptx", "odt", "ods",
                                          "odp", "rtf", "txt", "md", "markdown", "csv", "tsv", "epub", "pages",
                                          "numbers", "key", "log"};
  return s;
}

}  // namespace

std::string NameProblem(std::string_view utf8) {
  if (!ValidUtf8(utf8)) return "The name contains invalid characters.";
  const std::string n = Nfc(utf8);
  if (n.empty()) return "Enter a name.";
  if (n.size() > kMaxNameBytes) return "Names can be at most 255 bytes long.";
  for (unsigned char c : n) {
    if (IsControl(c)) return "Names can't contain control characters.";
    if (std::strchr(kForbidden, static_cast<char>(c)) && c != 0) return "Names can't contain / \\ : * ? \" < > |";
  }
  if (n == "." || n == "..") return "This name is reserved.";
  if (n.front() == ' ' || n.back() == ' ') return "Names can't start or end with a space.";
  if (n.back() == '.') return "Names can't end with a dot.";
  if (IsReservedWindowsName(n)) return "This name is reserved by Windows.";
  return {};
}

std::string RepairName(std::string_view utf8, std::string_view fallback) {
  std::string s = Nfc(SanitizeUtf8(utf8));
  for (char& c : s) {
    const unsigned char u = static_cast<unsigned char>(c);
    if (IsControl(u) || (u && std::strchr(kForbidden, c))) c = '_';
  }
  s = StripTail(TrimSpaces(s));
  s = StripTail(TrimSpaces(CutBytes(s, kMaxNameBytes)));
  if (s.empty() || s == "." || s == "..") {
    if (fallback.empty() || fallback == utf8) return "Untitled";
    return RepairName(fallback, "Untitled");
  }
  if (IsReservedWindowsName(s)) {
    const size_t dot = s.find('.');
    s.insert(dot == std::string::npos ? s.size() : dot, "_");
    s = CutBytes(s, kMaxNameBytes);
  }
  return s;
}

std::optional<std::string> Fold(std::string_view utf8) {
  if (!ValidUtf8(utf8)) return std::nullopt;
  auto n = sync::NormalizeNfc(utf8);
  if (!n) return std::nullopt;
  return AsciiLower(*n);
}

NameParts SplitName(std::string_view name) {
  const std::string_view ext = ExtOf(name);
  return {std::string(name.substr(0, name.size() - ext.size())), std::string(ext)};
}

std::string NumberedName(std::string_view name, int n) {
  NameParts p = SplitName(name);
  const std::string suffix = " (" + std::to_string(n) + ")";
  const size_t room = kMaxNameBytes > suffix.size() + p.ext.size() ? kMaxNameBytes - suffix.size() - p.ext.size() : 0;
  std::string stem = StripTail(TrimSpaces(CutBytes(p.stem, room)));
  if (stem.empty()) stem = "Untitled";
  return stem + suffix + p.ext;
}

std::string ConflictName(std::string_view name, std::string_view device_name, int64_t local_ms_since_epoch,
                         int utc_offset_minutes) {
  // Civil date from days (H. Hinnant's algorithm).
  const int64_t ms = local_ms_since_epoch + static_cast<int64_t>(utc_offset_minutes) * 60000;
  int64_t secs = ms >= 0 ? ms / 1000 : (ms - 999) / 1000;
  int64_t days = secs >= 0 ? secs / 86400 : (secs - 86399) / 86400;
  const int64_t rem = secs - days * 86400;
  const int hour = static_cast<int>(rem / 3600), minute = static_cast<int>((rem % 3600) / 60);
  days += 719468;
  const int64_t era = (days >= 0 ? days : days - 146096) / 146097;
  const int64_t doe = days - era * 146097;
  const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  int64_t y = yoe + era * 400;
  const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const int64_t mp = (5 * doy + 2) / 153;
  const int64_t d = doy - (153 * mp + 2) / 5 + 1;
  const int64_t m = mp < 10 ? mp + 3 : mp - 9;
  if (m <= 2) ++y;
  char when[32];
  std::snprintf(when, sizeof when, "%04lld-%02lld-%02lld %02d-%02d", static_cast<long long>(y),
                static_cast<long long>(m), static_cast<long long>(d), hour, minute);
  std::string device = CutChars(SanitizeUtf8(device_name), 40);
  if (device.empty()) device = "another device";
  NameParts p = SplitName(name);
  const std::string suffix = " (conflict from " + device + " " + when + ")";
  const size_t room = kMaxNameBytes > suffix.size() + p.ext.size() ? kMaxNameBytes - suffix.size() - p.ext.size() : 0;
  std::string stem = StripTail(TrimSpaces(CutBytes(p.stem, room)));
  if (stem.empty()) stem = "Untitled";
  return RepairName(stem + suffix + p.ext);
}

std::string TitleFromText(std::string_view text) {
  std::string_view rest = text;
  while (!rest.empty()) {
    const size_t nl = rest.find('\n');
    const std::string line = TrimWhite(rest.substr(0, nl));
    if (!line.empty()) return RepairName(CutChars(SanitizeUtf8(line), 60), "Note");
    if (nl == std::string_view::npos) break;
    rest.remove_prefix(nl + 1);
  }
  return "Note";
}

std::vector<std::string> NormalizeTags(const std::vector<std::string>& tags) {
  std::vector<std::string> out;
  std::set<std::string> seen;
  for (const std::string& raw : tags) {
    if (!ValidUtf8(raw)) continue;
    std::string t = TrimWhite(Nfc(raw));
    if (t.empty()) continue;
    if (std::any_of(t.begin(), t.end(), [](char c) { return IsControl(static_cast<unsigned char>(c)); })) continue;
    t = TrimWhite(CutChars(t, kMaxTagChars));
    if (t.empty()) continue;
    const std::string key = AsciiLower(t);
    if (!seen.insert(key).second) continue;
    out.push_back(std::move(t));
    if (out.size() >= kMaxTags) break;
  }
  return out;
}

std::string Extension(std::string_view name) {
  std::string_view ext = ExtOf(name);
  if (ext.empty()) return {};
  return AsciiLower(std::string(ext.substr(1)));
}

Category CategoryFor(NodeKind kind, std::string_view mime, std::string_view name) {
  switch (kind) {
    case NodeKind::kFolder: return "folder";
    case NodeKind::kNote: return "note";
    case NodeKind::kLink: return "link";
    default: break;
  }
  const std::string m = AsciiLower(std::string(mime));
  const std::string ext = Extension(name);
  if (m.rfind("image/", 0) == 0) return "image";
  if (m.rfind("video/", 0) == 0) return "video";
  if (m.rfind("audio/", 0) == 0) return "audio";
  if (ArchiveExts().count(ext)) return "archive";
  if (m == "application/pdf" || DocumentExts().count(ext)) return "document";
  if (CodeExts().count(ext)) return "code";
  const std::string guessed = GuessMime(name);
  if (guessed.rfind("image/", 0) == 0) return "image";
  if (guessed.rfind("video/", 0) == 0) return "video";
  if (guessed.rfind("audio/", 0) == 0) return "audio";
  return "other";
}

std::string GuessMime(std::string_view name, const uint8_t* head, size_t head_len) {
  if (head && head_len >= 4) {
    auto starts = [&](const char* sig, size_t n, size_t at = 0) {
      return head_len >= at + n && std::memcmp(head + at, sig, n) == 0;
    };
    if (starts("\x89PNG\r\n\x1a\n", 8)) return "image/png";
    if (starts("\xFF\xD8\xFF", 3)) return "image/jpeg";
    if (starts("GIF87a", 6) || starts("GIF89a", 6)) return "image/gif";
    if (starts("RIFF", 4) && starts("WEBP", 4, 8)) return "image/webp";
    if (starts("%PDF-", 5)) return "application/pdf";
    if (starts("ftyp", 4, 4)) {
      if (starts("avif", 4, 8)) return "image/avif";
      if (starts("qt  ", 4, 8)) return "video/quicktime";
      if (starts("M4A ", 4, 8)) return "audio/mp4";
      return "video/mp4";
    }
    if (starts("PK\x03\x04", 4)) {
      const std::string ext = Extension(name);
      for (const MimeExt& e : kMimes) {
        if (ext == e.ext) return e.mime;  // docx, xlsx, epub, ... are zips.
      }
      return "application/zip";
    }
  }
  const std::string ext = Extension(name);
  for (const MimeExt& e : kMimes) {
    if (ext == e.ext) return e.mime;
  }
  return "application/octet-stream";
}

bool ViewableInTab(std::string_view mime_in, std::string* served_type) {
  std::string mime = AsciiLower(std::string(mime_in));
  const size_t semi = mime.find(';');
  if (semi != std::string::npos) mime = TrimSpaces(mime.substr(0, semi));
  static const std::set<std::string> kInline = {
      "image/png", "image/jpeg", "image/gif", "image/webp", "image/avif", "image/bmp", "image/x-icon",
      "image/vnd.microsoft.icon", "image/svg+xml", "video/mp4", "video/webm", "video/ogg", "video/quicktime",
      "audio/mpeg", "audio/mp4", "audio/ogg", "audio/wav", "audio/x-wav", "audio/wave", "audio/webm",
      "audio/flac", "audio/aac", "application/pdf"};
  static const std::set<std::string> kText = {
      "text/plain", "text/markdown", "text/csv", "text/tab-separated-values", "application/json",
      "text/html", "application/xml", "text/xml", "text/css", "text/javascript", "application/javascript",
      "text/yaml", "application/x-yaml"};
  if (kInline.count(mime)) {
    if (served_type) *served_type = mime == "image/vnd.microsoft.icon" ? "image/x-icon" : mime;
    return true;
  }
  if (kText.count(mime) || mime.rfind("text/x-", 0) == 0) {
    if (served_type) *served_type = "text/plain;charset=utf-8";
    return true;
  }
  return false;
}

}  // namespace veyra::vault
