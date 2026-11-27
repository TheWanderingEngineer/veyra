// Veyra Vault and Stash: shared constants, IDs and plain structs of the client (docs/VAULT_SPEC.md).
// CONTRACT HEADER written with the spec (2026-11-27); the implementation helper (B) may add members and
// split files, but the values below mirror the protocol and must not drift from VAULT_SPEC.md / the Go
// reference (server/veyra-sync/vaultcrypto). No CEF dependency.
// Covers: VLT-001..VLT-025, STH-001..STH-011 (types only)

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace veyra::vault {

using Bytes = std::vector<uint8_t>;

// ---- protocol constants (§4, §6.1) ----
inline constexpr uint8_t kFormatV1 = 1;
inline constexpr uint32_t kChunkSize = 4194304;            // CS, plaintext bytes per chunk
inline constexpr uint32_t kChunkOverhead = 1 + 24 + 16;    // format, nonce, tag
inline constexpr uint64_t kChunkStride = kChunkSize + kChunkOverhead;  // 4194345
inline constexpr uint32_t kMaxLastPadded = kChunkSize + 65536;
inline constexpr uint32_t kMaxChunkCipher = kMaxLastPadded + kChunkOverhead;  // 4259881
inline constexpr uint32_t kMinLastCipher = 256 + kChunkOverhead;              // 297
inline constexpr uint32_t kMaxChunks = 16384;               // 64 GiB
inline constexpr size_t kIdBytes = 16;                      // node, content, item, op IDs
inline constexpr size_t kIdChars = 22;                      // b64u of 16 bytes
inline constexpr size_t kKeySize = 32;
inline constexpr size_t kMaxMetaBytes = 65536;              // padded plaintext of a meta / prefs envelope
inline constexpr size_t kMaxMetaEnvelope = 65581;           // whole envelope: 65536 + 1 + 4 + 24 + 16 (VAULT_SPEC 4.3)
inline constexpr size_t kMaxInlineNoteBytes = 48 * 1024;
inline constexpr size_t kMaxStashTextBytes = 60 * 1024;
inline constexpr size_t kMaxTags = 32;
inline constexpr size_t kMaxTagChars = 64;
inline constexpr size_t kMaxNameBytes = 255;
inline constexpr size_t kMaxLinkUrlBytes = 8192;
inline constexpr int kMaxBatchOps = 200;
inline constexpr int kMaxDepth = 64;
inline constexpr int kMaxParallelChunksPerDevice = 6;
inline constexpr int kMaxParallelChunksPerFile = 4;
inline constexpr int kMaxParallelFiles = 3;
inline constexpr uint32_t kThumbMaxBytes = 64 * 1024;
inline constexpr uint32_t kThumbMaxSide = 320;
inline constexpr uint64_t kMeteredWaitBytes = 50ull * 1024 * 1024;  // §11.6

// Domain-separation labels (§4). ASCII, no terminator on the wire.
inline constexpr char kLabelKeyringKdf[] = "veyra-vault/v1/keyring";   // KDF info and AAD label
inline constexpr char kLabelMetaKdf[] = "veyra-vault/v1/meta";
inline constexpr char kLabelStashKdf[] = "veyra-vault/v1/stash";       // KDF info and AAD label
inline constexpr char kLabelPrefsKdf[] = "veyra-vault/v1/prefs";       // KDF info and AAD label
inline constexpr char kLabelNodeAad[] = "veyra-vault/v1/node";
inline constexpr char kLabelChunkAad[] = "veyra-vault/v1/chunk";
inline constexpr char kLabelManifest[] = "veyra-vault/v1/manifest";
inline constexpr char kLabelNameTag[] = "veyra-vault/v1/name-tag";

enum class Area { kVault = 1, kStash = 2 };

// ---- plaintext (meta.proto) ----

struct ContentRef {
  std::string content_id;  // b64u
  Bytes file_key;          // FK, 32 bytes
  uint64_t plain_size = 0;
  uint32_t chunk_size = kChunkSize;
  uint64_t cipher_size = 0;
  Bytes manifest_hash;  // 32
  Bytes content_hash;   // 32, BLAKE2b-256 of the plaintext
  std::string mime;
  bool empty() const { return content_id.empty(); }
};

struct Thumbnail {
  ContentRef content;  // image/webp
  uint32_t width = 0;
  uint32_t height = 0;
};

struct DeviceRef {
  std::string device_id;
  std::string device_name;
};

enum class NodeKind { kUnknown = 0, kFolder = 1, kFile = 2, kNote = 3, kLink = 4 };

struct NodeMeta {
  NodeKind kind = NodeKind::kUnknown;
  std::string name;
  std::string mime;
  uint64_t size = 0;
  ContentRef content;
  Thumbnail thumb;
  std::string note_text;       // inline note text
  ContentRef note_content;     // long note
  bool note_monospace = false;
  std::string link_url, link_title, link_description;
  std::vector<std::string> tags;
  int64_t created_ms = 0, modified_ms = 0, file_mtime_ms = 0;
  std::string source;      // "upload" | "drop" | "paste" | "stash" | "copy" | "note" | "link"
  std::string origin_url;
  DeviceRef added_by, changed_by;
  Bytes content_hash;
  Bytes unknown_fields;    // kept when re-sealing (forward compatibility)
};

enum class StashKind { kUnknown = 0, kText = 1, kLink = 2, kImage = 3, kFile = 4 };

struct StashMeta {
  StashKind kind = StashKind::kUnknown;
  std::string text, url, title, name, mime;
  uint64_t size = 0;
  ContentRef content;
  Thumbnail thumb;
  int64_t created_ms = 0;
  DeviceRef added_by;
  std::string source;  // "paste" | "drop" | "pick" | "type"
  std::string origin_url;
  Bytes content_hash;
  Bytes unknown_fields;
};

struct KeyGeneration {
  uint32_t gen = 0;
  Bytes key;  // VK_g
  int64_t created_ms = 0;
  uint32_t ark_epoch = 0;
};

struct Keyring {
  std::vector<KeyGeneration> gens;
  uint32_t current_gen = 0;
  Bytes tag_key;
  int64_t created_ms = 0;
  const KeyGeneration* Find(uint32_t gen) const {
    for (const auto& g : gens) {
      if (g.gen == gen) return &g;
    }
    return nullptr;
  }
};

struct Pin {
  enum class Kind { kFolder = 1, kTag = 2 } kind = Kind::kFolder;
  std::string node_id;
  std::string tag;
  int64_t pinned_ms = 0;
};

struct VaultPrefs {
  std::vector<Pin> pins;
  std::string move_to_vault_folder;
};

// ---- wire records (api.proto), as the client keeps them ----

struct WireNode {
  std::string node_id, parent_id;
  bool folder = false;
  uint64_t version = 0, seq = 0;
  std::string name_tag;
  Bytes meta;
  uint32_t meta_gen = 0;
  std::string content_id, thumb_id;
  uint64_t stored_bytes = 0;
  int64_t trashed_at_ms = 0, purge_at_ms = 0, created_at_ms = 0, modified_at_ms = 0;
  std::string created_by, modified_by;
  uint32_t versions = 0;
  bool deleted = false;
  bool damaged = false;
};

struct WireStashItem {
  std::string item_id;
  uint64_t version = 0, seq = 0;
  Bytes meta;
  uint32_t meta_gen = 0;
  std::string content_id, thumb_id;
  uint64_t stored_bytes = 0;
  int64_t created_at_ms = 0, expires_at_ms = 0;
  std::string created_by;
  bool deleted = false;
};

struct Usage {
  uint64_t vault_bytes = 0, trash_bytes = 0, versions_bytes = 0, stash_bytes = 0, uploads_bytes = 0;
  uint64_t used_bytes = 0, quota_bytes = 0, disk_total_bytes = 0, disk_free_bytes = 0;
  uint64_t reserve_bytes = 0, available_bytes = 0, capacity_bytes = 0, stash_quota_bytes = 0;
  uint32_t damaged_contents = 0;
};

// ---- client views (what the bridge serializes; see docs/bridge/vault.md for the JSON shape) ----

// "folder" | "image" | "video" | "audio" | "document" | "archive" | "code" | "note" | "link" | "other"
using Category = std::string;

enum class ItemState { kSynced, kPending, kUploading, kFailed, kConflict, kDamaged };

struct ItemView {
  std::string id, parent_id;
  NodeKind kind = NodeKind::kUnknown;
  std::string name, ext, mime;
  Category category;
  uint64_t size = 0;        // files: plaintext; folders: total of the subtree
  uint32_t child_count = 0; // folders
  int64_t created_ms = 0, modified_ms = 0, file_mtime_ms = 0;
  std::vector<std::string> tags;
  bool pinned = false;
  std::string thumb_url;    // veyra://vault-file/t/... or ""
  std::string file_url;     // veyra://vault-file/n/... when viewable in a tab, else ""
  bool viewable = false;
  std::string link_url;
  std::string note_preview; // first 200 characters
  ItemState state = ItemState::kSynced;
  double progress = 0;      // 0..1 while uploading
  int64_t trashed_ms = 0, purge_ms = 0;
  DeviceRef added_by, changed_by;
  int64_t server_modified_ms = 0;
  uint64_t version = 0;
  uint32_t versions = 0;
  uint64_t stored_bytes = 0;
};

enum class TransferDirection { kUp, kDown };
enum class TransferState {
  kQueued, kRunning, kPaused, kWaitingNetwork, kWaitingMetered, kVerifying, kDone, kFailed, kCancelled
};
// "" | "network" | "server" | "quota" | "disk_full" | "local_disk" | "integrity" | "source_changed" |
// "source_missing" | "cancelled" | "name"
using TransferError = std::string;

struct TransferView {
  std::string id;
  TransferDirection direction = TransferDirection::kUp;
  Area area = Area::kVault;
  std::string name;
  uint64_t size = 0, done = 0;
  uint64_t speed = 0;  // bytes/s
  TransferState state = TransferState::kQueued;
  TransferError error;
  std::string target_name;  // folder name (uploads) or "Downloads"
  std::string item_id;      // node or stash item once it exists
  std::string saved_path;   // downloads, when done (UTF-8)
  int64_t started_ms = 0, ended_ms = 0;
};

struct StashView {
  std::string id;
  StashKind kind = StashKind::kUnknown;
  std::string title;  // first line of text, page title / host, file name
  std::string text, url, name, mime;
  uint64_t size = 0;
  int64_t created_ms = 0;   // server time
  int64_t expires_ms = 0;   // server time
  DeviceRef device;
  bool from_this_device = false;
  std::string thumb_url, file_url;
  bool viewable = false;
  enum class State { kReady, kUploading, kFailed, kPending } state = State::kReady;
  double progress = 0;
  std::string transfer_id;  // uploading placeholders of this device
};

// "private" | "signed_out" | "unavailable" | "loading" | "ready" | "syncing" | "offline" | "error"
struct VaultStatus {
  std::string state = "loading";
  std::string message;      // one user-visible sentence, "" when fine
  std::string server_host;  // host part of the server URL
  bool connected = false;   // event stream up
  int64_t last_sync_ms = 0;
  int pending_ops = 0;
  int transfers_running = 0, transfers_queued = 0, transfers_failed = 0;
  std::optional<Usage> usage;
  int trash_count = 0;
  int stash_count = 0;
  uint32_t stash_ttl_seconds = 86400;
  bool storage_full = false;
  bool rollback_warning = false;
  int integrity_errors = 0;
  int64_t server_clock_offset_ms = 0;  // server now - local now
};

}  // namespace veyra::vault
