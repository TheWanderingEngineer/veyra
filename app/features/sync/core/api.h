// The sync API messages of proto/veyra/sync/v1/api.proto (round 11, commit "MILESTONE proto") as plain
// structs with protobuf wire encoding (pb.h). Field numbers follow the .proto exactly; never renumber.
// Only the fields the client uses are decoded; the rest is skipped. No CEF dependency.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "app/features/sync/core/pb.h"

namespace veyra::sync::api {

using Bytes = std::vector<uint8_t>;

struct Error {
  std::string code;
  std::string message;
  uint32_t retry_after_seconds = 0;
  bool Decode(const Bytes& b);
};

struct Limits {
  uint32_t max_batch_ops = 0;
  uint32_t max_record_bytes = 0;
  uint32_t max_request_bytes = 0;
  uint32_t max_page_records = 0;
  uint32_t max_collections = 0;
  bool Decode(const Bytes& b);
};

struct ServerInfo {
  std::string server_id;
  std::vector<uint32_t> protocol_versions;
  std::string server_version;
  Limits limits;
  std::string registration;  // "open" | "token" | "closed" ("" = older server)
  bool Decode(const Bytes& b);
};

struct DeviceInfo {
  std::string name;
  std::string platform;
  Bytes sign_pub;
  Bytes box_pub;
  Bytes Encode() const;
  bool Decode(const Bytes& b);
};

struct Device {
  std::string device_id;
  std::string name;
  std::string platform;
  Bytes sign_pub;
  Bytes box_pub;
  Bytes cert;
  int64_t created_at_ms = 0;
  int64_t last_seen_ms = 0;
  bool revoked = false;
  int64_t revoked_at_ms = 0;
  std::string enrolled_via;
  bool current = false;
  bool Decode(const Bytes& b);
};

struct DevicesResponse {
  std::vector<Device> devices;
  bool Decode(const Bytes& b);
};

struct SetCertRequest {
  Bytes cert;
  Bytes Encode() const;
};

// RecoveryWrap: the recovery slot and the login (password) slot.
struct KeySlot {
  uint32_t kdf = 0;
  uint64_t opslimit = 0;
  uint64_t memlimit = 0;
  Bytes salt;
  Bytes wrapped_ark;
  Bytes auth_pub;
  Bytes Encode() const;
  bool Decode(const Bytes& b);
};

struct KeyBundle {
  uint32_t epoch = 0;
  bool has_recovery = false;
  KeySlot recovery;
  Bytes key_check;
  Bytes vault_wrap;
  bool has_login = false;
  KeySlot login;
  Bytes Encode() const;
  bool Decode(const Bytes& b);
};

struct SealedKey {
  std::string device_id;
  uint32_t epoch = 0;
  Bytes sealed;
  Bytes Encode() const;
  bool Decode(const Bytes& b);
};

struct GetKeysResponse {
  uint64_t version = 0;
  KeyBundle bundle;
  bool has_sealed_for_me = false;
  SealedKey sealed_for_me;
  bool Decode(const Bytes& b);
};

struct PutKeysRequest {
  uint64_t expected_version = 0;
  KeyBundle bundle;
  std::vector<SealedKey> sealed;
  Bytes login_change_sig;
  Bytes recovery_change_sig;
  Bytes Encode() const;
};

struct PutKeysResponse {
  uint64_t version = 0;
  bool Decode(const Bytes& b);
};

struct EnrollResponse {
  std::string account_id;
  std::string device_id;
  std::string username;
  bool Decode(const Bytes& b);
};

struct RegisterRequest {
  std::string username;
  DeviceInfo device;
  KeyBundle bundle;
  Bytes cert;
  std::string setup_token;
  Bytes Encode() const;
};

// LoginParams and RecoveryParams (same fields).
struct KdfParams {
  uint32_t kdf = 0;
  uint64_t opslimit = 0;
  uint64_t memlimit = 0;
  Bytes salt;
  bool Decode(const Bytes& b);
};

struct UsernameRequest {  // LoginChallengeRequest
  std::string username;
  Bytes Encode() const;
};

struct EnrollLoginRequest {
  std::string username;
  Bytes challenge;
  DeviceInfo device;
  Bytes signature;
  Bytes Encode() const;
};

struct DeleteAccountRequest {
  Bytes signature;
  Bytes recovery_signature;
  Bytes Encode() const;
};

struct ChallengeRequest {
  std::string device_id;
  Bytes Encode() const;
};

struct ChallengeResponse {
  Bytes challenge;
  int64_t expires_at_ms = 0;
  bool Decode(const Bytes& b);
};

struct TokenRequest {
  std::string device_id;
  Bytes challenge;
  Bytes signature;
  Bytes Encode() const;
};

struct TokenResponse {
  std::string access_token;
  int64_t expires_at_ms = 0;
  std::string account_id;
  std::string username;
  bool Decode(const Bytes& b);
};

struct RecoveryChallengeRequest {
  std::string account_id;
  std::string username;
  Bytes Encode() const;
};

struct EnrollRecoveryRequest {
  std::string account_id;
  Bytes challenge;
  DeviceInfo device;
  Bytes signature;
  std::string username;
  Bytes Encode() const;
};

enum class PairingState {
  kUnspecified = 0,
  kWaitingForJoin = 1,
  kJoined = 2,
  kInitiatorNonce = 3,
  kJoinerNonce = 4,
  kApproved = 5,
  kCancelled = 6,
  kExpired = 7,
};

struct CreatePairingRequest {
  Bytes initiator_pub;
  Bytes Encode() const;
};

struct CreatePairingResponse {
  std::string pairing_id;
  std::string code;
  int64_t expires_at_ms = 0;
  bool Decode(const Bytes& b);
};

struct JoinPairingRequest {
  std::string code;
  DeviceInfo device;
  Bytes commit;
  Bytes Encode() const;
};

struct JoinPairingResponse {
  std::string pairing_id;
  std::string join_token;
  Bytes initiator_pub;
  int64_t expires_at_ms = 0;
  std::string server_id;
  bool Decode(const Bytes& b);
};

struct PairingNonce {
  Bytes nonce;
  Bytes Encode() const;
};

struct ApprovePairingRequest {
  Bytes sealed_payload;
  Bytes cert;
  Bytes Encode() const;
};

struct Pairing {
  std::string pairing_id;
  PairingState state = PairingState::kUnspecified;
  Bytes initiator_pub;
  bool has_joiner = false;
  DeviceInfo joiner;
  Bytes commit;
  Bytes initiator_nonce;
  Bytes joiner_nonce;
  Bytes sealed_payload;
  std::string device_id;
  std::string account_id;
  int64_t expires_at_ms = 0;
  std::string server_id;
  bool Decode(const Bytes& b);
};

struct PairingPayload {
  Bytes ark;
  uint32_t epoch = 0;
  std::string account_id;
  std::string server_id;
  Bytes vault_key;
  Bytes Encode() const;
  bool Decode(const Bytes& b);
};

struct Record {
  std::string record_id;
  uint64_t version = 0;
  uint64_t seq = 0;
  bool deleted = false;
  Bytes payload;
  int64_t modified_at_ms = 0;
  int64_t expires_at_ms = 0;
  Bytes Encode() const;  // tests / fake server
  bool Decode(const Bytes& b);
};

struct ChangesResponse {
  std::vector<Record> records;
  uint64_t seq = 0;
  bool more = false;
  uint64_t next_since = 0;
  uint64_t purged_seq = 0;
  Bytes Encode() const;
  bool Decode(const Bytes& b);
};

struct WriteOp {
  Bytes op_id;
  std::string record_id;
  uint64_t expected_version = 0;
  bool deleted = false;
  Bytes payload;
  uint32_t ttl_seconds = 0;
  Bytes Encode() const;
  bool Decode(const Bytes& b);
};

struct BatchRequest {
  std::vector<WriteOp> ops;
  Bytes Encode() const;
  bool Decode(const Bytes& b);
};

struct WriteResult {
  enum Status { kUnspecified = 0, kApplied = 1, kConflict = 2, kRejected = 3 };
  Bytes op_id;
  Status status = kUnspecified;
  uint64_t version = 0;
  uint64_t seq = 0;
  bool has_current = false;
  Record current;
  std::string error;
  bool replayed = false;
  Bytes Encode() const;
  bool Decode(const Bytes& b);
};

struct BatchResponse {
  std::vector<WriteResult> results;
  uint64_t seq = 0;
  Bytes Encode() const;
  bool Decode(const Bytes& b);
};

struct CollectionInfo {
  std::string name;
  uint64_t seq = 0;
  uint64_t purged_seq = 0;
  uint64_t records = 0;
  uint64_t bytes = 0;
  bool Decode(const Bytes& b);
};

struct CollectionsResponse {
  std::vector<CollectionInfo> collections;
  bool Decode(const Bytes& b);
};

// The engine's view of a PlainRecord (records.proto): only the fields it checks. Bodies are the
// adapters' business.
struct PlainRecordHeader {
  bool deleted = false;
  uint64_t hlc = 0;
  std::string device_id;
  bool Decode(const Bytes& b);
};

}  // namespace veyra::sync::api
