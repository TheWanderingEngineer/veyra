// VaultEngine, part 1: lifecycle, account, keyring (create / open / re-seal after a rotation), the change feeds of
// the Vault and the Stash into index.db, the event stream with polling fallback, rollback and integrity checks,
// status, and the read side (views over the index plus the optimistic overlay). Writes: vault_engine_ops.cc.

#include "app/features/vault/core/vault_engine.h"

#include <algorithm>

#include "app/features/sync/core/protocol_crypto.h"
#include "app/features/vault/core/chunk_layout.h"
#include "app/features/vault/core/name_rules.h"
#include "app/features/vault/core/vault_crypto.h"
#include "app/features/vault/core/vault_engine_internal.h"
#include "app/services/crypto/crypto.h"

namespace veyra::vault {

namespace {

constexpr int kMaxRetryMs = 5 * 60 * 1000;
constexpr int kPollMs = 60 * 1000;
constexpr int kStreamSilenceMs = 75 * 1000;  // the server pings every 25 s
constexpr uint32_t kPage = 500;
constexpr int kStatusMinMs = 500;        // vault.status <= 2/s
constexpr int kTransferMinMs = 250;      // vault.transfers <= 4/s per transfer

std::string Join(const std::string& a, const std::string& b) {
  if (a.empty()) return b;
  return a.back() == '/' || a.back() == '\\' ? a + b : a + "/" + b;
}

std::string HostOf(const std::string& url) {
  std::string s = url;
  const size_t scheme = s.find("://");
  if (scheme != std::string::npos) s = s.substr(scheme + 3);
  const size_t end = s.find_first_of(":/");
  return end == std::string::npos ? s : s.substr(0, end);
}

std::string PercentEncode(const std::string& s) {
  static const char* hex = "0123456789ABCDEF";
  std::string out;
  for (unsigned char c : s) {
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
        c == '.' || c == '~') {
      out += static_cast<char>(c);
    } else {
      out += '%';
      out += hex[c >> 4];
      out += hex[c & 15];
    }
  }
  return out;
}

std::string FirstChars(const std::string& s, size_t max) {
  size_t count = 0;
  for (size_t i = 0; i < s.size(); ++i) {
    if ((static_cast<unsigned char>(s[i]) & 0xC0) != 0x80) {
      if (count == max) return s.substr(0, i);
      ++count;
    }
  }
  return s;
}

}  // namespace

bool IsCreateKind(const std::string& k) {
  return k == kCreateFolder || k == kCreateNote || k == kCreateLink || k == kCreateFile || k == kCopy;
}

bool IsNodeKind(const std::string& k) {
  return IsCreateKind(k) || k == kRename || k == kMove || k == kTags || k == kNoteText || k == kTrash ||
         k == kRestore || k == kPurge || k == kThumb;
}

// ================================================================ lifecycle

void VaultEngine::Impl::Start() {
  if (started) return;
  started = true;
  store = VaultStore::Open(config.dir.empty() ? std::string(":memory:") : Join(config.dir, "index.db"));
  // Device settings (Settings -> Vault & Stash, "On this device") live in index.db's kv.
  if (auto c = store->Get("cache_limit"); c && !c->empty()) config.cache_limit_bytes = std::stoull(*c);
  if (auto m = store->Get("metered_large"); m && !m->empty()) config.metered_large_wait = *m != "allow";
  api = std::make_unique<VaultApi>(transport, account);
  tm = std::make_unique<TransferManager>(env, api.get(), files, store.get(), self,
                                         config.dir.empty() ? std::string() : Join(config.dir, "spool"),
                                         config.dir.empty() ? std::string() : Join(config.dir, "cache"));
  tm->SetCacheLimit(config.cache_limit_bytes);
  tm->SetMeteredLargeWait(config.metered_large_wait);
  loaded = true;
  account->AddObserver(self);
  if (auto t = store->Get("stash_ttl")) ttl_seconds = static_cast<uint32_t>(std::stoul(*t));
  if (auto o = store->Get("clock_offset")) clock_offset_ms = std::stoll(*o);
  RebuildAllOverlays();
  RebuildStashOverlay();
  OnAccountChanged();
}

void VaultEngine::Impl::Shutdown() {
  if (shut_down) return;
  shut_down = true;
  *alive = false;
  CloseStream();
  if (account && started) account->RemoveObserver(self);
  if (tm) tm->Stop();
  tm.reset();
  if (store) store->Flush();
  if (keyring) {
    for (KeyGeneration& g : keyring->gens) veyra::crypto::Wipe(g.key);
    veyra::crypto::Wipe(keyring->tag_key);
  }
}

void VaultEngine::Impl::LoadCachedKeys() {
  // The keyring envelope of the last sync: the Vault opens offline too (metas, new intents).
  keyring.reset();
  auto env_b64 = store->Get("keyring_env");
  auto ver = store->Get("keyring_version");
  if (!env_b64 || !ver) return;
  auto envelope = sync::FromB64(*env_b64);
  if (!envelope) return;
  auto epoch = KeyringEpoch(*envelope);
  if (!epoch) return;
  auto ark = account->Ark(*epoch);
  if (!ark) return;
  keyring = OpenKeyring(*envelope, *ark, acct.account_id, std::stoull(*ver));
  veyra::crypto::Wipe(*ark);
  if (keyring) {
    keyring_version = std::stoull(*ver);
    keyring_epoch = *epoch;
  }
  if (auto p = store->Get("prefs_env"); p && keyring) {
    if (auto pe = sync::FromB64(*p)) {
      const uint64_t pv = std::stoull(store->Get("prefs_version").value_or("0"));
      if (auto opened = OpenPrefs(*pe, *keyring, acct.account_id, pv)) {
        prefs = *opened;
        prefs_version = pv;
      }
    }
  }
}

void VaultEngine::Impl::WipeLocal() {
  CloseStream();
  if (tm) {
    tm->Stop();
    tm->ClearCache();
  }
  store->Wipe(nullptr);
  if (!config.dir.empty()) {
    FileIo* f = files;
    const std::string spool = Join(config.dir, "spool");
    env->RunInBackground([f, spool] { f->RemoveTree(spool); }, [] {});
  }
  env->KeyDelete(kLocalKeyName);
  keyring.reset();
  keyring_version = 0;
  keyring_epoch = 0;
  keys_missing = false;
  prefs = {};
  prefs_version = 0;
  overlay.clear();
  overlay_gone.clear();
  stash_overlay.clear();
  stash_hidden.clear();
  stash_clear_pending = false;
  versions_cache.clear();
  integrity_ids.clear();
  rollback = false;
  have_info = false;
  unavailable = false;
  first_cycle_done = false;
  storage_full = false;
  // Rebuild the transfer manager so nothing from the old account survives.
  tm = std::make_unique<TransferManager>(env, api.get(), files, store.get(), self,
                                         config.dir.empty() ? std::string() : Join(config.dir, "spool"),
                                         config.dir.empty() ? std::string() : Join(config.dir, "cache"));
  tm->SetCacheLimit(config.cache_limit_bytes);
  tm->SetMeteredLargeWait(config.metered_large_wait);
  NotifyChanged({}, false);
  NotifyStash();
}

