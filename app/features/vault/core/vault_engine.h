// The Veyra Vault and Stash client engine (docs/VAULT_SPEC.md §7, §8, §9, §11): keyring (create, open,
// re-seal after a rotation), the change feeds of the Vault and the Stash into the local index, the outbox of
// intents with the conflict rules of §7.3, transfers, prefs (pins), usage, the event stream with polling
// fallback, rollback and integrity checks. One engine per install (account-wide), owned by VaultService
// (app/features/vault/vault_service.h); the per-profile features "vault" and "stash" translate bridge
// commands (docs/bridge/vault.md) into the calls below and engine events into bridge events.
// Main sequence (UI thread) only; heavy work through sync::Env::RunInBackground. No CEF.
// CONTRACT HEADER (2026-11-27): the public surface follows the bridge; B may refine it.
// Covers: VLT-001..VLT-019, VLT-021, VLT-024, VLT-025, STH-001..STH-009

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "app/features/sync/core/env.h"
#include "app/features/vault/core/account_link.h"
#include "app/features/vault/core/file_io.h"
#include "app/features/vault/core/transfers.h"
#include "app/features/vault/core/vault_api.h"
#include "app/features/vault/core/vault_store.h"
#include "app/features/vault/core/vault_types.h"

namespace veyra::vault {

struct EngineConfig {
  std::string dir;  // <user data root>/Veyra/vault (index.db, cache/, spool/)
  uint64_t cache_limit_bytes = 512ull * 1024 * 1024;
  bool metered_large_wait = true;  // "Large transfers on metered connections": Wait
  int debounce_ms = 200;           // batch intents typed in quick succession
};

// Why an engine call failed; mapped to the bridge's failure codes (docs/bridge/vault.md "Errors").
struct Failure {
  int code = 0;          // 400, 403, 404, 409, 413, 500, 503, 507
  std::string reason;    // "name_taken", "invalid_name", "not_viewable", "signed_out", "offline", ...
  std::string message;   // one user-visible sentence
};

// Results of the bulk actions (move, copy, restore, ...).
struct BulkResult {
  int done = 0;
  std::vector<std::string> renamed;         // got a "keep both" name
  std::vector<std::string> moved_to_root;   // restore: original folder gone
  std::vector<std::pair<std::string, std::string>> failed;  // id, reason
};

// A notice for a toast (event vault.notice).
struct Notice {
  // "conflict" | "renamed" | "moved_to_root" | "dropped" | "quota" | "disk_full" | "integrity" |
  // "source_changed" | "error" | "info"
  std::string kind;
  std::string message;
  std::vector<std::string> ids;
};

struct Collection {  // a pinned folder or tag (Home, Collections)
  Pin pin;
  std::string title;
  uint32_t count = 0;
  uint64_t size = 0;
  std::vector<std::string> cover_thumbs;  // up to 4 veyra://vault-file/t/... URLs
  bool missing = false;                   // the folder no longer exists
};

struct Properties {
  ItemView item;
  std::vector<ItemView> path;  // root first
  int64_t added_ms = 0, modified_ms = 0, file_mtime_ms = 0, server_modified_ms = 0;
  DeviceRef added_by, changed_by;   // names from the meta, refreshed from the device list when known
  std::string changed_by_server_device;  // device ID the server recorded
  uint64_t stored_bytes = 0;
  std::string content_hash_hex;     // first 16 hex characters
  bool verified = false;            // downloaded here and content_hash matched
};

struct VersionView {
  uint64_t version = 0;
  int64_t replaced_ms = 0, expires_ms = 0;
  DeviceRef by;
  uint64_t size = 0;
  std::string file_url;  // veyra://vault-file/v/... when viewable
};

// What the page sent with a drop (to match the browser's own drag data, §11.6).
struct DropExpectation {
  struct File {
    std::string name;
    uint64_t size = 0;
  };
  std::vector<File> files;
  bool has_link = false, has_text = false;
};

class VaultEngine : public AccountLink::Observer, public TransferManager::Delegate {
 public:
  class Observer {
   public:
    virtual ~Observer() = default;
    virtual void OnVaultStatus(const VaultStatus& status) {}
    // The index changed: |ids| (<= 200) or empty = reload the view.
    virtual void OnVaultChanged(uint64_t seq, const std::vector<std::string>& ids, bool remote) {}
    virtual void OnTransfers(const std::vector<TransferView>& changed, const std::vector<std::string>& removed) {}
    virtual void OnNotice(const Notice& notice) {}
    virtual void OnStashChanged(int count, int64_t next_expiry_ms, uint32_t ttl_seconds) {}
  };

