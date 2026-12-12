#include "app/features/vpn/core/vpn_store.h"

#include <algorithm>

#include "app/services/update/json.h"

namespace veyra::vpn {

namespace json = update::json;

std::string_view ScopeName(Scope scope) {
  switch (scope) {
    case Scope::kPrivate:
      return "private";
    case Scope::kAll:
      return "all";
    default:
      return "normal";
  }
}

Scope ParseScope(std::string_view name) {
  if (name == "private") return Scope::kPrivate;
  if (name == "all") return Scope::kAll;
  return Scope::kNormal;
}

bool IsValidLocationId(std::string_view id) {
  if (id.size() != 16) return false;
  return std::all_of(id.begin(), id.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

std::optional<std::string> CleanLocationName(std::string_view name) {
  std::string out;
  for (char c : name) {
    const unsigned char u = static_cast<unsigned char>(c);
    if (u < 0x20 || u == 0x7f) continue;
    out += c;
  }
  // Trim spaces.
  while (!out.empty() && out.front() == ' ') out.erase(out.begin());
  while (!out.empty() && out.back() == ' ') out.pop_back();
  if (out.size() > kMaxNameBytes) {
    size_t cut = kMaxNameBytes;
    // Do not split a UTF-8 sequence.
    while (cut > 0 && (static_cast<unsigned char>(out[cut]) & 0xC0) == 0x80) --cut;
    out.resize(cut);
  }
  if (out.empty()) return std::nullopt;
  return out;
}

std::string KeyItemName(std::string_view profile_dir, std::string_view location_id) {
  std::string out = "vpn.";
  for (char c : profile_dir.substr(0, 64)) {
    const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
                    c == '-';
    out.push_back(ok ? c : '_');
  }
  out += '.';
  out += location_id;
  return out.substr(0, 128);
}

std::vector<uint8_t> PackSecret(const KeySecret& secret) {
  std::vector<uint8_t> out = secret.private_key;
  out.insert(out.end(), secret.preshared_key.begin(), secret.preshared_key.end());
  return out;
}

std::optional<KeySecret> UnpackSecret(const std::vector<uint8_t>& blob) {
  if (blob.size() != 32 && blob.size() != 64) return std::nullopt;
  KeySecret s;
  s.private_key.assign(blob.begin(), blob.begin() + 32);
  if (blob.size() == 64) s.preshared_key.assign(blob.begin() + 32, blob.end());
  return s;
}

std::optional<KeySecret> SecretFromConfig(const WgConfig& config) {
  std::optional<std::vector<uint8_t>> pk = DecodeKey(config.private_key);
  if (!pk) return std::nullopt;
  KeySecret s;
  s.private_key = std::move(*pk);
  if (!config.peer.preshared_key.empty()) {
    std::optional<std::vector<uint8_t>> psk = DecodeKey(config.peer.preshared_key);
    if (!psk) return std::nullopt;
    s.preshared_key = std::move(*psk);
  }
  return s;
}

Location LocationFromConfig(const WgConfig& config, std::string id, std::string name, std::string country,
                            std::string city, int64_t now_ms) {
  Location l;
  l.id = std::move(id);
  l.name = std::move(name);
  l.country = std::move(country);
  l.city = std::move(city);
  l.created_ms = now_ms;
  l.addresses = config.addresses;
  l.dns = config.dns;
  l.mtu = config.mtu;
  l.peer_public_key = config.peer.public_key;
  l.has_preshared_key = !config.peer.preshared_key.empty();
  l.endpoint_host = config.peer.endpoint_host;
  l.endpoint_port = config.peer.endpoint_port;
  l.allowed_ips = config.peer.allowed_ips;
  l.keepalive = config.peer.keepalive;
  return l;
}

namespace {

void AppendList(std::string* out, const std::vector<std::string>& items) {
  *out += '[';
  for (size_t i = 0; i < items.size(); ++i) {
    if (i) *out += ',';
    *out += json::Quote(items[i]);
  }
  *out += ']';
}

std::string Str(const json::Value& v, std::string_view key) {
  const json::Value* m = v.Find(key);
  return m && m->is_string() ? m->string : std::string();
}

int64_t Int(const json::Value& v, std::string_view key) {
  const json::Value* m = v.Find(key);
  return m && m->integer ? *m->integer : 0;
}

bool Bool(const json::Value& v, std::string_view key) {
  const json::Value* m = v.Find(key);
  return m && m->is_bool() && m->boolean;
}

std::optional<std::vector<std::string>> CidrList(const json::Value& v, std::string_view key, bool ip_only) {
  const json::Value* m = v.Find(key);
  if (!m || m->type != json::Value::Type::kArray || m->array.size() > kMaxListItems) return std::nullopt;
  std::vector<std::string> out;
  for (const json::Value& item : m->array) {
    if (!item.is_string()) return std::nullopt;
    if (ip_only) {
      if (!IsIpv4Literal(item.string) && !IsIpv6Literal(item.string)) return std::nullopt;
      out.push_back(item.string);
    } else {
      std::optional<std::string> cidr = NormalizeCidr(item.string, false);
      if (!cidr) return std::nullopt;
      out.push_back(*cidr);
    }
  }
  return out;
}

}  // namespace

std::string SerializeLocations(const std::vector<Location>& locations) {
  std::string out = "[";
  for (size_t i = 0; i < locations.size(); ++i) {
    const Location& l = locations[i];
    if (i) out += ',';
    out += "{\"id\":" + json::Quote(l.id);
    out += ",\"name\":" + json::Quote(l.name);
    out += ",\"country\":" + json::Quote(l.country);
    out += ",\"city\":" + json::Quote(l.city);
    out += ",\"favorite\":";
    out += l.favorite ? "true" : "false";
    out += ",\"created\":" + std::to_string(l.created_ms);
    out += ",\"lastUsed\":" + std::to_string(l.last_used_ms);
    out += ",\"rtt\":" + std::to_string(l.last_rtt_ms);
    out += ",\"addresses\":";
    AppendList(&out, l.addresses);
    out += ",\"dns\":";
    AppendList(&out, l.dns);
    out += ",\"mtu\":" + std::to_string(l.mtu);
    out += ",\"peerKey\":" + json::Quote(l.peer_public_key);
    out += ",\"psk\":";
    out += l.has_preshared_key ? "true" : "false";
    out += ",\"host\":" + json::Quote(l.endpoint_host);
    out += ",\"port\":" + std::to_string(l.endpoint_port);
    out += ",\"allowed\":";
    AppendList(&out, l.allowed_ips);
    out += ",\"keepalive\":" + std::to_string(l.keepalive);
    out += '}';
  }
  out += ']';
  return out;
}

std::vector<Location> ParseLocations(std::string_view text) {
  std::vector<Location> out;
  if (text.empty()) return out;
  std::optional<json::Value> root = json::Parse(text);
  if (!root || root->type != json::Value::Type::kArray) return out;
  for (const json::Value& v : root->array) {
    if (!v.is_object() || out.size() >= kMaxLocations) continue;
    Location l;
    l.id = Str(v, "id");
    if (!IsValidLocationId(l.id)) continue;
    if (std::any_of(out.begin(), out.end(), [&](const Location& o) { return o.id == l.id; })) continue;
    std::optional<std::string> name = CleanLocationName(Str(v, "name"));
    l.name = name ? *name : std::string("WireGuard");
    l.country = Str(v, "country");
    if (l.country.size() != 2) l.country.clear();
    l.city = Str(v, "city").substr(0, 40);
    l.favorite = Bool(v, "favorite");
    l.created_ms = Int(v, "created");
    l.last_used_ms = Int(v, "lastUsed");
    l.last_rtt_ms = static_cast<int>(std::clamp<int64_t>(Int(v, "rtt"), 0, 60000));
    std::optional<std::vector<std::string>> addresses = CidrList(v, "addresses", false);
    std::optional<std::vector<std::string>> dns = CidrList(v, "dns", true);
    std::optional<std::vector<std::string>> allowed = CidrList(v, "allowed", false);
    if (!addresses || addresses->empty() || !dns || dns->empty() || !allowed || allowed->empty()) continue;
    l.addresses = std::move(*addresses);
    l.dns = std::move(*dns);
    l.allowed_ips = std::move(*allowed);
    const int64_t mtu = Int(v, "mtu");
    l.mtu = (mtu >= 576 && mtu <= 9000) ? static_cast<int>(mtu) : 0;
    l.peer_public_key = Str(v, "peerKey");
    if (!DecodeKey(l.peer_public_key)) continue;
    l.has_preshared_key = Bool(v, "psk");
    l.endpoint_host = Str(v, "host");
    if (!IsIpv4Literal(l.endpoint_host) && !IsIpv6Literal(l.endpoint_host) && !IsHostName(l.endpoint_host)) continue;
    const int64_t port = Int(v, "port");
    if (port < 1 || port > 65535) continue;
    l.endpoint_port = static_cast<int>(port);
    l.keepalive = static_cast<int>(std::clamp<int64_t>(Int(v, "keepalive"), 0, 65535));
    out.push_back(std::move(l));
  }
  return out;
}

}  // namespace veyra::vpn
