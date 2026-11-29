#include "app/features/passwords/core/vault_store.h"

#include <algorithm>

#include "app/services/crypto/crypto.h"

namespace veyra::passwords {
namespace {

constexpr char kAadPrefix[] = "veyra-passwords/v1";
constexpr char kKeyCheckPlain[] = "veyra-passwords key check v1";
constexpr char kKeyCheckAad[] = "veyra-passwords/v1/key-check";

constexpr char kColumns[] =
    "id, origin, username, password_enc, notes_enc, history_enc, created_ms, modified_ms, used_ms, "
    "times_used, deleted, deleted_ms, sync_meta";

std::string Hex(const uint8_t* data, size_t n) {
  static constexpr char kDigits[] = "0123456789abcdef";
  std::string out;
  out.reserve(n * 2);
  for (size_t i = 0; i < n; ++i) {
    out.push_back(kDigits[data[i] >> 4]);
    out.push_back(kDigits[data[i] & 15]);
  }
  return out;
}

std::string Hex(const std::string& s) {
  return Hex(reinterpret_cast<const uint8_t*>(s.data()), s.size());
}

int HexValue(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

std::optional<Bytes> Unhex(const std::string& hex) {
  if (hex.size() % 2) return std::nullopt;
  Bytes out(hex.size() / 2);
  for (size_t i = 0; i < out.size(); ++i) {
    const int hi = HexValue(hex[2 * i]);
    const int lo = HexValue(hex[2 * i + 1]);
    if (hi < 0 || lo < 0) return std::nullopt;
    out[i] = static_cast<uint8_t>(hi * 16 + lo);
  }
  return out;
}

Bytes ToBytes(const std::string& s) { return Bytes(s.begin(), s.end()); }

Bytes Aad(const std::string& id, const std::string& field, const std::string& origin,
          const std::string& username) {
  std::string a = kAadPrefix;
  for (const std::string* part : {&id, &field, &origin, &username}) {
    a.push_back('\0');
    a += *part;
  }
  return ToBytes(a);
}

void PutU32(std::string& out, uint32_t v) {
  for (int i = 0; i < 4; ++i) out.push_back(static_cast<char>((v >> (8 * i)) & 0xFF));
}
void PutI64(std::string& out, int64_t v) {
  const uint64_t u = static_cast<uint64_t>(v);
  for (int i = 0; i < 8; ++i) out.push_back(static_cast<char>((u >> (8 * i)) & 0xFF));
}
bool GetU32(const std::string& in, size_t& pos, uint32_t* v) {
  if (in.size() - pos < 4 || pos > in.size()) return false;
  uint32_t r = 0;
  for (int i = 0; i < 4; ++i) r |= static_cast<uint32_t>(static_cast<uint8_t>(in[pos + i])) << (8 * i);
  pos += 4;
  *v = r;
  return true;
}
bool GetI64(const std::string& in, size_t& pos, int64_t* v) {
  if (pos > in.size() || in.size() - pos < 8) return false;
  uint64_t r = 0;
  for (int i = 0; i < 8; ++i) r |= static_cast<uint64_t>(static_cast<uint8_t>(in[pos + i])) << (8 * i);
  pos += 8;
  *v = static_cast<int64_t>(r);
  return true;
}

void WipeEntry(VaultEntry& e) {
  crypto::Wipe(e.data.password);
  crypto::Wipe(e.data.notes);
  for (PreviousPassword& p : e.data.history) crypto::Wipe(p.password);
  e.data.history.clear();
}

}  // namespace

bool IsEntryId(const std::string& id) {
  if (id.size() != 32) return false;
  for (char c : id) {
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  }
  return true;
}

std::string EncodeHistory(const std::vector<PreviousPassword>& history) {
  std::string out;
  PutU32(out, static_cast<uint32_t>(history.size()));
  for (const PreviousPassword& p : history) {
    PutI64(out, p.replaced_ms);
    PutU32(out, static_cast<uint32_t>(p.password.size()));
    out += p.password;
  }
  return out;
}

std::optional<std::vector<PreviousPassword>> DecodeHistory(const std::string& in) {
  std::vector<PreviousPassword> out;
  if (in.empty()) return out;
  size_t pos = 0;
  uint32_t count = 0;
  if (!GetU32(in, pos, &count) || count > 1000) return std::nullopt;
  for (uint32_t i = 0; i < count; ++i) {
    PreviousPassword p;
    uint32_t len = 0;
    if (!GetI64(in, pos, &p.replaced_ms) || !GetU32(in, pos, &len) || in.size() - pos < len) {
      return std::nullopt;
    }
    p.password = in.substr(pos, len);
    pos += len;
    out.push_back(std::move(p));
  }
  if (pos != in.size()) return std::nullopt;
  return out;
}

std::vector<db::Migration> VaultStore::Migrations() {
  return {
      {1,
       "CREATE TABLE meta(key TEXT PRIMARY KEY, value TEXT NOT NULL);"
       "CREATE TABLE logins("
       "  id TEXT PRIMARY KEY,"
       "  origin TEXT NOT NULL,"
       "  username TEXT NOT NULL,"
       "  password_enc TEXT NOT NULL,"
       "  notes_enc TEXT NOT NULL,"
       "  history_enc TEXT NOT NULL,"
       "  created_ms INTEGER NOT NULL,"
       "  modified_ms INTEGER NOT NULL,"
       "  used_ms INTEGER NOT NULL DEFAULT 0,"
       "  times_used INTEGER NOT NULL DEFAULT 0,"
       "  deleted INTEGER NOT NULL DEFAULT 0,"
       "  deleted_ms INTEGER NOT NULL DEFAULT 0,"
       "  sync_meta TEXT NOT NULL DEFAULT '');"
       "CREATE INDEX logins_origin ON logins(origin);"
       "CREATE TABLE never_save(origin TEXT PRIMARY KEY, created_ms INTEGER NOT NULL);"},
  };
}

VaultStore::VaultStore(db::Database& db, std::function<Bytes(size_t)> random)
    : db_(db), random_(std::move(random)) {}

VaultStore::~VaultStore() { crypto::Wipe(key_); }

std::string VaultStore::NewId() {
  const Bytes b = random_(16);
  return b.size() == 16 ? Hex(b.data(), b.size()) : std::string();
}

bool VaultStore::WriteKeyCheck() {
  const Bytes sealed = crypto::AeadEncrypt(key_, ToBytes(kKeyCheckPlain), ToBytes(kKeyCheckAad));
  auto s = db_.Prepare("INSERT OR REPLACE INTO meta(key, value) VALUES('key_check', ?)");
  return s && s->Bind(1, Hex(sealed.data(), sealed.size())).Run();
}

VaultStore::State VaultStore::Unlock(const KeystoreOps& keystore) {
  crypto::Wipe(key_);
  std::string check;
  {
    auto s = db_.Prepare("SELECT value FROM meta WHERE key = 'key_check'");
    if (!s) return state_ = State::kUnavailable;  // Tables missing: the database did not open.
    if (s->Step()) check = s->ColumnText(0);
    if (!s->ok()) return state_ = State::kUnavailable;
  }
  crypto::KeystoreItem item = keystore.get ? keystore.get() : crypto::KeystoreItem{};
  // Refused, not missing: the key is still in the keystore. Never make (and store over it) a new one.
  if (item.error()) return state_ = State::kKeystoreError;
  std::optional<Bytes> key;
  if (item.ok()) key = std::move(item.value);
  if (!key || key->size() != 32) {
    if (key) crypto::Wipe(*key);
    if (!check.empty()) return state_ = State::kLocked;
    // A new vault: a new key, and the check that ties it to this database.
    key_ = random_(32);
    if (key_.size() != 32 || !keystore.put || !keystore.put(key_)) {
      crypto::Wipe(key_);
      return state_ = State::kUnavailable;
    }
    if (!WriteKeyCheck()) {
      crypto::Wipe(key_);
      return state_ = State::kUnavailable;
    }
    return state_ = State::kOk;
  }
  key_ = std::move(*key);
  if (check.empty()) {
    if (!WriteKeyCheck()) {
      crypto::Wipe(key_);
      return state_ = State::kUnavailable;
    }
    return state_ = State::kOk;
  }
  std::optional<Bytes> sealed = Unhex(check);
  std::optional<Bytes> plain =
      sealed ? crypto::AeadDecrypt(key_, *sealed, ToBytes(kKeyCheckAad)) : std::nullopt;
  if (!plain || *plain != ToBytes(kKeyCheckPlain)) {
    crypto::Wipe(key_);
    return state_ = State::kLocked;
  }
  return state_ = State::kOk;
}

VaultStore::State VaultStore::ResetLocked(const KeystoreOps& keystore) {
  db::Transaction t(db_);
  if (!db_.Execute("DELETE FROM logins; DELETE FROM meta WHERE key = 'key_check';") || !t.Commit()) {
    return state_;
  }
  crypto::Wipe(key_);
  key_ = random_(32);
  if (key_.size() != 32 || !keystore.put || !keystore.put(key_) || !WriteKeyCheck()) {
    crypto::Wipe(key_);
    return state_ = State::kUnavailable;
  }
  return state_ = State::kOk;
}

std::string VaultStore::Seal(const std::string& id, const std::string& field,
                             const std::string& origin, const std::string& username,
                             const std::string& plaintext) {
  Bytes plain = ToBytes(plaintext);
  const Bytes sealed = crypto::AeadEncrypt(key_, plain, Aad(id, field, origin, username));
  crypto::Wipe(plain);
  return Hex(sealed.data(), sealed.size());
}

std::optional<std::string> VaultStore::Open(const std::string& id, const std::string& field,
                                            const std::string& origin, const std::string& username,
                                            const std::string& hex) {
  std::optional<Bytes> sealed = Unhex(hex);
  if (!sealed) return std::nullopt;
  std::optional<Bytes> plain = crypto::AeadDecrypt(key_, *sealed, Aad(id, field, origin, username));
  if (!plain) return std::nullopt;
  std::string out(plain->begin(), plain->end());
  crypto::Wipe(*plain);
  return out;
}

std::optional<VaultEntry> VaultStore::ReadRow(db::Statement& s) {
  VaultEntry e;
  e.data.entry_id = s.ColumnText(0);
  e.data.origin = s.ColumnText(1);
  e.data.username = s.ColumnText(2);
  e.data.created_ms = s.ColumnInt64(6);
  e.data.modified_ms = s.ColumnInt64(7);
  e.used_ms = s.ColumnInt64(8);
  e.times_used = s.ColumnInt(9);
  e.data.deleted = s.ColumnInt(10) != 0;
  e.deleted_ms = s.ColumnInt64(11);
  if (std::optional<Bytes> meta = Unhex(s.ColumnText(12))) {
    e.data.sync_meta.assign(meta->begin(), meta->end());
  }
  if (e.data.deleted) {
    // Tombstones carry no secrets (sync_meta and timestamps only).
    e.data.origin.clear();
    e.data.username.clear();
    return e;
  }
  const std::string& id = e.data.entry_id;
  std::optional<std::string> password =
      Open(id, "password", e.data.origin, e.data.username, s.ColumnText(3));
  std::optional<std::string> notes = Open(id, "notes", e.data.origin, e.data.username, s.ColumnText(4));
  std::optional<std::string> history =
      Open(id, "history", e.data.origin, e.data.username, s.ColumnText(5));
  if (!password || !notes || !history) {
    if (password) crypto::Wipe(*password);
    if (notes) crypto::Wipe(*notes);
    if (history) crypto::Wipe(*history);
    return std::nullopt;  // Damaged or tampered with.
  }
  std::optional<std::vector<PreviousPassword>> list = DecodeHistory(*history);
  crypto::Wipe(*history);
  if (!list) {
    crypto::Wipe(*password);
    crypto::Wipe(*notes);
    return std::nullopt;
  }
  e.data.password = std::move(*password);
  e.data.notes = std::move(*notes);
  e.data.history = std::move(*list);
  return e;
}

std::vector<LoginRef> VaultStore::Logins() {
  std::vector<LoginRef> out;
  if (!HasKey()) return out;
  auto s = db_.Prepare("SELECT id, origin, username, used_ms FROM logins WHERE deleted = 0");
  while (s && s->Step()) out.push_back({s->ColumnText(0), s->ColumnText(1), s->ColumnText(2), s->ColumnInt64(3)});
  return out;
}

int VaultStore::LiveCount() {
  auto s = db_.Prepare("SELECT COUNT(*) FROM logins WHERE deleted = 0");
  return s && s->Step() ? s->ColumnInt(0) : 0;
}

std::vector<VaultEntry> VaultStore::All(bool with_tombstones) {
  std::vector<VaultEntry> out;
  if (!HasKey()) return out;
  auto s = db_.Prepare(std::string("SELECT ") + kColumns + " FROM logins" +
                       (with_tombstones ? "" : " WHERE deleted = 0") + " ORDER BY origin, username");
  while (s && s->Step()) {
    if (std::optional<VaultEntry> e = ReadRow(*s)) out.push_back(std::move(*e));
  }
  return out;
}

std::optional<VaultEntry> VaultStore::Get(const std::string& id) {
  if (!HasKey()) return std::nullopt;
  auto s = db_.Prepare(std::string("SELECT ") + kColumns + " FROM logins WHERE id = ?");
  if (!s) return std::nullopt;
  s->Bind(1, id);
  if (!s->Step()) return std::nullopt;
  return ReadRow(*s);
}

std::optional<VaultEntry> VaultStore::FindLogin(const std::string& origin, const std::string& username) {
  if (!HasKey()) return std::nullopt;
  auto s = db_.Prepare(std::string("SELECT ") + kColumns +
                       " FROM logins WHERE deleted = 0 AND origin = ? AND username = ?");
  if (!s) return std::nullopt;
  s->Bind(1, origin).Bind(2, username);
  while (s->Step()) {
    if (std::optional<VaultEntry> e = ReadRow(*s)) return e;
  }
  return std::nullopt;
}

VaultStore::AddResult VaultStore::Add(VaultEntry& entry) {
  if (!HasKey()) return AddResult::kError;
  {
    auto s = db_.Prepare("SELECT 1 FROM logins WHERE deleted = 0 AND origin = ? AND username = ?");
    if (!s) return AddResult::kError;
    s->Bind(1, entry.data.origin).Bind(2, entry.data.username);
    if (s->Step()) return AddResult::kConflict;
  }
  if (entry.data.entry_id.empty()) entry.data.entry_id = NewId();
  if (!IsEntryId(entry.data.entry_id)) return AddResult::kError;
  entry.data.deleted = false;
  return Put(entry) ? AddResult::kOk : AddResult::kError;
}

bool VaultStore::Put(const VaultEntry& entry) {
  if (!HasKey() || !IsEntryId(entry.data.entry_id)) return false;
  const SyncedPassword& d = entry.data;
  std::string origin = d.deleted ? std::string() : d.origin;
  std::string username = d.deleted ? std::string() : d.username;
  std::string pw, notes, history;
  if (!d.deleted) {
    pw = Seal(d.entry_id, "password", origin, username, d.password);
    notes = Seal(d.entry_id, "notes", origin, username, d.notes);
    std::string h = EncodeHistory(d.history);
    history = Seal(d.entry_id, "history", origin, username, h);
    crypto::Wipe(h);
  }
  auto s = db_.Prepare(std::string("INSERT OR REPLACE INTO logins(") + kColumns +
                       ") VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)");
  if (!s) return false;
  s->Bind(1, d.entry_id)
      .Bind(2, origin)
      .Bind(3, username)
      .Bind(4, pw)
      .Bind(5, notes)
      .Bind(6, history)
      .Bind(7, d.created_ms)
      .Bind(8, d.modified_ms)
      .Bind(9, entry.used_ms)
      .Bind(10, entry.times_used)
      .Bind(11, d.deleted ? 1 : 0)
      .Bind(12, d.deleted ? (entry.deleted_ms ? entry.deleted_ms : d.modified_ms) : int64_t{0})
      .Bind(13, Hex(d.sync_meta));
  return s->Run();
}

std::optional<VaultEntry> VaultStore::SetPassword(const std::string& id, const std::string& password,
                                                  int64_t now_ms) {
  std::optional<VaultEntry> e = Get(id);
  if (!e || e->data.deleted) return std::nullopt;
  if (e->data.password == password) return e;
  e->data.history.insert(e->data.history.begin(), PreviousPassword{e->data.password, now_ms});
  while (e->data.history.size() > kMaxHistory) {
    crypto::Wipe(e->data.history.back().password);
    e->data.history.pop_back();
  }
  crypto::Wipe(e->data.password);
  e->data.password = password;
  e->data.modified_ms = now_ms;
  if (!Put(*e)) {
    WipeEntry(*e);
    return std::nullopt;
  }
  return e;
}

std::optional<VaultEntry> VaultStore::SetNotes(const std::string& id, const std::string& notes,
                                               int64_t now_ms) {
  std::optional<VaultEntry> e = Get(id);
  if (!e || e->data.deleted) return std::nullopt;
  crypto::Wipe(e->data.notes);
  e->data.notes = notes;
  e->data.modified_ms = now_ms;
  if (!Put(*e)) {
    WipeEntry(*e);
    return std::nullopt;
  }
  return e;
}

std::optional<VaultEntry> VaultStore::Delete(const std::string& id, int64_t now_ms) {
  if (!HasKey()) return std::nullopt;
  auto s = db_.Prepare(
      "UPDATE logins SET deleted = 1, deleted_ms = ?, modified_ms = ? WHERE id = ? AND deleted = 0");
  if (!s) return std::nullopt;
  s->Bind(1, now_ms).Bind(2, now_ms).Bind(3, id);
  if (!s->Run() || db_.Changes() != 1) return std::nullopt;
  // The sealed fields stay for the Undo window (Maintain wipes them).
  return Get(id);
}

std::optional<VaultEntry> VaultStore::Undelete(const std::string& id, int64_t now_ms) {
  if (!HasKey()) return std::nullopt;
  auto s = db_.Prepare(
      "UPDATE logins SET deleted = 0, deleted_ms = 0, modified_ms = ? WHERE id = ? AND deleted = 1 "
      "AND deleted_ms >= ? AND password_enc != ''");
  if (!s) return std::nullopt;
  s->Bind(1, now_ms).Bind(2, id).Bind(3, now_ms - kUndoWindowMs);
  if (!s->Run() || db_.Changes() != 1) return std::nullopt;
  std::optional<VaultEntry> e = Get(id);
  if (!e) return std::nullopt;
  // Another login with the same origin and username may exist by now: both are kept.
  return e;
}

std::vector<VaultEntry> VaultStore::DeleteAll(int64_t now_ms) {
  std::vector<VaultEntry> out;
  for (const LoginRef& ref : Logins()) {
    if (std::optional<VaultEntry> e = Delete(ref.id, now_ms)) out.push_back(std::move(*e));
  }
  return out;
}

void VaultStore::MarkUsed(const std::string& id, int64_t now_ms) {
  auto s = db_.Prepare("UPDATE logins SET used_ms = ?, times_used = times_used + 1 WHERE id = ?");
  if (s) s->Bind(1, now_ms).Bind(2, id).Run();
}

void VaultStore::Maintain(int64_t now_ms) {
  auto wipe = db_.Prepare(
      "UPDATE logins SET origin = '', username = '', password_enc = '', notes_enc = '', "
      "history_enc = '' WHERE deleted = 1 AND deleted_ms < ? AND password_enc != ''");
  if (wipe) wipe->Bind(1, now_ms - kUndoWindowMs).Run();
  auto drop = db_.Prepare("DELETE FROM logins WHERE deleted = 1 AND deleted_ms < ?");
  if (drop) drop->Bind(1, now_ms - kTombstoneKeepMs).Run();
}

bool VaultStore::AddNever(const std::string& origin, int64_t now_ms) {
  auto s = db_.Prepare("INSERT OR IGNORE INTO never_save(origin, created_ms) VALUES(?, ?)");
  return s && s->Bind(1, origin).Bind(2, now_ms).Run();
}

bool VaultStore::RemoveNever(const std::string& origin) {
  auto s = db_.Prepare("DELETE FROM never_save WHERE origin = ?");
  return s && s->Bind(1, origin).Run();
}

std::vector<std::string> VaultStore::NeverList() {
  std::vector<std::string> out;
  auto s = db_.Prepare("SELECT origin FROM never_save ORDER BY origin");
  while (s && s->Step()) out.push_back(s->ColumnText(0));
  return out;
}

bool VaultStore::IsNever(const std::string& origin) {
  auto s = db_.Prepare("SELECT 1 FROM never_save WHERE origin = ?");
  return s && s->Bind(1, origin).Step();
}

std::string VaultStore::RawColumnForTesting(const std::string& id, const std::string& column) {
  auto s = db_.Prepare("SELECT " + column + " FROM logins WHERE id = ?");
  return s && s->Bind(1, id).Step() ? s->ColumnText(0) : std::string();
}

bool VaultStore::SetColumnForTesting(const std::string& id, const std::string& column,
                                     const std::string& value) {
  auto s = db_.Prepare("UPDATE logins SET " + column + " = ? WHERE id = ?");
  return s && s->Bind(1, value).Bind(2, id).Run();
}

}  // namespace veyra::passwords