  // Called with the drag data the browser recorded for a drop (drop_tracker.h), or the clipboard contents.
  struct NativeInput {
    std::vector<std::string> paths;     // files and folders (UTF-8)
    struct Blob {
      std::string name, mime;
      Bytes data;                       // page-dragged file contents, clipboard image (PNG)
    };
    std::vector<Blob> blobs;
    std::string link_url, link_title;
    std::string text;
    std::string origin_url;
  };

  template <typename T>
  using Reply = std::function<void(const Failure* failure, T value)>;
  using ReplyOk = std::function<void(const Failure* failure)>;

  VaultEngine(sync::Env* env, sync::Transport* transport, AccountLink* account, FileIo* files,
              EngineConfig config);
  ~VaultEngine() override;

  void Start();     // loads index.db, then syncs when signed in
  void Shutdown();  // flushes; no callbacks afterwards
  void AddObserver(Observer* o);
  void RemoveObserver(Observer* o);
  RotationHook* rotation_hook();  // installed into the sync engine by VaultService

  VaultStatus Status() const;
  void SyncNow();

  // ---- reads (from the index; instant) ----
  struct HomeView {
    std::vector<Collection> pinned;
    std::vector<ItemView> recent;
    std::vector<TagCount> tags;
    std::vector<StashView> stash;  // newest 5
  };
  HomeView Home() const;
  std::vector<ItemView> List(const ListQuery& q, uint32_t* total, std::vector<ItemView>* path) const;
  std::vector<ItemView> Search(const SearchQuery& q, uint32_t* total) const;
  std::vector<ItemView> Recent(uint32_t limit, const std::vector<Category>& categories) const;
  std::vector<Collection> Collections() const;
  std::vector<TagCount> Tags(uint32_t limit) const;
  std::vector<ItemView> Folders(const std::string& parent_id) const;  // move dialog
  bool Get(const std::string& id, Properties* out) const;
  void Versions(const std::string& id, Reply<std::vector<VersionView>> done);  // server call
  void NoteText(const std::string& id, Reply<std::pair<std::string, uint64_t>> done);  // text, version

  // ---- writes (intents, §7.3; reply once the intent is stored and the view updated) ----
  void CreateFolder(const std::string& parent_id, const std::string& name, Reply<ItemView> done);
  void CreateNote(const std::string& parent_id, const std::string& title, const std::string& text,
                  Reply<ItemView> done);
  void UpdateNote(const std::string& id, uint64_t base_version, const std::string& title,
                  const std::string& text, Reply<ItemView> done);
  void CreateLink(const std::string& parent_id, const std::string& url, const std::string& title,
                  Reply<ItemView> done);
  // Interactive rename: Failure{409, "name_taken"} / {400, "invalid_name"} go back to the user.
  void Rename(const std::string& id, const std::string& name, Reply<ItemView> done);
  void Move(const std::vector<std::string>& ids, const std::string& folder_id, Reply<BulkResult> done);
  void Copy(const std::vector<std::string>& ids, const std::string& folder_id, Reply<BulkResult> done);
  void Trash(const std::vector<std::string>& ids, Reply<BulkResult> done);
  void Restore(const std::vector<std::string>& ids, Reply<BulkResult> done);
  void Purge(const std::vector<std::string>& ids, Reply<BulkResult> done);
  void EmptyTrash(Reply<BulkResult> done);
  void SetTags(const std::vector<std::string>& ids, const std::vector<std::string>& add,
               const std::vector<std::string>& remove, Reply<BulkResult> done);
  void SetPin(const Pin& pin, bool pinned, ReplyOk done);
  void ReorderPins(const std::vector<Pin>& order, ReplyOk done);
  void RestoreVersion(const std::string& id, uint64_t version, Reply<ItemView> done);

  // ---- bytes in (§11.6) ----
  // Vault target: |folder_id|; Stash target: |stash| true.
  struct Target {
    bool stash = false;
    std::string folder_id;
    std::string replace_node_id;  // new version of a file
    uint64_t replace_base_version = 0;
  };
  // From a drop / paste / picker: files and folders by path, blobs spooled, links and text as items.
  // Returns the number of transfers / items queued.
  // |transfer_ids| (optional) gets one entry per input path (its upload; "" for folders and skipped ones), then
  // one per blob, in input order.
  int AddNative(const NativeInput& input, const Target& target, std::string source,
                std::vector<std::string>* transfer_ids = nullptr);
  // Bridge slice path (fallback): begin / chunk / end.
  bool UploadBegin(const Target& target, const std::string& name, uint64_t size, const std::string& mime,
                   int64_t last_modified_ms, std::string* transfer_id, Failure* failure);
  bool UploadChunk(const std::string& transfer_id, uint64_t offset, const Bytes& data, Failure* failure);
  bool UploadEnd(const std::string& transfer_id, Failure* failure);
  void UploadCancel(const std::string& transfer_id);
  // Thumbnail made by the UI (WebP <= 64 KiB, <= 320 px).
  void SetThumbnail(const std::string& id, uint64_t version, Bytes webp, uint32_t width, uint32_t height,
                    bool stash, ReplyOk done);

