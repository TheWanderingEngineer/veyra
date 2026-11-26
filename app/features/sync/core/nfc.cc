// NormalizeNfc (protocol_crypto.h): Unicode NFC through the OS (Windows NormalizeString, macOS
// CFStringNormalize). Account passwords are NFC before Argon2id (docs/SYNC_PROTOCOL.md 2, 3.1).

#include "app/features/sync/core/protocol_crypto.h"

#if defined(_WIN32)
#include <windows.h>
#pragma comment(lib, "normaliz.lib")
#elif defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#endif

namespace veyra::sync {

namespace {

bool IsAscii(std::string_view s) {
  for (unsigned char c : s) {
    if (c >= 0x80) return false;
  }
  return true;
}

}  // namespace

std::optional<std::string> NormalizeNfc(std::string_view utf8) {
  if (IsAscii(utf8)) return std::string(utf8);
#if defined(_WIN32)
  const int wn = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(),
                                     static_cast<int>(utf8.size()), nullptr, 0);
  if (wn <= 0) return std::nullopt;
  std::wstring w(static_cast<size_t>(wn), L'\0');
  MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), static_cast<int>(utf8.size()),
                      w.data(), wn);
  int need = NormalizeString(NormalizationC, w.c_str(), wn, nullptr, 0);
  std::wstring out;
  for (int attempt = 0; attempt < 4 && need > 0; ++attempt) {
    out.assign(static_cast<size_t>(need), L'\0');
    const int got = NormalizeString(NormalizationC, w.c_str(), wn, out.data(), need);
    if (got > 0) {
      out.resize(static_cast<size_t>(got));
      break;
    }
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER) return std::nullopt;
    need = -got;  // The estimate is returned negated.
    out.clear();
  }
  if (out.empty()) return std::nullopt;
  const int n = WideCharToMultiByte(CP_UTF8, 0, out.data(), static_cast<int>(out.size()), nullptr,
                                    0, nullptr, nullptr);
  std::string result(static_cast<size_t>(n), '\0');
  WideCharToMultiByte(CP_UTF8, 0, out.data(), static_cast<int>(out.size()), result.data(), n,
                      nullptr, nullptr);
  SecureZeroMemory(w.data(), w.size() * sizeof(wchar_t));
  SecureZeroMemory(out.data(), out.size() * sizeof(wchar_t));
  return result;
#elif defined(__APPLE__)
  CFStringRef s = CFStringCreateWithBytes(kCFAllocatorDefault,
                                          reinterpret_cast<const UInt8*>(utf8.data()),
                                          static_cast<CFIndex>(utf8.size()), kCFStringEncodingUTF8,
                                          false);
  if (!s) return std::nullopt;
  CFMutableStringRef m = CFStringCreateMutableCopy(kCFAllocatorDefault, 0, s);
  CFRelease(s);
  CFStringNormalize(m, kCFStringNormalizationFormC);
  const CFIndex len = CFStringGetLength(m);
  CFIndex bytes = 0;
  CFStringGetBytes(m, CFRangeMake(0, len), kCFStringEncodingUTF8, 0, false, nullptr, 0, &bytes);
  std::string result(static_cast<size_t>(bytes), '\0');
  CFStringGetBytes(m, CFRangeMake(0, len), kCFStringEncodingUTF8, 0, false,
                   reinterpret_cast<UInt8*>(result.data()), bytes, nullptr);
  CFRelease(m);
  return result;
#else
  return std::nullopt;
#endif
}

}  // namespace veyra::sync