void VaultEngine::Impl::OnAccountChanged() {
  if (!loaded || shut_down) return;
  const AccountInfo now = account->Info();
  if (!now.ready) return;  // the sync engine is still loading: nothing is known yet
  if (now.keys_locked) {
    // Sync is enrolled but the OS keystore refuses its keys now: not a sign-out. Nothing is wiped; the Vault waits
    // until Sync can read its keys again (then this runs once more, signed in).
    syncing = false;
    CloseStream();
    state = "error";
    message = "Veyra couldn't unlock its sync keys, so the Vault can't sync right now. Try again in Settings \xE2\x80\xBA Sync.";
    NotifyStatus();
    return;
  }
  const std::string stored = store->Get("account_id").value_or("");
  const bool other_account = !stored.empty() && (stored != now.account_id || !now.signed_in);
  const bool epoch_changed = acct.signed_in && now.signed_in && acct.account_id == now.account_id &&
                             now.epoch != acct.epoch;
  const std::string old_device = acct.device_id;
  acct = now;
  if (other_account) {
    // Signed out, device removed, account deleted or another account: local data only (the server keeps it).
    WipeLocal();
  }
  if (!now.signed_in) {
    syncing = false;
    CloseStream();
    state = "signed_out";
    message.clear();
    NotifyStatus();
    return;
  }
  if (stored.empty() || other_account) {
    store->Put("account_id", now.account_id);
  }
  if (!keyring || other_account || old_device != now.device_id) LoadCachedKeys();
  if (epoch_changed) {
    // A new ARK (rotation by another device or by this one): the next cycle checks the keyring epoch.
    keyring_version = 0;
  }
  if (!syncing) {
    syncing = true;
    state = first_cycle_done ? state : "loading";
    tm->OnNetworkChanged(true, account->Metered(), account->MeteredPauseAll());
  }
  Kick();
}

// ================================================================ sync cycle

void VaultEngine::Impl::Kick() {
  dirty = true;
  if (busy || !syncing || shut_down) return;
  std::weak_ptr<bool> a = alive;
  env->PostDelayed(0, [this, a] {
    auto l = a.lock();
    if (!l || !*l || busy || !dirty) return;
    Cycle();
  });
}

void VaultEngine::Impl::Cycle() {
  if (!syncing || shut_down) return;
  busy = true;
  dirty = false;
  outbox_rounds = 0;
  skip_this_cycle.clear();
  if (state != "loading") state = "syncing";
  NotifyStatus();
  std::weak_ptr<bool> a = alive;
  api->Info([this, a](const ApiError* err, VaultInfo vi) {
    auto l = a.lock();
    if (!l || !*l) return;
    if (err) {
      if (err->status == 404 || (err->status == 503 && err->code == "vault_unavailable")) {
        // The server has no Vault (older veyra-sync, or switched off).
        unavailable = true;
        busy = false;
        state = "unavailable";
        message = "Your server doesn't have the Vault yet. Update veyra-sync to 0.3.0 or newer.";
        NotifyStatus();
        retry_delay_ms = kMaxRetryMs;
        ScheduleRetry();
        return;
      }
      return CycleFailed(*err);
    }
    unavailable = false;
    if (vi.now_ms) {
      clock_offset_ms = vi.now_ms - Now();
      store->Put("clock_offset", std::to_string(clock_offset_ms));
    }
    // Rollback (§7.4): a head lower than one seen before.
    const uint64_t max_v = std::stoull(store->Get("max_vault_seq").value_or("0"));
    const uint64_t max_s = std::stoull(store->Get("max_stash_seq").value_or("0"));
    if ((vi.vault_seq < max_v) || (vi.stash_seq < max_s)) {
      rollback = true;
      NotifyNotice("error", "The server presented older Vault data than before (restored backup?).");
    }
    if (vi.vault_seq > max_v) store->Put("max_vault_seq", std::to_string(vi.vault_seq));
    if (vi.stash_seq > max_s) store->Put("max_stash_seq", std::to_string(vi.stash_seq));
    if (vi.stash_ttl_seconds) {
      ttl_seconds = vi.stash_ttl_seconds;
      store->Put("stash_ttl", std::to_string(ttl_seconds));
    }
    storage_full = vi.usage.capacity_bytes && vi.usage.available_bytes == 0;
    info = vi;
    have_info = true;
    StepKeyring(0);
  });
}

void VaultEngine::Impl::CycleFailed(const ApiError& e) {
  busy = false;
  if (e.status == 0 || e.code == "network") {
    state = "offline";
    message = "Offline \xE2\x80\x94 changes and uploads wait until the server is back.";
    tm->OnNetworkChanged(false, account->Metered(), account->MeteredPauseAll());
  } else if (e.code == "signed_out" || e.code == "not_enrolled") {
    state = "signed_out";
    message.clear();
  } else {
    state = "error";
    message = e.message.empty() ? "The Vault could not sync." : "The Vault could not sync: " + e.message;
  }
  NotifyStatus();
  retry_delay_ms = std::min(kMaxRetryMs, std::max(2000, retry_delay_ms * 2));
  ScheduleRetry();
}

void VaultEngine::Impl::ScheduleRetry() {
  const int gen = ++retry_generation;
  std::weak_ptr<bool> a = alive;
  env->PostDelayed(retry_delay_ms, [this, a, gen] {
    auto l = a.lock();
    if (!l || !*l || gen != retry_generation) return;
    Kick();
  });
}

void VaultEngine::Impl::CycleDone() {
  busy = false;
  retry_delay_ms = 0;
  ++retry_generation;
  last_sync_ms = Now();
  state = keys_missing ? "error" : "ready";
  if (!keys_missing) message.clear();
  tm->OnNetworkChanged(true, account->Metered(), account->MeteredPauseAll());
  if (!first_cycle_done) {
    first_cycle_done = true;
    tm->Resume();
  }
  tm->Kick();
  if (!stream) OpenStream();
  NotifyStatus();
  NotifyStash();
  if (dirty) Kick();
}

// ---------------------------------------------------------------- keyring

void VaultEngine::Impl::StepKeyring(int attempt) {
  if (keyring && keyring_version == info.keyring_version && keyring_epoch == acct.epoch && !keys_missing) {
    return StepPrefs();
  }
  std::weak_ptr<bool> a = alive;
  api->GetKeyring([this, a, attempt](const ApiError* err, VersionedBlob blob) {
    auto l = a.lock();
    if (!l || !*l) return;
    if (err && err->status == 404) {
      // First use of the Vault on this account (§4.2): create generation 1 and a tag key.
      auto ark = account->Ark(acct.epoch);
      if (!ark) {
        keys_missing = true;
        message = "Vault keys missing on this device. Sign out of Sync and sign in again.";
        busy = false;
        state = "error";
        return NotifyStatus();
      }
      Keyring k = NewKeyring(acct.epoch, ServerNow());
      const Bytes envelope = SealKeyring(k, *ark, acct.epoch, acct.account_id, 1);
      veyra::crypto::Wipe(*ark);
      api->PutKeyring(0, envelope, [this, a, attempt](const ApiError* e2, VersionedBlob put) {
        auto l2 = a.lock();
        if (!l2 || !*l2) return;
        if (e2 && e2->status == 409 && attempt < 3) return StepKeyring(attempt + 1);  // another device won
        if (e2) return CycleFailed(*e2);
        AdoptKeyring(put, attempt);
      });
      return;
    }
    if (err) return CycleFailed(*err);
    AdoptKeyring(blob, attempt);
  });
}

