// Upload and download state machines of Veyra Vault (docs/VAULT_SPEC.md §6.3, §6.5, §7.1, §7.2, §11.4,
// §11.6): chunked, parallel, resumable after a restart (state in index.db before the first request),
// verified (chunk SHA-256, AEAD, manifest, content hash), atomic (commit with the node op / stash item;
// downloads staged and renamed only after verification). Owned by VaultEngine; main sequence, with chunk
// sealing / opening and file I/O on background threads through sync::Env::RunInBackground.
// CONTRACT HEADER (2026-11-27). No CEF. Covers: VLT-004, VLT-005, VLT-024, VLT-025, STH-004

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "app/features/sync/core/env.h"
#include "app/features/vault/core/file_io.h"
#include "app/features/vault/core/vault_api.h"
#include "app/features/vault/core/vault_types.h"

namespace veyra::vault {

class VaultStore;

// Keystore item of the local wrap key (§4.1): seals FKs of unfinished uploads in index.db.
inline constexpr char kLocalKeyName[] = "vault.local";

// Where an upload's bytes come from.
struct UploadSource {
  enum class Kind {
    kPath,   // a local file (OS drop, picker, clipboard file list): re-read on resume, re-stat before commit
    kSpool,  // ciphertext chunks already sealed into <vault>/spool/<content hex>/ (clipboard image, page drag
             // contents, bridge slices): the plaintext never touches the disk
  } kind = Kind::kPath;
  std::string path;     // kPath (UTF-8)
  uint64_t size = 0;
  int64_t mtime_ms = 0; // kPath: checked before commit (§7.1 step 3)
  std::string name;     // repaired name (§3.1)
  std::string mime;
  std::string origin_url;
  std::string source;   // meta.source
};

// What the upload becomes once its content is committed (attached in the commit, §6.3).
struct UploadTarget {
  Area area = Area::kVault;
  // Vault: create a FILE node in |folder_id| ("" = root), or replace the content of |replace_node_id|
  // (new version, base |replace_base_version|, keep-both on conflict, §7.3).
  std::string folder_id;
  std::string replace_node_id;
  uint64_t replace_base_version = 0;
  std::vector<std::string> tags;
  // A thumbnail content (image/webp, single chunk) instead of a file: attached later by the engine.
  bool is_thumbnail_for = false;
  std::string thumb_owner_id;  // node or stash item
  uint32_t thumb_width = 0, thumb_height = 0;
  uint64_t thumb_owner_version = 0;  // the node / item version the thumbnail was made for
  std::string folder_name;           // for the transfers tray ("Projects", "Stash")
};

class TransferManager {
 public:
  class Delegate {
   public:
    virtual ~Delegate() = default;
    // Progress / state of one transfer changed (the engine throttles to ~4/s per transfer for the bridge).
    virtual void OnTransferChanged(const TransferView& view) = 0;
    // An upload's content is committed. |result| holds the attached op's outcome; the engine resolves
    // name_taken / conflicts (§7.1 step 4, §7.3) with the committed content (no re-upload).
    virtual void OnUploadCommitted(const std::string& transfer_id, const ContentRef& content,
                                   const CommitResult& result) = 0;
    // Builds the meta (and node op / stash item) to attach to the commit once the content is known.
    // Returning false commits the content alone.
    virtual bool BuildAttach(const std::string& transfer_id, const ContentRef& content, NodeOp* node,
                             CreateStashItem* stash_item) = 0;
  };

  TransferManager(sync::Env* env, VaultApi* api, FileIo* files, VaultStore* store, Delegate* delegate,
                  std::string spool_dir, std::string cache_dir);
  ~TransferManager();

  // Loads unfinished transfers from the store and resumes them (after start / sign-in / reconnect).
  void Resume();
  // Stops starting new chunks; running requests finish or are dropped. Used on sign-out / shutdown.
  void Stop();

  // Returns the transfer ID. The FK and content ID are created and persisted (sealed with the local wrap
  // key) before anything is sent.
  // |id| "" = a new one (callers that must know it before the upload starts pass NewId()).
  std::string Upload(const UploadSource& source, const UploadTarget& target, const std::string& id = std::string());
  // Streaming in-memory data into a spool upload (bridge slice path, clipboard images): Begin / Append in
  // order / End. Append seals full chunks as they fill.
  std::string BeginSpool(const UploadSource& source, const UploadTarget& target);
  bool AppendSpool(const std::string& transfer_id, uint64_t offset, const Bytes& data);
  bool EndSpool(const std::string& transfer_id);

  // Downloads a content into |dir| as |file_name| (staged, verified, then renamed; MOTW on Windows).
  // |expected| carries FK, sizes, manifest and content hash from the meta.
  std::string Download(const ContentRef& expected, const std::string& dir, const std::string& file_name,
                       const std::string& item_id);

  // Reads plaintext chunk |index| of a content (cache first, else server), verified. For the scheme handler
  // and previews. |done| gets nullptr-equivalent (empty optional) on failure with |error| set.
  void ReadChunk(const ContentRef& content, uint32_t index,
                 std::function<void(const TransferError& error, std::shared_ptr<const Bytes> plain)> done);

  void Cancel(const std::string& transfer_id);  // uploads: AbortUpload on the server, spool removed
  void Retry(const std::string& transfer_id);
  std::vector<TransferView> List() const;

  // The network or the metered state changed: waiting transfers re-evaluate.
  void OnNetworkChanged(bool online, bool metered, bool pause_all);
  // Cache size limit (bytes) for ciphertext chunks (§11.3), applied LRU.
  void SetCacheLimit(uint64_t bytes);
  void ClearCache();
  uint64_t CacheBytes() const;
  // "Large transfers on metered connections": wait (default) or allow.
  void SetMeteredLargeWait(bool wait);
  // The upload of |transfer_id| became item |item_id| (shown in the tray, used to attach thumbnails).
  void SetItemId(const std::string& transfer_id, const std::string& item_id);
  // Transfers that wait for the server (storage full, network): try again now (sync now, reconnect).
  void Kick();
  // Running / queued / failed counts for the status line.
  void Counts(int* running, int* queued, int* failed) const;
  // Finished downloads: where the file went ("" if unknown).
  std::string SavedPath(const std::string& transfer_id) const;
  // The source and target of an upload (BuildAttach / OnUploadCommitted look them up). False if unknown.
  bool UploadInfo(const std::string& transfer_id, UploadSource* source, UploadTarget* target) const;
  // Tests: spool chunk files present.
  size_t SpoolFilesForTesting() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace veyra::vault
