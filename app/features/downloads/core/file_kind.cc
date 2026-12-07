#include "app/features/downloads/core/file_kind.h"

#include <algorithm>
#include <cstdint>
#include <string>

#include "app/features/downloads/core/danger.h"

namespace veyra::downloads {
namespace {

struct ExtEntry {
  std::string_view ext;
  Kind kind;
};

// Lowercase extension -> kind. Ambiguous names go where people expect them:
// ".ts" is TypeScript more often than an MPEG transport stream, CSV/TSV are
// data, scripts are code (DL-004 still warns before opening them).
constexpr ExtEntry kExtensions[] = {
    // Documents.
    {"pdf", Kind::kDocument}, {"doc", Kind::kDocument}, {"docx", Kind::kDocument},
    {"docm", Kind::kDocument}, {"dot", Kind::kDocument}, {"dotx", Kind::kDocument},
    {"odt", Kind::kDocument}, {"ott", Kind::kDocument}, {"rtf", Kind::kDocument},
    {"txt", Kind::kDocument}, {"text", Kind::kDocument}, {"md", Kind::kDocument},
    {"markdown", Kind::kDocument}, {"tex", Kind::kDocument}, {"xls", Kind::kDocument},
    {"xlsx", Kind::kDocument}, {"xlsm", Kind::kDocument}, {"xlsb", Kind::kDocument},
    {"xlt", Kind::kDocument}, {"xltx", Kind::kDocument}, {"ods", Kind::kDocument},
    {"ppt", Kind::kDocument}, {"pptx", Kind::kDocument}, {"pptm", Kind::kDocument},
    {"pps", Kind::kDocument}, {"ppsx", Kind::kDocument}, {"odp", Kind::kDocument},
    {"key", Kind::kDocument}, {"pages", Kind::kDocument}, {"numbers", Kind::kDocument},
    {"epub", Kind::kDocument}, {"mobi", Kind::kDocument}, {"azw", Kind::kDocument},
    {"azw3", Kind::kDocument}, {"fb2", Kind::kDocument}, {"djvu", Kind::kDocument},
    {"xps", Kind::kDocument}, {"oxps", Kind::kDocument}, {"one", Kind::kDocument},
    {"msg", Kind::kDocument}, {"eml", Kind::kDocument}, {"ics", Kind::kDocument},
    {"vcf", Kind::kDocument}, {"html", Kind::kDocument}, {"htm", Kind::kDocument},
    {"xhtml", Kind::kDocument}, {"mht", Kind::kDocument}, {"mhtml", Kind::kDocument},
    {"ps", Kind::kDocument}, {"srt", Kind::kDocument}, {"vtt", Kind::kDocument},
    // Images.
    {"jpg", Kind::kImage}, {"jpeg", Kind::kImage}, {"jpe", Kind::kImage}, {"jfif", Kind::kImage},
    {"png", Kind::kImage}, {"apng", Kind::kImage}, {"gif", Kind::kImage}, {"webp", Kind::kImage},
    {"avif", Kind::kImage}, {"heic", Kind::kImage}, {"heif", Kind::kImage}, {"jxl", Kind::kImage},
    {"bmp", Kind::kImage}, {"tif", Kind::kImage}, {"tiff", Kind::kImage}, {"ico", Kind::kImage},
    {"cur", Kind::kImage}, {"svg", Kind::kImage}, {"svgz", Kind::kImage}, {"psd", Kind::kImage},
    {"ai", Kind::kImage}, {"eps", Kind::kImage}, {"xcf", Kind::kImage}, {"raw", Kind::kImage},
    {"cr2", Kind::kImage}, {"cr3", Kind::kImage}, {"nef", Kind::kImage}, {"arw", Kind::kImage},
    {"dng", Kind::kImage}, {"orf", Kind::kImage}, {"rw2", Kind::kImage}, {"tga", Kind::kImage},
    // Video.
    {"mp4", Kind::kVideo}, {"m4v", Kind::kVideo}, {"mkv", Kind::kVideo}, {"webm", Kind::kVideo},
    {"mov", Kind::kVideo}, {"qt", Kind::kVideo}, {"avi", Kind::kVideo}, {"wmv", Kind::kVideo},
    {"flv", Kind::kVideo}, {"mpg", Kind::kVideo}, {"mpeg", Kind::kVideo}, {"m2ts", Kind::kVideo},
    {"mts", Kind::kVideo}, {"3gp", Kind::kVideo}, {"3g2", Kind::kVideo}, {"ogv", Kind::kVideo},
    {"vob", Kind::kVideo},
    // Audio.
    {"mp3", Kind::kAudio}, {"m4a", Kind::kAudio}, {"m4b", Kind::kAudio}, {"aac", Kind::kAudio},
    {"wav", Kind::kAudio}, {"flac", Kind::kAudio}, {"ogg", Kind::kAudio}, {"oga", Kind::kAudio},
    {"opus", Kind::kAudio}, {"wma", Kind::kAudio}, {"aiff", Kind::kAudio}, {"aif", Kind::kAudio},
    {"alac", Kind::kAudio}, {"mid", Kind::kAudio}, {"midi", Kind::kAudio}, {"amr", Kind::kAudio},
    {"weba", Kind::kAudio}, {"mka", Kind::kAudio},
    // Archives and disk images.
    {"zip", Kind::kArchive}, {"zipx", Kind::kArchive}, {"7z", Kind::kArchive},
    {"rar", Kind::kArchive}, {"tar", Kind::kArchive}, {"gz", Kind::kArchive},
    {"tgz", Kind::kArchive}, {"bz2", Kind::kArchive}, {"tbz", Kind::kArchive},
    {"tbz2", Kind::kArchive}, {"xz", Kind::kArchive}, {"txz", Kind::kArchive},
    {"zst", Kind::kArchive}, {"lz", Kind::kArchive}, {"lzma", Kind::kArchive},
    {"z", Kind::kArchive}, {"cab", Kind::kArchive}, {"arj", Kind::kArchive},
    {"lzh", Kind::kArchive}, {"lha", Kind::kArchive}, {"ace", Kind::kArchive},
    {"cpio", Kind::kArchive}, {"iso", Kind::kArchive}, {"img", Kind::kArchive},
    {"vhd", Kind::kArchive}, {"vhdx", Kind::kArchive}, {"wim", Kind::kArchive},
    // Programs and installers.
    {"exe", Kind::kApp}, {"msi", Kind::kApp}, {"msix", Kind::kApp},
    {"msixbundle", Kind::kApp}, {"appx", Kind::kApp}, {"appxbundle", Kind::kApp},
    {"dmg", Kind::kApp}, {"pkg", Kind::kApp}, {"mpkg", Kind::kApp}, {"app", Kind::kApp},
    {"apk", Kind::kApp}, {"aab", Kind::kApp}, {"xapk", Kind::kApp}, {"ipa", Kind::kApp},
    {"deb", Kind::kApp}, {"rpm", Kind::kApp}, {"appimage", Kind::kApp}, {"snap", Kind::kApp},
    {"flatpak", Kind::kApp}, {"flatpakref", Kind::kApp}, {"jar", Kind::kApp},
    {"crx", Kind::kApp}, {"xpi", Kind::kApp}, {"vsix", Kind::kApp}, {"scr", Kind::kApp},
    {"com", Kind::kApp},
    // Code and data.
    {"js", Kind::kCode}, {"mjs", Kind::kCode}, {"cjs", Kind::kCode}, {"ts", Kind::kCode},
    {"tsx", Kind::kCode}, {"jsx", Kind::kCode}, {"json", Kind::kCode}, {"jsonl", Kind::kCode},
    {"ndjson", Kind::kCode}, {"geojson", Kind::kCode}, {"xml", Kind::kCode}, {"yaml", Kind::kCode},
    {"yml", Kind::kCode}, {"toml", Kind::kCode}, {"ini", Kind::kCode}, {"cfg", Kind::kCode},
    {"conf", Kind::kCode}, {"env", Kind::kCode}, {"csv", Kind::kCode}, {"tsv", Kind::kCode},
    {"sql", Kind::kCode}, {"sqlite", Kind::kCode}, {"sqlite3", Kind::kCode}, {"db", Kind::kCode},
    {"parquet", Kind::kCode}, {"py", Kind::kCode}, {"pyw", Kind::kCode}, {"ipynb", Kind::kCode},
    {"rb", Kind::kCode}, {"go", Kind::kCode}, {"rs", Kind::kCode}, {"c", Kind::kCode},
    {"h", Kind::kCode}, {"cc", Kind::kCode}, {"cpp", Kind::kCode}, {"cxx", Kind::kCode},
    {"hpp", Kind::kCode}, {"cs", Kind::kCode}, {"java", Kind::kCode}, {"kt", Kind::kCode},
    {"kts", Kind::kCode}, {"swift", Kind::kCode}, {"m", Kind::kCode}, {"mm", Kind::kCode},
    {"php", Kind::kCode}, {"pl", Kind::kCode}, {"lua", Kind::kCode}, {"r", Kind::kCode},
    {"dart", Kind::kCode}, {"scala", Kind::kCode}, {"sh", Kind::kCode}, {"bash", Kind::kCode},
    {"zsh", Kind::kCode}, {"fish", Kind::kCode}, {"ps1", Kind::kCode}, {"psm1", Kind::kCode},
    {"bat", Kind::kCode}, {"cmd", Kind::kCode}, {"vbs", Kind::kCode}, {"css", Kind::kCode},
    {"scss", Kind::kCode}, {"sass", Kind::kCode}, {"less", Kind::kCode}, {"svelte", Kind::kCode},
    {"vue", Kind::kCode}, {"wasm", Kind::kCode}, {"proto", Kind::kCode}, {"gradle", Kind::kCode},
    {"cmake", Kind::kCode}, {"diff", Kind::kCode}, {"patch", Kind::kCode}, {"log", Kind::kCode},
    {"lock", Kind::kCode}, {"reg", Kind::kCode},
};

struct MimeEntry {
  std::string_view mime;
  Kind kind;
};

constexpr MimeEntry kMimes[] = {
    {"application/pdf", Kind::kDocument},
    {"application/msword", Kind::kDocument},
    {"application/rtf", Kind::kDocument},
    {"application/vnd.ms-excel", Kind::kDocument},
    {"application/vnd.ms-powerpoint", Kind::kDocument},
    {"application/epub+zip", Kind::kDocument},
    {"application/postscript", Kind::kDocument},
    {"application/vnd.ms-xpsdocument", Kind::kDocument},
    {"application/xhtml+xml", Kind::kDocument},
    {"message/rfc822", Kind::kDocument},
    {"text/plain", Kind::kDocument},
    {"text/html", Kind::kDocument},
    {"text/markdown", Kind::kDocument},
    {"text/calendar", Kind::kDocument},
    {"text/csv", Kind::kCode},
    {"text/tab-separated-values", Kind::kCode},
    {"application/json", Kind::kCode},
    {"application/ld+json", Kind::kCode},
    {"application/xml", Kind::kCode},
    {"application/javascript", Kind::kCode},
    {"application/x-javascript", Kind::kCode},
    {"application/sql", Kind::kCode},
    {"application/x-sqlite3", Kind::kCode},
    {"application/vnd.sqlite3", Kind::kCode},
    {"application/yaml", Kind::kCode},
    {"application/x-yaml", Kind::kCode},
    {"application/toml", Kind::kCode},
    {"application/wasm", Kind::kCode},
    {"application/x-sh", Kind::kCode},
    {"application/x-shellscript", Kind::kCode},
    {"application/zip", Kind::kArchive},
    {"application/x-zip-compressed", Kind::kArchive},
    {"application/x-7z-compressed", Kind::kArchive},
    {"application/x-rar-compressed", Kind::kArchive},
    {"application/vnd.rar", Kind::kArchive},
    {"application/x-tar", Kind::kArchive},
    {"application/gzip", Kind::kArchive},
    {"application/x-gzip", Kind::kArchive},
    {"application/x-bzip2", Kind::kArchive},
    {"application/x-xz", Kind::kArchive},
    {"application/zstd", Kind::kArchive},
    {"application/vnd.ms-cab-compressed", Kind::kArchive},
    {"application/x-iso9660-image", Kind::kArchive},
    {"application/x-msdownload", Kind::kApp},
    {"application/x-msdos-program", Kind::kApp},
    {"application/x-ms-installer", Kind::kApp},
    {"application/x-msi", Kind::kApp},
    {"application/vnd.microsoft.portable-executable", Kind::kApp},
    {"application/x-executable", Kind::kApp},
    {"application/x-dosexec", Kind::kApp},
    {"application/x-apple-diskimage", Kind::kApp},
    {"application/vnd.android.package-archive", Kind::kApp},
    {"application/x-debian-package", Kind::kApp},
    {"application/vnd.debian.binary-package", Kind::kApp},
    {"application/x-rpm", Kind::kApp},
    {"application/x-redhat-package-manager", Kind::kApp},
    {"application/java-archive", Kind::kApp},
    {"application/x-chrome-extension", Kind::kApp},
    {"application/x-xpinstall", Kind::kApp},
    {"application/vnd.appimage", Kind::kApp},
};

std::string Lower(std::string_view s) {
  std::string out(s);
  std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
    return static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
  });
  return out;
}