void VaultEngine::Impl::AdoptKeyring(const VersionedBlob& blob, int attempt) {
  auto epoch = KeyringEpoch(blob.envelope);
  auto ark = epoch ? account->Ark(*epoch) : std::nullopt;
  if (!epoch || !ark) {
    // Sealed under an epoch this device never had (two rotations without a re-seal in between, §4.2).
    keys_missing = true;
    busy = false;
    state = "error";
    message = "Vault keys missing on this device: the Vault keyring was sealed under a key this device doesn't have.";
    return NotifyStatus();
  }
  auto opened = OpenKeyring(blob.envelope, *ark, acct.account_id, blob.version);
  veyra::crypto::Wipe(*ark);
  if (!opened) {
    keys_missing = true;
    busy = false;
    state = "error";
    message = "The Vault keyring on the server failed its integrity check.";
    IntegrityError("keyring");
    return NotifyStatus();
  }
  if (*epoch < acct.epoch) {
    // The account key was rotated and nobody re-sealed the keyring yet: add a generation and re-seal (§4.2).
    auto new_ark = account->Ark(acct.epoch);
    if (!new_ark) {
      keys_missing = true;
      busy = false;
      state = "error";
      return NotifyStatus();
    }
    Keyring k = *opened;
    AddGeneration(k, acct.epoch, ServerNow());
    const Bytes envelope = SealKeyring(k, *new_ark, acct.epoch, acct.account_id, blob.version + 1);
    veyra::crypto::Wipe(*new_ark);
    std::weak_ptr<bool> a = alive;
    api->PutKeyring(blob.version, envelope, [this, a, attempt](const ApiError* e2, VersionedBlob put) {
      auto l = a.lock();
      if (!l || !*l) return;
      if (e2 && e2->status == 409 && attempt < 3) return StepKeyring(attempt + 1);
      if (e2) return CycleFailed(*e2);
      AdoptKeyring(put, attempt);
    });
    return;
  }
  const bool new_gens = !keyring || keyring->gens.size() != opened->gens.size();
  keyring = std::move(*opened);
  keyring_version = blob.version;
  keyring_epoch = *epoch;
  keys_missing = false;
  store->Put("keyring_env", sync::B64(blob.envelope));
  store->Put("keyring_version", std::to_string(blob.version));
  if (new_gens && !integrity_ids.empty()) {
    // Metas sealed under a generation we did not know yet: read everything again.
    integrity_ids.clear();
    store->Put("vault_cursor", "0");
    store->Put("stash_cursor", "0");
  }
  StepPrefs();
}

void VaultEngine::Impl::OnArkRotated(const Bytes& prev_ark, uint32_t prev_epoch, const Bytes& new_ark,
                                     uint32_t new_epoch, std::function<void(bool ok)> done) {
  if (!api) return done(true);
  RotateKeyring(std::make_shared<Bytes>(prev_ark), prev_epoch, std::make_shared<Bytes>(new_ark), new_epoch, 0,
                std::move(done));
}

void VaultEngine::Impl::RotateKeyring(std::shared_ptr<Bytes> prev, uint32_t prev_epoch, std::shared_ptr<Bytes> next,
                                      uint32_t new_epoch, int attempt, std::function<void(bool ok)> done) {
  const std::string account_id = account->Info().account_id;
  std::weak_ptr<bool> a = alive;
  api->GetKeyring([this, a, prev, prev_epoch, next, new_epoch, attempt, account_id, done](const ApiError* err,
                                                                                          VersionedBlob blob) {
    auto l = a.lock();
    if (!l || !*l) return done(false);
    if (err && (err->status == 404 || err->status == 503)) return done(true);  // never used / no Vault
    if (err) return done(false);
    auto epoch = KeyringEpoch(blob.envelope);
    if (!epoch) return done(false);
    if (*epoch >= new_epoch) return done(true);    // already re-sealed (idempotent)
    if (*epoch != prev_epoch) return done(false);  // cannot be opened here (§4.2)
    auto k = OpenKeyring(blob.envelope, *prev, account_id, blob.version);
    if (!k) return done(false);
    AddGeneration(*k, new_epoch, ServerNow());
    const Bytes envelope = SealKeyring(*k, *next, new_epoch, account_id, blob.version + 1);
    api->PutKeyring(blob.version, envelope, [this, a, prev, prev_epoch, next, new_epoch, attempt, done](
                                                const ApiError* e2, VersionedBlob) {
      auto l2 = a.lock();
      if (!l2 || !*l2) return done(false);
      if (e2 && e2->status == 409 && attempt < 3) {
        return RotateKeyring(prev, prev_epoch, next, new_epoch, attempt + 1, done);
      }
      if (e2) return done(false);
      keyring_version = 0;  // read again at the next cycle (with the new ARK)
      Kick();
      done(true);
    });
  });
}

// ---------------------------------------------------------------- prefs

void VaultEngine::Impl::StepPrefs() {
  if (prefs_version == info.prefs_version || !keyring) {
    return StepVault(std::stoull(store->Get("vault_cursor").value_or("0")), false, 0, 0);
  }
  std::weak_ptr<bool> a = alive;
  api->GetPrefs([this, a](const ApiError* err, VersionedBlob blob) {
    auto l = a.lock();
    if (!l || !*l) return;
    if (err && err->status != 404) return CycleFailed(*err);
    if (!err) {
      if (auto p = OpenPrefs(blob.envelope, *keyring, acct.account_id, blob.version)) {
        prefs = *p;
        prefs_version = blob.version;
        store->Put("prefs_env", sync::B64(blob.envelope));
        store->Put("prefs_version", std::to_string(blob.version));
        NotifyChanged({}, true);
      } else {
        IntegrityError("prefs");
      }
    }
    StepVault(std::stoull(store->Get("vault_cursor").value_or("0")), false, 0, 0);
  });
}

// ---------------------------------------------------------------- feeds

std::optional<IndexedNode> VaultEngine::Impl::Decrypt(const WireNode& w, bool count_errors) {
  if (!keyring) return std::nullopt;
  auto m = OpenNodeMeta(w.meta, *keyring, {acct.account_id, w.node_id, w.parent_id, w.version, w.folder});
  bool ok = m.has_value();
  if (ok) {
    // §4.3: the meta must agree with what the server says about the node.
    if (m->kind == NodeKind::kFile) {
      ok = m->content.content_id == w.content_id && !w.content_id.empty();
    } else if (m->kind == NodeKind::kNote) {
      ok = m->note_content.content_id == w.content_id;
    } else {
      ok = w.content_id.empty();
    }
    ok = ok && m->thumb.content.content_id == w.thumb_id;
    ok = ok && NameProblem(m->name).empty();
  }
  if (!ok) {
    if (count_errors) IntegrityError(w.node_id);
    return std::nullopt;
  }
  IndexedNode n;
  n.wire = w;
  n.meta = std::move(*m);
  integrity_ids.erase(w.node_id);
  return n;
}

std::optional<IndexedStash> VaultEngine::Impl::DecryptStash(const WireStashItem& w, bool count_errors) {
  if (!keyring) return std::nullopt;
  auto m = OpenStashMeta(w.meta, *keyring, {acct.account_id, w.item_id, w.version});
  bool ok = m.has_value();
  if (ok) {
    ok = m->content.content_id == w.content_id && m->thumb.content.content_id == w.thumb_id;
    if (m->kind == StashKind::kImage || m->kind == StashKind::kFile) ok = ok && !w.content_id.empty();
  }
  if (!ok) {
    if (count_errors) IntegrityError("s:" + w.item_id);
    return std::nullopt;
  }
  IndexedStash s;
  s.wire = w;
  s.meta = std::move(*m);
  return s;
}

std::optional<NodeMeta> VaultEngine::Impl::FullMeta(const IndexedNode& n) const {
  if (!keyring || n.wire.meta.empty()) return std::nullopt;
  return OpenNodeMeta(n.wire.meta, *keyring,
                      {acct.account_id, n.wire.node_id, n.wire.parent_id, n.wire.version, n.wire.folder});
}

std::optional<StashMeta> VaultEngine::Impl::FullStashMeta(const IndexedStash& s) const {
  if (!keyring || s.wire.meta.empty()) return std::nullopt;
  return OpenStashMeta(s.wire.meta, *keyring, {acct.account_id, s.wire.item_id, s.wire.version});
}

void VaultEngine::Impl::IntegrityError(const std::string& id) {
  if (integrity_ids.insert(id).second) {
    NotifyNotice("integrity", "1 item failed its integrity check and is hidden.", {});
  }
}

