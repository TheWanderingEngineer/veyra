#include "app/features/sync/core/api.h"

namespace veyra::sync::api {

namespace {

using pb::Reader;
using pb::Writer;

// Repeated uint32 (packed in proto3, but unpacked is accepted too).
void ReadU32s(Reader& r, std::vector<uint32_t>* out) {
  if (r.wire_type() == 0) {
    out->push_back(static_cast<uint32_t>(r.Varint()));
    return;
  }
  const Bytes packed = r.Bytes();
  size_t i = 0;
  while (i < packed.size()) {
    uint64_t v = 0;
    int shift = 0;
    while (i < packed.size() && shift < 64) {
      const uint8_t b = packed[i++];
      v |= static_cast<uint64_t>(b & 0x7f) << shift;
      shift += 7;
      if (!(b & 0x80)) break;
    }
    out->push_back(static_cast<uint32_t>(v));
  }
}

}  // namespace

bool Error::Decode(const Bytes& b) {
  Reader r(b);
  while (r.Next()) {
    switch (r.field()) {
      case 1: code = r.String(); break;
      case 2: message = r.String(); break;
      case 3: retry_after_seconds = static_cast<uint32_t>(r.Varint()); break;
      default: break;
    }
  }
  return r.ok();
}

bool Limits::Decode(const Bytes& b) {
  Reader r(b);
  while (r.Next()) {
    switch (r.field()) {
      case 1: max_batch_ops = static_cast<uint32_t>(r.Varint()); break;
      case 2: max_record_bytes = static_cast<uint32_t>(r.Varint()); break;
      case 3: max_request_bytes = static_cast<uint32_t>(r.Varint()); break;
      case 4: max_page_records = static_cast<uint32_t>(r.Varint()); break;
      case 9: max_collections = static_cast<uint32_t>(r.Varint()); break;
      default: break;
    }
  }
  return r.ok();
}

bool ServerInfo::Decode(const Bytes& b) {
  Reader r(b);
  while (r.Next()) {
    switch (r.field()) {
      case 1: server_id = r.String(); break;
      case 2: ReadU32s(r, &protocol_versions); break;
      case 3: server_version = r.String(); break;
      case 4: limits.Decode(r.Bytes()); break;
      case 5: registration = r.String(); break;
      default: break;
    }
  }
  return r.ok();
}

Bytes DeviceInfo::Encode() const {
  Writer w;
  w.String(1, name);
  w.String(2, platform);
  w.Bytes(3, sign_pub);
  w.Bytes(4, box_pub);
  return w.Take();
}

bool DeviceInfo::Decode(const Bytes& b) {
  Reader r(b);
  while (r.Next()) {
    switch (r.field()) {
      case 1: name = r.String(); break;
      case 2: platform = r.String(); break;
      case 3: sign_pub = r.Bytes(); break;
      case 4: box_pub = r.Bytes(); break;
      default: break;
    }
  }
  return r.ok();
}

bool Device::Decode(const Bytes& b) {
  Reader r(b);
  while (r.Next()) {
    switch (r.field()) {
      case 1: device_id = r.String(); break;
      case 2: name = r.String(); break;
      case 3: platform = r.String(); break;
      case 4: sign_pub = r.Bytes(); break;
      case 5: box_pub = r.Bytes(); break;
      case 6: cert = r.Bytes(); break;
      case 7: created_at_ms = r.Int64(); break;
      case 8: last_seen_ms = r.Int64(); break;
      case 9: revoked = r.Bool(); break;
      case 10: revoked_at_ms = r.Int64(); break;
      case 11: enrolled_via = r.String(); break;
      case 12: current = r.Bool(); break;
      default: break;
    }
  }
  return r.ok();
}

bool DevicesResponse::Decode(const Bytes& b) {
  Reader r(b);
  while (r.Next()) {
    if (r.field() == 1) {
      Device d;
      if (!d.Decode(r.Bytes())) return false;
      devices.push_back(std::move(d));
    }
  }
  return r.ok();
}

Bytes SetCertRequest::Encode() const {
  Writer w;
  w.Bytes(1, cert);
  return w.Take();
}

Bytes KeySlot::Encode() const {
  Writer w;
  w.Varint(1, kdf);
  w.Varint(2, opslimit);
  w.Varint(3, memlimit);
  w.Bytes(4, salt);
  w.Bytes(5, wrapped_ark);
  w.Bytes(6, auth_pub);
  return w.Take();
}

bool KeySlot::Decode(const Bytes& b) {
  Reader r(b);
  while (r.Next()) {
    switch (r.field()) {
      case 1: kdf = static_cast<uint32_t>(r.Varint()); break;
      case 2: opslimit = r.Varint(); break;
      case 3: memlimit = r.Varint(); break;
      case 4: salt = r.Bytes(); break;
      case 5: wrapped_ark = r.Bytes(); break;
      case 6: auth_pub = r.Bytes(); break;
      default: break;
    }
  }
  return r.ok();
}

Bytes KeyBundle::Encode() const {
  Writer w;
  w.Varint(1, epoch);
  if (has_recovery) w.Message(2, recovery.Encode());
  w.Bytes(3, key_check);
  w.Bytes(4, vault_wrap);
  if (has_login) w.Message(5, login.Encode());
  return w.Take();
}

bool KeyBundle::Decode(const Bytes& b) {
  Reader r(b);
  while (r.Next()) {
    switch (r.field()) {
      case 1: epoch = static_cast<uint32_t>(r.Varint()); break;
      case 2: has_recovery = recovery.Decode(r.Bytes()); break;
      case 3: key_check = r.Bytes(); break;
      case 4: vault_wrap = r.Bytes(); break;
      case 5: has_login = login.Decode(r.Bytes()); break;
      default: break;
    }
  }
  return r.ok();
}

Bytes SealedKey::Encode() const {
  Writer w;
  w.String(1, device_id);
  w.Varint(2, epoch);
  w.Bytes(3, sealed);
  return w.Take();
}

bool SealedKey::Decode(const Bytes& b) {
  Reader r(b);
  while (r.Next()) {
    switch (r.field()) {
      case 1: device_id = r.String(); break;
      case 2: epoch = static_cast<uint32_t>(r.Varint()); break;
      case 3: sealed = r.Bytes(); break;
      default: break;
    }
  }
  return r.ok();
}

bool GetKeysResponse::Decode(const Bytes& b) {
  Reader r(b);
  while (r.Next()) {
    switch (r.field()) {
      case 1: version = r.Varint(); break;
      case 2: bundle.Decode(r.Bytes()); break;
      case 3: has_sealed_for_me = sealed_for_me.Decode(r.Bytes()); break;
      default: break;
    }
  }
  return r.ok();
}

Bytes PutKeysRequest::Encode() const {
  Writer w;
  w.Varint(1, expected_version);
  w.Message(2, bundle.Encode());
  for (const SealedKey& s : sealed) w.Message(3, s.Encode());
  w.Bytes(4, login_change_sig);
  w.Bytes(5, recovery_change_sig);
  return w.Take();
}

bool PutKeysResponse::Decode(const Bytes& b) {
  Reader r(b);
  while (r.Next()) {
    if (r.field() == 1) version = r.Varint();
  }
  return r.ok();
}

bool EnrollResponse::Decode(const Bytes& b) {
  Reader r(b);
  while (r.Next()) {
    switch (r.field()) {
      case 1: account_id = r.String(); break;
      case 2: device_id = r.String(); break;
      case 3: username = r.String(); break;
      default: break;
    }
  }
  return r.ok();
}

Bytes RegisterRequest::Encode() const {
  Writer w;
  w.String(1, username);
  w.Message(2, device.Encode());
  w.Message(3, bundle.Encode());
  w.Bytes(4, cert);
  w.String(5, setup_token);
  return w.Take();
}

bool KdfParams::Decode(const Bytes& b) {
  Reader r(b);
  while (r.Next()) {
    switch (r.field()) {
      case 1: kdf = static_cast<uint32_t>(r.Varint()); break;
      case 2: opslimit = r.Varint(); break;
      case 3: memlimit = r.Varint(); break;
      case 4: salt = r.Bytes(); break;
      default: break;
    }
  }
  return r.ok();
}

Bytes UsernameRequest::Encode() const {
  Writer w;
  w.String(1, username);
  return w.Take();
}

Bytes EnrollLoginRequest::Encode() const {
  Writer w;
  w.String(1, username);
  w.Bytes(2, challenge);
  w.Message(3, device.Encode());
  w.Bytes(4, signature);
  return w.Take();
}

Bytes DeleteAccountRequest::Encode() const {
  Writer w;
  w.Bytes(1, signature);
  w.Bytes(2, recovery_signature);
  return w.Take();
}

Bytes ChallengeRequest::Encode() const {
  Writer w;
  w.String(1, device_id);
  return w.Take();
}

bool ChallengeResponse::Decode(const Bytes& b) {
  Reader r(b);
  while (r.Next()) {
    switch (r.field()) {
      case 1: challenge = r.Bytes(); break;
      case 2: expires_at_ms = r.Int64(); break;
      default: break;
    }
  }
  return r.ok();
}

Bytes TokenRequest::Encode() const {
  Writer w;
  w.String(1, device_id);
  w.Bytes(2, challenge);
  w.Bytes(3, signature);
  return w.Take();
}

bool TokenResponse::Decode(const Bytes& b) {
  Reader r(b);
  while (r.Next()) {
    switch (r.field()) {
      case 1: access_token = r.String(); break;
      case 2: expires_at_ms = r.Int64(); break;
      case 3: account_id = r.String(); break;
      case 4: username = r.String(); break;
      default: break;
    }
  }
  return r.ok();
}

Bytes RecoveryChallengeRequest::Encode() const {
  Writer w;
  w.String(1, account_id);
  w.String(2, username);
  return w.Take();
}

Bytes EnrollRecoveryRequest::Encode() const {
  Writer w;
  w.String(1, account_id);
  w.Bytes(2, challenge);
  w.Message(3, device.Encode());
  w.Bytes(4, signature);
  w.String(5, username);
  return w.Take();
}

Bytes CreatePairingRequest::Encode() const {
  Writer w;
  w.Bytes(1, initiator_pub);
  return w.Take();
}

bool CreatePairingResponse::Decode(const Bytes& b) {
  Reader r(b);
  while (r.Next()) {
    switch (r.field()) {
      case 1: pairing_id = r.String(); break;
      case 2: code = r.String(); break;
      case 3: expires_at_ms = r.Int64(); break;
      default: break;
    }
  }
  return r.ok();
}

Bytes JoinPairingRequest::Encode() const {
  Writer w;
  w.String(1, code);
  w.Message(2, device.Encode());
  w.Bytes(3, commit);
  return w.Take();
}

bool JoinPairingResponse::Decode(const Bytes& b) {
  Reader r(b);
  while (r.Next()) {
    switch (r.field()) {
      case 1: pairing_id = r.String(); break;
      case 2: join_token = r.String(); break;
      case 3: initiator_pub = r.Bytes(); break;
      case 4: expires_at_ms = r.Int64(); break;
      case 5: server_id = r.String(); break;
      default: break;
    }
  }
  return r.ok();
}

Bytes PairingNonce::Encode() const {
  Writer w;
  w.Bytes(1, nonce);
  return w.Take();
}

Bytes ApprovePairingRequest::Encode() const {
  Writer w;
  w.Bytes(1, sealed_payload);
  w.Bytes(2, cert);
  return w.Take();
}

bool Pairing::Decode(const Bytes& b) {
  Reader r(b);
  while (r.Next()) {
    switch (r.field()) {
      case 1: pairing_id = r.String(); break;
      case 2: state = static_cast<PairingState>(r.Varint()); break;
      case 3: initiator_pub = r.Bytes(); break;
      case 4: has_joiner = joiner.Decode(r.Bytes()); break;
      case 5: commit = r.Bytes(); break;
      case 6: initiator_nonce = r.Bytes(); break;
      case 7: joiner_nonce = r.Bytes(); break;
      case 8: sealed_payload = r.Bytes(); break;
      case 9: device_id = r.String(); break;
      case 10: account_id = r.String(); break;
      case 11: expires_at_ms = r.Int64(); break;
      case 12: server_id = r.String(); break;
      default: break;
    }
  }
  return r.ok();
}

Bytes PairingPayload::Encode() const {
  Writer w;
  w.Bytes(1, ark);
  w.Varint(2, epoch);
  w.String(3, account_id);
  w.String(4, server_id);
  w.Bytes(5, vault_key);
  return w.Take();
}

bool PairingPayload::Decode(const Bytes& b) {
  Reader r(b);
  while (r.Next()) {
    switch (r.field()) {
      case 1: ark = r.Bytes(); break;
      case 2: epoch = static_cast<uint32_t>(r.Varint()); break;
      case 3: account_id = r.String(); break;
      case 4: server_id = r.String(); break;
      case 5: vault_key = r.Bytes(); break;
      default: break;
    }
  }
  return r.ok();
}

Bytes Record::Encode() const {
  Writer w;
  w.String(1, record_id);
  w.Varint(2, version);
  w.Varint(3, seq);
  w.Bool(4, deleted);
  w.Bytes(5, payload);
  w.Int64(6, modified_at_ms);
  w.Int64(7, expires_at_ms);
  return w.Take();
}

bool Record::Decode(const Bytes& b) {
  Reader r(b);
  while (r.Next()) {
    switch (r.field()) {
      case 1: record_id = r.String(); break;
      case 2: version = r.Varint(); break;
      case 3: seq = r.Varint(); break;
      case 4: deleted = r.Bool(); break;
      case 5: payload = r.Bytes(); break;
      case 6: modified_at_ms = r.Int64(); break;
      case 7: expires_at_ms = r.Int64(); break;
      default: break;
    }
  }
  return r.ok();
}

Bytes ChangesResponse::Encode() const {
  Writer w;
  for (const Record& rec : records) w.Message(1, rec.Encode());
  w.Varint(2, seq);
  w.Bool(3, more);
  w.Varint(4, next_since);
  w.Varint(5, purged_seq);
  return w.Take();
}

bool ChangesResponse::Decode(const Bytes& b) {
  Reader r(b);
  while (r.Next()) {
    switch (r.field()) {
      case 1: {
        Record rec;
        if (!rec.Decode(r.Bytes())) return false;
        records.push_back(std::move(rec));
        break;
      }
      case 2: seq = r.Varint(); break;
      case 3: more = r.Bool(); break;
      case 4: next_since = r.Varint(); break;
      case 5: purged_seq = r.Varint(); break;
      default: break;
    }
  }
  return r.ok();
}

Bytes WriteOp::Encode() const {
  Writer w;
  w.Bytes(1, op_id);
  w.String(2, record_id);
  w.Varint(3, expected_version);
  w.Bool(4, deleted);
  w.Bytes(5, payload);
  w.Varint(6, ttl_seconds);
  return w.Take();
}

bool WriteOp::Decode(const Bytes& b) {
  Reader r(b);
  while (r.Next()) {
    switch (r.field()) {
      case 1: op_id = r.Bytes(); break;
      case 2: record_id = r.String(); break;
      case 3: expected_version = r.Varint(); break;
      case 4: deleted = r.Bool(); break;
      case 5: payload = r.Bytes(); break;
      case 6: ttl_seconds = static_cast<uint32_t>(r.Varint()); break;
      default: break;
    }
  }
  return r.ok();
}

Bytes BatchRequest::Encode() const {
  Writer w;
  for (const WriteOp& op : ops) w.Message(1, op.Encode());
  return w.Take();
}

bool BatchRequest::Decode(const Bytes& b) {
  Reader r(b);
  while (r.Next()) {
    if (r.field() == 1) {
      WriteOp op;
      if (!op.Decode(r.Bytes())) return false;
      ops.push_back(std::move(op));
    }
  }
  return r.ok();
}

Bytes WriteResult::Encode() const {
  Writer w;
  w.Bytes(1, op_id);
  w.Varint(2, static_cast<uint64_t>(status));
  w.Varint(3, version);
  w.Varint(4, seq);
  if (has_current) w.Message(5, current.Encode());
  w.String(6, error);
  w.Bool(7, replayed);
  return w.Take();
}

bool WriteResult::Decode(const Bytes& b) {
  Reader r(b);
  while (r.Next()) {
    switch (r.field()) {
      case 1: op_id = r.Bytes(); break;
      case 2: status = static_cast<Status>(r.Varint()); break;
      case 3: version = r.Varint(); break;
      case 4: seq = r.Varint(); break;
      case 5: has_current = current.Decode(r.Bytes()); break;
      case 6: error = r.String(); break;
      case 7: replayed = r.Bool(); break;
      default: break;
    }
  }
  return r.ok();
}

Bytes BatchResponse::Encode() const {
  Writer w;
  for (const WriteResult& res : results) w.Message(1, res.Encode());
  w.Varint(2, seq);
  return w.Take();
}

bool BatchResponse::Decode(const Bytes& b) {
  Reader r(b);
  while (r.Next()) {
    switch (r.field()) {
      case 1: {
        WriteResult res;
        if (!res.Decode(r.Bytes())) return false;
        results.push_back(std::move(res));
        break;
      }
      case 2: seq = r.Varint(); break;
      default: break;
    }
  }
  return r.ok();
}

bool CollectionInfo::Decode(const Bytes& b) {
  Reader r(b);
  while (r.Next()) {
    switch (r.field()) {
      case 1: name = r.String(); break;
      case 2: seq = r.Varint(); break;
      case 3: purged_seq = r.Varint(); break;
      case 4: records = r.Varint(); break;
      case 5: bytes = r.Varint(); break;
      default: break;
    }
  }
  return r.ok();
}

bool CollectionsResponse::Decode(const Bytes& b) {
  Reader r(b);
  while (r.Next()) {
    if (r.field() == 1) {
      CollectionInfo c;
      if (!c.Decode(r.Bytes())) return false;
      collections.push_back(std::move(c));
    }
  }
  return r.ok();
}

bool PlainRecordHeader::Decode(const Bytes& b) {
  Reader r(b);
  while (r.Next()) {
    switch (r.field()) {
      case 2: deleted = r.Bool(); break;
      case 3: hlc = r.Varint(); break;
      case 4: device_id = r.String(); break;
      default: break;
    }
  }
  return r.ok();
}

}  // namespace veyra::sync::api
