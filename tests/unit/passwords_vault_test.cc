// Covers: PWD-003 (vault encryption round trip, AAD tamper detection, key check, locked vault), PWD-002 (store),
// PWD-004 (sync source semantics at the store: tombstones, opaque sync_meta, entry IDs), ARC-022

#include "app/features/passwords/core/vault_store.h"

#include <memory>
#include <optional>
#include <string>

#include "app/services/crypto/crypto.h"
#include "tests/gtest/include/gtest/gtest.h"

using veyra::db::Database;
using namespace veyra::passwords;

namespace {

constexpr int64_t kNow = 1'800'000'000'000;

// An in-memory stand-in for the OS keystore item.
struct FakeKeystore {
  std::optional<Bytes> item;
  bool refused = false;  // the OS keystore refuses the read (kError)
  int puts = 0;
  KeystoreOps Ops() {
    return {[this] {
              veyra::crypto::KeystoreItem r;
              if (refused) {
                r.status = veyra::crypto::KeystoreStatus::kError;
              } else if (item) {
                r.status = veyra::crypto::KeystoreStatus::kOk;
                r.value = *item;
              }
              return r;
            },
            [this](const Bytes& k) {
              item = k;
              ++puts;
              return true;
            }};
  }
};

struct Fixture {
  std::unique_ptr<Database> db;
  std::unique_ptr<VaultStore> store;
  FakeKeystore keystore;
};

std::unique_ptr<Fixture> Open() {
  auto f = std::make_unique<Fixture>();
  std::string error;
  f->db = Database::Open(":memory:", &error);
  EXPECT_TRUE(f->db) << error;
  EXPECT_TRUE(f->db->Migrate(VaultStore::Migrations(), &error)) << error;
  f->store = std::make_unique<VaultStore>(*f->db, [](size_t n) { return veyra::crypto::RandomBytes(n); });
  EXPECT_EQ(f->store->Unlock(f->keystore.Ops()), VaultStore::State::kOk);
  return f;
}

VaultEntry Login(const std::string& origin, const std::string& user, const std::string& pw) {
  VaultEntry e;
  e.data.origin = origin;
  e.data.username = user;
  e.data.password = pw;
  e.data.notes = "note for " + user;
  e.data.created_ms = kNow;
  e.data.modified_ms = kNow;
  return e;
}

}  // namespace

TEST(PasswordsVault, NewVaultCreatesKey) {
  auto f = Open();
  ASSERT_TRUE(f->keystore.item);
  EXPECT_EQ(f->keystore.item->size(), 32u);
  EXPECT_EQ(f->keystore.puts, 1);
  // Unlocking again uses the same key (no new one).
  VaultStore again(*f->db, [](size_t n) { return veyra::crypto::RandomBytes(n); });
  EXPECT_EQ(again.Unlock(f->keystore.Ops()), VaultStore::State::kOk);
  EXPECT_EQ(f->keystore.puts, 1);
}

TEST(PasswordsVault, RoundTripAndNoPlaintextInDb) {
  auto f = Open();
  VaultEntry e = Login("https://example.com", "alice", "S3cret-Pass!x");
  ASSERT_EQ(f->store->Add(e), VaultStore::AddResult::kOk);
  EXPECT_TRUE(IsEntryId(e.data.entry_id));
  const std::optional<VaultEntry> back = f->store->Get(e.data.entry_id);
  ASSERT_TRUE(back);
  EXPECT_EQ(back->data.password, "S3cret-Pass!x");
  EXPECT_EQ(back->data.notes, "note for alice");
  EXPECT_EQ(back->data.origin, "https://example.com");
  // The sealed column is hex of nonce(24) || ciphertext || tag(16), not the password.
  const std::string raw = f->store->RawColumnForTesting(e.data.entry_id, "password_enc");
  EXPECT_EQ(raw.size(), (24 + 13 + 16) * 2u);
  EXPECT_EQ(raw.find("S3cret"), std::string::npos);
  // Clear columns for lookup.
  ASSERT_EQ(f->store->Logins().size(), 1u);
  EXPECT_EQ(f->store->Logins()[0].username, "alice");
  // Same origin + username: conflict.
  VaultEntry dup = Login("https://example.com", "alice", "other");
  EXPECT_EQ(f->store->Add(dup), VaultStore::AddResult::kConflict);
}