void VaultEngine::Impl::ApplyServerNodes(std::vector<IndexedNode> upserts, const std::vector<std::string>& removed,
                                         uint64_t cursor) {
  std::vector<std::string> ids;
  for (const IndexedNode& n : upserts) {
    // Rollback per node (§7.4): a lower version than one seen before.
    if (n.wire.version < store->MaxVersionSeen(n.wire.node_id)) rollback = true;
    ids.push_back(n.wire.node_id);
  }
  for (const std::string& id : removed) ids.push_back(id);
  store->ApplyNodes(upserts, removed, cursor);
  for (const std::string& id : ids) RebuildOverlay(id);
  if (!ids.empty()) {
    if (ids.size() > 200) ids.clear();
    NotifyChanged(ids, true);
  }
}

void VaultEngine::Impl::StepVault(uint64_t since, bool full, uint64_t purged, int restarts) {
  if (!keyring) return CycleFailed({200, "keys", "The Vault keyring is not available.", 0});
  std::weak_ptr<bool> a = alive;
  if (full && since == 0 && purged == 0) store->BeginFullRead();
  api->Changes(since, kPage, purged, [this, a, since, full, purged, restarts](const ApiError* err, Page<WireNode> p) {
    auto l = a.lock();
    if (!l || !*l) return;
    if (err && err->status == 410) {
      if (restarts > 3) return CycleFailed(*err);
      store->BeginFullRead();  // mark-and-sweep: what the full read does not return goes (§8.1)
      return StepVault(0, true, 0, restarts + 1);
    }
    if (err) return CycleFailed(*err);
    std::vector<IndexedNode> upserts;
    std::vector<std::string> removed;
    for (const WireNode& w : p.items) {
      if (w.deleted) {
        removed.push_back(w.node_id);
        continue;
      }
      if (auto n = Decrypt(w)) upserts.push_back(std::move(*n));
    }
    if (full && !p.more) {
      ApplyServerNodes(std::move(upserts), removed, 0);
      store->FinishFullRead(p.next_since ? p.next_since : p.head_seq);
      NotifyChanged({}, true);
    } else {
      ApplyServerNodes(std::move(upserts), removed, p.next_since ? p.next_since : since);
    }
    if (p.head_seq > std::stoull(store->Get("max_vault_seq").value_or("0"))) {
      store->Put("max_vault_seq", std::to_string(p.head_seq));
    }
    if (p.more) return StepVault(p.next_since, full, full ? (purged ? purged : p.purged_seq) : 0, restarts);
    StepStash(std::stoull(store->Get("stash_cursor").value_or("0")), false, 0, 0);
  });
}

void VaultEngine::Impl::StepStash(uint64_t since, bool full, uint64_t purged, int restarts) {
  std::weak_ptr<bool> a = alive;
  if (full && since == 0 && purged == 0) store->BeginStashFullRead();
  api->StashChanges(since, kPage, purged, [this, a, since, full, purged, restarts](const ApiError* err,
                                                                                   Page<WireStashItem> p) {
    auto l = a.lock();
    if (!l || !*l) return;
    if (err && err->status == 410) {
      if (restarts > 3) return CycleFailed(*err);
      store->BeginStashFullRead();
      return StepStash(0, true, 0, restarts + 1);
    }
    if (err) return CycleFailed(*err);
    if (p.ttl_seconds) {
      ttl_seconds = p.ttl_seconds;
      store->Put("stash_ttl", std::to_string(ttl_seconds));
    }
    if (p.now_ms) clock_offset_ms = p.now_ms - Now();
    std::vector<IndexedStash> upserts;
    std::vector<std::string> removed;
    for (const WireStashItem& w : p.items) {
      if (w.deleted) {
        removed.push_back(w.item_id);
        continue;
      }
      if (auto s = DecryptStash(w)) upserts.push_back(std::move(*s));
    }
    const uint64_t cursor = p.next_since ? p.next_since : since;
    store->ApplyStash(upserts, removed, full ? 0 : cursor);
    if (full && !p.more) store->FinishStashFullRead(p.next_since ? p.next_since : p.head_seq);
    if (p.head_seq > std::stoull(store->Get("max_stash_seq").value_or("0"))) {
      store->Put("max_stash_seq", std::to_string(p.head_seq));
    }
    if (!upserts.empty() || !removed.empty() || full) {
      RebuildStashOverlay();
      NotifyStash();
    }
    if (p.more) return StepStash(p.next_since, full, full ? (purged ? purged : p.purged_seq) : 0, restarts);
    StepOutbox();
  });
}

void VaultEngine::Impl::StepOutbox() {
  if (!CanWrite()) return CycleDone();
  std::vector<Intent> others;
  for (const Intent& in : store->Intents()) {
    if (!IsNodeKind(in.kind) && !skip_this_cycle.count(in.seq)) others.push_back(in);
  }
  std::weak_ptr<bool> a = alive;
  FlushOther(std::move(others), 0, [this, a] {
    auto l = a.lock();
    if (!l || !*l) return;
    FlushNodes([this, a] {
      auto l2 = a.lock();
      if (!l2 || !*l2) return;
      CycleDone();
    });
  });
}

// ================================================================ events

void VaultEngine::Impl::OpenStream() {
  if (!syncing || shut_down || unavailable) return;
  const int gen = ++stream_generation;
  std::weak_ptr<bool> a = alive;
  account->Token([this, a, gen](const std::string& err_code, const std::string& token) {
    auto l = a.lock();
    if (!l || !*l || gen != stream_generation) return;
    if (!err_code.empty()) return OnStreamEnd(gen);
    sse = sync::SseParser();
    stream = api->OpenEvents(
        [this, a, gen](int status) {
          auto l2 = a.lock();
          if (!l2 || !*l2 || gen != stream_generation) return;
          if (status == 200) {
            connected = true;
            stream_backoff_ms = 0;
            stream_last_data_ms = Now();
            NotifyStatus();
            StreamWatchdog(gen);
          }
        },
        [this, a, gen](std::string_view chunk) {
          auto l2 = a.lock();
          if (!l2 || !*l2 || gen != stream_generation) return;
          OnStreamData(chunk);
        },
        [this, a, gen] {
          auto l2 = a.lock();
          if (!l2 || !*l2) return;
          OnStreamEnd(gen);
        },
        token);
  });
}

void VaultEngine::Impl::CloseStream() {
  ++stream_generation;
  stream.reset();
  if (connected) {
    connected = false;
    if (!shut_down) NotifyStatus();
  }
}

void VaultEngine::Impl::OnStreamData(std::string_view chunk) {
  stream_last_data_ms = Now();
  bool keepalive = false;
  for (const sync::SseEvent& ev : sse.Feed(chunk, &keepalive)) {
    auto v = update::json::Parse(ev.data);
    auto num = [&](const char* key) -> uint64_t {
      if (!v || !v->is_object()) return 0;
      const update::json::Value* f = v->Find(key);
      return f && f->integer && *f->integer > 0 ? static_cast<uint64_t>(*f->integer) : 0;
    };
    if (ev.name == "hello") {
      const uint64_t vs = num("vault"), ss = num("stash");
      const bool behind = vs > std::stoull(store->Get("vault_cursor").value_or("0")) ||
                          ss > std::stoull(store->Get("stash_cursor").value_or("0")) ||
                          num("keyring") != keyring_version || num("prefs") != prefs_version;
      if (behind || !store->Intents().empty()) Kick();
    } else if (ev.name == "vault") {
      if (num("seq") > std::stoull(store->Get("vault_cursor").value_or("0"))) Kick();
    } else if (ev.name == "stash") {
      if (const uint64_t ttl = num("ttl_seconds"); ttl && ttl != ttl_seconds) {
        ttl_seconds = static_cast<uint32_t>(ttl);
        store->Put("stash_ttl", std::to_string(ttl_seconds));
        NotifyStash();
      }
      if (num("seq") > std::stoull(store->Get("stash_cursor").value_or("0"))) Kick();
    } else if (ev.name == "keyring") {
      if (num("version") != keyring_version) {
        info.keyring_version = num("version");
        Kick();
      }
    } else if (ev.name == "prefs") {
      if (num("version") != prefs_version) Kick();
    } else if (ev.name == "revoked") {
      CloseStream();  // the sync engine handles the revocation (AccountLink observer)
      return;
    }
  }
}

