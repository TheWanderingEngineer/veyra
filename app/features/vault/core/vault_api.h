// HTTP calls of the Veyra Vault and Stash API (docs/VAULT_SPEC.md §6, proto/veyra/vault/v1/api.proto) over
// the sync transport (app/features/sync/core/env.h: CefURLRequest in the browser, fakes in tests), with bearer
// tokens from AccountLink (one retry after 401 token_expired). Protobuf bodies (vault_pb.h) except chunk
// bodies, which are raw bytes with the Veyra-Chunk-Sha256 header. Every callback runs once on the main
// sequence; |err| is null on success. No CEF. CONTRACT HEADER (2026-11-27).
// Covers: VLT-004, VLT-005, VLT-006, VLT-017, STH-001, STH-002

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "app/features/sync/core/env.h"
#include "app/features/vault/core/account_link.h"
#include "app/features/vault/core/vault_types.h"

namespace veyra::vault {

struct ApiError {
  int status = 0;            // HTTP status; 0 = no answer
  std::string code;          // Error.code ("name_taken", "insufficient_storage", ...) or "network"
  std::string message;
  uint32_t retry_after_seconds = 0;
};

struct VaultInfo {
  bool enabled = false;
  uint32_t chunk_size = kChunkSize;
  uint64_t max_file_bytes = 0, max_stash_item_bytes = 0;
  uint32_t max_batch_ops = kMaxBatchOps, max_parallel_chunks = kMaxParallelChunksPerDevice;
  uint32_t trash_retention_seconds = 0, version_retention_seconds = 0, max_versions = 0;
  uint32_t stash_min_ttl_seconds = 600, stash_max_ttl_seconds = 2592000, stash_default_ttl_seconds = 86400;
  uint32_t stash_ttl_seconds = 86400;
  Usage usage;
  uint64_t vault_seq = 0, stash_seq = 0, keyring_version = 0, prefs_version = 0;
  int64_t now_ms = 0;
};

struct VersionedBlob {  // keyring, prefs
  uint64_t version = 0;
  Bytes envelope;
  int64_t modified_at_ms = 0;
  std::string modified_by;
};

struct UploadStatus {
  enum class State { kUploading = 1, kCommitted = 2, kAborted = 3 } state = State::kUploading;
  std::string content_id;
  Area area = Area::kVault;
  uint64_t cipher_size = 0;
  uint32_t chunk_count = 0;
  std::vector<bool> received;  // decoded bitmap
  uint32_t received_count = 0;
  int64_t expires_at_ms = 0;
};

// One NodeOp (§6.4).
struct NodeOp {
  enum class Kind { kCreate, kUpdate, kPurge } kind = Kind::kCreate;
  Bytes op_id;
  std::string node_id, parent_id, name_tag, content_id, thumb_id;
  bool folder = false;    // create
  uint64_t expected_version = 0;  // update, purge
  Bytes meta;             // create, update
  bool trashed = false;   // update: complete new state
};

struct NodeOpResult {
  enum class Status { kApplied = 1, kConflict = 2, kRejected = 3 } status = Status::kRejected;
  Bytes op_id;
  WireNode node;             // applied
  bool has_current = false;
  WireNode current;          // conflict
  std::string error;         // conflict / rejected code
  std::string existing_node_id;
  bool replayed = false;
  uint32_t purged_nodes = 0;
};

struct CreateStashItem {
  Bytes op_id;
  std::string item_id;
  Bytes meta;
  std::string content_id, thumb_id;
};

struct CommitResult {
  bool has_node_result = false;
  NodeOpResult node_result;
  bool has_stash_item = false;
  WireStashItem stash_item;
  std::string stash_error;
};

struct NodeVersion {
  uint64_t version = 0;
  std::string parent_id;
  bool folder = false;
  Bytes meta;
  std::string content_id, thumb_id;
  uint64_t stored_bytes = 0;
  int64_t replaced_at_ms = 0, expires_at_ms = 0;
  std::string replaced_by;
};

template <typename T>
struct Page {
  std::vector<T> items;
  bool more = false;
  uint64_t next_since = 0, head_seq = 0, purged_seq = 0;
  int64_t now_ms = 0;
  uint32_t ttl_seconds = 0;  // stash pages
};

struct SmallContent {
  std::string content_id;
  Bytes chunk;
  Bytes chunk_sha256;
};

class VaultApi {
 public:
  template <typename T>
  using Done = std::function<void(const ApiError* err, T value)>;
  using DoneOk = std::function<void(const ApiError* err)>;