bool StartsWith(std::string_view s, std::string_view prefix) {
  return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}

bool At(std::string_view s, size_t pos, std::string_view what) {
  return s.size() >= pos + what.size() && s.compare(pos, what.size(), what) == 0;
}

uint8_t Byte(std::string_view s, size_t i) { return i < s.size() ? static_cast<uint8_t>(s[i]) : 0; }

std::optional<SignatureKind> Strong(Kind kind) { return SignatureKind{kind, true}; }
std::optional<SignatureKind> Weak(Kind kind) { return SignatureKind{kind, false}; }

// ISO base media (MP4, MOV, HEIF, AVIF, M4A): the "ftyp" box's major brand.
std::optional<SignatureKind> IsoMedia(std::string_view head) {
  if (!At(head, 4, "ftyp") || head.size() < 12) return std::nullopt;
  const std::string_view brand = head.substr(8, 4);
  for (std::string_view b : {"heic", "heix", "heim", "heis", "hevc", "hevx", "mif1", "msf1", "avif", "avis"}) {
    if (brand == b) return Strong(Kind::kImage);
  }
  for (std::string_view b : {"M4A ", "M4B ", "M4P ", "F4A ", "F4B "}) {
    if (brand == b) return Strong(Kind::kAudio);
  }
  if (brand == "qt  ") return Strong(Kind::kVideo);
  // isom, mp41, mp42, dash, 3gp4, ...: usually video, but an .m4a may carry them.
  return Weak(Kind::kVideo);
}

