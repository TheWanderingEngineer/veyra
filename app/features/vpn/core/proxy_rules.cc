#include "app/features/vpn/core/proxy_rules.h"

#include <algorithm>
#include <cctype>
#include <cstdint>

#include "app/features/vpn/core/wg_config.h"

namespace veyra::vpn {

const std::vector<std::string_view>& BuiltinBypass() {
  static const std::vector<std::string_view> kList = {
      "localhost",      "*.localhost",    "127.0.0.0/8",    "::1/128",        "10.0.0.0/8",
      "172.16.0.0/12",  "192.168.0.0/16", "169.254.0.0/16", "fe80::/10",      "fc00::/7",
      "100.64.0.0/10",  "*.ts.net",       "*.local",        "*.home.arpa",    "<local>",
  };
  return kList;
}

namespace {

std::string Lower(std::string_view s) {
  std::string out(s);
  for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return out;
}

std::string_view Trim(std::string_view s) {
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
  return s;
}

}  // namespace

std::optional<std::string> NormalizeBypassEntry(std::string_view entry, std::string* error) {
  auto fail = [error](const char* why) -> std::optional<std::string> {
    if (error) *error = why;
    return std::nullopt;
  };
  std::string e = Lower(Trim(entry));
  if (e.empty()) return fail("empty");
  if (e.size() > 253) return fail("too long");
  if (e.find("://") != std::string::npos || e.find('/') == 0) return fail("enter a site name or an address, not a link");
  if (e.front() == '[' && e.back() == ']') e = e.substr(1, e.size() - 2);
  if (e.find('/') != std::string::npos) {
    std::optional<std::string> cidr = NormalizeCidr(e, false);
    if (!cidr) return fail("not a valid address range");
    return cidr;
  }
  if (IsIpv4Literal(e) || IsIpv6Literal(e)) return e;
  std::string host = e;
  bool suffix = false;
  if (host.rfind("*.", 0) == 0) {
    host = host.substr(2);
    suffix = true;
  } else if (host.front() == '.') {
    host = host.substr(1);
    suffix = true;
  }
  if (host.find(':') != std::string::npos) return fail("leave out the port");
  if (!IsHostName(host)) return fail("not a valid site name");
  return suffix ? "*." + host : host;
}

std::vector<std::string> ParseBypassText(std::string_view text, int* dropped) {
  std::vector<std::string> out;
  int bad = 0;
  size_t pos = 0;
  while (pos <= text.size()) {
    size_t end = text.find_first_of("\n,;", pos);
    if (end == std::string_view::npos) end = text.size();
    std::string_view line = Trim(text.substr(pos, end - pos));
    pos = end + 1;
    if (line.empty()) continue;
    std::optional<std::string> n = NormalizeBypassEntry(line);
    if (!n || out.size() >= kMaxBypassEntries) {
      ++bad;
      continue;
    }
    if (std::find(out.begin(), out.end(), *n) == out.end()) out.push_back(*n);
  }
  if (dropped) *dropped = bad;
  return out;
}

std::string BypassText(const std::vector<std::string>& entries) {
  std::string out;
  for (const std::string& e : entries) {
    if (!out.empty()) out += '\n';
    out += e;
  }
  return out;
}

std::string BypassList(const std::vector<std::string>& own) {
  std::string out;
  for (std::string_view b : BuiltinBypass()) {
    if (!out.empty()) out += ';';
    out += b;
  }
  for (const std::string& e : own) {
    out += ';';
    out += e;
  }
  return out;
}

namespace {

// 4 or 16 bytes of an IP literal, or empty.
std::vector<uint8_t> IpBytes(std::string_view s) {
  std::vector<uint8_t> out;
  if (IsIpv4Literal(s)) {
    size_t start = 0;
    for (int i = 0; i < 4; ++i) {
      size_t dot = s.find('.', start);
      std::string_view part = s.substr(start, dot == std::string_view::npos ? std::string_view::npos : dot - start);
      int v = 0;
      for (char c : part) v = v * 10 + (c - '0');
      out.push_back(static_cast<uint8_t>(v));
      start = dot + 1;
    }
    return out;
  }
  if (!IsIpv6Literal(s)) return out;
  // Groups before and after "::"; an embedded IPv4 tail counts as two groups.
  std::vector<uint16_t> head, tail;
  std::vector<uint16_t>* cur = &head;
  size_t i = 0;
  if (s.substr(0, 2) == "::") {
    cur = &tail;
    i = 2;
  }
  while (i < s.size()) {
    size_t next = s.find(':', i);
    std::string_view g = s.substr(i, next == std::string_view::npos ? std::string_view::npos : next - i);
    if (g.find('.') != std::string_view::npos) {
      std::vector<uint8_t> v4 = IpBytes(g);
      if (v4.size() != 4) return {};
      cur->push_back(static_cast<uint16_t>((v4[0] << 8) | v4[1]));
      cur->push_back(static_cast<uint16_t>((v4[2] << 8) | v4[3]));
      break;
    }
    uint16_t v = 0;
    for (char c : g) {
      v = static_cast<uint16_t>(v * 16 + (std::isdigit(static_cast<unsigned char>(c)) ? c - '0' : (std::tolower(c) - 'a' + 10)));
    }
    cur->push_back(v);
    if (next == std::string_view::npos) break;
    if (next + 1 < s.size() && s[next + 1] == ':') {
      cur = &tail;
      i = next + 2;
    } else {
      i = next + 1;
    }
  }
  std::vector<uint16_t> all = head;
  all.resize(8 - tail.size(), 0);
  all.insert(all.end(), tail.begin(), tail.end());
  if (all.size() != 8) return {};
  for (uint16_t g : all) {
    out.push_back(static_cast<uint8_t>(g >> 8));
    out.push_back(static_cast<uint8_t>(g & 0xff));
  }
  return out;
}

bool InCidr(const std::vector<uint8_t>& ip, std::string_view cidr) {
  const size_t slash = cidr.find('/');
  if (slash == std::string_view::npos) return false;
  const std::vector<uint8_t> net = IpBytes(cidr.substr(0, slash));
  if (net.empty() || net.size() != ip.size()) return false;
  int prefix = 0;
  for (char c : cidr.substr(slash + 1)) prefix = prefix * 10 + (c - '0');
  for (size_t i = 0; i < ip.size() && prefix > 0; ++i, prefix -= 8) {
    const uint8_t mask = prefix >= 8 ? 0xff : static_cast<uint8_t>(0xff << (8 - prefix));
    if ((ip[i] & mask) != (net[i] & mask)) return false;
  }
  return true;
}

bool EntryMatches(std::string_view entry, std::string_view host, const std::vector<uint8_t>& ip) {
  if (entry == "<local>") return ip.empty() && host.find('.') == std::string_view::npos;
  if (entry.find('/') != std::string_view::npos) return !ip.empty() && InCidr(ip, entry);
  if (entry.substr(0, 2) == "*.") {
    const std::string_view suffix = entry.substr(1);  // ".example.com"
    return ip.empty() && host.size() > suffix.size() && host.substr(host.size() - suffix.size()) == suffix;
  }
  if (!ip.empty()) return IpBytes(entry) == ip;
  return host == entry;
}

}  // namespace

bool BypassMatches(std::string_view host, const std::vector<std::string>& own) {
  if (host.size() >= 2 && host.front() == '[' && host.back() == ']') host = host.substr(1, host.size() - 2);
  if (host.empty()) return false;
  std::string lower = Lower(host);
  if (!lower.empty() && lower.back() == '.') lower.pop_back();
  const std::vector<uint8_t> ip = IpBytes(lower);
  for (std::string_view b : BuiltinBypass()) {
    if (EntryMatches(b, lower, ip)) return true;
  }
  for (const std::string& e : own) {
    if (EntryMatches(e, lower, ip)) return true;
  }
  return false;
}

std::string SocksServer(int port) { return "socks5://127.0.0.1:" + std::to_string(port); }

std::optional<int> ParseLoopbackSocks(std::string_view host_port) {
  const size_t colon = host_port.rfind(':');
  if (colon == std::string_view::npos) return std::nullopt;
  if (host_port.substr(0, colon) != "127.0.0.1") return std::nullopt;
  std::string_view port = host_port.substr(colon + 1);
  if (port.empty() || port.size() > 5) return std::nullopt;
  int v = 0;
  for (char c : port) {
    if (c < '0' || c > '9') return std::nullopt;
    v = v * 10 + (c - '0');
  }
  if (v < 1 || v > 65535) return std::nullopt;
  return v;
}

bool IsProxyNetError(int net_error) {
  switch (net_error) {
    case -130:  // ERR_PROXY_CONNECTION_FAILED
    case -120:  // ERR_SOCKS_CONNECTION_FAILED
    case -121:  // ERR_SOCKS_CONNECTION_HOST_UNREACHABLE
    case -111:  // ERR_TUNNEL_CONNECTION_FAILED
    case -336:  // ERR_PROXY_HTTP_1_1_REQUIRED (not expected; listed for completeness)
    case -102:  // ERR_CONNECTION_REFUSED (a refused proxy socket on some paths)
    case -101:  // ERR_CONNECTION_RESET (the engine went away mid-handshake)
    case -100:  // ERR_CONNECTION_CLOSED
    case -324:  // ERR_EMPTY_RESPONSE
    case -118:  // ERR_CONNECTION_TIMED_OUT
    case -7:    // ERR_TIMED_OUT
      return true;
    default:
      return false;
  }
}

}  // namespace veyra::vpn