TEST(PasswordsVault, TamperedOrMovedFieldsDoNotDecrypt) {
  auto f = Open();
  VaultEntry a = Login("https://bank.example", "alice", "bank-pass-1");
  VaultEntry b = Login("https://forum.example", "alice", "forum-pass");
  ASSERT_EQ(f->store->Add(a), VaultStore::AddResult::kOk);
  ASSERT_EQ(f->store->Add(b), VaultStore::AddResult::kOk);
  // 1. The clear origin changed in the file (to get the bank password filled into another site).
  ASSERT_TRUE(f->store->SetColumnForTesting(a.data.entry_id, "origin", "https://evil.example"));
  EXPECT_FALSE(f->store->Get(a.data.entry_id));
  EXPECT_EQ(f->store->All(false).size(), 1u);  // Skipped as damaged.
  ASSERT_TRUE(f->store->SetColumnForTesting(a.data.entry_id, "origin", "https://bank.example"));
  EXPECT_TRUE(f->store->Get(a.data.entry_id));
  // 2. A sealed password copied to another entry (AAD binds the entry ID).
  const std::string sealed = f->store->RawColumnForTesting(a.data.entry_id, "password_enc");
  ASSERT_TRUE(f->store->SetColumnForTesting(b.data.entry_id, "password_enc", sealed));
  EXPECT_FALSE(f->store->Get(b.data.entry_id));
  // 3. The sealed password moved into the notes field of its own entry (AAD binds the field).
  ASSERT_TRUE(f->store->SetColumnForTesting(a.data.entry_id, "notes_enc", sealed));
  EXPECT_FALSE(f->store->Get(a.data.entry_id));
  // 4. A flipped bit.
  VaultEntry c = Login("https://c.example", "carol", "carol-pass");
  ASSERT_EQ(f->store->Add(c), VaultStore::AddResult::kOk);
  std::string raw = f->store->RawColumnForTesting(c.data.entry_id, "password_enc");
  raw[60] = raw[60] == '0' ? '1' : '0';
  ASSERT_TRUE(f->store->SetColumnForTesting(c.data.entry_id, "password_enc", raw));
  EXPECT_FALSE(f->store->Get(c.data.entry_id));
}

TEST(PasswordsVault, WrongOrMissingKeyLocks) {
  auto f = Open();
  VaultEntry e = Login("https://example.com", "alice", "pw-123456");
  ASSERT_EQ(f->store->Add(e), VaultStore::AddResult::kOk);
  // Another key (profile copied to another user): locked, nothing readable, nothing overwritten.
  FakeKeystore other;
  other.item = veyra::crypto::RandomBytes(32);
  VaultStore wrong(*f->db, [](size_t n) { return veyra::crypto::RandomBytes(n); });
  EXPECT_EQ(wrong.Unlock(other.Ops()), VaultStore::State::kLocked);
  EXPECT_FALSE(wrong.Get(e.data.entry_id));
  EXPECT_TRUE(wrong.All(true).empty());
  // No key at all while the vault exists: locked too (no new key silently created).
  FakeKeystore none;
  VaultStore missing(*f->db, [](size_t n) { return veyra::crypto::RandomBytes(n); });
  EXPECT_EQ(missing.Unlock(none.Ops()), VaultStore::State::kLocked);
  EXPECT_EQ(none.puts, 0);
  // Reset: entries gone, a fresh key.
  EXPECT_EQ(missing.ResetLocked(none.Ops()), VaultStore::State::kOk);
  EXPECT_EQ(none.puts, 1);
  EXPECT_EQ(missing.LiveCount(), 0);
}