void VaultEngine::Impl::OnStreamEnd(int generation) {
  if (generation != stream_generation) return;
  stream.reset();
  const bool was = connected;
  connected = false;
  if (was) NotifyStatus();
  if (!syncing || shut_down) return;
  stream_backoff_ms = std::min(60000, std::max(1000, stream_backoff_ms * 2));
  const int gen = stream_generation;
  std::weak_ptr<bool> a = alive;
  env->PostDelayed(stream_backoff_ms, [this, a, gen] {
    auto l = a.lock();
    if (!l || !*l || gen != stream_generation) return;
    OpenStream();
  });
  SchedulePoll();
}

void VaultEngine::Impl::StreamWatchdog(int generation) {
  std::weak_ptr<bool> a = alive;
  env->PostDelayed(kStreamSilenceMs, [this, a, generation] {
    auto l = a.lock();
    if (!l || !*l || generation != stream_generation || !stream) return;
    if (Now() - stream_last_data_ms >= kStreamSilenceMs) {
      stream.reset();
      return OnStreamEnd(generation);
    }
    StreamWatchdog(generation);
  });
}

void VaultEngine::Impl::SchedulePoll() {
  if (poll_scheduled) return;
  poll_scheduled = true;
  std::weak_ptr<bool> a = alive;
  env->PostDelayed(kPollMs, [this, a] {
    auto l = a.lock();
    if (!l || !*l) return;
    poll_scheduled = false;
    if (connected || !syncing) return;
    Kick();  // Info carries both seqs (§8.2 polling fallback)
    SchedulePoll();
  });
}

// ================================================================ status and notifications

VaultStatus VaultEngine::Impl::Status() const {
  VaultStatus s;
  s.state = state;
  s.message = message;
  s.server_host = HostOf(acct.server);
  s.connected = connected;
  s.last_sync_ms = last_sync_ms;
  s.pending_ops = static_cast<int>(store ? store->Intents().size() : 0);
  if (tm) tm->Counts(&s.transfers_running, &s.transfers_queued, &s.transfers_failed);
  if (have_info) s.usage = info.usage;
  s.trash_count = store ? static_cast<int>(store->TrashCount()) : 0;
  int stash = 0;
  int64_t now = ServerNow();
  if (store) {
    for (const IndexedStash& it : store->StashItems()) {
      if (stash_hidden.count(it.wire.item_id) || stash_clear_pending) continue;
      if (it.wire.created_at_ms + static_cast<int64_t>(ttl_seconds) * 1000 <= now) continue;
      ++stash;
    }
  }
  s.stash_count = stash + static_cast<int>(stash_overlay.size());
  s.stash_ttl_seconds = ttl_seconds;
  s.storage_full = storage_full;
  s.rollback_warning = rollback;
  s.integrity_errors = static_cast<int>(integrity_ids.size());
  s.server_clock_offset_ms = clock_offset_ms;
  return s;
}

void VaultEngine::Impl::NotifyStatus() {
  if (shut_down) return;
  const int64_t now = Now();
  if (now - status_last_ms < kStatusMinMs) {
    if (status_scheduled) return;
    status_scheduled = true;
    std::weak_ptr<bool> a = alive;
    env->PostDelayed(kStatusMinMs - (now - status_last_ms), [this, a] {
      auto l = a.lock();
      if (!l || !*l) return;
      status_scheduled = false;
      NotifyStatus();
    });
    return;
  }
  status_last_ms = now;
  const VaultStatus s = Status();
  auto copy = observers;
  for (Observer* o : copy) {
    if (observers.count(o)) o->OnVaultStatus(s);
  }
}

void VaultEngine::Impl::NotifyChanged(const std::vector<std::string>& ids, bool remote) {
  if (shut_down) return;
  const uint64_t seq = std::stoull(store->Get("vault_cursor").value_or("0"));
  auto copy = observers;
  for (Observer* o : copy) {
    if (observers.count(o)) o->OnVaultChanged(seq, ids, remote);
  }
}

void VaultEngine::Impl::NotifyNotice(const std::string& kind, const std::string& msg, std::vector<std::string> ids) {
  if (shut_down) return;
  Notice n{kind, msg, std::move(ids)};
  auto copy = observers;
  for (Observer* o : copy) {
    if (observers.count(o)) o->OnNotice(n);
  }
}

void VaultEngine::Impl::NotifyStash() {
  if (shut_down || !store) return;
  int64_t now_ms = 0;
  const std::vector<StashView> items = self->StashList(&now_ms);
  int64_t next = 0;
  for (const StashView& v : items) {
    if (v.expires_ms && (next == 0 || v.expires_ms < next)) next = v.expires_ms;
  }
  auto copy = observers;
  for (Observer* o : copy) {
    if (observers.count(o)) o->OnStashChanged(static_cast<int>(items.size()), next, ttl_seconds);
  }
}

void VaultEngine::Impl::NotifyTransfer(const TransferView& v) {
  if (shut_down) return;
  const bool final_state = v.state == TransferState::kDone || v.state == TransferState::kFailed ||
                           v.state == TransferState::kCancelled;
  const int64_t now = Now();
  transfer_pending[v.id] = v;
  if (final_state || now - transfer_last_ms[v.id] >= kTransferMinMs) {
    transfer_last_ms[v.id] = now;
    FlushTransfers();
    return;
  }
  if (transfer_flush_scheduled) return;
  transfer_flush_scheduled = true;
  std::weak_ptr<bool> a = alive;
  env->PostDelayed(kTransferMinMs, [this, a] {
    auto l = a.lock();
    if (!l || !*l) return;
    transfer_flush_scheduled = false;
    const int64_t t = Now();
    for (auto& [id, view] : transfer_pending) transfer_last_ms[id] = t;
    FlushTransfers();
  });
}

void VaultEngine::Impl::FlushTransfers() {
  if (transfer_pending.empty()) return;
  std::vector<TransferView> changed;
  for (auto& [id, v] : transfer_pending) changed.push_back(v);
  transfer_pending.clear();
  auto copy = observers;
  for (Observer* o : copy) {
    if (observers.count(o)) o->OnTransfers(changed, {});
  }
}

// ================================================================ views

std::optional<IndexedNode> VaultEngine::Impl::Look(const std::string& id) const {
  if (id.empty() || overlay_gone.count(id) || integrity_ids.count(id)) return std::nullopt;
  auto it = overlay.find(id);
  if (it != overlay.end()) return it->second;
  return store->Node(id);
}

std::vector<IndexedNode> VaultEngine::Impl::ChildrenView(const std::string& parent_id) const {
  std::vector<IndexedNode> out;
  for (const std::string& id : store->Children(parent_id)) {
    if (overlay_gone.count(id) || integrity_ids.count(id)) continue;
    auto ov = overlay.find(id);
    if (ov != overlay.end()) {
      if (ov->second.wire.parent_id == parent_id) out.push_back(ov->second);
      continue;
    }
    if (auto n = store->Node(id)) out.push_back(std::move(*n));
  }
  for (const auto& [id, n] : overlay) {
    if (n.wire.parent_id != parent_id) continue;
    if (auto s = store->Node(id); s && s->wire.parent_id == parent_id) continue;  // added above
    out.push_back(n);
  }
  return out;
}

