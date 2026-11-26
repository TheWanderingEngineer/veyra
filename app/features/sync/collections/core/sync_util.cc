#include "app/features/sync/collections/core/sync_util.h"

#include <algorithm>
#include <charconv>
#include <memory>
#include <random>
#include <variant>

namespace veyra::sync {

// ------------------------------------------------------------------ HLC

int CompareStamp(uint64_t hlc_a, std::string_view device_a, uint64_t hlc_b, std::string_view device_b) {
  if (hlc_a != hlc_b) return hlc_a < hlc_b ? -1 : 1;
  const int c = device_a.compare(device_b);
  return c < 0 ? -1 : (c > 0 ? 1 : 0);
}

const pb::LwwString& LwwWinner(const pb::LwwString& a, const pb::LwwString& b) {
  const int c = CompareStamp(a.hlc, a.device_id, b.hlc, b.device_id);
  if (c != 0) return c > 0 ? a : b;
  if (a.value != b.value) return a.value > b.value ? a : b;
  return a.unknown >= b.unknown ? a : b;
}

std::optional<pb::LwwString> LwwMerge(const std::optional<pb::LwwString>& a,
                                      const std::optional<pb::LwwString>& b) {
  if (!a) return b;
  if (!b) return a;
  return LwwWinner(*a, *b);
}

pb::LwwString Lww(std::string value, uint64_t hlc, std::string device_id) {
  pb::LwwString v;
  v.value = std::move(value);
  v.hlc = hlc;
  v.device_id = std::move(device_id);
  return v;
}

const pb::PlainRecord& LaterRecord(const pb::PlainRecord& a, const pb::PlainRecord& b) {
  const int c = CompareStamp(a.hlc, a.device_id, b.hlc, b.device_id);
  if (c != 0) return c > 0 ? a : b;
  // Same stamp: deterministic by encoding.
  return pb::EncodeToString(a) >= pb::EncodeToString(b) ? a : b;
}

void MergeStamp(const pb::PlainRecord& a, const pb::PlainRecord& b, pb::PlainRecord* out) {
  const pb::PlainRecord& later = CompareStamp(a.hlc, a.device_id, b.hlc, b.device_id) >= 0 ? a : b;
  out->hlc = later.hlc;
  out->device_id = later.device_id;
  out->schema = std::max(a.schema, b.schema);
}

// ------------------------------------------------------------------ bytes and IDs

std::string HexEncode(std::string_view bytes) {
  static constexpr char kDigits[] = "0123456789abcdef";
  std::string out;
  out.reserve(bytes.size() * 2);
  for (char c : bytes) {
    const auto b = static_cast<uint8_t>(c);
    out.push_back(kDigits[b >> 4]);
    out.push_back(kDigits[b & 15]);
  }
  return out;
}

namespace {
int HexValue(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}
}  // namespace

bool HexDecode(std::string_view hex, std::string* out) {
  if (hex.size() % 2) return false;
  std::string bytes;
  bytes.reserve(hex.size() / 2);
  for (size_t i = 0; i < hex.size(); i += 2) {
    const int hi = HexValue(hex[i]);
    const int lo = HexValue(hex[i + 1]);
    if (hi < 0 || lo < 0) return false;
    bytes.push_back(static_cast<char>((hi << 4) | lo));
  }
  *out = std::move(bytes);
  return true;
}

namespace {
std::unique_ptr<std::mt19937_64>& SeededForTesting() {
  static std::unique_ptr<std::mt19937_64> engine;
  return engine;
}
}  // namespace

void SeedIdsForTesting(uint64_t seed) { SeededForTesting() = std::make_unique<std::mt19937_64>(seed); }

std::string RandomBytes(size_t n) {
  // IDs only need to be unique, not secret; std::random_device is the OS generator on every
  // platform Veyra builds for.
  thread_local std::random_device device;
  std::string out(n, '\0');
  for (size_t i = 0; i < n; i += 4) {
    const uint32_t v = SeededForTesting() ? static_cast<uint32_t>((*SeededForTesting())()) : device();
    for (size_t k = 0; k < 4 && i + k < n; ++k) out[i + k] = static_cast<char>((v >> (8 * k)) & 0xFF);
  }
  return out;
}

std::string NewHexId() { return HexEncode(RandomBytes(16)); }

bool IsHexId(std::string_view id) {
  if (id.size() != 32) return false;
  for (char c : id) {
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  }
  return true;
}

std::string NewBookmarkGuid() {
  std::string h = HexEncode(RandomBytes(16));
  h[12] = '4';                                                  // version 4
  h[16] = "89ab"[static_cast<uint8_t>(RandomBytes(1)[0]) & 3];  // RFC 4122 variant
  return h.substr(0, 8) + "-" + h.substr(8, 4) + "-" + h.substr(12, 4) + "-" + h.substr(16, 4) + "-" + h.substr(20, 12);
}

std::string NewSyncId() {
  static constexpr char kAlphabet[] = "abcdefghijklmnopqrstuvwxyz234567";
  const std::string bytes = RandomBytes(8);
  std::string out;
  for (char c : bytes) out.push_back(kAlphabet[static_cast<uint8_t>(c) & 31]);
  return out;
}

bool IsValidSyncId(std::string_view id) {
  if (id.size() != 8) return false;
  for (char c : id) {
    if (!((c >= 'a' && c <= 'z') || (c >= '2' && c <= '7'))) return false;
  }
  return true;
}

// ------------------------------------------------------------------ fractional index

namespace {
int Digit(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'z') return c - 'a' + 10;
  return -1;
}
char DigitChar(int d) { return static_cast<char>(d < 10 ? '0' + d : 'a' + d - 10); }
}  // namespace

