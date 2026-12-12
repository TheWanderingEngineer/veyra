#include "app/features/vpn/core/wg_config.h"

#include <algorithm>
#include <cctype>

namespace veyra::vpn {

namespace {

std::string_view Trim(std::string_view s) {
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n')) {
    s.remove_prefix(1);
  }
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) {
    s.remove_suffix(1);
  }
  return s;
}

std::string Lower(std::string_view s) {
  std::string out(s);
  for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return out;
}

std::vector<std::string_view> SplitList(std::string_view value) {
  std::vector<std::string_view> out;
  size_t start = 0;
  while (start <= value.size()) {
    size_t comma = value.find(',', start);
    if (comma == std::string_view::npos) comma = value.size();
    std::string_view item = Trim(value.substr(start, comma - start));
    if (!item.empty()) out.push_back(item);
    start = comma + 1;
  }
  return out;
}

std::optional<int> ParseInt(std::string_view s, int min, int max) {
  if (s.empty() || s.size() > 6) return std::nullopt;
  int v = 0;
  for (char c : s) {
    if (c < '0' || c > '9') return std::nullopt;
    v = v * 10 + (c - '0');
  }
  if (v < min || v > max) return std::nullopt;
  return v;
}

int B64Value(char c) {
  if (c >= 'A' && c <= 'Z') return c - 'A';
  if (c >= 'a' && c <= 'z') return c - 'a' + 26;
  if (c >= '0' && c <= '9') return c - '0' + 52;
  if (c == '+') return 62;
  if (c == '/') return 63;
  return -1;
}

bool IsHex(char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; }

}  // namespace

std::optional<std::vector<uint8_t>> DecodeKey(std::string_view b64) {
  // 32 bytes = 44 characters with one '=' of padding.
  if (b64.size() != 44 || b64[43] != '=') return std::nullopt;
  std::vector<uint8_t> out;
  out.reserve(33);
  uint32_t acc = 0;
  int bits = 0;
  for (size_t i = 0; i < 43; ++i) {
    const int v = B64Value(b64[i]);
    if (v < 0) return std::nullopt;
    acc = (acc << 6) | static_cast<uint32_t>(v);
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out.push_back(static_cast<uint8_t>((acc >> bits) & 0xff));
    }
  }
  // 43 * 6 = 258 bits: 32 bytes and 2 leftover bits that must be zero (canonical encoding).
  if (out.size() != 32 || (acc & ((1u << bits) - 1)) != 0) return std::nullopt;
  return out;
}

std::string EncodeKey(const uint8_t* bytes, size_t n) {
  static constexpr char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  size_t i = 0;
  for (; i + 2 < n; i += 3) {
    const uint32_t v = (uint32_t{bytes[i]} << 16) | (uint32_t{bytes[i + 1]} << 8) | bytes[i + 2];
    out += kAlphabet[(v >> 18) & 63];
    out += kAlphabet[(v >> 12) & 63];
    out += kAlphabet[(v >> 6) & 63];
    out += kAlphabet[v & 63];
  }
  if (n - i == 1) {
    const uint32_t v = uint32_t{bytes[i]} << 16;
    out += kAlphabet[(v >> 18) & 63];
    out += kAlphabet[(v >> 12) & 63];
    out += "==";
  } else if (n - i == 2) {
    const uint32_t v = (uint32_t{bytes[i]} << 16) | (uint32_t{bytes[i + 1]} << 8);
    out += kAlphabet[(v >> 18) & 63];
    out += kAlphabet[(v >> 12) & 63];
    out += kAlphabet[(v >> 6) & 63];
    out += '=';
  }
  return out;
}

bool IsIpv4Literal(std::string_view s) {
  int parts = 0;
  size_t start = 0;
  while (true) {
    size_t dot = s.find('.', start);
    std::string_view part = s.substr(start, dot == std::string_view::npos ? std::string_view::npos : dot - start);
    if (part.empty() || part.size() > 3) return false;
    if (part.size() > 1 && part[0] == '0') return false;  // No octal-looking parts.
    int v = 0;
    for (char c : part) {
      if (c < '0' || c > '9') return false;
      v = v * 10 + (c - '0');
    }
    if (v > 255) return false;
    ++parts;
    if (dot == std::string_view::npos) break;
    start = dot + 1;
  }
  return parts == 4;
}

