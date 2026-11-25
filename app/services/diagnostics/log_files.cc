#include "app/services/diagnostics/log_files.h"

#include <atomic>
#include <filesystem>
#include <system_error>

#include "app/services/util/utf8_path.h"

namespace veyra::diagnostics {
namespace {

namespace fs = std::filesystem;

std::atomic<bool> g_log_urls{false};

std::string Utf8(const fs::path& path) {
  const auto s = path.u8string();
  return std::string(s.begin(), s.end());
}

bool IsSchemeChar(char c, bool first) {
  if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) return true;
  return !first && ((c >= '0' && c <= '9') || c == '+' || c == '-' || c == '.');
}

}  // namespace

void SetLogUrls(bool enabled) { g_log_urls = enabled; }
bool LogUrlsEnabled() { return g_log_urls; }

std::string RedactUrl(std::string_view url) {
  if (url.empty()) return "<empty>";
  if (g_log_urls) return std::string(url);
  size_t colon = 0;
  while (colon < url.size() && colon < 32 && IsSchemeChar(url[colon], colon == 0)) ++colon;
  if (colon == 0 || colon >= url.size() || url[colon] != ':') return "<not a URL>";
  std::string scheme(url.substr(0, colon));
  for (char& c : scheme) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  // Veyra's own pages carry no user data in host and path; queries can
  // (veyra://error/?url=...), so they are cut.
  if (scheme == "veyra") {
    const size_t end = url.find_first_of("?#");
    std::string page(url.substr(0, end == std::string_view::npos ? url.size() : end));
    return page.size() <= 64 ? page : page.substr(0, 64);
  }
  const bool authority = url.substr(colon + 1, 2) == "//";
  return scheme + (authority ? "://\xE2\x80\xA6" : ":\xE2\x80\xA6");
}

std::string RotatedLogPath(const std::string& path, int index) {
  const fs::path p = veyra::PathFromUtf8(path);
  return Utf8(p.parent_path() /
              veyra::PathFromUtf8(Utf8(p.stem()) + "." + std::to_string(index) + Utf8(p.extension())));
}

bool RotateLogFile(const std::string& path, uint64_t max_bytes, int keep) {
  std::error_code ec;
  const fs::path current = veyra::PathFromUtf8(path);
  const uint64_t size = fs::file_size(current, ec);
  if (ec || size < max_bytes || keep < 1) return false;
  // Move the live file first: if it is in use, nothing else changes.
  const fs::path staged = veyra::PathFromUtf8(path + ".rotating");
  fs::remove(staged, ec);
  fs::rename(current, staged, ec);
  if (ec) return false;
  fs::remove(veyra::PathFromUtf8(RotatedLogPath(path, keep)), ec);
  for (int i = keep - 1; i >= 1; --i) {
    const fs::path from = veyra::PathFromUtf8(RotatedLogPath(path, i));
    if (fs::exists(from, ec)) fs::rename(from, veyra::PathFromUtf8(RotatedLogPath(path, i + 1)), ec);
  }
  fs::rename(staged, veyra::PathFromUtf8(RotatedLogPath(path, 1)), ec);
  return !ec;
}

uint64_t LogFilesSize(const std::string& path, int keep) {
  uint64_t total = 0;
  std::error_code ec;
  for (int i = 0; i <= keep; ++i) {
    const uint64_t size = fs::file_size(veyra::PathFromUtf8(i == 0 ? path : RotatedLogPath(path, i)), ec);
    if (!ec) total += size;
  }
  return total;
}

}  // namespace veyra::diagnostics
