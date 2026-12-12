#include "app/features/vpn/core/engine_protocol.h"

#include <algorithm>

#include "app/features/vpn/core/proxy_rules.h"
#include "app/services/update/json.h"

namespace veyra::vpn {

namespace json = update::json;

namespace {

void AppendList(std::string* out, const std::vector<std::string>& items) {
  *out += '[';
  for (size_t i = 0; i < items.size(); ++i) {
    if (i) *out += ',';
    *out += json::Quote(items[i]);
  }
  *out += ']';
}

std::string CleanText(const std::string& s) {
  std::string out;
  for (char c : s) {
    const unsigned char u = static_cast<unsigned char>(c);
    if (u < 0x20 || u == 0x7f) continue;
    out += c;
    if (out.size() >= 200) break;
  }
  return out;
}

int64_t IntField(const json::Value& v, std::string_view key) {
  const json::Value* m = v.Find(key);
  if (!m || m->type != json::Value::Type::kNumber) return 0;
  if (m->integer) return *m->integer;
  return m->number > 0 && m->number < 9.0e15 ? static_cast<int64_t>(m->number) : 0;
}

}  // namespace

std::string UpCommand(int id, const Location& location, const KeySecret& secret) {
  std::string out = "{\"cmd\":\"up\",\"id\":" + std::to_string(id) + ",\"config\":{";
  out += "\"private_key\":" + json::Quote(EncodeKey(secret.private_key.data(), secret.private_key.size()));
  out += ",\"address\":";
  AppendList(&out, location.addresses);
  out += ",\"dns\":";
  AppendList(&out, location.dns);
  // The engine takes 1280..1500 (docs/bridge/vpn_engine.md); a file's larger or smaller MTU is brought into range.
  if (location.mtu > 0) out += ",\"mtu\":" + std::to_string(std::clamp(location.mtu, 1280, 1500));
  out += ",\"peer\":{\"public_key\":" + json::Quote(location.peer_public_key);
  if (!secret.preshared_key.empty()) {
    out += ",\"preshared_key\":" +
           json::Quote(EncodeKey(secret.preshared_key.data(), secret.preshared_key.size()));
  }
  const bool v6 = location.endpoint_host.find(':') != std::string::npos;
  const std::string endpoint = (v6 ? "[" + location.endpoint_host + "]" : location.endpoint_host) + ":" +
                               std::to_string(location.endpoint_port);
  out += ",\"endpoint\":" + json::Quote(endpoint);
  out += ",\"allowed_ips\":";
  AppendList(&out, location.allowed_ips);
  if (location.keepalive > 0) out += ",\"keepalive\":" + std::to_string(location.keepalive);
  out += "}}}\n";
  return out;
}

std::string StatsCommand(bool on) { return std::string("{\"cmd\":\"stats\",\"on\":") + (on ? "true" : "false") + "}\n"; }

std::string DownCommand() { return "{\"cmd\":\"down\"}\n"; }

std::string NetworkChangedCommand() { return "{\"cmd\":\"network_changed\"}\n"; }

std::optional<EngineEvent> ParseEngineEvent(std::string_view line) {
  while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.remove_suffix(1);
  if (line.empty() || line.size() > 16 * 1024) return std::nullopt;
  std::optional<json::Value> v = json::Parse(line);
  if (!v || !v->is_object()) return std::nullopt;
  const json::Value* ev = v->Find("ev");
  if (!ev || !ev->is_string()) return std::nullopt;
  EngineEvent out;
  const std::string& name = ev->string;
  if (name == "ready") {
    const json::Value* socks = v->Find("socks");
    if (!socks || !socks->is_string()) return std::nullopt;
    std::optional<int> port = ParseLoopbackSocks(socks->string);
    if (!port) return std::nullopt;
    out.type = EngineEvent::Type::kReady;
    out.socks_port = *port;
  } else if (name == "handshake") {
    out.type = EngineEvent::Type::kHandshake;
    out.rtt_ms = static_cast<int>(std::clamp<int64_t>(IntField(*v, "rtt_ms"), 0, 60000));
  } else if (name == "stats") {
    out.type = EngineEvent::Type::kStats;
    out.rx = std::max<int64_t>(0, IntField(*v, "rx"));
    out.tx = std::max<int64_t>(0, IntField(*v, "tx"));
  } else if (name == "down" || name == "error") {
    out.type = name == "down" ? EngineEvent::Type::kDown : EngineEvent::Type::kError;
    const json::Value* text = v->Find(name == "down" ? "reason" : "message");
    if (text && text->is_string()) out.text = CleanText(text->string);
    const json::Value* code = v->Find("code");
    if (code && code->is_string()) out.code = CleanText(code->string).substr(0, 40);
  } else if (name == "client_rejected") {
    out.type = EngineEvent::Type::kClientRejected;
    out.count = std::max<int64_t>(0, IntField(*v, "count"));
    const json::Value* reason = v->Find("reason");
    if (reason && reason->is_string()) out.text = CleanText(reason->string);
  } else {
    out.type = EngineEvent::Type::kUnknown;
  }
  return out;
}

int RestartDelayMs(int attempt) {
  static constexpr int kDelays[] = {500, 1000, 2000, 4000, 8000};
  if (attempt < 0) attempt = 0;
  if (attempt < 5) return kDelays[attempt];
  return 15000;
}

}  // namespace veyra::vpn