  VaultApi(sync::Transport* transport, AccountLink* account);
  ~VaultApi();

  void Info(Done<VaultInfo> done);
  // 404 not_found -> err with code "not_found" (no keyring yet).
  void GetKeyring(Done<VersionedBlob> done);
  void PutKeyring(uint64_t expected_version, const Bytes& envelope, Done<VersionedBlob> done);
  void GetPrefs(Done<VersionedBlob> done);
  void PutPrefs(uint64_t expected_version, const Bytes& envelope, Done<VersionedBlob> done);

  // ---- uploads (§6.3) ----
  void CreateUpload(const std::string& content_id, Area area, uint64_t cipher_size, uint32_t chunk_count,
                    Done<UploadStatus> done);
  void GetUpload(const std::string& content_id, Done<UploadStatus> done);
  // |chunk| moved in; |sha256| = Sha256(chunk) (sent as Veyra-Chunk-Sha256).
  void PutChunk(const std::string& content_id, uint32_t index, Bytes chunk, const Bytes& sha256,
                DoneOk done);
  // At most one of |node| / |stash_item|.
  void Commit(const std::string& content_id, const Bytes& manifest_hash, const NodeOp* node,
              const CreateStashItem* stash_item, Done<CommitResult> done);
  void AbortUpload(const std::string& content_id, DoneOk done);

  // ---- downloads (§6.5) ----
  // Checks the Veyra-Chunk-Sha256 header against the body; a mismatch is err code "integrity".
  void GetChunk(const std::string& content_id, uint32_t index, Done<Bytes> done);
  void GetSmallContents(const std::vector<std::string>& content_ids,
                        Done<std::vector<SmallContent>> done);  // missing ones are left out

  // ---- nodes ----
  void Changes(uint64_t since, uint32_t limit, uint64_t purged, Done<Page<WireNode>> done);
  void GetNode(const std::string& node_id, Done<WireNode> done);
  void Versions(const std::string& node_id, Done<std::vector<NodeVersion>> done);
  void Batch(const std::vector<NodeOp>& ops, Done<std::vector<NodeOpResult>> done);
  void EmptyTrash(DoneOk done);

  // ---- stash ----
  void StashChanges(uint64_t since, uint32_t limit, uint64_t purged, Done<Page<WireStashItem>> done);
  void CreateStashItem(const vault::CreateStashItem& item, Done<WireStashItem> done);
  void UpdateStashThumb(const std::string& item_id, const Bytes& op_id, uint64_t expected_version,
                        const Bytes& meta, const std::string& thumb_id, Done<WireStashItem> done);
  void DeleteStashItem(const std::string& item_id, DoneOk done);
  void ClearStash(DoneOk done);
  void StashToVault(const std::string& item_id, const NodeOp& create, Done<NodeOpResult> done);
  void GetStashTtl(Done<uint32_t> done);
  void PutStashTtl(uint32_t ttl_seconds, Done<uint32_t> done);

  // ---- events (§8.2): GET /v1/events?topics=vault ----
  // Same contract as sync::Transport::OpenEvents (parse with sync::SseParser); event names "hello", "vault",
  // "stash", "keyring", "prefs", "revoked".
  std::unique_ptr<sync::Transport::Stream> OpenEvents(std::function<void(int status)> on_open,
                                                      std::function<void(std::string_view chunk)> on_data,
                                                      std::function<void()> on_end,
                                                      const std::string& bearer);

 private:
  sync::Transport* transport_;
  AccountLink* account_;
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

}  // namespace veyra::vault
