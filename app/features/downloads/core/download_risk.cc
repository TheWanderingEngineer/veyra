#include "app/features/downloads/core/download_risk.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <iterator>

#include "app/features/downloads/core/danger.h"

namespace veyra::downloads {

namespace {

// Explorer reads these when it merely lists or previews the folder (NTLM
// credential leaks: .library-ms / .searchConnector-ms, CVE-2025-24054 and
// CVE-2025-24071; .search-ms; .website like .url), or they run commands when
// opened and no site has a reason to send one (.settingcontent-ms). Held on
// every platform: they are never a legitimate web download.
constexpr std::string_view kAlwaysHold[] = {"library-ms", "searchconnector-ms", "search-ms", "settingcontent-ms",
                                            "website"};
// Chromium already renames these to "<name>.download" on Windows
// (net::GenerateFileName, IsShellIntegratedExtension); held too should one
// arrive under its own name.
constexpr std::string_view kAlwaysHoldWindows[] = {"url", "lnk", "scf", "local"};

// Programs, scripts, installers and disk images that run (or mount with
// programs inside) when opened on Windows. Libraries and drivers (.dll,
// .sys) do not run by double-click and stay out.
constexpr std::string_view kProgramsWindows[] = {
    "exe",  "com",   "scr",  "pif",  "cpl",  "msi",        "msp",  "mst",  "msix", "msixbundle", "appx",
    "appxbundle", "application", "appref-ms", "bat", "cmd", "ps1", "ps1xml", "ps2", "ps2xml", "psc1", "psc2",
    "psd1", "psm1", "vb",  "vbs",  "vbe",  "js",         "jse",  "wsf",  "wsh",  "ws",         "wsc",
    "hta",  "sct",   "shb",  "reg",  "inf",  "msc",        "chm",  "hlp",  "xll",  "jar",        "jnlp",
    "gadget", "vsix", "xbap", "msh", "msh1", "msh2", "mshxml", "msh1xml", "msh2xml", "iso", "img", "vhd", "vhdx"};

// The same on macOS: installers, Terminal-run scripts, disk images (how Mac
// malware usually arrives), Java, and .fileloc (opens a local program).
constexpr std::string_view kProgramsMac[] = {"pkg", "mpkg", "command", "tool", "terminal", "dmg", "jar", "jnlp",
                                             "fileloc", "app"};

// A program "dressed" as one of these is a decoy ("invoice.pdf.exe").
constexpr std::string_view kDecoyExtensions[] = {
    "pdf", "doc",  "docx", "xls", "xlsx", "ppt", "pptx", "rtf",  "txt", "csv", "odt", "ods", "odp", "jpg",
    "jpeg", "png", "gif",  "bmp", "heic", "webp", "tif", "tiff", "svg", "mp3", "wav", "m4a", "mp4", "mov",
    "avi", "mkv",  "wmv",  "html", "htm", "eml", "msg", "zip",  "rar", "7z"};

template <size_t N>
bool Contains(const std::string_view (&list)[N], std::string_view value) {
  return std::find(std::begin(list), std::end(list), value) != std::end(list);
}

std::string Lower(std::string_view s) {
  std::string out(s);
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return out;
}

bool StartsWithNoCase(std::string_view s, std::string_view prefix) {
  return s.size() >= prefix.size() && Lower(s.substr(0, prefix.size())) == prefix;
}

// Decodes one UTF-8 code point at |i| (advances |i|); malformed bytes count
// as themselves.
uint32_t NextCodePoint(std::string_view s, size_t& i) {
  const auto b = [&](size_t k) { return static_cast<unsigned char>(s[k]); };
  const unsigned char c = b(i);
  int len = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : (c >> 3) == 0x1E ? 4 : 1;
  if (i + static_cast<size_t>(len) > s.size()) len = 1;
  uint32_t cp = len == 1 ? c : len == 2 ? (c & 0x1F) : len == 3 ? (c & 0x0F) : (c & 0x07);
  for (int k = 1; k < len; ++k) {
    if ((b(i + static_cast<size_t>(k)) & 0xC0) != 0x80) {
      len = 1;
      cp = c;
      break;
    }
    cp = (cp << 6) | (b(i + static_cast<size_t>(k)) & 0x3F);
  }
  i += static_cast<size_t>(len);
  return cp;
}

// Blank-looking characters used to push the real extension out of sight.
bool IsBlank(uint32_t cp) {
  return cp == ' ' || cp == '\t' || cp == 0xA0 || (cp >= 0x2000 && cp <= 0x200B) || cp == 0x202F ||
         cp == 0x205F || cp == 0x3000 || cp == 0x3164 || cp == 0x115F || cp == 0x1160 || cp == 0xFFA0 ||
         cp == 0x2800 || cp == 0x2028 || cp == 0x2029;
}

// The name without trailing dots and blanks (Windows drops them) and
// without any folder part.
std::string_view BaseNamePart(std::string_view name) {
  const size_t slash = name.find_last_of("/\\");
  if (slash != std::string_view::npos) name.remove_prefix(slash + 1);
  while (!name.empty() && (name.back() == '.' || name.back() == ' ')) name.remove_suffix(1);
  return name;
}

struct HostPort {
  std::string scheme;
  std::string host;  // Lowercase, IPv6 without brackets, no trailing dot.
  std::string port;  // As written ("" if none).
};

bool ParseWebUrl(std::string_view url, HostPort* out) {
  const size_t colon = url.find("://");
  if (colon == std::string_view::npos) return false;
  out->scheme = Lower(url.substr(0, colon));
  if (out->scheme != "http" && out->scheme != "https") return false;
  std::string_view rest = url.substr(colon + 3);
  rest = rest.substr(0, rest.find_first_of("/?#\\"));
  if (const size_t at = rest.rfind('@'); at != std::string_view::npos) rest = rest.substr(at + 1);
  std::string_view host;
  std::string_view port;
  if (!rest.empty() && rest.front() == '[') {
    const size_t close = rest.find(']');
    if (close == std::string_view::npos) return false;
    host = rest.substr(1, close - 1);
    if (close + 1 < rest.size() && rest[close + 1] == ':') port = rest.substr(close + 2);
  } else {
    const size_t c = rest.find(':');
    host = rest.substr(0, c);
    if (c != std::string_view::npos) port = rest.substr(c + 1);
  }
  out->host = Lower(host);
  if (!out->host.empty() && out->host.back() == '.') out->host.pop_back();
  out->port = std::string(port);
  return !out->host.empty();
}

// Dotted-quad IPv4 (exactly four decimal parts 0..255), else false.
bool ParseIpv4(std::string_view host, std::array<int, 4>* parts) {
  int n = 0;
  size_t i = 0;
  while (n < 4) {
    if (i >= host.size() || host[i] < '0' || host[i] > '9') return false;
    int v = 0;
    size_t digits = 0;
    while (i < host.size() && host[i] >= '0' && host[i] <= '9') {
      v = v * 10 + (host[i] - '0');
      if (++digits > 3 || v > 255) return false;
      ++i;
    }
    (*parts)[static_cast<size_t>(n++)] = v;
    if (n < 4) {
      if (i >= host.size() || host[i] != '.') return false;
      ++i;
    }
  }
  return i == host.size();
}

bool IsLocalHost(const std::string& host) {
  std::array<int, 4> ip{};
  if (ParseIpv4(host, &ip)) {
    const int a = ip[0], b = ip[1];
    return a == 127 || a == 10 || a == 0 || (a == 172 && b >= 16 && b <= 31) || (a == 192 && b == 168) ||
           (a == 169 && b == 254) || (a == 100 && b >= 64 && b <= 127);  // 100.64/10: CGNAT, Tailscale.
  }
  if (host.find(':') != std::string::npos) {  // IPv6 literal.
    return host == "::1" || StartsWithNoCase(host, "fc") || StartsWithNoCase(host, "fd") ||
           StartsWithNoCase(host, "fe8") || StartsWithNoCase(host, "fe9") || StartsWithNoCase(host, "fea") ||
           StartsWithNoCase(host, "feb");
  }
  const auto ends_with = [&](std::string_view suffix) {
    return host.size() > suffix.size() && host.compare(host.size() - suffix.size(), suffix.size(), suffix) == 0;
  };
  return host == "localhost" || ends_with(".localhost") || ends_with(".local") || ends_with(".home.arpa") ||
         ends_with(".lan") || ends_with(".internal") || host.find('.') == std::string::npos;
}

std::string ExtensionOf(std::string_view file_name) { return FileExtension(BaseNamePart(file_name)); }

}  // namespace

RiskPlatform CurrentRiskPlatform() {
#if defined(__APPLE__)
  return RiskPlatform::kMac;
#else
  return RiskPlatform::kWindows;
#endif
}

RiskType ClassifyRiskType(std::string_view file_name, RiskPlatform platform) {
  const std::string ext = ExtensionOf(file_name);
  if (ext.empty()) return RiskType::kNone;
  if (Contains(kAlwaysHold, ext)) return RiskType::kAlwaysHold;
  if (platform == RiskPlatform::kWindows) {
    if (Contains(kAlwaysHoldWindows, ext)) return RiskType::kAlwaysHold;
    if (Contains(kProgramsWindows, ext)) return RiskType::kProgram;
  } else if (Contains(kProgramsMac, ext)) {
    return RiskType::kProgram;
  }
  return RiskType::kNone;
}

std::string_view RiskReasonName(RiskReason reason) {
  switch (reason) {
    case RiskReason::kNone: return "";
    case RiskReason::kShellFile: return "shell-file";
    case RiskReason::kDisguisedName: return "disguised";
    case RiskReason::kInsecure: return "insecure";
    case RiskReason::kDataUrl: return "data-url";
    case RiskReason::kForeignBlob: return "foreign-blob";
    case RiskReason::kNoGesture: return "no-gesture";
  }
  return "";
}

bool HasDecoyName(std::string_view file_name) {
  const std::string_view name = BaseNamePart(file_name);
  // A run of three or more blanks anywhere pushes the extension away; a
  // bidirectional control (U+202E "right-to-left override") shows the name
  // in another order than it is ("invoice\u202Efdp.exe" reads "invoiceexe.pdf").
  int run = 0;
  for (size_t i = 0; i < name.size();) {
    const uint32_t cp = NextCodePoint(name, i);
    if (cp == 0x200E || cp == 0x200F || (cp >= 0x202A && cp <= 0x202E) || (cp >= 0x2066 && cp <= 0x2069)) {
      return true;
    }
    if (IsBlank(cp)) {
      if (++run >= 3) return true;
    } else {
      run = 0;
    }
  }
  const size_t dot = name.rfind('.');
  if (dot == std::string_view::npos || dot == 0) return false;
  std::string_view stem = name.substr(0, dot);
  while (!stem.empty() && (stem.back() == ' ' || stem.back() == '.')) stem.remove_suffix(1);
  const size_t inner = stem.rfind('.');
  if (inner == std::string_view::npos || inner == 0) return false;
  return Contains(kDecoyExtensions, Lower(stem.substr(inner + 1)));
}

bool IsInsecureRemoteUrl(std::string_view url) {
  HostPort hp;
  if (!ParseWebUrl(url, &hp) || hp.scheme != "http") return false;
  return !IsLocalHost(hp.host);
}

std::string WebOrigin(std::string_view url) {
  if (StartsWithNoCase(url, "blob:")) url.remove_prefix(5);
  HostPort hp;
  if (!ParseWebUrl(url, &hp)) return {};
  const bool ipv6 = hp.host.find(':') != std::string::npos;
  std::string out = hp.scheme + "://" + (ipv6 ? "[" + hp.host + "]" : hp.host);
  const bool default_port =
      hp.port.empty() || (hp.scheme == "http" && hp.port == "80") || (hp.scheme == "https" && hp.port == "443");
  if (!default_port) out += ":" + hp.port;
  return out;
}

namespace {

// Every reason except kNoGesture.
RiskReason ReasonWithoutGesture(const RiskInput& in) {
  const RiskType type = ClassifyRiskType(in.file_name, in.platform);
  if (type == RiskType::kAlwaysHold) return RiskReason::kShellFile;
  if (type != RiskType::kProgram) return RiskReason::kNone;
  if (HasDecoyName(in.file_name) || HasDecoyName(in.raw_name)) return RiskReason::kDisguisedName;
  const std::string_view first = in.original_url.empty() ? std::string_view(in.url) : in.original_url;
  if (StartsWithNoCase(in.url, "data:") || StartsWithNoCase(first, "data:")) return RiskReason::kDataUrl;
  if (StartsWithNoCase(in.url, "blob:")) {
    const std::string page = WebOrigin(in.page_url);
    if (!page.empty() && WebOrigin(in.url) != page) return RiskReason::kForeignBlob;
  }
  if (IsInsecureRemoteUrl(in.url)) return RiskReason::kInsecure;
  return RiskReason::kNone;
}

}  // namespace

RiskReason AssessDownload(const RiskInput& input) {
  const RiskReason reason = ReasonWithoutGesture(input);
  if (reason != RiskReason::kNone) return reason;
  if (NeedsGesture(input) && input.gesture == Gesture::kNo) return RiskReason::kNoGesture;
  return RiskReason::kNone;
}

bool NeedsGesture(const RiskInput& input) {
  return ClassifyRiskType(input.file_name, input.platform) == RiskType::kProgram &&
         ReasonWithoutGesture(input) == RiskReason::kNone;
}

}  // namespace veyra::downloads