bool VaultEngine::Impl::InTrashView(const std::string& id) const {
  std::string cur = id;
  for (int depth = 0; !cur.empty() && depth < kMaxDepth + 2; ++depth) {
    auto n = Look(cur);
    if (!n) return false;
    if (n->wire.trashed_at_ms) return true;
    cur = n->wire.parent_id;
  }
  return false;
}

bool VaultEngine::Impl::NameUsedView(const std::string& parent_id, const std::string& name,
                                     const std::string& except) const {
  const std::string fold = Fold(name).value_or(name);
  for (const IndexedNode& n : ChildrenView(parent_id)) {
    if (n.wire.node_id == except || n.wire.trashed_at_ms) continue;
    if (Fold(n.meta.name).value_or(n.meta.name) == fold) return true;
  }
  return false;
}

std::string VaultEngine::Impl::FreeName(const std::string& parent_id, const std::string& name,
                                        const std::string& except, int first) const {
  if (first <= 1 && !NameUsedView(parent_id, name, except)) return name;
  for (int k = std::max(2, first); k <= 99; ++k) {
    const std::string candidate = NumberedName(name, k);
    if (!NameUsedView(parent_id, candidate, except)) return candidate;
  }
  return NumberedName(name, 100 + static_cast<int>(Now() % 900));
}

DeviceRef VaultEngine::Impl::Named(const DeviceRef& d) const {
  DeviceRef out = d;
  auto it = device_names.find(d.device_id);
  if (it != device_names.end() && !it->second.empty()) out.device_name = it->second;
  return out;
}

bool VaultEngine::Impl::IsPending(const std::string& id) const {
  for (const Intent& in : store->Intents()) {
    if (in.node_id == id) return true;
  }
  return false;
}

std::string VaultEngine::Impl::ViewerUrl(const IndexedNode& n) const {
  if (n.meta.kind != NodeKind::kFile || n.wire.version == 0) return {};
  if (!ViewableInTab(n.meta.mime, nullptr)) return {};
  return "veyra://vault-file/n/" + n.wire.node_id + "/" + std::to_string(n.wire.version) + "/" +
         PercentEncode(n.meta.name);
}

ItemView VaultEngine::Impl::View(const IndexedNode& n, bool with_size) const {
  ItemView v;
  v.id = n.wire.node_id;
  v.parent_id = n.wire.parent_id;
  v.kind = n.meta.kind;
  v.name = n.meta.name;
  v.ext = n.meta.kind == NodeKind::kFile ? Extension(n.meta.name) : std::string();
  v.mime = n.meta.mime;
  v.category = n.category.empty() ? CategoryFor(n.meta.kind, n.meta.mime, n.meta.name) : n.category;
  if (n.meta.kind == NodeKind::kFolder) {
    std::vector<IndexedNode> kids = ChildrenView(n.wire.node_id);
    uint32_t live = 0;
    for (const IndexedNode& k : kids) live += k.wire.trashed_at_ms ? 0 : 1;
    v.child_count = live;
    if (with_size) v.size = store->SubtreeSize(n.wire.node_id);
  } else if (n.meta.kind == NodeKind::kNote) {
    v.size = n.meta.note_content.empty() ? n.meta.note_text.size() : n.meta.note_content.plain_size;
  } else {
    v.size = n.meta.size;
  }
  v.created_ms = n.meta.created_ms;
  v.modified_ms = n.meta.modified_ms;
  v.file_mtime_ms = n.meta.file_mtime_ms;
  v.tags = n.meta.tags;
  for (const Pin& p : prefs.pins) {
    if (p.kind == Pin::Kind::kFolder && p.node_id == n.wire.node_id) v.pinned = true;
  }
  if (!n.meta.thumb.content.empty() && n.wire.version) {
    v.thumb_url = "veyra://vault-file/t/" + n.wire.node_id + "/" + std::to_string(n.wire.version);
  }
  v.file_url = ViewerUrl(n);
  v.viewable = !v.file_url.empty() || n.meta.kind == NodeKind::kLink;
  v.link_url = n.meta.link_url;
  if (n.meta.kind == NodeKind::kNote) v.note_preview = FirstChars(n.meta.note_text, 200);
  v.state = n.wire.damaged ? ItemState::kDamaged : IsPending(n.wire.node_id) ? ItemState::kPending : ItemState::kSynced;
  v.trashed_ms = n.wire.trashed_at_ms;
  v.purge_ms = n.wire.purge_at_ms;
  if (v.trashed_ms && !v.purge_ms) v.purge_ms = v.trashed_ms + 30LL * 86400 * 1000;
  v.added_by = Named(n.meta.added_by);
  v.changed_by = Named(n.meta.changed_by);
  v.server_modified_ms = n.wire.modified_at_ms;
  v.version = n.wire.version;
  v.versions = n.wire.versions;
  v.stored_bytes = n.wire.stored_bytes;
  return v;
}

StashView VaultEngine::Impl::StashViewOf(const IndexedStash& s) const {
  StashView v;
  const StashMeta& m = s.meta;
  v.id = s.wire.item_id;
  v.kind = m.kind;
  v.text = m.text;
  v.url = m.url;
  v.name = m.name;
  v.mime = m.mime;
  v.size = m.kind == StashKind::kText ? m.text.size() : m.size;
  v.created_ms = s.wire.created_at_ms ? s.wire.created_at_ms : ServerNow();
  v.expires_ms = v.created_ms + static_cast<int64_t>(ttl_seconds) * 1000;
  v.device = Named(m.added_by);
  if (v.device.device_id.empty()) v.device.device_id = s.wire.created_by;
  v.from_this_device = v.device.device_id == acct.device_id;
  switch (m.kind) {
    case StashKind::kText: {
      const size_t nl = m.text.find('\n');
      v.title = FirstChars(nl == std::string::npos ? m.text : m.text.substr(0, nl), 120);
      break;
    }
    case StashKind::kLink: v.title = m.title.empty() ? HostOf(m.url) : m.title; break;
    default: v.title = m.name; break;
  }
  if (s.wire.version && !m.thumb.content.empty()) v.thumb_url = "veyra://vault-file/ts/" + s.wire.item_id;
  if (s.wire.version && !m.content.empty() && ViewableInTab(m.mime, nullptr)) {
    v.file_url = "veyra://vault-file/s/" + s.wire.item_id + "/" + PercentEncode(m.name);
  }
  v.viewable = !v.file_url.empty() || m.kind == StashKind::kLink;
  v.state = s.wire.version ? StashView::State::kReady : StashView::State::kPending;
  return v;
}

// ================================================================ VaultEngine (public, read side)

VaultEngine::VaultEngine(sync::Env* env, sync::Transport* transport, AccountLink* account, FileIo* files,
                         EngineConfig config)
    : impl_(std::make_unique<Impl>(this)) {
  impl_->env = env;
  impl_->transport = transport;
  impl_->account = account;
  impl_->files = files;
  impl_->config = std::move(config);
}

VaultEngine::~VaultEngine() { impl_->Shutdown(); }

void VaultEngine::Start() { impl_->Start(); }
void VaultEngine::Shutdown() { impl_->Shutdown(); }
void VaultEngine::AddObserver(Observer* o) { impl_->observers.insert(o); }
void VaultEngine::RemoveObserver(Observer* o) { impl_->observers.erase(o); }
RotationHook* VaultEngine::rotation_hook() { return impl_.get(); }
VaultStatus VaultEngine::Status() const { return impl_->Status(); }
VaultStore* VaultEngine::store_for_testing() { return impl_->store.get(); }
int64_t VaultEngine::ServerNowMs() const { return impl_->ServerNow(); }
std::string VaultEngine::DeviceId() const { return impl_->acct.device_id; }

std::string VaultEngine::DeviceName(const std::string& device_id) const {
  auto it = impl_->device_names.find(device_id);
  return it == impl_->device_names.end() ? std::string() : it->second;
}

