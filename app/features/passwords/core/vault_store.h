// The password vault of one profile (PWD-002, PWD-003): <profile>/Veyra/passwords.db. Lives on the
// feature's DbWorker thread (not thread-safe). No CEF dependency (unit tested:
// tests/unit/passwords_vault_test.cc).
//
// Storage (ARC-022: no secret in the clear in SQLite):
//   logins(id, origin, username, password_enc, notes_enc, history_enc, created_ms, modified_ms,
//          used_ms, times_used, deleted, deleted_ms, sync_meta)
//   never_save(origin, created_ms)
//   meta(key, value): "key_check"
// The origin and username are clear columns (lookup by site without decrypting anything); the
// password, the notes and the previous passwords are each sealed with crypto::AeadEncrypt
// (XChaCha20-Poly1305) under the profile's 32-byte vault key, stored hex-encoded. The AAD of each
// field is "veyra-passwords/v1" NUL id NUL field NUL origin NUL username, so a sealed value moved to
// another entry, another field, or an entry whose clear origin or username was changed in the file
// does not decrypt (the entry then reads as damaged and is skipped).
//
// The vault key is an OS keystore item ("passwords.vault.<profile dir>", created on first use;
// crypto.h). "key_check" is a sealed constant: with a key that does not open it (or no key while
// it exists) the vault is kLocked and nothing is read or written until ResetLocked(). A key the
// keystore refuses to read (kError) is kKeystoreError: no new key is made, nothing is replaced.
//
// Deletion leaves a tombstone (deleted = 1) so the deletion syncs; its sealed fields stay for 60 s
// (Undo), then they, the origin and the username are wiped. Tombstones are removed after 90 days.

#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "app/features/passwords/password_sync_source.h"
#include "app/services/crypto/crypto.h"
#include "app/services/db/database.h"

namespace veyra::passwords {

using Bytes = std::vector<uint8_t>;

inline constexpr int64_t kUndoWindowMs = 60 * 1000;
inline constexpr int64_t kTombstoneKeepMs = 90LL * 24 * 3600 * 1000;
inline constexpr size_t kMaxHistory = 10;

// A decrypted entry (SyncedPassword plus local-only fields).
struct VaultEntry {
  SyncedPassword data;
  int64_t used_ms = 0;
  int times_used = 0;
  int64_t deleted_ms = 0;
};

// Clear columns only (no decryption): what the account chooser needs.
struct LoginRef {
  std::string id;
  std::string origin;
  std::string username;
  int64_t used_ms = 0;
};

struct KeystoreOps {
  // crypto::KeystoreRead of the vault key item: kError (the keystore refuses it now) is never "no key".
  std::function<crypto::KeystoreItem()> get;
  std::function<bool(const Bytes&)> put;
};

bool IsEntryId(const std::string& id);

class VaultStore {
 public:
  // kKeystoreError: the OS keystore refused the vault key (macOS Keychain after an update, Deny, locked;
  // Windows DPAPI failure). Nothing is created or replaced; the next start tries again.
  enum class State { kOk, kLocked, kUnavailable, kKeystoreError };
  enum class AddResult { kOk, kConflict, kError };

  static std::vector<db::Migration> Migrations();

  // |random| fills n bytes (crypto::RandomBytes in the app).
  VaultStore(db::Database& db, std::function<Bytes(size_t)> random);
  ~VaultStore();
  VaultStore(const VaultStore&) = delete;
  VaultStore& operator=(const VaultStore&) = delete;

  // Loads the vault key (creating it, and the key check, for a new vault).
  State Unlock(const KeystoreOps& keystore);
  State state() const { return state_; }
  // A locked vault: deletes every entry, makes a new key. kOk on success.
  State ResetLocked(const KeystoreOps& keystore);

  std::string NewId();

  // Live entries (no tombstones), clear columns only.
  std::vector<LoginRef> Logins();
  int LiveCount();
  // Every entry decrypted; tombstones (fields empty) only with |with_tombstones|. Damaged entries
  // (fields that do not decrypt) are skipped.
  std::vector<VaultEntry> All(bool with_tombstones);
  std::optional<VaultEntry> Get(const std::string& id);
  // Live entry with this origin and username.
  std::optional<VaultEntry> FindLogin(const std::string& origin, const std::string& username);

  // New entry (id from NewId() when empty). kConflict: a live entry has this origin + username.
  AddResult Add(VaultEntry& entry);
  // Insert or replace the whole entry (by id). Tombstones store no secrets.
  bool Put(const VaultEntry& entry);
  // New password: the old one goes to the front of the history (at most 10). nullopt if unknown.
  std::optional<VaultEntry> SetPassword(const std::string& id, const std::string& password,
                                        int64_t now_ms);
  std::optional<VaultEntry> SetNotes(const std::string& id, const std::string& notes, int64_t now_ms);
  // Tombstone; returns it (fields empty). nullopt if unknown or already deleted.
  std::optional<VaultEntry> Delete(const std::string& id, int64_t now_ms);
  // Within kUndoWindowMs of Delete: the entry again (modified now). nullopt otherwise.
  std::optional<VaultEntry> Undelete(const std::string& id, int64_t now_ms);
  // Every live entry becomes a tombstone; returns them.
  std::vector<VaultEntry> DeleteAll(int64_t now_ms);
  void MarkUsed(const std::string& id, int64_t now_ms);
  // Wipes tombstones older than kUndoWindowMs, removes those older than kTombstoneKeepMs.
  void Maintain(int64_t now_ms);

  bool AddNever(const std::string& origin, int64_t now_ms);
  bool RemoveNever(const std::string& origin);
  std::vector<std::string> NeverList();
  bool IsNever(const std::string& origin);

  // Tests: the raw sealed password column of an entry (hex), and a way to overwrite columns.
  std::string RawColumnForTesting(const std::string& id, const std::string& column);
  bool SetColumnForTesting(const std::string& id, const std::string& column, const std::string& value);

 private:
  bool HasKey() const { return key_.size() == 32; }
  std::string Seal(const std::string& id, const std::string& field, const std::string& origin,
                   const std::string& username, const std::string& plaintext);
  std::optional<std::string> Open(const std::string& id, const std::string& field,
                                  const std::string& origin, const std::string& username,
                                  const std::string& hex);
  std::optional<VaultEntry> ReadRow(db::Statement& s);
  bool WriteKeyCheck();

  db::Database& db_;
  std::function<Bytes(size_t)> random_;
  Bytes key_;
  State state_ = State::kUnavailable;
};

// Previous passwords <-> bytes (sealed as one field).
std::string EncodeHistory(const std::vector<PreviousPassword>& history);
std::optional<std::vector<PreviousPassword>> DecodeHistory(const std::string& bytes);

}  // namespace veyra::passwords
