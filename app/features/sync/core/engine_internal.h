// Shared between engine.cc (sync loop) and engine_account.cc (account flows). Not a public header.

#pragma once

#include <string>

#include "app/features/sync/core/engine.h"

namespace veyra::sync {

// OS keystore items (crypto.h names).
inline constexpr char kKeySign[] = "sync.device-sign";        // Ed25519 secret key, 64 bytes
inline constexpr char kKeyBox[] = "sync.device-box";          // X25519 secret key, 32 bytes
inline constexpr char kKeyArk[] = "sync.ark";                 // u32be(epoch) || ARK
inline constexpr char kKeyVault[] = "sync.vault";             // vault key, 32 bytes
inline constexpr char kKeyRecoveryPending[] = "sync.recovery-pending";  // kit not confirmed yet
inline constexpr char kKeyArkPrev[] = "sync.ark-prev";              // u32be(epoch) || the ARK before a rotation
inline constexpr char kKeyRotation[] = "sync.rotation";             // a rotation in progress (engine_rotation.cc)

struct Engine::Enrollment {
  std::string server;
  std::string server_id;
  std::string account_id;
  std::string device_id;
  std::string username;
  std::string device_name;
  SignKeyPair sign;
  BoxKeyPair box;
  Bytes ark;
  Bytes vault;
  uint32_t epoch = 0;
  // Flow data.
  std::string recovery_key;
  PassKeys recovery;
  PassKeys login;
  Bytes recovery_salt;
  Bytes login_salt;
  bool has_login_slot = false;
  bool derive_ok = false;
};

struct Engine::PairingSession {
  bool initiator = false;
  std::string pairing_id;
  std::string code;
  std::string join_token;
  std::string server;
  std::string server_id;
  BoxKeyPair eph;          // initiator's ephemeral key
  Bytes e_nonce;           // initiator nonce
  Bytes n_nonce;           // joiner nonce
  Bytes initiator_pub;     // joiner view
  api::DeviceInfo joiner;  // initiator view
  Bytes commit;
  bool nonce_sent = false;
  bool revealed = false;
  bool compared = false;
  bool polling = false;  // a poll request is in flight
  std::shared_ptr<Enrollment> enroll;  // joiner: the new device's keys
};

// "Readable sentence" for an API error in the flows.
std::string FlowErrorText(const ApiError& err, const std::string& fallback);

}  // namespace veyra::sync