bool IsIpv6Literal(std::string_view s) {
  if (s.size() < 2 || s.size() > 45) return false;
  int groups = 0;
  bool double_colon = false;
  size_t i = 0;
  if (s.substr(0, 2) == "::") {
    double_colon = true;
    i = 2;
    if (i == s.size()) return true;  // "::"
  } else if (s[0] == ':') {
    return false;
  }
  while (i < s.size()) {
    // An embedded IPv4 address ends the literal ("::ffff:1.2.3.4").
    size_t next = s.find(':', i);
    std::string_view group = s.substr(i, next == std::string_view::npos ? std::string_view::npos : next - i);
    if (next == std::string_view::npos && group.find('.') != std::string_view::npos) {
      if (!IsIpv4Literal(group)) return false;
      groups += 2;
      break;
    }
    if (group.empty() || group.size() > 4) return false;
    for (char c : group) {
      if (!IsHex(c)) return false;
    }
    ++groups;
    if (next == std::string_view::npos) break;
    if (next + 1 < s.size() && s[next + 1] == ':') {
      if (double_colon) return false;
      double_colon = true;
      i = next + 2;
      if (i == s.size()) break;  // Ends with "::".
    } else {
      if (next + 1 == s.size()) return false;  // Ends with a single ':'.
      i = next + 1;
    }
  }
  return double_colon ? groups < 8 : groups == 8;
}

bool IsHostName(std::string_view s) {
  if (s.empty() || s.size() > 253) return false;
  if (s.back() == '.') s.remove_suffix(1);
  size_t start = 0;
  bool all_numeric = true;
  while (true) {
    size_t dot = s.find('.', start);
    std::string_view label = s.substr(start, dot == std::string_view::npos ? std::string_view::npos : dot - start);
    if (label.empty() || label.size() > 63 || label.front() == '-' || label.back() == '-') return false;
    for (char c : label) {
      const bool ok = std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_';
      if (!ok) return false;
      if (!(c >= '0' && c <= '9')) all_numeric = false;
    }
    if (dot == std::string_view::npos) break;
    start = dot + 1;
  }
  return !all_numeric;  // "1.2.3" is not a host name.
}

std::optional<std::string> NormalizeCidr(std::string_view text, bool default_prefix) {
  text = Trim(text);
  const size_t slash = text.find('/');
  std::string_view addr = text.substr(0, slash);
  std::string lower = Lower(addr);
  const bool v4 = IsIpv4Literal(lower);
  const bool v6 = !v4 && IsIpv6Literal(lower);
  if (!v4 && !v6) return std::nullopt;
  const int max_prefix = v4 ? 32 : 128;
  int prefix = max_prefix;
  if (slash != std::string_view::npos) {
    std::optional<int> p = ParseInt(text.substr(slash + 1), 0, max_prefix);
    if (!p) return std::nullopt;
    prefix = *p;
  } else if (!default_prefix) {
    return std::nullopt;
  }
  return lower + "/" + std::to_string(prefix);
}

bool WgConfig::has_ipv6_address() const {
  return std::any_of(addresses.begin(), addresses.end(),
                     [](const std::string& a) { return a.find(':') != std::string::npos; });
}

bool WgConfig::routes_ipv6() const {
  return std::any_of(peer.allowed_ips.begin(), peer.allowed_ips.end(),
                     [](const std::string& a) { return a.find(':') != std::string::npos; });
}

namespace {

// "Country: Germany" / "country = de" inside a comment.
bool CommentHint(std::string_view comment, std::string_view key, std::string* out) {
  comment = Trim(comment);
  if (comment.size() <= key.size() || Lower(comment.substr(0, key.size())) != key) return false;
  std::string_view rest = Trim(comment.substr(key.size()));
  if (rest.empty() || (rest.front() != ':' && rest.front() != '=')) return false;
  rest = Trim(rest.substr(1));
  if (rest.empty() || rest.size() > 64) return false;
  for (char c : rest) {
    if (static_cast<unsigned char>(c) < 0x20) return false;
  }
  if (out->empty()) *out = std::string(rest);
  return true;
}

bool ParseEndpoint(std::string_view value, WgPeer* peer) {
  value = Trim(value);
  std::string_view host;
  std::string_view port;
  if (!value.empty() && value.front() == '[') {
    const size_t close = value.find(']');
    if (close == std::string_view::npos || close + 1 >= value.size() || value[close + 1] != ':') return false;
    host = value.substr(1, close - 1);
    port = value.substr(close + 2);
    if (!IsIpv6Literal(Lower(host))) return false;
  } else {
    const size_t colon = value.rfind(':');
    if (colon == std::string_view::npos || colon == 0) return false;
    host = value.substr(0, colon);
    port = value.substr(colon + 1);
    if (host.find(':') != std::string_view::npos) return false;  // IPv6 needs brackets.
    if (!IsIpv4Literal(host) && !IsHostName(host)) return false;
  }
  std::optional<int> p = ParseInt(port, 1, 65535);
  if (!p) return false;
  peer->endpoint_host = Lower(host);
  peer->endpoint_port = *p;
  return true;
}

}  // namespace