TEST(PasswordsVault, RefusedKeyIsNeverReplaced) {
  auto f = Open();
  VaultEntry e = Login("https://example.com", "alice", "pw-123456");
  ASSERT_EQ(f->store->Add(e), VaultStore::AddResult::kOk);
  const Bytes original = *f->keystore.item;
  // The keystore refuses the key (Keychain after an update): a distinct state, no new key, nothing written.
  f->keystore.refused = true;
  const int puts = f->keystore.puts;
  VaultStore again(*f->db, [](size_t n) { return veyra::crypto::RandomBytes(n); });
  EXPECT_EQ(again.Unlock(f->keystore.Ops()), VaultStore::State::kKeystoreError);
  EXPECT_EQ(f->keystore.puts, puts);
  EXPECT_EQ(*f->keystore.item, original);
  // No key in the fake at all but the read is refused: still no new key (it could overwrite a real one).
  auto fresh = Open();
  fresh->keystore.item.reset();
  fresh->keystore.refused = true;
  const int fresh_puts = fresh->keystore.puts;
  VaultStore empty(*fresh->db, [](size_t n) { return veyra::crypto::RandomBytes(n); });
  EXPECT_EQ(empty.Unlock(fresh->keystore.Ops()), VaultStore::State::kKeystoreError);
  EXPECT_EQ(fresh->keystore.puts, fresh_puts);
  // Readable again (next start): the same key opens everything.
  f->keystore.refused = false;
  VaultStore back(*f->db, [](size_t n) { return veyra::crypto::RandomBytes(n); });
  EXPECT_EQ(back.Unlock(f->keystore.Ops()), VaultStore::State::kOk);
  ASSERT_TRUE(back.Get(e.data.entry_id));
  EXPECT_EQ(back.Get(e.data.entry_id)->data.password, "pw-123456");
}

TEST(PasswordsVault, PasswordHistory) {
  auto f = Open();
  VaultEntry e = Login("https://example.com", "alice", "v0");
  ASSERT_EQ(f->store->Add(e), VaultStore::AddResult::kOk);
  for (int i = 1; i <= 12; ++i) {
    ASSERT_TRUE(f->store->SetPassword(e.data.entry_id, "v" + std::to_string(i), kNow + i));
  }
  const auto back = f->store->Get(e.data.entry_id);
  ASSERT_TRUE(back);
  EXPECT_EQ(back->data.password, "v12");
  ASSERT_EQ(back->data.history.size(), kMaxHistory);
  EXPECT_EQ(back->data.history[0].password, "v11");  // Newest first.
  EXPECT_EQ(back->data.history[0].replaced_ms, kNow + 12);
  EXPECT_EQ(back->data.history.back().password, "v2");
  EXPECT_EQ(DecodeHistory(EncodeHistory(back->data.history))->size(), kMaxHistory);
  EXPECT_FALSE(DecodeHistory(std::string("\x05\x00\x00\x00", 4)));  // Truncated.
}

