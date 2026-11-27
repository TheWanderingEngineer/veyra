// Protocol Buffers codec of the Veyra Vault messages (proto/veyra/vault/v1/meta.proto and api.proto), written by
// hand on the sync client's wire helpers (app/features/sync/core/pb.h): varint and length-delimited fields only.
// Encoders write fields in field-number order and leave proto3 defaults out (as Go's deterministic marshalling),
// so a re-encoded message equals the Go reference's bytes (vectors). Plaintext metas keep their unknown fields
// (forward compatibility, docs/VAULT_SPEC.md meta.proto header). Both directions exist for every API message:
// the client needs one, the fake server of the unit tests the other. No CEF.

#pragma once

#include <optional>
#include <string>
#include <vector>

#include "app/features/vault/core/vault_api.h"
#include "app/features/vault/core/vault_types.h"

namespace veyra::vault::pb {

// ---- meta.proto ----
Bytes EncodeKeyring(const Keyring& k);
std::optional<Keyring> DecodeKeyring(const Bytes& b);
Bytes EncodeContentRef(const ContentRef& c);
bool DecodeContentRef(const Bytes& b, ContentRef* c);
Bytes EncodeNodeMeta(const NodeMeta& m);
std::optional<NodeMeta> DecodeNodeMeta(const Bytes& b);
Bytes EncodeStashMeta(const StashMeta& m);
std::optional<StashMeta> DecodeStashMeta(const Bytes& b);
Bytes EncodePrefs(const VaultPrefs& p);
std::optional<VaultPrefs> DecodePrefs(const Bytes& b);

// ---- api.proto ----
Bytes EncodeUsage(const Usage& u);
bool DecodeUsage(const Bytes& b, Usage* u);
Bytes EncodeVaultInfo(const VaultInfo& v);
std::optional<VaultInfo> DecodeVaultInfo(const Bytes& b);

Bytes EncodeVersionedBlob(const VersionedBlob& v);  // Keyring / Prefs
std::optional<VersionedBlob> DecodeVersionedBlob(const Bytes& b);
Bytes EncodePutBlob(uint64_t expected_version, const Bytes& envelope);  // PutKeyringRequest / PutPrefsRequest
bool DecodePutBlob(const Bytes& b, uint64_t* expected_version, Bytes* envelope);

struct CreateUploadRequest {
  std::string content_id;
  Area area = Area::kVault;
  uint64_t cipher_size = 0;
  uint32_t chunk_count = 0;
};
Bytes EncodeCreateUpload(const CreateUploadRequest& r);
std::optional<CreateUploadRequest> DecodeCreateUpload(const Bytes& b);
Bytes EncodeUploadStatus(const UploadStatus& s);
std::optional<UploadStatus> DecodeUploadStatus(const Bytes& b);
Bytes EncodeChunkAck(uint32_t index, uint32_t received_count, bool replayed);

Bytes EncodeWireNode(const WireNode& n);
bool DecodeWireNode(const Bytes& b, WireNode* n);
Bytes EncodeNodeOp(const NodeOp& op);
bool DecodeNodeOp(const Bytes& b, NodeOp* op);
Bytes EncodeNodeOpResult(const NodeOpResult& r);
bool DecodeNodeOpResult(const Bytes& b, NodeOpResult* r);
Bytes EncodeBatchRequest(const std::vector<NodeOp>& ops);
std::optional<std::vector<NodeOp>> DecodeBatchRequest(const Bytes& b);
Bytes EncodeBatchResponse(const std::vector<NodeOpResult>& results, uint64_t seq);
std::optional<std::vector<NodeOpResult>> DecodeBatchResponse(const Bytes& b, uint64_t* seq = nullptr);

Bytes EncodeStashItem(const WireStashItem& s);
bool DecodeStashItem(const Bytes& b, WireStashItem* s);
Bytes EncodeCreateStashItem(const CreateStashItem& c);
bool DecodeCreateStashItem(const Bytes& b, CreateStashItem* c);

struct CommitRequest {
  Bytes manifest_hash;
  bool has_node = false;
  NodeOp node;
  bool has_stash_item = false;
  CreateStashItem stash_item;
};
Bytes EncodeCommitRequest(const CommitRequest& r);
std::optional<CommitRequest> DecodeCommitRequest(const Bytes& b);
struct ContentInfo {
  std::string content_id;
  Area area = Area::kVault;
  int state = 0;  // Content.State
  uint64_t cipher_size = 0;
  uint32_t chunk_count = 0;
  Bytes manifest_hash;
  Bytes chunk_hashes;
  int64_t committed_at_ms = 0;
};
Bytes EncodeContentInfo(const ContentInfo& c);
bool DecodeContentInfo(const Bytes& b, ContentInfo* c);
Bytes EncodeCommitResponse(const ContentInfo& content, const CommitResult& r);
std::optional<CommitResult> DecodeCommitResponse(const Bytes& b);

Bytes EncodeSmallRequest(const std::vector<std::string>& ids);
std::optional<std::vector<std::string>> DecodeSmallRequest(const Bytes& b);
Bytes EncodeSmallResponse(const std::vector<SmallContent>& items, const std::vector<std::string>& missing);
std::optional<std::vector<SmallContent>> DecodeSmallResponse(const Bytes& b);

Bytes EncodeVersions(const std::vector<NodeVersion>& v);
std::optional<std::vector<NodeVersion>> DecodeVersions(const Bytes& b);

Bytes EncodeVaultChanges(const Page<WireNode>& p);
std::optional<Page<WireNode>> DecodeVaultChanges(const Bytes& b);
Bytes EncodeStashChanges(const Page<WireStashItem>& p);
std::optional<Page<WireStashItem>> DecodeStashChanges(const Bytes& b);

struct UpdateStashItemRequest {
  Bytes op_id;
  uint64_t expected_version = 0;
  Bytes meta;
  std::string thumb_id;
};
Bytes EncodeUpdateStashItem(const UpdateStashItemRequest& r);
std::optional<UpdateStashItemRequest> DecodeUpdateStashItem(const Bytes& b);
Bytes EncodeStashToVault(const NodeOp& create);
std::optional<NodeOp> DecodeStashToVault(const Bytes& b);

struct StashSettings {
  uint32_t ttl_seconds = 0, default_ttl_seconds = 0, min_ttl_seconds = 0, max_ttl_seconds = 0;
  int64_t modified_at_ms = 0;
};
Bytes EncodeStashSettings(const StashSettings& s);
std::optional<StashSettings> DecodeStashSettings(const Bytes& b);
Bytes EncodePutStashSettings(uint32_t ttl_seconds);
std::optional<uint32_t> DecodePutStashSettings(const Bytes& b);

// EmptyTrashResponse {purged_roots, purged_nodes, seq} / ClearStashResponse {deleted, seq}.
Bytes EncodeCounts(uint32_t a, uint32_t b, uint64_t seq);  // EmptyTrash
Bytes EncodeClearStash(uint32_t deleted, uint64_t seq);
bool DecodeClearStash(const Bytes& b, uint32_t* deleted);

// The upload bitmap (§6.3): bit i = byte i/8, bit i%8, LSB first.
Bytes EncodeBitmap(const std::vector<bool>& bits);
std::vector<bool> DecodeBitmap(const Bytes& b, uint32_t count);

}  // namespace veyra::vault::pb
