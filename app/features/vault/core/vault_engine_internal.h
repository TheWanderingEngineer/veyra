// Shared between vault_engine.cc (lifecycle, keyring, feeds, events, status, views) and vault_engine_ops.cc
// (intents and the outbox, uploads' attach/commit, stash, prefs). Not a public header.

#pragma once

#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "app/features/sync/core/sse.h"
#include "app/features/vault/core/json_util.h"
#include "app/features/vault/core/vault_engine.h"

namespace veyra::vault {

// Intent kinds (vault_store.h Intent::kind).
inline constexpr char kCreateFolder[] = "create_folder";
inline constexpr char kCreateNote[] = "create_note";
inline constexpr char kCreateLink[] = "create_link";
inline constexpr char kCreateFile[] = "create_file";  // a committed content becoming a node (keep-both, late attach)
inline constexpr char kCopy[] = "copy";
inline constexpr char kRename[] = "rename";
inline constexpr char kMove[] = "move";
inline constexpr char kTags[] = "tags";
inline constexpr char kNoteText[] = "note_text";
inline constexpr char kTrash[] = "trash";
inline constexpr char kRestore[] = "restore";
inline constexpr char kPurge[] = "purge";
inline constexpr char kThumb[] = "thumb";
inline constexpr char kStashCreate[] = "stash_create";
inline constexpr char kStashDelete[] = "stash_delete";
inline constexpr char kStashThumb[] = "stash_thumb";
inline constexpr char kStashToVault[] = "stash_to_vault";
inline constexpr char kStashClear[] = "stash_clear";
inline constexpr char kPrefs[] = "prefs";
inline constexpr char kEmptyTrash[] = "empty_trash";

bool IsCreateKind(const std::string& kind);
bool IsNodeKind(const std::string& kind);  // applied through nodes/batch

struct VaultEngine::Impl : public RotationHook {
  explicit Impl(VaultEngine* owner) : self(owner) {}

  VaultEngine* self;
  sync::Env* env = nullptr;
  sync::Transport* transport = nullptr;
  AccountLink* account = nullptr;
  FileIo* files = nullptr;
  EngineConfig config;
  std::unique_ptr<VaultStore> store;
  std::unique_ptr<VaultApi> api;
  std::unique_ptr<TransferManager> tm;
  std::set<Observer*> observers;
  std::shared_ptr<bool> alive = std::make_shared<bool>(true);

  // ---- lifecycle / account ----
  bool started = false, loaded = false, shut_down = false;
  AccountInfo acct;
  bool syncing = false;  // signed in and running

  // ---- keys ----
  std::optional<Keyring> keyring;
  uint64_t keyring_version = 0;
  uint32_t keyring_epoch = 0;
  bool keys_missing = false;
  VaultPrefs prefs;
  uint64_t prefs_version = 0;

  // ---- server ----
  bool unavailable = false;
  VaultInfo info;
  bool have_info = false;
  int64_t clock_offset_ms = 0;
  uint32_t ttl_seconds = 86400;
  bool storage_full = false;

  // ---- loop ----
  bool busy = false, dirty = false, first_cycle_done = false;
  int retry_delay_ms = 0;
  int retry_generation = 0;
  std::string state = "loading", message;
  int64_t last_sync_ms = 0;
  bool rollback = false;
  std::set<std::string> integrity_ids;
  int outbox_rounds = 0;
  std::set<int64_t> skip_this_cycle;  // intents backed off after 5 conflicts in a row

  // ---- optimistic view (pending intents applied to the server state) ----
  std::map<std::string, IndexedNode> overlay;
  std::set<std::string> overlay_gone;
  std::map<std::string, IndexedStash> stash_overlay;  // pending stash creates
  std::set<std::string> stash_hidden;                 // pending stash deletes / moves
  bool stash_clear_pending = false;

  // ---- versions seen through Versions() (veyra://vault-file/v/...) ----
  std::map<std::string, std::vector<NodeVersion>> versions_cache;

  // ---- devices ----
  std::map<std::string, std::string> device_names;

  // ---- events ----
  std::unique_ptr<sync::Transport::Stream> stream;
  sync::SseParser sse;
  bool connected = false;
  int stream_backoff_ms = 0;
  int stream_generation = 0;
  int64_t stream_last_data_ms = 0;
  bool poll_scheduled = false;

  // ---- notify throttles ----
  bool status_scheduled = false;
  int64_t status_last_ms = 0;
  std::map<std::string, int64_t> transfer_last_ms;
  std::map<std::string, TransferView> transfer_pending;
  bool transfer_flush_scheduled = false;

  // ================================================== vault_engine.cc
  int64_t Now() const { return env->NowMs(); }
  int64_t ServerNow() const { return env->NowMs() + clock_offset_ms; }
  DeviceRef Me() const { return {acct.device_id, acct.device_name}; }
  bool CanWrite() const { return keyring.has_value() && !keys_missing; }

  void Start();
  void Shutdown();
  void OnAccountChanged();
  void WipeLocal();
  void LoadCachedKeys();