void VaultEngine::SyncNow() {
  if (!impl_->started) return;
  impl_->retry_delay_ms = 0;
  if (impl_->tm) impl_->tm->Kick();
  impl_->Kick();
}

VaultEngine::HomeView VaultEngine::Home() const {
  HomeView h;
  h.pinned = Collections();
  h.recent = Recent(12, {});
  h.tags = Tags(20);
  int64_t now = 0;
  std::vector<StashView> s = StashList(&now);
  if (s.size() > 5) s.resize(5);
  h.stash = std::move(s);
  return h;
}

std::vector<ItemView> VaultEngine::List(const ListQuery& q, uint32_t* total, std::vector<ItemView>* path) const {
  std::vector<IndexedNode> nodes;
  if (q.trash && !q.folder_id.empty()) {
    // A folder inside the Trash, read-only: everything in it.
    nodes = impl_->ChildrenView(q.folder_id);
  } else if (q.trash) {
    uint32_t t = 0;
    ListQuery all = q;
    all.offset = 0;
    all.limit = 1000000;
    for (IndexedNode& n : impl_->store->List(all, &t)) {
      if (impl_->overlay.count(n.wire.node_id) || impl_->overlay_gone.count(n.wire.node_id) ||
          impl_->integrity_ids.count(n.wire.node_id)) {
        continue;
      }
      nodes.push_back(std::move(n));
    }
    for (const auto& [id, n] : impl_->overlay) {
      if (n.wire.trashed_at_ms) nodes.push_back(n);
    }
  } else {
    for (IndexedNode& n : impl_->ChildrenView(q.folder_id)) {
      if (!n.wire.trashed_at_ms) nodes.push_back(std::move(n));
    }
  }
  SortForList(nodes, q.sort, q.descending);
  if (total) *total = static_cast<uint32_t>(nodes.size());
  std::vector<ItemView> out;
  for (size_t i = q.offset; i < nodes.size() && out.size() < q.limit; ++i) out.push_back(impl_->View(nodes[i], true));
  if (path && !q.folder_id.empty()) {
    std::vector<ItemView> crumbs;
    std::string cur = q.folder_id;
    for (int depth = 0; !cur.empty() && depth < kMaxDepth + 2; ++depth) {
      auto n = impl_->Look(cur);
      if (!n) break;
      crumbs.push_back(impl_->View(*n, false));
      cur = n->wire.parent_id;
    }
    std::reverse(crumbs.begin(), crumbs.end());
    *path = std::move(crumbs);
  }
  return out;
}

std::vector<ItemView> VaultEngine::Search(const SearchQuery& q, uint32_t* total) const {
  SearchQuery wide = q;
  wide.limit = 20000;
  uint32_t t = 0;
  std::vector<IndexedNode> hits;
  for (IndexedNode& n : impl_->store->Search(wide, &t)) {
    if (impl_->overlay.count(n.wire.node_id) || impl_->overlay_gone.count(n.wire.node_id) ||
        impl_->integrity_ids.count(n.wire.node_id)) {
      continue;
    }
    hits.push_back(std::move(n));
  }
  // Pending nodes the index does not hold in this form yet.
  std::vector<IndexedNode> pending;
  for (const auto& [id, n] : impl_->overlay) {
    IndexedNode c = n;
    if (c.category.empty()) c.category = CategoryFor(c.meta.kind, c.meta.mime, c.meta.name);
    if (!MatchesQuery(c, q)) continue;
    if (!q.include_trash && impl_->InTrashView(id)) continue;
    if (!q.within_folder.empty()) {
      bool within = false;
      std::string cur = c.wire.parent_id;
      for (int d = 0; !cur.empty() && d < kMaxDepth + 2 && !within; ++d) {
        within = cur == q.within_folder;
        auto p = impl_->Look(cur);
        cur = p ? p->wire.parent_id : std::string();
      }
      if (!within) continue;
    }
    pending.push_back(std::move(c));
  }
  hits.insert(hits.begin(), pending.begin(), pending.end());
  if (total) *total = static_cast<uint32_t>(hits.size());
  std::vector<ItemView> out;
  for (size_t i = 0; i < hits.size() && out.size() < q.limit; ++i) out.push_back(impl_->View(hits[i], false));
  return out;
}

std::vector<ItemView> VaultEngine::Recent(uint32_t limit, const std::vector<Category>& categories) const {
  std::vector<ItemView> out;
  for (const IndexedNode& n : impl_->store->Recent(limit + 50, categories)) {
    if (impl_->overlay_gone.count(n.wire.node_id) || impl_->integrity_ids.count(n.wire.node_id)) continue;
    auto v = impl_->Look(n.wire.node_id);
    if (!v || impl_->InTrashView(n.wire.node_id)) continue;
    out.push_back(impl_->View(*v, false));
    if (out.size() >= limit) break;
  }
  return out;
}

std::vector<TagCount> VaultEngine::Tags(uint32_t limit) const { return impl_->store->Tags(limit); }

std::vector<Collection> VaultEngine::Collections() const {
  std::vector<Collection> out;
  for (const Pin& p : impl_->prefs.pins) {
    Collection c;
    c.pin = p;
    if (p.kind == Pin::Kind::kFolder) {
      auto n = impl_->Look(p.node_id);
      if (!n || impl_->InTrashView(p.node_id)) {
        c.missing = true;
        c.title = "Missing folder";
      } else {
        c.title = n->meta.name;
        std::vector<IndexedNode> kids = impl_->ChildrenView(p.node_id);
        for (const IndexedNode& k : kids) {
          if (k.wire.trashed_at_ms) continue;
          ++c.count;
          if (!k.meta.thumb.content.empty() && c.cover_thumbs.size() < 4 && k.wire.version) {
            c.cover_thumbs.push_back("veyra://vault-file/t/" + k.wire.node_id + "/" + std::to_string(k.wire.version));
          }
        }
        c.size = impl_->store->SubtreeSize(p.node_id);
      }
    } else {
      c.title = "#" + p.tag;
      SearchQuery q;
      q.tags = {p.tag};
      q.limit = 100000;
      uint32_t total = 0;
      for (const IndexedNode& n : impl_->store->Search(q, &total)) {
        ++c.count;
        c.size += n.meta.size;
        if (!n.meta.thumb.content.empty() && c.cover_thumbs.size() < 4) {
          c.cover_thumbs.push_back("veyra://vault-file/t/" + n.wire.node_id + "/" + std::to_string(n.wire.version));
        }
      }
    }
    out.push_back(std::move(c));
  }
  return out;
}

std::vector<ItemView> VaultEngine::Folders(const std::string& parent_id) const {
  std::vector<IndexedNode> nodes;
  for (IndexedNode& n : impl_->ChildrenView(parent_id)) {
    if (n.wire.folder && !n.wire.trashed_at_ms) nodes.push_back(std::move(n));
  }
  SortForList(nodes, SortKey::kName, false);
  std::vector<ItemView> out;
  for (const IndexedNode& n : nodes) out.push_back(impl_->View(n, false));
  return out;
}

bool VaultEngine::Get(const std::string& id, Properties* out) const {
  auto n = impl_->Look(id);
  if (!n) return false;
  out->item = impl_->View(*n, true);
  out->path.clear();
  std::string cur = n->wire.parent_id;
  for (int depth = 0; !cur.empty() && depth < kMaxDepth + 2; ++depth) {
    auto p = impl_->Look(cur);
    if (!p) break;
    out->path.push_back(impl_->View(*p, false));
    cur = p->wire.parent_id;
  }
  std::reverse(out->path.begin(), out->path.end());
  out->added_ms = n->meta.created_ms;
  out->modified_ms = n->meta.modified_ms;
  out->file_mtime_ms = n->meta.file_mtime_ms;
  out->server_modified_ms = n->wire.modified_at_ms;
  out->added_by = impl_->Named(n->meta.added_by);
  out->changed_by = impl_->Named(n->meta.changed_by);
  out->changed_by_server_device = n->wire.modified_by;
  out->stored_bytes = n->wire.stored_bytes;
  const Bytes& h = !n->meta.content_hash.empty() ? n->meta.content_hash : n->meta.content.content_hash;
  out->content_hash_hex = h.empty() ? std::string() : sync::Hex(h).substr(0, 16);
  out->verified = impl_->store->Get("verified:" + id).value_or("") == std::to_string(n->wire.version);
  return true;
}