// "<!doctype html" or "<html" after an optional UTF-8 BOM and white space.
bool LooksLikeHtml(std::string_view head) {
  if (StartsWith(head, "\xEF\xBB\xBF")) head.remove_prefix(3);
  while (!head.empty() && (head.front() == ' ' || head.front() == '\t' || head.front() == '\r' ||
                           head.front() == '\n')) {
    head.remove_prefix(1);
  }
  const std::string lower = Lower(head.substr(0, 16));
  return StartsWith(lower, "<!doctype html") || StartsWith(lower, "<html");
}

}  // namespace

std::string_view KindName(Kind kind) {
  switch (kind) {
    case Kind::kDocument: return "documents";
    case Kind::kImage: return "images";
    case Kind::kVideo: return "video";
    case Kind::kAudio: return "audio";
    case Kind::kArchive: return "archives";
    case Kind::kApp: return "apps";
    case Kind::kCode: return "code";
    case Kind::kOther: return "other";
  }
  return "other";
}

std::optional<Kind> KindFromExtension(std::string_view file_name) {
  const std::string ext = FileExtension(file_name);
  if (ext.empty()) return std::nullopt;
  for (const ExtEntry& e : kExtensions) {
    if (e.ext == ext) return e.kind;
  }
  return std::nullopt;
}