  void Kick();
  void Cycle();
  void CycleFailed(const ApiError& e);
  void CycleDone();
  void ScheduleRetry();
  void StepKeyring(int attempt);
  void AdoptKeyring(const VersionedBlob& blob, int attempt);
  void StepPrefs();
  void StepVault(uint64_t since, bool full, uint64_t purged, int restarts);
  void StepStash(uint64_t since, bool full, uint64_t purged, int restarts);
  void StepOutbox();

  std::optional<IndexedNode> Decrypt(const WireNode& w, bool count_errors = true);
  std::optional<IndexedStash> DecryptStash(const WireStashItem& w, bool count_errors = true);
  std::optional<NodeMeta> FullMeta(const IndexedNode& server_node) const;  // with FKs
  std::optional<StashMeta> FullStashMeta(const IndexedStash& item) const;
  void IntegrityError(const std::string& id);
  void ApplyServerNodes(std::vector<IndexedNode> upserts, const std::vector<std::string>& removed, uint64_t cursor);

  void OpenStream();
  void CloseStream();
  void OnStreamData(std::string_view chunk);
  void OnStreamEnd(int generation);
  void StreamWatchdog(int generation);
  void SchedulePoll();

  // RotationHook
  void OnArkRotated(const Bytes& prev_ark, uint32_t prev_epoch, const Bytes& new_ark, uint32_t new_epoch,
                    std::function<void(bool ok)> done) override;
  void RotateKeyring(std::shared_ptr<Bytes> prev, uint32_t prev_epoch, std::shared_ptr<Bytes> next,
                     uint32_t new_epoch, int attempt, std::function<void(bool ok)> done);

  // status / events
  VaultStatus Status() const;
  void NotifyStatus();
  void NotifyChanged(const std::vector<std::string>& ids, bool remote);
  void NotifyNotice(const std::string& kind, const std::string& message, std::vector<std::string> ids = {});
  void NotifyStash();
  void NotifyTransfer(const TransferView& v);
  void FlushTransfers();

  // views
  std::optional<IndexedNode> Look(const std::string& id) const;  // overlay first
  std::vector<IndexedNode> ChildrenView(const std::string& parent_id) const;
  bool InTrashView(const std::string& id) const;
  bool NameUsedView(const std::string& parent_id, const std::string& name, const std::string& except) const;
  std::string FreeName(const std::string& parent_id, const std::string& name, const std::string& except,
                       int first = 2) const;
  ItemView View(const IndexedNode& n, bool with_size) const;
  StashView StashViewOf(const IndexedStash& s) const;
  std::string ViewerUrl(const IndexedNode& n) const;
  DeviceRef Named(const DeviceRef& d) const;
  bool IsPending(const std::string& id) const;
  void RebuildOverlay(const std::string& node_id);
  void RebuildAllOverlays();
  void RebuildStashOverlay();

  // ================================================== vault_engine_ops.cc
  Intent NewIntent(const std::string& kind, const std::string& node_id, const std::string& args,
                   uint64_t base_version = 0);
  void Enqueue(Intent intent);  // stored, view updated, flush scheduled
  std::vector<Intent> IntentsFor(const std::string& node_id) const;
  // Applies |intents| to |n| for the view (no keys). False if the node is gone (purged / create dropped).
  bool ApplyLocal(std::optional<IndexedNode>* n, const std::vector<Intent>& intents) const;
  void FlushOther(std::vector<Intent> others, size_t i, std::function<void()> done);
  void FlushNodes(std::function<void()> done);
  void SendOther(const Intent& in, std::function<void(bool progressed)> done);

  struct Built {
    NodeOp op;
    std::vector<int64_t> seqs;  // intents covered
    std::string name;           // the node's name after the op (for keep-both)
    std::string parent;
  };
  // Builds the op for the pending intents of one node; nullopt if there is nothing to send now.
  std::optional<Built> BuildNodeOp(const std::string& node_id, const std::vector<Intent>& intents);
  void OnOpResult(const Built& b, const NodeOpResult& r, std::vector<std::string>* changed);
  void DropIntents(const std::vector<int64_t>& seqs);
  void KeepBothNote(const Intent& in, const std::string& folder, const std::string& reason_title);
  std::optional<Bytes> SealNode(const NodeMeta& m, const std::string& node_id, const std::string& parent,
                                uint64_t version, bool folder) const;
  std::string Tag(const std::string& parent, const std::string& name) const;

  // uploads
  bool BuildAttach(const std::string& transfer_id, const ContentRef& content, NodeOp* node, CreateStashItem* item);
  void OnUploadCommitted(const std::string& transfer_id, const ContentRef& content, const CommitResult& result);
  void EnqueueCreateFile(const ContentRef& c, const UploadSource& src, const UploadTarget& tgt,
                         const std::string& parent, const std::string& name, const std::string& node_id);
  NodeMeta FileMeta(const ContentRef& c, const UploadSource& src, const UploadTarget& tgt,
                    const std::string& name) const;
  int AddPaths(const std::vector<std::string>& paths, const Target& target, const std::string& source,
               const std::string& origin_url, const std::vector<std::string>& top_ids);
};

}  // namespace veyra::vault
