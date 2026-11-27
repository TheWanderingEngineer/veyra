// The local, account-wide index of Veyra Vault: SQLite <user data root>/Veyra/vault/index.db (docs/VAULT_SPEC.md
// §11.3). Holds the decrypted fields the UI and search need (names, kinds, tags, dates, note text, link URLs:
// plaintext, like bookmarks and history), the meta envelopes as received (FKs stay sealed), FTS5 search,
// the stash items, the outbox of intents (§7.3), unfinished transfers (FK sealed with the local wrap key)
// and cursors. Reads are synchronous against an in-memory snapshot or a read connection (the UI must stay
// instant: < 30 ms per query on 100k nodes); writes go behind on a DbWorker, in order.
// Tables (B decides columns): kv, nodes, nodes_fts (FTS5 unicode61 remove_diacritics 2, prefix 2 3), stash,
// outbox, transfers, seen (max versions per node, heads).
// CONTRACT HEADER (2026-11-27). No CEF. Covers: VLT-009, VLT-014, VLT-017

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "app/features/vault/core/vault_types.h"

namespace veyra::vault {

// A node as the index keeps it (decrypted view fields + the envelope).
struct IndexedNode {
  WireNode wire;  // as the server sent it (the engine keeps optimistic changes in its own overlay)
  NodeMeta meta;        // decrypted; meta.content.file_key and meta.thumb FK are NOT kept here (zeroed):
                        // re-open wire.meta with the keyring when a key is needed
  std::string name_fold;
  Category category;
  bool pending = false; // has unapplied intents
};

struct IndexedStash {
  WireStashItem wire;
  StashMeta meta;       // FKs zeroed as above
  bool pending = false;
};

enum class SortKey { kName, kModified, kAdded, kSize, kKind };

struct ListQuery {
  std::string folder_id;       // "" = root
  bool trash = false;          // list trash roots instead
  SortKey sort = SortKey::kName;
  bool descending = false;
  uint32_t offset = 0, limit = 500;
};

struct SearchQuery {
  std::string text;                    // words (prefix match), "quoted phrases"
  std::vector<std::string> tags;       // #tag (fold match), all must match
  std::vector<Category> categories;    // type:… / filter chip (any)
  std::vector<std::string> extensions; // ext:…
  std::string within_folder;           // "" = whole Vault; else this subtree
  bool include_trash = false;
  uint32_t limit = 200;
};

// Folders first, then |key| (ascending unless |desc|), then name: the order of List.
void SortForList(std::vector<IndexedNode>& nodes, SortKey key, bool desc);
// Does |n| match the parsed query's words (prefix, ASCII case-insensitive), tags, categories, extensions? (No
// folder or trash checks.) The engine uses it for its optimistic nodes that the index does not hold yet.
bool MatchesQuery(const IndexedNode& n, const SearchQuery& q);

// Parses the search syntax of VAULT_SPEC §12.1 / bridge vault.search: words (prefix match), "quoted phrases",
// #tag, type:image|video|audio|document|archive|code|note|link|folder, ext:pdf. Unknown "x:y" stays a word.
void ParseSearchQuery(std::string_view query, SearchQuery* q);

struct TagCount {
  std::string tag;
  uint32_t count = 0;
};

// One outbox intent (§7.3). |args_json| is the intent's own data (new name, target folder, tag sets, note
// text + base text, ...); |base_version| the node version the user acted on.
struct Intent {
  int64_t seq = 0;  // local order
  Bytes op_id;
  std::string node_id;
  std::string kind;  // "create_folder" | "create_note" | "create_link" | "copy" | "rename" | "move" | "tags" |
                     // "note_text" | "trash" | "restore" | "purge" | "thumb" | "stash_create" |
                     // "stash_delete" | "stash_to_vault" | "stash_clear" | "prefs"
  std::string args_json;
  uint64_t base_version = 0;
  int attempts = 0, conflicts = 0;
  int64_t created_ms = 0;
};

// An unfinished transfer, persisted before its first request (§7.1 step 1).
struct TransferRecord {
  std::string id;
  std::string json;     // the manager's own state (source, target, IDs, geometry, chunk progress)
  Bytes sealed_fk;      // FK sealed with the local wrap key
};

class VaultStore {
 public:
  // Opens or creates |db_path|; a damaged file is moved aside and rebuilt from the server (full read).
  static std::unique_ptr<VaultStore> Open(const std::string& db_path);
  virtual ~VaultStore() = default;

