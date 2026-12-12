// The browser <-> engine control protocol (VPN-007; the engine's side: docs/bridge/vpn_engine.md), without CEF.
//
// The browser starts the engine (veyra-vpn) with pipes and speaks JSON, one object per line:
//   browser -> engine   {"cmd":"up","id":N,"config":{private_key, address[], dns[], peer:{public_key,
//                         preshared_key?, endpoint, allowed_ips[], keepalive?}, mtu?}}
//                       {"cmd":"stats","on":true|false}   stats events every 2 s while on
//                       {"cmd":"down"}
//   engine -> browser   {"ev":"ready","socks":"127.0.0.1:<port>"}
//                       {"ev":"handshake","rtt_ms":N}
//                       {"ev":"stats","rx":N,"tx":N}       bytes since up
//                       {"ev":"down","reason":"..."}
//                       {"ev":"error","message":"..."}
// The engine exits when its stdin closes (the browser quit or crashed): no orphan processes. Keys travel only over
// this pipe; nothing here logs a command (they hold keys).
//
// Unit tested: tests/unit/vpn_engine_test.cc.

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "app/features/vpn/core/vpn_store.h"

namespace veyra::vpn {

// The "up" line (with the trailing '\n'). Holds the keys: wipe it after writing it to the pipe.
std::string UpCommand(int id, const Location& location, const KeySecret& secret);
std::string StatsCommand(bool on);
std::string DownCommand();
// The OS network changed or the machine woke: the engine opens a new socket and handshakes now.
std::string NetworkChangedCommand();

struct EngineEvent {
  enum class Type { kReady, kHandshake, kStats, kDown, kError, kClientRejected, kUnknown };
  Type type = Type::kUnknown;
  int socks_port = 0;       // kReady (loopback only)
  int rtt_ms = 0;           // kHandshake
  int64_t rx = 0, tx = 0;   // kStats
  int64_t count = 0;        // kClientRejected: refused local programs so far
  std::string text;         // kDown reason / kError message (<= 200 bytes, control characters removed)
  std::string code;         // kError: bad_config, bad_command, endpoint, socket, listen, ... (docs/bridge/vpn_engine.md)
};

// nullopt for a line that is not a JSON object with "ev" (logged and ignored by the caller), or a ready event
// whose socks address is not on 127.0.0.1.
std::optional<EngineEvent> ParseEngineEvent(std::string_view line);

// Restart delay after the engine exited or the tunnel stayed down: 0.5 s, 1 s, 2 s, 4 s, 8 s, then 15 s.
int RestartDelayMs(int attempt);

}  // namespace veyra::vpn