bool IsValidPosition(std::string_view p) {
  if (p.empty() || p.size() > 256 || p.back() == '0') return false;
  for (char c : p) {
    if (Digit(c) < 0) return false;
  }
  return true;
}

std::string PositionBetween(std::string_view a, std::string_view b) {
  std::string out;
  bool unbounded = b.empty();
  for (size_t i = 0; i < 1024; ++i) {
    const int da = i < a.size() ? std::max(0, Digit(a[i])) : 0;
    int db = 36;
    if (!unbounded) db = i < b.size() ? std::max(0, Digit(b[i])) : 36;
    if (da == db) {
      out.push_back(DigitChar(da));
      continue;
    }
    if (db - da > 1) {
      out.push_back(DigitChar((da + db) / 2));
      return out;
    }
    if (db < da) {  // Inputs out of order: fall back to "after a".
      unbounded = true;
      out.push_back(DigitChar(da));
      continue;
    }
    out.push_back(DigitChar(da));
    unbounded = true;
  }
  out.push_back('i');
  return out;
}

// ------------------------------------------------------------------ history URLs

namespace {
char Lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

bool ValidScheme(std::string_view s) {
  if (s.empty()) return false;
  for (char c : s) {
    const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '+' ||
                    c == '-' || c == '.';
    if (!ok) return false;
  }
  return true;
}
}  // namespace

std::string NormalizeHistoryUrl(std::string_view url) {
  const size_t sep = url.find("://");
  if (sep == std::string_view::npos || !ValidScheme(url.substr(0, sep))) return {};
  const size_t host_start = sep + 3;
  size_t host_end = url.find_first_of("/?#", host_start);
  if (host_end == std::string_view::npos) host_end = url.size();
  std::string out;
  out.reserve(url.size());
  for (size_t i = 0; i < host_end; ++i) out.push_back(Lower(url[i]));
  std::string_view rest = url.substr(host_end);
  const size_t hash = rest.find('#');
  if (hash != std::string_view::npos) rest = rest.substr(0, hash);
  out.append(rest.data(), rest.size());
  return out;
}

std::string HostOfUrl(std::string_view url) {
  const size_t sep = url.find("://");
  if (sep == std::string_view::npos) return {};
  const size_t start = sep + 3;
  size_t end = url.find_first_of("/?#", start);
  if (end == std::string_view::npos) end = url.size();
  std::string_view authority = url.substr(start, end - start);
  const size_t at = authority.rfind('@');
  if (at != std::string_view::npos) authority = authority.substr(at + 1);
  if (!authority.empty() && authority.front() == '[') {
    const size_t close = authority.find(']');
    authority = authority.substr(0, close == std::string_view::npos ? authority.size() : close + 1);
  } else {
    const size_t colon = authority.find(':');
    if (colon != std::string_view::npos) authority = authority.substr(0, colon);
  }
  std::string out;
  for (char c : authority) out.push_back(Lower(c));
  return out;
}