TEST(PasswordsVault, DeleteUndoAndTombstones) {
  auto f = Open();
  VaultEntry e = Login("https://example.com", "alice", "pw-to-delete");
  ASSERT_EQ(f->store->Add(e), VaultStore::AddResult::kOk);
  const std::string id = e.data.entry_id;
  const auto t = f->store->Delete(id, kNow);
  ASSERT_TRUE(t);
  EXPECT_TRUE(t->data.deleted);
  EXPECT_TRUE(t->data.password.empty());
  EXPECT_TRUE(t->data.origin.empty());
  EXPECT_EQ(f->store->LiveCount(), 0);
  EXPECT_FALSE(f->store->Delete(id, kNow));  // Already gone.
  // Undo inside the window.
  const auto back = f->store->Undelete(id, kNow + 10'000);
  ASSERT_TRUE(back);
  EXPECT_EQ(back->data.password, "pw-to-delete");
  EXPECT_EQ(f->store->LiveCount(), 1);
  // Too late: the sealed fields are wiped once the window is over.
  ASSERT_TRUE(f->store->Delete(id, kNow + 20'000));
  f->store->Maintain(kNow + 20'000 + kUndoWindowMs + 1);
  EXPECT_FALSE(f->store->Undelete(id, kNow + 20'000 + kUndoWindowMs + 2));
  EXPECT_EQ(f->store->RawColumnForTesting(id, "password_enc"), "");
  EXPECT_EQ(f->store->RawColumnForTesting(id, "username"), "");
  // The tombstone syncs for 90 days, then goes.
  ASSERT_EQ(f->store->All(true).size(), 1u);
  EXPECT_TRUE(f->store->All(true)[0].data.deleted);
  EXPECT_TRUE(f->store->All(false).empty());
  f->store->Maintain(kNow + 20'000 + kTombstoneKeepMs + 1);
  EXPECT_TRUE(f->store->All(true).empty());
}

TEST(PasswordsVault, SyncSemantics) {
  auto f = Open();
  // An entry from sync: stored as given (id, timestamps, opaque sync_meta with any bytes).
  VaultEntry s;
  s.data.entry_id = "0123456789abcdef0123456789abcdef";
  s.data.origin = "https://synced.example";
  s.data.username = "sam";
  s.data.password = "from-other-device";
  s.data.history = {{"older", kNow - 5}};
  s.data.created_ms = kNow - 100;
  s.data.modified_ms = kNow - 50;
  s.data.sync_meta = std::string("\x00\x01hlc\xff", 6);
  ASSERT_TRUE(f->store->Put(s));
  auto back = f->store->Get(s.data.entry_id);
  ASSERT_TRUE(back);
  EXPECT_EQ(back->data.sync_meta, s.data.sync_meta);
  EXPECT_EQ(back->data.created_ms, kNow - 100);
  EXPECT_EQ(back->data.history.size(), 1u);
  // A local password change keeps sync_meta untouched (the adapter's business).
  ASSERT_TRUE(f->store->SetPassword(s.data.entry_id, "changed-here", kNow));
  EXPECT_EQ(f->store->Get(s.data.entry_id)->data.sync_meta, s.data.sync_meta);
  // A tombstone from sync: no secrets stored, still listed for sync with its meta.
  VaultEntry t;
  t.data.entry_id = s.data.entry_id;
  t.data.deleted = true;
  t.data.modified_ms = kNow + 1;
  t.data.sync_meta = "meta2";
  ASSERT_TRUE(f->store->Put(t));
  EXPECT_EQ(f->store->RawColumnForTesting(s.data.entry_id, "password_enc"), "");
  const auto all = f->store->All(true);
  ASSERT_EQ(all.size(), 1u);
  EXPECT_TRUE(all[0].data.deleted);
  EXPECT_EQ(all[0].data.sync_meta, "meta2");
  EXPECT_EQ(f->store->LiveCount(), 0);
  // Invalid entry IDs are refused.
  VaultEntry bad = s;
  bad.data.entry_id = "NOT-HEX";
  EXPECT_FALSE(f->store->Put(bad));
  EXPECT_FALSE(IsEntryId("0123456789ABCDEF0123456789ABCDEF"));
}

TEST(PasswordsVault, NeverList) {
  auto f = Open();
  EXPECT_FALSE(f->store->IsNever("https://a.example"));
  EXPECT_TRUE(f->store->AddNever("https://a.example", kNow));
  EXPECT_TRUE(f->store->AddNever("https://a.example", kNow));  // Idempotent.
  EXPECT_TRUE(f->store->IsNever("https://a.example"));
  EXPECT_FALSE(f->store->IsNever("https://b.a.example"));
  EXPECT_EQ(f->store->NeverList().size(), 1u);
  EXPECT_TRUE(f->store->RemoveNever("https://a.example"));
  EXPECT_TRUE(f->store->NeverList().empty());
}

TEST(PasswordsVault, DeleteAll) {
  auto f = Open();
  for (const char* u : {"a", "b", "c"}) {
    VaultEntry e = Login("https://x.example", u, "pw");
    ASSERT_EQ(f->store->Add(e), VaultStore::AddResult::kOk);
  }
  EXPECT_EQ(f->store->DeleteAll(kNow).size(), 3u);
  EXPECT_EQ(f->store->LiveCount(), 0);
  EXPECT_EQ(f->store->All(true).size(), 3u);
}