ParseResult ParseWgConfig(std::string_view text) {
  ParseResult result;
  auto fail = [&result](std::string error) {
    result.config.reset();
    result.error = std::move(error);
    return result;
  };
  if (text.size() > kMaxConfigBytes) return fail("The file is too large for a WireGuard configuration.");
  if (text.substr(0, 3) == "\xEF\xBB\xBF") text.remove_prefix(3);  // UTF-8 byte order mark.
  for (unsigned char c : text) {
    if (c == 0) return fail("This is not a text file.");
  }

  WgConfig cfg;
  enum class Section { kNone, kInterface, kPeer, kOther } section = Section::kNone;
  int interfaces = 0;
  int peers = 0;
  bool saw_address = false;
  bool saw_allowed = false;
  size_t line_no = 0;
  size_t pos = 0;
  while (pos <= text.size()) {
    size_t end = text.find('\n', pos);
    if (end == std::string_view::npos) end = text.size();
    std::string_view line = text.substr(pos, end - pos);
    pos = end + 1;
    ++line_no;
    const std::string where = " (line " + std::to_string(line_no) + ")";

    // Comments: a whole-line comment may carry a hint; '#' anywhere starts a comment (wg-quick).
    std::string_view trimmed = Trim(line);
    if (!trimmed.empty() && (trimmed.front() == '#' || trimmed.front() == ';')) {
      std::string_view comment = trimmed.substr(1);
      CommentHint(comment, "country", &cfg.hint_country) || CommentHint(comment, "city", &cfg.hint_city) ||
          CommentHint(comment, "name", &cfg.hint_name) || CommentHint(comment, "location", &cfg.hint_city);
      if (pos > text.size()) break;
      continue;
    }
    if (const size_t hash = trimmed.find('#'); hash != std::string_view::npos) trimmed = Trim(trimmed.substr(0, hash));
    if (trimmed.empty()) {
      if (pos > text.size()) break;
      continue;
    }

    if (trimmed.front() == '[') {
      if (trimmed.back() != ']') return fail("A section header is not closed" + where + ".");
      const std::string name = Lower(Trim(trimmed.substr(1, trimmed.size() - 2)));
      if (name == "interface") {
        if (++interfaces > 1) return fail("The file has more than one [Interface] section.");
        section = Section::kInterface;
      } else if (name == "peer") {
        if (++peers > 1) {
          return fail("The file has more than one [Peer]. Veyra uses one server per location: split it into one file "
                      "per server.");
        }
        section = Section::kPeer;
      } else {
        section = Section::kOther;
      }
      if (pos > text.size()) break;
      continue;
    }

    const size_t eq = trimmed.find('=');
    if (eq == std::string_view::npos) return fail("Expected \"Key = value\"" + where + ".");
    const std::string key = Lower(Trim(trimmed.substr(0, eq)));
    const std::string_view value = Trim(trimmed.substr(eq + 1));

    if (section == Section::kNone) return fail("A setting comes before the [Interface] section" + where + ".");
    if (section == Section::kOther) {
      if (pos > text.size()) break;
      continue;
    }
    if (section == Section::kInterface) {
      if (key == "privatekey") {
        if (!DecodeKey(value)) return fail("The private key is not a valid WireGuard key" + where + ".");
        cfg.private_key = std::string(value);
      } else if (key == "address") {
        saw_address = true;
        for (std::string_view a : SplitList(value)) {
          std::optional<std::string> cidr = NormalizeCidr(a, true);
          if (!cidr) return fail("\"" + std::string(a.substr(0, 60)) + "\" is not an IP address" + where + ".");
          if (cfg.addresses.size() >= kMaxListItems) return fail("Too many addresses.");
          cfg.addresses.push_back(*cidr);
        }
      } else if (key == "dns") {
        for (std::string_view d : SplitList(value)) {
          const std::string lower = Lower(d);
          if (IsIpv4Literal(lower) || IsIpv6Literal(lower)) {
            if (cfg.dns.size() >= kMaxListItems) return fail("Too many DNS servers.");
            cfg.dns.push_back(lower);
          } else if (IsHostName(lower)) {
            if (cfg.dns_search.size() < kMaxListItems) cfg.dns_search.push_back(lower);
          } else {
            return fail("\"" + std::string(d.substr(0, 60)) + "\" is not a DNS server" + where + ".");
          }
        }
      } else if (key == "mtu") {
        std::optional<int> mtu = ParseInt(value, 576, 9000);
        if (!mtu) return fail("The MTU must be a number from 576 to 9000" + where + ".");
        cfg.mtu = *mtu;
      } else {
        // ListenPort, FwMark, Table, SaveConfig, PreUp/PostUp/PreDown/PostDown, provider extras: not acted on.
        std::string name(Trim(trimmed.substr(0, eq)));
        if (name.size() > 32) name.resize(32);
        if (std::find(cfg.ignored.begin(), cfg.ignored.end(), name) == cfg.ignored.end() && cfg.ignored.size() < 16) {
          cfg.ignored.push_back(name);
        }
      }
    } else {  // Peer
      if (key == "publickey") {
        if (!DecodeKey(value)) return fail("The server's public key is not a valid WireGuard key" + where + ".");
        cfg.peer.public_key = std::string(value);
      } else if (key == "presharedkey") {
        if (!DecodeKey(value)) return fail("The preshared key is not a valid WireGuard key" + where + ".");
        cfg.peer.preshared_key = std::string(value);
      } else if (key == "endpoint") {
        if (!ParseEndpoint(value, &cfg.peer)) {
          return fail("The server address (Endpoint) must be host:port or [IPv6]:port" + where + ".");
        }
      } else if (key == "allowedips") {
        saw_allowed = true;
        for (std::string_view a : SplitList(value)) {
          std::optional<std::string> cidr = NormalizeCidr(a, true);
          if (!cidr) return fail("\"" + std::string(a.substr(0, 60)) + "\" in AllowedIPs is not an IP range" + where + ".");
          if (cfg.peer.allowed_ips.size() >= kMaxListItems) return fail("Too many AllowedIPs ranges.");
          cfg.peer.allowed_ips.push_back(*cidr);
        }
      } else if (key == "persistentkeepalive") {
        if (Lower(value) == "off") {
          cfg.peer.keepalive = 0;
        } else {
          std::optional<int> k = ParseInt(value, 0, 65535);
          if (!k) return fail("PersistentKeepalive must be a number of seconds" + where + ".");
          cfg.peer.keepalive = *k;
        }
      } else {
        std::string name(Trim(trimmed.substr(0, eq)));
        if (name.size() > 32) name.resize(32);
        if (std::find(cfg.ignored.begin(), cfg.ignored.end(), name) == cfg.ignored.end() && cfg.ignored.size() < 16) {
          cfg.ignored.push_back(name);
        }
      }
    }
    if (pos > text.size()) break;
  }

  if (interfaces == 0) return fail("This is not a WireGuard configuration: it has no [Interface] section.");
  if (cfg.private_key.empty()) return fail("The [Interface] section has no PrivateKey.");
  if (!saw_address || cfg.addresses.empty()) return fail("The [Interface] section has no Address.");
  if (peers == 0) return fail("The file has no [Peer] section.");
  if (cfg.peer.public_key.empty()) return fail("The [Peer] section has no PublicKey.");
  if (cfg.peer.endpoint_host.empty()) return fail("The [Peer] section has no Endpoint (server address).");
  if (!saw_allowed || cfg.peer.allowed_ips.empty()) return fail("The [Peer] section has no AllowedIPs.");
  if (cfg.dns.empty()) {
    return fail("The file has no DNS server (DNS = ...). Veyra looks up names inside the tunnel and needs one.");
  }
  if (cfg.private_key == cfg.peer.public_key) return fail("The private key and the server's public key are the same.");
  result.config = std::move(cfg);
  return result;
}

}  // namespace veyra::vpn
