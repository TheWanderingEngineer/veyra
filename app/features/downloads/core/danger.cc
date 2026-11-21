#include "app/features/downloads/core/danger.h"

#include <algorithm>
#include <iterator>

namespace veyra::downloads {

namespace {

// Runs code (or changes the system) when opened. Sources: Chromium's
// download_file_types.asciipb (ALLOW_ON_USER_GESTURE / DANGEROUS entries) and
// Windows' "unsafe" attachment list.
constexpr std::string_view kDangerousExtensions[] = {
    // Windows executables and libraries.
    "exe", "com", "scr", "pif", "cpl", "dll", "ocx", "sys", "drv", "efi", "cmd", "bat",
    // Windows installers and packages.
    "msi", "msp", "mst", "msix", "msixbundle", "appx", "appxbundle", "application",
    "appref-ms", "vsix", "xbap", "gadget", "msh", "msh1", "msh2", "mshxml", "msh1xml",
    "msh2xml",
    // Windows scripts and script hosts.
    "ps1", "ps1xml", "ps2", "ps2xml", "psc1", "psc2", "psd1", "psm1", "vb", "vbs", "vbe",
    "js", "jse", "wsf", "wsh", "ws", "wsc", "hta", "sct", "shb", "scf",
    // Shortcuts, settings and registry files that can launch programs.
    "lnk", "url", "website", "inf", "reg", "settingcontent-ms", "library-ms", "search-ms",
    "searchconnector-ms", "msc", "chm", "hlp", "cer", "crt", "der", "xll", "mof", "rdp",
    // Macro-enabled Office documents.
    "docm", "dotm", "xlsm", "xltm", "xlam", "pptm", "potm", "ppam", "ppsm", "sldm",
    // Cross-platform runtimes and scripts.
    "jar", "jnlp", "py", "pyw", "pyz", "pyc", "pl", "rb",
    // macOS.
    "app", "pkg", "mpkg", "command", "tool", "workflow", "action", "scpt", "applescript",
    "osax", "terminal",
    // Linux.
    "sh", "bash", "run", "deb", "rpm", "appimage", "desktop"};

// Archives and disk images: may hold any of the above, and some (ISO, VHD)
// historically dropped Mark-of-the-Web when mounted.
constexpr std::string_view kArchiveExtensions[] = {
    "zip", "zipx", "7z", "rar", "tar", "gz", "tgz", "bz2", "tbz", "tbz2", "xz", "txz",
    "zst", "lz", "lzma", "z", "cab", "arj", "lzh", "lha", "ace", "cpio", "iso", "img",
    "vhd", "vhdx", "wim", "dmg", "sparseimage", "udf"};

constexpr std::string_view kDangerousMimes[] = {
    "application/x-msdownload", "application/x-msdos-program", "application/x-ms-installer",
    "application/x-msi", "application/x-ms-application", "application/vnd.microsoft.portable-executable",
    "application/x-executable", "application/x-dosexec", "application/x-sh",
    "application/x-shellscript", "application/x-bat", "application/java-archive",
    "application/hta", "application/x-apple-diskimage-installer"};

constexpr std::string_view kArchiveMimes[] = {
    "application/zip", "application/x-zip-compressed", "application/x-7z-compressed",
    "application/x-rar-compressed", "application/vnd.rar", "application/x-tar",
    "application/gzip", "application/x-gzip", "application/x-bzip2",
    "application/x-iso9660-image", "application/x-apple-diskimage"};

std::string Lower(std::string_view s) {
  std::string out(s);
  std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
    return static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
  });
  return out;
}

template <size_t N>
bool Contains(const std::string_view (&list)[N], std::string_view value) {
  return std::find(std::begin(list), std::end(list), value) != std::end(list);
}

}  // namespace

std::string FileExtension(std::string_view file_name) {
  const size_t slash = file_name.find_last_of("/\\");
  if (slash != std::string_view::npos) file_name.remove_prefix(slash + 1);
  // Windows ignores trailing dots and spaces: "a.exe." runs as "a.exe".
  while (!file_name.empty() && (file_name.back() == '.' || file_name.back() == ' ')) {
    file_name.remove_suffix(1);
  }
  const size_t dot = file_name.rfind('.');
  if (dot == std::string_view::npos || dot == 0) return {};
  return Lower(file_name.substr(dot + 1));
}

Danger ClassifyDanger(std::string_view file_name, std::string_view mime) {
  Danger by_name = Danger::kSafe;
  const std::string ext = FileExtension(file_name);
  if (!ext.empty()) {
    if (Contains(kDangerousExtensions, ext)) {
      by_name = Danger::kDangerous;
    } else if (Contains(kArchiveExtensions, ext)) {
      by_name = Danger::kArchive;
    }
  }
  Danger by_mime = Danger::kSafe;
  std::string m = Lower(mime.substr(0, mime.find(';')));
  while (!m.empty() && m.back() == ' ') m.pop_back();
  if (Contains(kDangerousMimes, m)) {
    by_mime = Danger::kDangerous;
  } else if (Contains(kArchiveMimes, m)) {
    by_mime = Danger::kArchive;
  }
  return static_cast<int>(by_mime) > static_cast<int>(by_name) ? by_mime : by_name;
}

}  // namespace veyra::downloads