std::optional<Kind> KindFromMime(std::string_view mime) {
  std::string m = Lower(mime.substr(0, mime.find(';')));
  while (!m.empty() && (m.back() == ' ' || m.back() == '\t')) m.pop_back();
  while (!m.empty() && (m.front() == ' ' || m.front() == '\t')) m.erase(0, 1);
  if (m.empty() || m == "application/octet-stream" || m == "binary/octet-stream") return std::nullopt;
  for (const MimeEntry& e : kMimes) {
    if (e.mime == m) return e.kind;
  }
  if (StartsWith(m, "image/")) return Kind::kImage;
  if (StartsWith(m, "video/")) return Kind::kVideo;
  if (StartsWith(m, "audio/")) return Kind::kAudio;
  if (StartsWith(m, "font/")) return Kind::kOther;
  if (StartsWith(m, "application/vnd.openxmlformats-officedocument.") ||
      StartsWith(m, "application/vnd.oasis.opendocument.") ||
      StartsWith(m, "application/vnd.ms-word") || StartsWith(m, "application/vnd.ms-excel") ||
      StartsWith(m, "application/vnd.ms-powerpoint")) {
    return Kind::kDocument;
  }
  if (StartsWith(m, "text/")) return Kind::kCode;  // javascript, css, xml, x-python, ...
  return std::nullopt;
}