std::vector<StashView> VaultEngine::StashList(int64_t* now_ms) const {
  const int64_t now = impl_->ServerNow();
  if (now_ms) *now_ms = now;
  std::vector<StashView> out;
  // Uploads to the Stash from this device (others see them once committed).
  if (impl_->tm) {
    for (const TransferView& t : impl_->tm->List()) {
      if (t.direction != TransferDirection::kUp || t.area != Area::kStash) continue;
      if (t.state == TransferState::kDone || t.state == TransferState::kCancelled) continue;
      UploadSource src;
      UploadTarget tgt;
      if (impl_->tm->UploadInfo(t.id, &src, &tgt) && tgt.is_thumbnail_for) continue;
      StashView v;
      v.id = t.id;
      v.transfer_id = t.id;
      v.kind = src.mime.rfind("image/", 0) == 0 ? StashKind::kImage : StashKind::kFile;
      v.title = v.name = t.name;
      v.mime = src.mime;
      v.size = t.size;
      v.created_ms = now;
      v.device = impl_->Me();
      v.from_this_device = true;
      v.state = t.state == TransferState::kFailed ? StashView::State::kFailed : StashView::State::kUploading;
      v.progress = t.size ? static_cast<double>(t.done) / static_cast<double>(t.size) : 0;
      out.push_back(std::move(v));
    }
  }
  for (const auto& [id, s] : impl_->stash_overlay) out.push_back(impl_->StashViewOf(s));
  if (!impl_->stash_clear_pending) {
    for (const IndexedStash& s : impl_->store->StashItems()) {
      if (impl_->stash_hidden.count(s.wire.item_id) || impl_->integrity_ids.count("s:" + s.wire.item_id)) continue;
      StashView v = impl_->StashViewOf(s);
      if (v.expires_ms <= now) continue;  // hidden until the server confirms the expiry (§9)
      out.push_back(std::move(v));
    }
  }
  std::stable_sort(out.begin(), out.end(), [](const StashView& a, const StashView& b) {
    return a.created_ms > b.created_ms;
  });
  return out;
}

uint32_t VaultEngine::StashTtl() const { return impl_->ttl_seconds; }

int VaultEngine::StashWouldDelete(uint32_t ttl_seconds) const {
  const int64_t now = impl_->ServerNow();
  int n = 0;
  for (const IndexedStash& s : impl_->store->StashItems()) {
    if (impl_->stash_hidden.count(s.wire.item_id)) continue;
    if (s.wire.created_at_ms + static_cast<int64_t>(ttl_seconds) * 1000 <= now) ++n;
  }
  return n;
}

std::vector<TransferView> VaultEngine::Transfers() const {
  return impl_->tm ? impl_->tm->List() : std::vector<TransferView>{};
}

std::string VaultEngine::SavedPath(const std::string& transfer_id) const {
  return impl_->tm ? impl_->tm->SavedPath(transfer_id) : std::string();
}

void VaultEngine::CancelTransfer(const std::string& id) {
  if (impl_->tm) impl_->tm->Cancel(id);
}

void VaultEngine::RetryTransfer(const std::string& id) {
  if (impl_->tm) impl_->tm->Retry(id);
}

void VaultEngine::SetCacheLimit(uint64_t bytes) {
  impl_->config.cache_limit_bytes = bytes;
  if (impl_->store) impl_->store->Put("cache_limit", std::to_string(bytes));
  if (impl_->tm) impl_->tm->SetCacheLimit(bytes);
}

uint64_t VaultEngine::CacheLimit() const { return impl_->config.cache_limit_bytes; }
bool VaultEngine::MeteredLargeWait() const { return impl_->config.metered_large_wait; }

uint64_t VaultEngine::CacheBytes() const { return impl_->tm ? impl_->tm->CacheBytes() : 0; }

void VaultEngine::ClearCache() {
  if (impl_->tm) impl_->tm->ClearCache();
}

void VaultEngine::SetMeteredLargeWait(bool wait) {
  impl_->config.metered_large_wait = wait;
  if (impl_->store) impl_->store->Put("metered_large", wait ? "wait" : "allow");
  if (impl_->tm) impl_->tm->SetMeteredLargeWait(wait);
}

VaultEngine::Diagnostics VaultEngine::Diag() const {
  Diagnostics d;
  impl_->store->ForEachNode([&](const IndexedNode& n) {
    ++d.nodes;
    switch (n.meta.kind) {
      case NodeKind::kFolder: ++d.folders; break;
      case NodeKind::kFile: ++d.files; break;
      case NodeKind::kNote: ++d.notes; break;
      case NodeKind::kLink: ++d.links; break;
      default: break;
    }
    if (n.wire.trashed_at_ms) ++d.trash;
  });
  d.stash = static_cast<int>(impl_->store->StashItems().size());
  d.pending_ops = static_cast<int>(impl_->store->Intents().size());
  d.transfers = static_cast<int>(Transfers().size());
  d.integrity_errors = static_cast<int>(impl_->integrity_ids.size());
  d.cache_bytes = CacheBytes();
  d.vault_seq = std::stoull(impl_->store->Get("vault_cursor").value_or("0"));
  d.stash_seq = std::stoull(impl_->store->Get("stash_cursor").value_or("0"));
  d.keyring_gen = impl_->keyring ? impl_->keyring->current_gen : 0;
  d.rollback_warning = impl_->rollback;
  return d;
}

void VaultEngine::OnAccountChanged() { impl_->OnAccountChanged(); }

void VaultEngine::OnDevicesChanged() {
  impl_->device_names = impl_->account->DeviceNames();
  impl_->NotifyChanged({}, true);
}

void VaultEngine::OnMeteredChanged() {
  if (impl_->tm) impl_->tm->OnNetworkChanged(impl_->state != "offline", impl_->account->Metered(),
                                             impl_->account->MeteredPauseAll());
}

void VaultEngine::OnTransferChanged(const TransferView& view) {
  impl_->NotifyTransfer(view);
  if (view.direction == TransferDirection::kDown && view.state == TransferState::kDone && impl_->store) {
    // "Verified" in Properties: downloaded here and the content hash matched (§12.1).
    const std::string tag = impl_->store->Get("dl:" + view.id).value_or("");
    const size_t colon = tag.find(':');
    if (colon != std::string::npos) impl_->store->Put("verified:" + tag.substr(0, colon), tag.substr(colon + 1));
  }
  if (view.error == "source_changed" && view.state == TransferState::kRunning) {
    impl_->NotifyNotice("source_changed", "The file changed while uploading; starting over.", {view.id});
  }
  if (view.area == Area::kStash) impl_->NotifyStash();
  if (view.state == TransferState::kDone || view.state == TransferState::kFailed) impl_->NotifyStatus();
}

void VaultEngine::OnUploadCommitted(const std::string& transfer_id, const ContentRef& content,
                                    const CommitResult& result) {
  impl_->OnUploadCommitted(transfer_id, content, result);
}

bool VaultEngine::BuildAttach(const std::string& transfer_id, const ContentRef& content, NodeOp* node,
                              CreateStashItem* stash_item) {
  return impl_->BuildAttach(transfer_id, content, node, stash_item);
}

}  // namespace veyra::vault