bool HostMatchesRule(std::string_view host, std::string_view rule_host) {
  if (rule_host.empty()) return false;
  if (host == rule_host) return true;
  return host.size() > rule_host.size() + 1 && host.substr(host.size() - rule_host.size()) == rule_host &&
         host[host.size() - rule_host.size() - 1] == '.';
}

// ------------------------------------------------------------------ settings JSON

namespace {

void AppendUtf8(uint32_t cp, std::string* out) {
  if (cp < 0x80) {
    out->push_back(static_cast<char>(cp));
  } else if (cp < 0x800) {
    out->push_back(static_cast<char>(0xC0 | (cp >> 6)));
    out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else if (cp < 0x10000) {
    out->push_back(static_cast<char>(0xE0 | (cp >> 12)));
    out->push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else {
    out->push_back(static_cast<char>(0xF0 | (cp >> 18)));
    out->push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
    out->push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  }
}

bool ParseHex4(std::string_view s, size_t i, uint32_t* out) {
  if (i + 4 > s.size()) return false;
  uint32_t v = 0;
  for (size_t k = 0; k < 4; ++k) {
    const int h = HexValue(s[i + k]);
    if (h < 0) return false;
    v = (v << 4) | static_cast<uint32_t>(h);
  }
  *out = v;
  return true;
}

std::optional<std::string> ParseJsonString(std::string_view s) {
  if (s.size() < 2 || s.front() != '"' || s.back() != '"') return std::nullopt;
  std::string out;
  for (size_t i = 1; i + 1 < s.size(); ++i) {
    const char c = s[i];
    if (static_cast<uint8_t>(c) < 0x20) return std::nullopt;
    if (c == '"') return std::nullopt;  // Unescaped quote inside.
    if (c != '\\') {
      out.push_back(c);
      continue;
    }
    if (++i + 1 > s.size() - 1) return std::nullopt;
    switch (s[i]) {
      case '"': out.push_back('"'); break;
      case '\\': out.push_back('\\'); break;
      case '/': out.push_back('/'); break;
      case 'b': out.push_back('\b'); break;
      case 'f': out.push_back('\f'); break;
      case 'n': out.push_back('\n'); break;
      case 'r': out.push_back('\r'); break;
      case 't': out.push_back('\t'); break;
      case 'u': {
        uint32_t cp = 0;
        if (!ParseHex4(s, i + 1, &cp)) return std::nullopt;
        i += 4;
        if (cp >= 0xD800 && cp <= 0xDBFF) {
          uint32_t lo = 0;
          if (i + 2 >= s.size() || s[i + 1] != '\\' || s[i + 2] != 'u' || !ParseHex4(s, i + 3, &lo) ||
              lo < 0xDC00 || lo > 0xDFFF) {
            return std::nullopt;
          }
          i += 6;
          cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
        } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
          return std::nullopt;
        }
        AppendUtf8(cp, &out);
        break;
      }
      default:
        return std::nullopt;
    }
  }
  return out;
}

}  // namespace

std::string ValueToJson(const prefs::Value& value) {
  if (const bool* b = std::get_if<bool>(&value)) return *b ? "true" : "false";
  if (const int64_t* i = std::get_if<int64_t>(&value)) return std::to_string(*i);
  const std::string& s = std::get<std::string>(value);
  std::string out = "\"";
  for (char c : s) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (static_cast<uint8_t>(c) < 0x20) {
          static constexpr char kDigits[] = "0123456789abcdef";
          out += "\\u00";
          out.push_back(kDigits[(c >> 4) & 15]);
          out.push_back(kDigits[c & 15]);
        } else {
          out.push_back(c);
        }
    }
  }
  out += '"';
  return out;
}

std::optional<prefs::Value> ValueFromJson(std::string_view json, const prefs::Value& like) {
  if (std::holds_alternative<bool>(like)) {
    if (json == "true") return prefs::Value(true);
    if (json == "false") return prefs::Value(false);
    return std::nullopt;
  }
  if (std::holds_alternative<int64_t>(like)) {
    int64_t v = 0;
    const char* end = json.data() + json.size();
    auto [ptr, ec] = std::from_chars(json.data(), end, v);
    if (json.empty() || ec != std::errc() || ptr != end) return std::nullopt;
    return prefs::Value(v);
  }
  std::optional<std::string> s = ParseJsonString(json);
  if (!s) return std::nullopt;
  return prefs::Value(std::move(*s));
}

}  // namespace veyra::sync