std::optional<SignatureKind> KindFromSignature(std::string_view h) {
  if (h.size() < 2) return std::nullopt;
  // Documents.
  if (StartsWith(h, "%PDF-")) return Strong(Kind::kDocument);
  if (StartsWith(h, "{\\rtf")) return Strong(Kind::kDocument);
  if (StartsWith(h, "%!PS")) return Strong(Kind::kDocument);
  if (StartsWith(h, "AT&TFORM")) return Strong(Kind::kDocument);  // DjVu
  // OLE2 compound file: .doc .xls .ppt .msg, but also .msi installers.
  if (StartsWith(h, "\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1")) return Weak(Kind::kDocument);
  // Images.
  if (StartsWith(h, "\x89PNG\r\n\x1A\n")) return Strong(Kind::kImage);
  if (StartsWith(h, "\xFF\xD8\xFF")) return Strong(Kind::kImage);
  if (StartsWith(h, "GIF87a") || StartsWith(h, "GIF89a")) return Strong(Kind::kImage);
  if (StartsWith(h, "8BPS")) return Strong(Kind::kImage);
  // ISO base media first: its box size (00 00 01 00) could pass for an icon header below.
  if (auto iso = IsoMedia(h)) return iso;
  if (h.size() >= 4 && ((Byte(h, 0) == 'I' && Byte(h, 1) == 'I' && Byte(h, 2) == 0x2A && Byte(h, 3) == 0) ||
                        (Byte(h, 0) == 'M' && Byte(h, 1) == 'M' && Byte(h, 2) == 0 && Byte(h, 3) == 0x2A))) {
    return Strong(Kind::kImage);  // TIFF (and TIFF-based camera raw)
  }
  if (h.size() >= 14 && Byte(h, 0) == 'B' && Byte(h, 1) == 'M' && Byte(h, 6) == 0 && Byte(h, 7) == 0 &&
      Byte(h, 8) == 0 && Byte(h, 9) == 0) {
    return Strong(Kind::kImage);  // BMP (reserved bytes zero)
  }
  if (StartsWith(h, "\xFF\x0A") || StartsWith(h, std::string_view("\0\0\0\x0CJXL \r\n\x87\n", 12))) {
    return Strong(Kind::kImage);  // JPEG XL
  }
  if (h.size() >= 6 && Byte(h, 0) == 0 && Byte(h, 1) == 0 && (Byte(h, 2) == 1 || Byte(h, 2) == 2) &&
      Byte(h, 3) == 0 && Byte(h, 4) > 0) {
    return Weak(Kind::kImage);  // ICO / CUR
  }
  // RIFF containers.
  if (StartsWith(h, "RIFF") && h.size() >= 12) {
    const std::string_view form = h.substr(8, 4);
    if (form == "WEBP") return Strong(Kind::kImage);
    if (form == "WAVE") return Strong(Kind::kAudio);
    if (form == "AVI ") return Strong(Kind::kVideo);
  }
  if (StartsWith(h, "FORM") && (At(h, 8, "AIFF") || At(h, 8, "AIFC"))) return Strong(Kind::kAudio);
  // Media.
  if (StartsWith(h, "\x1A\x45\xDF\xA3")) return Weak(Kind::kVideo);  // Matroska / WebM
  if (StartsWith(h, "FLV\x01")) return Strong(Kind::kVideo);
  if (h.size() >= 4 && Byte(h, 0) == 0 && Byte(h, 1) == 0 && Byte(h, 2) == 1 &&
      (Byte(h, 3) == 0xBA || Byte(h, 3) == 0xB3)) {
    return Strong(Kind::kVideo);  // MPEG program stream / video
  }
  if (StartsWith(h, "\x30\x26\xB2\x75\x8E\x66\xCF\x11")) return Weak(Kind::kVideo);  // ASF (WMV/WMA)
  if (StartsWith(h, "OggS")) return Weak(Kind::kAudio);
  if (StartsWith(h, "fLaC")) return Strong(Kind::kAudio);
  if (StartsWith(h, "ID3")) return Strong(Kind::kAudio);
  if (StartsWith(h, "MThd")) return Strong(Kind::kAudio);
  if (StartsWith(h, "#!AMR")) return Strong(Kind::kAudio);
  if (Byte(h, 0) == 0xFF && (Byte(h, 1) & 0xF0) == 0xF0) return Weak(Kind::kAudio);  // MPEG audio / ADTS
  // Programs.
  if (StartsWith(h, "MZ")) return Strong(Kind::kApp);
  if (StartsWith(h, "\x7F" "ELF")) return Strong(Kind::kApp);
  if (StartsWith(h, "\xFE\xED\xFA\xCE") || StartsWith(h, "\xFE\xED\xFA\xCF") ||
      StartsWith(h, "\xCE\xFA\xED\xFE") || StartsWith(h, "\xCF\xFA\xED\xFE")) {
    return Strong(Kind::kApp);  // Mach-O
  }
  if (StartsWith(h, "\xCA\xFE\xBA\xBE")) return Weak(Kind::kApp);  // Universal binary (or a Java class)
  if (StartsWith(h, "Cr24")) return Strong(Kind::kApp);              // Chrome extension
  if (StartsWith(h, "xar!")) return Strong(Kind::kApp);              // macOS installer package
  if (StartsWith(h, "!<arch>\ndebian")) return Strong(Kind::kApp);
  if (StartsWith(h, "\xED\xAB\xEE\xDB")) return Strong(Kind::kApp);  // RPM
  // Archives.
  if (StartsWith(h, "PK\x03\x04") || StartsWith(h, "PK\x05\x06") || StartsWith(h, "PK\x07\x08")) {
    return Weak(Kind::kArchive);  // ZIP: also .docx, .epub, .jar, .apk, ...
  }
  if (StartsWith(h, "Rar!\x1A\x07")) return Strong(Kind::kArchive);
  if (StartsWith(h, "7z\xBC\xAF\x27\x1C")) return Strong(Kind::kArchive);
  if (StartsWith(h, "\x1F\x8B")) return Weak(Kind::kArchive);  // gzip (also .svgz)
  if (StartsWith(h, "BZh")) return Strong(Kind::kArchive);
  if (StartsWith(h, "\xFD" "7zXZ")) return Strong(Kind::kArchive);
  if (StartsWith(h, "\x28\xB5\x2F\xFD")) return Strong(Kind::kArchive);  // zstd
  if (StartsWith(h, "MSCF")) return Strong(Kind::kArchive);              // cabinet
  // Data.
  if (StartsWith(h, std::string_view("SQLite format 3\0", 16))) return Strong(Kind::kCode);
  if (StartsWith(h, std::string_view("\0asm", 4))) return Strong(Kind::kCode);  // WebAssembly
  // Text formats.
  if (LooksLikeHtml(h)) return Strong(Kind::kDocument);
  if (StartsWith(h, "#!")) return Weak(Kind::kCode);
  if (StartsWith(h, "<?xml")) return Weak(Kind::kCode);
  if (StartsWith(h, "<svg")) return Weak(Kind::kImage);
  return std::nullopt;
}

Kind DetectKind(std::string_view file_name, std::string_view mime, std::string_view head) {
  const std::optional<SignatureKind> sig = KindFromSignature(head);
  if (sig && sig->strong) return sig->kind;
  const std::optional<Kind> by_name = KindFromExtension(file_name);
  if (by_name) return *by_name;
  if (sig) return sig->kind;
  return KindFromMime(mime).value_or(Kind::kOther);
}

}  // namespace veyra::downloads