  // ---- kv (cursors, keyring and prefs envelopes, seen heads) ----
  virtual std::optional<std::string> Get(const std::string& key) const = 0;
  virtual void Put(const std::string& key, const std::string& value) = 0;

  // ---- nodes (one transaction per feed page) ----
  virtual void ApplyNodes(const std::vector<IndexedNode>& upserts, const std::vector<std::string>& removed,
                          uint64_t cursor) = 0;
  // Full read (410 / first sync): nodes not seen since BeginFullRead are removed at FinishFullRead.
  virtual void BeginFullRead() = 0;
  virtual void FinishFullRead(uint64_t cursor) = 0;
  virtual std::optional<IndexedNode> Node(const std::string& node_id) const = 0;
  virtual std::vector<IndexedNode> List(const ListQuery& q, uint32_t* total) const = 0;
  virtual std::vector<IndexedNode> Search(const SearchQuery& q, uint32_t* total) const = 0;
  virtual std::vector<IndexedNode> Recent(uint32_t limit, const std::vector<Category>& categories) const = 0;
  virtual std::vector<IndexedNode> Path(const std::string& node_id) const = 0;  // root first, excl. the node
  virtual std::vector<std::string> Subtree(const std::string& folder_id, uint32_t max) const = 0;
  virtual uint64_t SubtreeSize(const std::string& folder_id) const = 0;
  virtual std::vector<TagCount> Tags(uint32_t limit) const = 0;
  // Name already used by a live sibling (fold compare), for "keep both" before a round trip.
  virtual bool NameUsed(const std::string& parent_id, const std::string& name_fold,
                        const std::string& except_node_id) const = 0;
  virtual uint32_t TrashCount() const = 0;
  // Highest version ever seen per node and highest heads (rollback detection, §7.4).
  virtual uint64_t MaxVersionSeen(const std::string& node_id) const = 0;
  // Every node (diagnostics, rebuilding the engine's optimistic view).
  virtual void ForEachNode(const std::function<void(const IndexedNode&)>& fn) const = 0;
  virtual std::vector<std::string> Children(const std::string& parent_id) const = 0;  // incl. trash roots
  // The node or one of its ancestors is a trash root.
  virtual bool InTrash(const std::string& node_id) const = 0;
  virtual size_t NodeCount() const = 0;

  // ---- stash ----
  virtual void ApplyStash(const std::vector<IndexedStash>& upserts, const std::vector<std::string>& removed,
                          uint64_t cursor) = 0;
  virtual std::vector<IndexedStash> StashItems() const = 0;  // newest first
  virtual void BeginStashFullRead() = 0;
  virtual void FinishStashFullRead(uint64_t cursor) = 0;
  virtual std::optional<IndexedStash> StashItem(const std::string& item_id) const = 0;

  // ---- outbox ----
  virtual void AddIntent(const Intent& intent) = 0;
  virtual void UpdateIntent(const Intent& intent) = 0;
  virtual void RemoveIntent(int64_t seq) = 0;
  virtual std::vector<Intent> Intents() const = 0;  // local order

  // ---- transfers ----
  virtual void PutTransfer(const TransferRecord& t) = 0;
  virtual void RemoveTransfer(const std::string& id) = 0;
  virtual std::vector<TransferRecord> Transfers() const = 0;

  // Everything (sign-out, device removed, account deleted). Then the file is deleted.
  virtual void Wipe(std::function<void()> done) = 0;
  // Finishes pending writes (shutdown).
  virtual void Flush() = 0;
};

}  // namespace veyra::vault
