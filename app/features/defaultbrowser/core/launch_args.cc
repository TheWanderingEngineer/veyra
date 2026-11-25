#include "app/features/defaultbrowser/core/launch_args.h"

#include <filesystem>

#include "app/core/url_input.h"
#include "app/services/util/utf8_path.h"

namespace veyra::launch {
namespace {

char Lower(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

std::string Utf8(const std::filesystem::path& p) {
  const std::u8string s = p.u8string();
  return std::string(s.begin(), s.end());
}

bool IsAlpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
bool IsDigit(char c) { return c >= '0' && c <= '9'; }

std::string_view Trim(std::string_view s) {
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
  return s;
}

bool HasControlCharacter(std::string_view s) {
  for (char c : s) {
    const unsigned char u = static_cast<unsigned char>(c);
    if (u < 0x20 || u == 0x7F) return true;
  }
  return false;
}

// "Scheme:" prefix in lowercase ("" if none). A single letter is a drive.
std::string SchemeOf(std::string_view s) {
  const size_t colon = s.find(':');
  if (colon == std::string_view::npos || colon < 2 || !IsAlpha(s[0])) return {};
  for (size_t i = 1; i < colon; ++i) {
    const char c = s[i];
    if (!(IsAlpha(c) || IsDigit(c) || c == '+' || c == '-' || c == '.')) return {};
  }
  std::string out;
  for (size_t i = 0; i < colon; ++i) out += Lower(s[i]);
  return out;
}

// "localhost:8080", "example.com:443/x": host:port, not a scheme.
bool LooksLikeHostAndPort(std::string_view s) {
  const size_t colon = s.find(':');
  size_t i = colon + 1;
  if (i >= s.size() || !IsDigit(s[i])) return false;
  while (i < s.size() && IsDigit(s[i])) ++i;
  return i == s.size() || s[i] == '/' || s[i] == '?' || s[i] == '#';
}

// Schemes refused even if the rest looks like "host:port".
bool IsDangerousScheme(std::string_view scheme) {
  for (std::string_view bad : {"javascript", "vbscript", "data", "veyra", "chrome", "chrome-extension",
                               "chrome-search", "chrome-untrusted", "devtools", "about", "view-source",
                               "blob", "filesystem", "ftp", "mailto", "file"}) {
    if (scheme == bad) return true;
  }
  return false;
}

std::string EncodeSpaces(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  for (char c : s) {
    if (c == ' ') {
      out += "%20";
    } else {
      out += c;
    }
  }
  return out;
}

// http(s)://<host>...: a non-empty authority is required.
bool HasAuthority(std::string_view url, size_t scheme_len) {
  const std::string_view rest = url.substr(scheme_len + 1);
  if (rest.size() < 3 || rest[0] != '/' || rest[1] != '/') return false;
  const std::string_view after = rest.substr(2);
  const size_t end = after.find_first_of("/?#");
  return (end == std::string_view::npos ? after.size() : end) > 0;
}

}  // namespace

bool IsAbsolutePath(std::string_view p) {
  if (p.size() >= 3 && IsAlpha(p[0]) && p[1] == ':' && (p[2] == '\\' || p[2] == '/')) return true;
  if (p.size() >= 3 && ((p[0] == '\\' && p[1] == '\\') || (p[0] == '/' && p[1] == '/'))) return true;
#if !defined(_WIN32)
  if (!p.empty() && p[0] == '/') return true;
#endif
  return false;
}

std::string FilePathToUrl(std::string_view path) {
  std::string body;
  std::string prefix = "file:///";
  std::string_view rest = path;
  if (rest.size() >= 2 && (rest[0] == '\\' || rest[0] == '/') && (rest[1] == '\\' || rest[1] == '/')) {
    prefix = "file://";  // UNC: \\server\share -> file://server/share
    rest.remove_prefix(2);
  } else if (!rest.empty() && rest[0] == '/') {
    rest.remove_prefix(1);
  }
  static constexpr char kHex[] = "0123456789ABCDEF";
  for (char c : rest) {
    const unsigned char u = static_cast<unsigned char>(c);
    if (c == '\\') {
      body += '/';
    } else if (IsAlpha(c) || IsDigit(c) || std::string_view("-._~/:!$&'()*+,;=@").find(c) !=
                                               std::string_view::npos) {
      body += c;
    } else {
      body += '%';
      body += kHex[u >> 4];
      body += kHex[u & 0xF];
    }
  }
  return prefix + body;
}

std::string UrlForArgument(std::string_view argument, std::string_view current_directory,
                           const PathExists& exists, std::string* why) {
  std::string ignored;
  std::string& reason = why ? *why : ignored;
  const std::string_view arg = Trim(argument);
  if (arg.empty()) {
    reason = "empty";
    return {};
  }
  if (arg.size() > kMaxArgumentLength) {
    reason = "too long";
    return {};
  }
  if (HasControlCharacter(arg)) {
    reason = "control character";
    return {};
  }

  // 1. A local file or folder (Explorer passes absolute paths; scripts may
  //    pass relative ones).
  if (IsAbsolutePath(arg)) {
    const std::string p(arg);
    if (exists && exists(p)) {
      return FilePathToUrl(Utf8(veyra::PathFromUtf8(p).lexically_normal()));
    }
    reason = "file not found";
    return {};
  }

  const std::string scheme = SchemeOf(arg);
  if (!scheme.empty() && !(LooksLikeHostAndPort(arg) && !IsDangerousScheme(scheme))) {
    // 2. An explicit URL.
    if (scheme == "http" || scheme == "https") {
      if (!HasAuthority(arg, scheme.size())) {
        reason = "no host";
        return {};
      }
      return scheme + EncodeSpaces(arg.substr(scheme.size()));
    }
    if (scheme == "file") {
      if (arg.substr(scheme.size()).rfind("://", 0) != 0) {
        reason = "malformed file URL";
        return {};
      }
      return scheme + EncodeSpaces(arg.substr(scheme.size()));
    }
    reason = "scheme " + scheme.substr(0, 32);
    return {};
  }

  // 3. A relative path that exists.
  if (!current_directory.empty() && exists) {
    const std::filesystem::path joined =
        (veyra::PathFromUtf8(std::string(current_directory)) / veyra::PathFromUtf8(std::string(arg)))
            .lexically_normal();
    const std::string p = Utf8(joined);
    if (IsAbsolutePath(p) && exists(p)) return FilePathToUrl(p);
  }

  // 4. Host-like text, as the address bar would open it (never a search).
  if (IsNavigationInput(arg)) {
    const std::string url = ResolveNavigationInput(arg);
    if (url.rfind("https://", 0) == 0 || url.rfind("http://", 0) == 0) return EncodeSpaces(url);
  }
  reason = "not a URL or an existing file";
  return {};
}

LaunchRequest ParseLaunch(const LaunchInput& input, const PathExists& exists) {
  LaunchRequest r;
  r.from_shell = input.from_shell;
  r.private_window = input.private_window && !input.from_shell;
  r.new_window = input.new_window && !input.from_shell;
  const std::string_view profile = input.from_shell ? std::string_view() : Trim(input.profile);
  if (profile.size() <= kMaxProfileLength && !HasControlCharacter(profile)) {
    r.profile = std::string(profile);
  } else {
    r.refused.push_back("profile name");
  }
  for (const std::string& arg : input.arguments) {
    std::string why;
    std::string url = UrlForArgument(arg, input.current_directory, exists, &why);
    if (url.empty()) {
      r.refused.push_back(why);
    } else if (r.urls.size() >= kMaxUrls) {
      r.refused.push_back("too many URLs");
    } else {
      r.urls.push_back(std::move(url));
    }
  }
  return r;
}

}  // namespace veyra::launch