  // ---- bytes out ----
  // veyra://vault-file URL of a node (version 0 = current) / an old version / a stash item, "" if not viewable.
  std::string ViewerUrl(const std::string& id, uint64_t version, bool stash) const;
  // Download into |dir| (the profile's downloads folder or a "Save as" choice).
  void Download(const std::vector<std::string>& ids, const std::string& dir, bool stash,
                Reply<int> done);  // number started
  void DownloadVersion(const std::string& id, uint64_t version, const std::string& dir, Reply<int> done);
  // For the scheme handler: resolves a vault-file path to the content and serves verified plaintext chunks.
  bool ResolveViewerPath(const std::string& path, ContentRef* content, std::string* served_type,
                         std::string* file_name) const;
  void ReadChunk(const ContentRef& content, uint32_t index,
                 std::function<void(const TransferError& error, std::shared_ptr<const Bytes> plain)> done);
  // Text / URL / image for the OS clipboard (copy actions): |kind| "text" | "link" | "image"; images come as their
  // stored bytes and |mime| (the browser converts them to PNG + DIB); other files fail with 409 not_viewable.
  void ClipboardPayload(const std::string& id, bool stash,
                        std::function<void(const Failure*, std::string kind, std::string text, Bytes image,
                                           std::string mime)> done);
  // Reads a whole small content (images to copy, long notes): at most |max_bytes| plaintext.
  void ReadWhole(const ContentRef& content, uint64_t max_bytes,
                 std::function<void(const TransferError& error, Bytes data)> done);

  // ---- transfers ----
  std::vector<TransferView> Transfers() const;
  std::string SavedPath(const std::string& transfer_id) const;
  void CancelTransfer(const std::string& id);
  void RetryTransfer(const std::string& id);

  // ---- stash ----
  std::vector<StashView> StashList(int64_t* now_ms) const;  // server-clock corrected now
  void StashAddText(const std::string& text, Reply<StashView> done);  // a single http(s) URL becomes a link
  void StashDelete(const std::string& id, ReplyOk done);
  void StashClear(Reply<int> done);
  void StashToVault(const std::string& id, const std::string& folder_id /* "" = last used */,
                    Reply<ItemView> done);
  uint32_t StashTtl() const;
  int StashWouldDelete(uint32_t ttl_seconds) const;  // items that a shorter lifetime would delete now
  void SetStashTtl(uint32_t ttl_seconds, Reply<uint32_t> done);

  // ---- device settings ----
  void SetCacheLimit(uint64_t bytes);
  uint64_t CacheBytes() const;
  void ClearCache();
  void SetMeteredLargeWait(bool wait);
  uint64_t CacheLimit() const;
  bool MeteredLargeWait() const;

  // ---- diagnostics (counts only: vault.diagnostics, veyra://sync-internals) ----
  struct Diagnostics {
    int nodes = 0, folders = 0, files = 0, notes = 0, links = 0, trash = 0, stash = 0, pending_ops = 0,
        transfers = 0, integrity_errors = 0;
    uint64_t cache_bytes = 0, vault_seq = 0, stash_seq = 0;
    uint32_t keyring_gen = 0;
    bool rollback_warning = false;
  };
  Diagnostics Diag() const;
  int64_t ServerNowMs() const;  // local clock corrected by the server's now_ms
  // The account's device ID (to mark "this device" in views).
  std::string DeviceId() const;
  // Current name of a device by ID ("" if unknown).
  std::string DeviceName(const std::string& device_id) const;
  // Tests: run pending work now / the engine's store.
  VaultStore* store_for_testing();

  // AccountLink::Observer
  void OnAccountChanged() override;
  void OnDevicesChanged() override;
  void OnMeteredChanged() override;

  // TransferManager::Delegate
  void OnTransferChanged(const TransferView& view) override;
  void OnUploadCommitted(const std::string& transfer_id, const ContentRef& content,
                         const CommitResult& result) override;
  bool BuildAttach(const std::string& transfer_id, const ContentRef& content, NodeOp* node,
                   CreateStashItem* stash_item) override;

  struct Impl;  // internal (vault_engine_internal.h)

 private:
  std::unique_ptr<Impl> impl_;
};

}  // namespace veyra::vault
