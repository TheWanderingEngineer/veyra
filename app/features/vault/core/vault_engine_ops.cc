// VaultEngine, part 2: the write side. Every user action becomes an intent in the outbox of index.db before the
// view shows it (§7.3); the outbox is applied with compare-and-swap writes, rebased on conflicts, "keep both" for
// names and for content / note edits that lose a race. Uploads attach their node / stash item in the commit; a
// failed attach becomes a "create_file" intent that reuses the committed content (no second upload).

#include <algorithm>
#include <ctime>

#include "app/features/sync/core/protocol_crypto.h"
#include "app/features/vault/core/chunk_layout.h"
#include "app/features/vault/core/name_rules.h"
#include "app/features/vault/core/vault_crypto.h"
#include "app/features/vault/core/vault_engine.h"
#include "app/features/vault/core/vault_engine_internal.h"
#include "app/services/crypto/crypto.h"

namespace veyra::vault {

namespace {

constexpr uint64_t kMaxSliceUpload = 2ull << 30;  // bridge slice path: 2 GiB
constexpr size_t kMaxNoteBytes = 4u << 20;
constexpr size_t kMaxCopyNodes = 10000;
constexpr int kMaxConflicts = 5;
constexpr char kLocalFkLabel[] = "veyra-vault/v1/local-intent-fk";

Failure F(int code, const char* reason, const std::string& message) { return {code, reason, message}; }

std::string ToB64(const Bytes& b) { return sync::B64(b); }
Bytes FromB64(const std::string& s) { return sync::FromB64(s).value_or(Bytes{}); }

Bytes TextHash(const std::string& s) { return sync::Blake2b(sync::ToBytes(s), {}, 32); }

// The device-local key (keystore item vault.local) that seals the file keys kept in intents. nullopt while the OS
// keystore refuses the read (kError): the intent waits, it is never dropped for it. Not found: an empty key (that
// intent's key is gone for good, handled as before).
std::optional<Bytes> ReadLocalKey(sync::Env* env) {
  veyra::crypto::KeystoreItem k = env->KeyRead(kLocalKeyName);
  if (k.error()) return std::nullopt;
  if (!k.ok()) return Bytes{};
  return std::move(k.value);
}

// Deterministic 16-byte IDs: retries after a lost answer reuse them (idempotent creates, §6.4).
Bytes Derive16(std::string_view label, std::string_view from) {
  Bytes msg = sync::ToBytes(label);
  sync::Append(msg, sync::ToBytes(from));
  return sync::Blake2b(msg, {}, 16);
}

int UtcOffsetMinutes(int64_t ms) {
  const std::time_t t = static_cast<std::time_t>(ms / 1000);
  std::tm local{}, utc{};
#if defined(_WIN32)
  localtime_s(&local, &t);
  gmtime_s(&utc, &t);
#else
  localtime_r(&t, &local);
  gmtime_r(&t, &utc);
#endif
  int diff = (local.tm_hour - utc.tm_hour) * 60 + (local.tm_min - utc.tm_min);
  const int day = local.tm_yday - utc.tm_yday;
  if (day == 1 || day < -1) diff += 24 * 60;
  if (day == -1 || day > 1) diff -= 24 * 60;
  return diff;
}

bool IsWebUrl(const std::string& url) {
  if (url.size() > kMaxLinkUrlBytes) return false;
  const bool scheme = url.rfind("http://", 0) == 0 || url.rfind("https://", 0) == 0;
  if (!scheme) return false;
  for (unsigned char c : url) {
    if (c <= 0x20 || c == 0x7f) return false;
  }
  return url.size() > 8;
}

std::string HostOf(const std::string& url) {
  std::string s = url;
  const size_t scheme = s.find("://");
  if (scheme != std::string::npos) s = s.substr(scheme + 3);
  const size_t end = s.find_first_of(":/?#");
  s = end == std::string::npos ? s : s.substr(0, end);
  const size_t at = s.rfind('@');
  return at == std::string::npos ? s : s.substr(at + 1);
}

std::string Trimmed(const std::string& s) {
  size_t a = 0, b = s.size();
  while (a < b && (s[a] == ' ' || s[a] == '\n' || s[a] == '\r' || s[a] == '\t')) ++a;
  while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\n' || s[b - 1] == '\r' || s[b - 1] == '\t')) --b;
  return s.substr(a, b - a);
}

std::vector<std::string> ApplyTagSets(std::vector<std::string> tags, const std::vector<std::string>& add,
                                      const std::vector<std::string>& remove) {
  std::vector<std::string> out;
  for (const std::string& t : tags) {
    const std::string f = Fold(t).value_or(t);
    bool drop = false;
    for (const std::string& r : remove) drop = drop || Fold(r).value_or(r) == f;
    if (!drop) out.push_back(t);
  }
  for (const std::string& a : add) out.push_back(a);
  return NormalizeTags(out);
}

std::string ContentJson(jsonu::Obj& o, const ContentRef& c, const std::string& sealed_fk) {
  o.S("cid", c.content_id).S("fk", sealed_fk).U("plain", c.plain_size).U("cipher", c.cipher_size)
      .S("manifest", ToB64(c.manifest_hash)).S("hash", ToB64(c.content_hash)).S("cmime", c.mime);
  return o.Str();
}

}  // namespace

// ================================================================ intents

Intent VaultEngine::Impl::NewIntent(const std::string& kind, const std::string& node_id, const std::string& args,
                                    uint64_t base_version) {
  Intent i;
  i.op_id = NewOpId();
  i.node_id = node_id;
  i.kind = kind;
  i.args_json = args;
  i.base_version = base_version;
  i.created_ms = ServerNow();
  return i;
}

void VaultEngine::Impl::Enqueue(Intent intent) {
  const std::string id = intent.node_id;
  const std::string kind = intent.kind;
  store->AddIntent(intent);
  if (IsNodeKind(kind)) {
    RebuildOverlay(id);
    NotifyChanged({id}, false);
  } else if (kind == kEmptyTrash || kind == kStashToVault) {
    RebuildAllOverlays();
    RebuildStashOverlay();
    NotifyChanged({}, false);
    NotifyStash();
  } else if (kind == kPrefs) {
    NotifyChanged({}, false);
  } else {
    RebuildStashOverlay();
    NotifyStash();
  }
  NotifyStatus();
  // Typing in quick succession (renames, note autosave) goes out as one batch.
  std::weak_ptr<bool> a = alive;
  env->PostDelayed(config.debounce_ms, [this, a] {
    auto l = a.lock();
    if (!l || !*l) return;
    Kick();
  });
}

std::vector<Intent> VaultEngine::Impl::IntentsFor(const std::string& node_id) const {
  std::vector<Intent> out;
  for (const Intent& i : store->Intents()) {
    if (i.node_id == node_id && IsNodeKind(i.kind)) out.push_back(i);
  }
  return out;
}

bool VaultEngine::Impl::ApplyLocal(std::optional<IndexedNode>* n, const std::vector<Intent>& intents) const {
  for (const Intent& in : intents) {
    std::string json, blob;
    jsonu::Unpack(in.args_json, &json, &blob);
    auto a = jsonu::Parse(json);
    if (!a) continue;
    if (IsCreateKind(in.kind)) {
      if (*n && (*n)->wire.version) continue;  // created on the server already
      IndexedNode c;
      c.wire.node_id = in.node_id;
      c.wire.parent_id = jsonu::GetS(*a, "parent");
      c.wire.created_at_ms = c.wire.modified_at_ms = in.created_ms;
      c.meta.created_ms = c.meta.modified_ms = in.created_ms;
      c.meta.added_by = c.meta.changed_by = Me();
      c.meta.name = jsonu::GetS(*a, "name");
      if (in.kind == kCreateFolder) {
        c.wire.folder = true;
        c.meta.kind = NodeKind::kFolder;
      } else if (in.kind == kCreateNote) {
        c.meta.kind = NodeKind::kNote;
        c.meta.note_text = blob;
        c.meta.note_monospace = jsonu::GetB(*a, "mono");
      } else if (in.kind == kCreateLink) {
        c.meta.kind = NodeKind::kLink;
        c.meta.link_url = jsonu::GetS(*a, "url");
        c.meta.link_title = jsonu::GetS(*a, "title");
      } else if (in.kind == kCreateFile) {
        c.meta.kind = NodeKind::kFile;
        c.meta.mime = jsonu::GetS(*a, "mime");
        c.meta.size = static_cast<uint64_t>(jsonu::GetI(*a, "plain"));
        c.meta.content.content_id = jsonu::GetS(*a, "cid");
        c.wire.content_id = c.meta.content.content_id;
      } else {  // copy
        auto src = Look(jsonu::GetS(*a, "source"));
        if (!src) return false;
        const std::string name = c.meta.name;
        c.meta = src->meta;
        c.meta.name = name;
        c.meta.created_ms = c.meta.modified_ms = in.created_ms;
        c.meta.added_by = c.meta.changed_by = Me();
        c.wire.folder = src->wire.folder;
        c.wire.content_id = src->wire.content_id;
        c.wire.thumb_id = src->wire.thumb_id;
      }
      *n = std::move(c);
      continue;
    }
    if (!*n) continue;
    IndexedNode& x = **n;
    if (in.kind == kRename) {
      x.meta.name = jsonu::GetS(*a, "name");
    } else if (in.kind == kMove) {
      x.wire.parent_id = jsonu::GetS(*a, "parent");
      if (const std::string name = jsonu::GetS(*a, "name"); !name.empty()) x.meta.name = name;
    } else if (in.kind == kTags) {
      x.meta.tags = ApplyTagSets(x.meta.tags, jsonu::GetA(*a, "add"), jsonu::GetA(*a, "remove"));
    } else if (in.kind == kNoteText) {
      if (const std::string t = jsonu::GetS(*a, "title"); !t.empty()) x.meta.name = t;
      x.meta.note_text = blob;
      x.meta.note_content = {};
      x.meta.note_monospace = jsonu::GetB(*a, "mono");
      x.meta.modified_ms = in.created_ms;
    } else if (in.kind == kTrash) {
      if (!x.wire.trashed_at_ms) {
        x.wire.trashed_at_ms = in.created_ms;
        x.wire.purge_at_ms = in.created_ms + 30LL * 86400 * 1000;
      }
    } else if (in.kind == kRestore) {
      x.wire.trashed_at_ms = x.wire.purge_at_ms = 0;
      if (jsonu::GetB(*a, "to_root")) x.wire.parent_id.clear();
      if (const std::string name = jsonu::GetS(*a, "name"); !name.empty()) x.meta.name = name;
    } else if (in.kind == kPurge) {
      n->reset();
      return false;
    }
  }
  return n->has_value();
}

void VaultEngine::Impl::RebuildOverlay(const std::string& node_id) {
  if (!store) return;
  const std::vector<Intent> intents = IntentsFor(node_id);
  if (intents.empty()) {
    overlay.erase(node_id);
    overlay_gone.erase(node_id);
    return;
  }
  std::optional<IndexedNode> n = store->Node(node_id);
  if (ApplyLocal(&n, intents) && n) {
    n->category = CategoryFor(n->meta.kind, n->meta.mime, n->meta.name);
    n->name_fold = Fold(n->meta.name).value_or(n->meta.name);
    n->pending = true;
    overlay[node_id] = std::move(*n);
    overlay_gone.erase(node_id);
  } else {
    overlay.erase(node_id);
    overlay_gone.insert(node_id);
  }
}

void VaultEngine::Impl::RebuildAllOverlays() {
  overlay.clear();
  overlay_gone.clear();
  std::set<std::string> ids;
  bool empty_trash = false;
  for (const Intent& in : store->Intents()) {
    if (IsNodeKind(in.kind)) ids.insert(in.node_id);
    if (in.kind == kEmptyTrash) empty_trash = true;
  }
  for (const std::string& id : ids) RebuildOverlay(id);
  if (empty_trash) {
    ListQuery q;
    q.trash = true;
    q.limit = 1000000;
    uint32_t total = 0;
    for (const IndexedNode& n : store->List(q, &total)) {
      overlay.erase(n.wire.node_id);
      overlay_gone.insert(n.wire.node_id);
    }
  }
}

void VaultEngine::Impl::RebuildStashOverlay() {
  if (!store) return;
  stash_overlay.clear();
  stash_hidden.clear();
  stash_clear_pending = false;
  // Synthetic vault nodes of pending "Move to Vault" (they live in |overlay| until applied).
  for (auto it = overlay.begin(); it != overlay.end();) {
    if (it->second.wire.version == 0 && it->second.meta.source == "stash" && IntentsFor(it->first).empty()) {
      it = overlay.erase(it);
    } else {
      ++it;
    }
  }
  for (const Intent& in : store->Intents()) {
    std::string json, blob;
    jsonu::Unpack(in.args_json, &json, &blob);
    auto a = jsonu::Parse(json);
    if (in.kind == kStashCreate && a) {
      IndexedStash s;
      s.wire.item_id = in.node_id;
      s.wire.created_at_ms = in.created_ms;
      s.meta.kind = jsonu::GetS(*a, "kind") == "link" ? StashKind::kLink : StashKind::kText;
      s.meta.text = blob;
      s.meta.url = jsonu::GetS(*a, "url");
      s.meta.title = jsonu::GetS(*a, "title");
      s.meta.created_ms = in.created_ms;
      s.meta.added_by = Me();
      s.pending = true;
      stash_overlay[in.node_id] = std::move(s);
    } else if (in.kind == kStashDelete) {
      stash_hidden.insert(in.node_id);
      stash_overlay.erase(in.node_id);
    } else if (in.kind == kStashClear) {
      stash_clear_pending = true;
      stash_overlay.clear();
    } else if (in.kind == kStashToVault && a) {
      stash_hidden.insert(in.node_id);
      auto item = store->StashItem(in.node_id);
      if (!item) continue;
      IndexedNode n;
      n.wire.node_id = jsonu::GetS(*a, "node");
      n.wire.parent_id = jsonu::GetS(*a, "folder");
      n.wire.created_at_ms = in.created_ms;
      const StashMeta& m = item->meta;
      n.meta.kind = m.kind == StashKind::kText ? NodeKind::kNote : m.kind == StashKind::kLink ? NodeKind::kLink
                                                                                              : NodeKind::kFile;
      n.meta.name = jsonu::GetS(*a, "name");
      n.meta.note_text = m.text;
      n.meta.link_url = m.url;
      n.meta.link_title = m.title;
      n.meta.mime = m.mime;
      n.meta.size = m.size;
      n.meta.source = "stash";
      n.meta.created_ms = n.meta.modified_ms = in.created_ms;
      n.meta.added_by = m.added_by;
      n.meta.changed_by = Me();
      n.category = CategoryFor(n.meta.kind, n.meta.mime, n.meta.name);
      n.pending = true;
      if (!n.wire.node_id.empty() && !store->Node(n.wire.node_id)) overlay[n.wire.node_id] = std::move(n);
    }
  }
}

void VaultEngine::Impl::DropIntents(const std::vector<int64_t>& seqs) {
  std::set<std::string> ids;
  const std::vector<Intent> all = store->Intents();
  for (int64_t s : seqs) {
    for (const Intent& in : all) {
      if (in.seq == s) ids.insert(in.node_id);
    }
    store->RemoveIntent(s);
  }
  for (const std::string& id : ids) RebuildOverlay(id);
}

std::optional<Bytes> VaultEngine::Impl::SealNode(const NodeMeta& m, const std::string& node_id,
                                                 const std::string& parent, uint64_t version, bool folder) const {
  if (!keyring) return std::nullopt;
  return SealNodeMeta(m, *keyring, {acct.account_id, node_id, parent, version, folder});
}

std::string VaultEngine::Impl::Tag(const std::string& parent, const std::string& name) const {
  if (!keyring) return {};
  return NameTag(keyring->tag_key, parent, name).value_or(std::string());
}

void VaultEngine::Impl::KeepBothNote(const Intent& in, const std::string& folder, const std::string& title) {
  std::string json, blob;
  jsonu::Unpack(in.args_json, &json, &blob);
  auto a = jsonu::Parse(json);
  std::string parent = folder;
  if (!parent.empty()) {
    auto p = Look(parent);
    if (!p || !p->wire.folder || InTrashView(parent)) parent.clear();
  }
  const int64_t now = Now();
  std::string name = ConflictName(title.empty() ? "Note" : title, acct.device_name, now, UtcOffsetMinutes(now));
  name = FreeName(parent, name, "", 1);
  jsonu::Obj o;
  o.S("parent", parent).S("name", name).B("mono", a ? jsonu::GetB(*a, "mono") : false);
  Intent c = NewIntent(kCreateNote, NewId(), jsonu::Pack(o.Str(), blob));
  Enqueue(c);
  NotifyNotice("conflict", "Edited on another device at the same time \xE2\x80\x94 both versions kept.", {in.node_id});
}

// ================================================================ the outbox

void VaultEngine::Impl::FlushOther(std::vector<Intent> others, size_t i, std::function<void()> done) {
  if (i >= others.size() || !syncing) return done();
  const Intent in = others[i];
  std::weak_ptr<bool> a = alive;
  SendOther(in, [this, a, others = std::move(others), i, done](bool) mutable {
    auto l = a.lock();
    if (!l || !*l) return;
    if (!busy) return;  // a network error ended the cycle
    FlushOther(std::move(others), i + 1, std::move(done));
  });
}

void VaultEngine::Impl::SendOther(const Intent& in, std::function<void(bool progressed)> done) {
  std::string json, blob;
  jsonu::Unpack(in.args_json, &json, &blob);
  auto a = jsonu::Parse(json).value_or(update::json::Value{});
  std::weak_ptr<bool> alive_w = alive;
  const int64_t seq = in.seq;
  auto finish = [this, seq](bool remove) {
    if (remove) store->RemoveIntent(seq);
    RebuildStashOverlay();
    NotifyStash();
    NotifyStatus();
  };
  auto failed = [this, done](const ApiError& e) {
    if (e.status == 0 || e.status >= 500 || e.status == 429) {
      CycleFailed(e);
      return;  // |done| not called: the cycle ends here
    }
    done(false);
  };

  if (in.kind == kStashCreate) {
    StashMeta m;
    m.kind = jsonu::GetS(a, "kind") == "link" ? StashKind::kLink : StashKind::kText;
    m.text = blob;
    m.url = jsonu::GetS(a, "url");
    m.title = jsonu::GetS(a, "title");
    m.created_ms = in.created_ms;
    m.added_by = Me();
    m.source = jsonu::GetS(a, "source");
    auto env_meta = SealStashMeta(m, *keyring, {acct.account_id, in.node_id, 1});
    if (!env_meta) {
      finish(true);
      NotifyNotice("error", "That text is too long for the Stash.");
      return done(true);
    }
    CreateStashItem c{in.op_id, in.node_id, *env_meta, "", ""};
    api->CreateStashItem(c, [this, alive_w, finish, failed, done](const ApiError* err, WireStashItem item) {
      auto l = alive_w.lock();
      if (!l || !*l) return;
      if (err) {
        if (err->status == 409) {  // item_exists: created already (the feed brings it)
          finish(true);
          return done(true);
        }
        if (err->status == 507 || err->status == 400) {
          finish(true);
          NotifyNotice("quota", err->status == 507 ? "The Stash is full." : "The Stash refused that item.");
          return done(true);
        }
        return failed(*err);
      }
      if (auto s = DecryptStash(item)) store->ApplyStash({*s}, {}, 0);
      finish(true);
      done(true);
    });
    return;
  }
  if (in.kind == kStashDelete) {
    api->DeleteStashItem(in.node_id, [this, alive_w, finish, failed, done, id = in.node_id](const ApiError* err) {
      auto l = alive_w.lock();
      if (!l || !*l) return;
      if (err && err->status != 404) return failed(*err);
      store->ApplyStash({}, {id}, 0);
      finish(true);
      done(true);
    });
    return;
  }
  if (in.kind == kStashClear) {
    api->ClearStash([this, alive_w, finish, failed, done](const ApiError* err) {
      auto l = alive_w.lock();
      if (!l || !*l) return;
      if (err) return failed(*err);
      std::vector<std::string> ids;
      for (const IndexedStash& s : store->StashItems()) ids.push_back(s.wire.item_id);
      store->ApplyStash({}, ids, 0);
      finish(true);
      done(true);
    });
    return;
  }
  if (in.kind == kStashThumb) {
    auto item = store->StashItem(in.node_id);
    auto full = item ? FullStashMeta(*item) : std::nullopt;
    if (!item || !full) {
      finish(true);
      return done(true);
    }
    const std::optional<Bytes> local = ReadLocalKey(env);
    if (!local) return done(false);  // the keystore refuses the local key now: the intent waits
    full->thumb.content.content_id = jsonu::GetS(a, "cid");
    full->thumb.content.file_key =
        OpenLocal(*local, FromB64(jsonu::GetS(a, "fk")), kLocalFkLabel).value_or(Bytes{});
    full->thumb.content.plain_size = static_cast<uint64_t>(jsonu::GetI(a, "plain"));
    full->thumb.content.chunk_size = kChunkSize;
    full->thumb.content.cipher_size = static_cast<uint64_t>(jsonu::GetI(a, "cipher"));
    full->thumb.content.manifest_hash = FromB64(jsonu::GetS(a, "manifest"));
    full->thumb.content.content_hash = FromB64(jsonu::GetS(a, "hash"));
    full->thumb.content.mime = "image/webp";
    full->thumb.width = static_cast<uint32_t>(jsonu::GetI(a, "w"));
    full->thumb.height = static_cast<uint32_t>(jsonu::GetI(a, "h"));
    auto env_meta = SealStashMeta(*full, *keyring, {acct.account_id, in.node_id, item->wire.version + 1});
    if (!env_meta || full->thumb.content.file_key.size() != kKeySize) {
      finish(true);
      return done(true);
    }
    api->UpdateStashThumb(in.node_id, in.op_id, item->wire.version, *env_meta, full->thumb.content.content_id,
                          [this, alive_w, finish, done](const ApiError* err, WireStashItem updated) {
                            auto l = alive_w.lock();
                            if (!l || !*l) return;
                            // Thumbnails are optional: any failure drops it (regenerated later).
                            if (!err) {
                              if (auto s = DecryptStash(updated)) store->ApplyStash({*s}, {}, 0);
                            }
                            finish(true);
                            done(true);
                          });
    return;
  }
  if (in.kind == kStashToVault) {
    auto item = store->StashItem(in.node_id);
    auto full = item ? FullStashMeta(*item) : std::nullopt;
    if (!item || !full) {
      finish(true);
      NotifyNotice("dropped", "Couldn't move the item to the Vault: it is no longer in the Stash.");
      return done(true);
    }
    std::string parent = jsonu::GetS(a, "folder");
    if (!parent.empty()) {
      auto p = store->Node(parent);
      if (!p || !p->wire.folder || store->InTrash(parent)) parent.clear();
    }
    NodeMeta m;
    switch (full->kind) {
      case StashKind::kText:
        m.kind = NodeKind::kNote;
        m.name = TitleFromText(full->text);
        m.note_text = full->text;
        break;
      case StashKind::kLink:
        m.kind = NodeKind::kLink;
        m.name = RepairName(full->title.empty() ? HostOf(full->url) : full->title, "Link");
        m.link_url = full->url;
        m.link_title = full->title;
        break;
      default:
        m.kind = NodeKind::kFile;
        m.name = RepairName(full->name, "File");
        m.mime = full->mime;
        m.size = full->size;
        m.content = full->content;  // the same FK: nothing is uploaded again (§9)
        m.thumb = full->thumb;
        m.content_hash = full->content_hash;
        break;
    }
    const std::string want = jsonu::GetS(a, "name");
    // Its own optimistic node holds the name already: only others count.
    m.name = FreeName(parent, want.empty() ? m.name : want, jsonu::GetS(a, "node"), 1);
    m.source = "stash";
    m.origin_url = full->origin_url;
    m.created_ms = in.created_ms;
    m.modified_ms = in.created_ms;
    m.added_by = full->added_by;
    m.changed_by = Me();
    const std::string node_id = jsonu::GetS(a, "node");
    auto envelope = SealNode(m, node_id, parent, 1, false);
    if (!envelope || !IsValidId(node_id)) {
      finish(true);
      return done(true);
    }
    NodeOp op;
    op.kind = NodeOp::Kind::kCreate;
    op.op_id = in.op_id;
    op.node_id = node_id;
    op.parent_id = parent;
    op.name_tag = Tag(parent, m.name);
    op.meta = *envelope;
    op.content_id = item->wire.content_id;
    op.thumb_id = item->wire.thumb_id;
    const std::string item_id = in.node_id;
    api->StashToVault(item_id, op, [this, alive_w, finish, failed, done, item_id, in, parent](const ApiError* err,
                                                                                             NodeOpResult r) {
      auto l = alive_w.lock();
      if (!l || !*l) return;
      if (err) {
        if (err->status == 404) {
          finish(true);
          NotifyNotice("dropped", "Couldn't move the item to the Vault: it is no longer in the Stash.");
          return done(true);
        }
        return failed(*err);
      }
      if (r.status == NodeOpResult::Status::kApplied) {
        if (auto n = Decrypt(r.node)) ApplyServerNodes({*n}, {}, 0);
        store->ApplyStash({}, {item_id}, 0);
        finish(true);
        NotifyChanged({r.node.node_id}, false);
        return done(true);
      }
      if (r.error == "name_taken") {
        // Another name next time (the overlay's name is free locally; the server knows one more).
        Intent next = in;
        ++next.conflicts;
        std::string json2, blob2;
        jsonu::Unpack(in.args_json, &json2, &blob2);
        auto a2 = jsonu::Parse(json2).value_or(update::json::Value{});
        auto item2 = store->StashItem(item_id);
        const std::string base = item2 ? (item2->meta.name.empty() ? std::string("Item") : item2->meta.name) : "Item";
        jsonu::Obj o;
        o.S("folder", jsonu::GetS(a2, "folder")).S("node", jsonu::GetS(a2, "node"))
            .S("name", FreeName(parent, base, "", 2 + next.conflicts));
        next.args_json = o.Str();
        if (next.conflicts >= kMaxConflicts) skip_this_cycle.insert(next.seq);
        store->UpdateIntent(next);
        finish(false);
        return done(true);
      }
      if (r.error.rfind("parent_", 0) == 0) {
        Intent next = in;
        std::string json2, blob2;
        jsonu::Unpack(in.args_json, &json2, &blob2);
        auto a2 = jsonu::Parse(json2).value_or(update::json::Value{});
        jsonu::Obj o;
        o.S("folder", "").S("node", jsonu::GetS(a2, "node")).S("name", jsonu::GetS(a2, "name"));
        next.args_json = o.Str();
        store->UpdateIntent(next);
        NotifyNotice("moved_to_root", "The folder was deleted, so the item went to the Vault's top level.");
        finish(false);
        return done(true);
      }
      finish(true);
      NotifyNotice("error", "Couldn't move the item to the Vault (" + r.error + ").");
      done(true);
    });
    return;
  }
  if (in.kind == kPrefs) {
    // Prefs are optimistic in memory; the PUT carries the whole object (CAS on its version).
    auto envelope = SealPrefs(prefs, *keyring, acct.account_id, prefs_version + 1);
    if (!envelope) {
      finish(true);
      return done(true);
    }
    api->PutPrefs(prefs_version, *envelope, [this, alive_w, finish, failed, done, seq](const ApiError* err,
                                                                                      VersionedBlob put) {
      auto l = alive_w.lock();
      if (!l || !*l) return;
      if (err && err->status == 409) {
        // Another device changed them: take theirs, apply our pending changes again, retry next round.
        api->GetPrefs([this, alive_w, done](const ApiError* e2, VersionedBlob blob) {
          auto l2 = alive_w.lock();
          if (!l2 || !*l2) return;
          if (!e2) {
            if (auto p = OpenPrefs(blob.envelope, *keyring, acct.account_id, blob.version)) {
              VaultPrefs merged = *p;
              for (const Pin& mine : prefs.pins) {
                bool has = false;
                for (const Pin& theirs : merged.pins) {
                  has = has || (theirs.kind == mine.kind && theirs.node_id == mine.node_id &&
                                Fold(theirs.tag).value_or(theirs.tag) == Fold(mine.tag).value_or(mine.tag));
                }
                if (!has) merged.pins.push_back(mine);
              }
              if (!prefs.move_to_vault_folder.empty()) merged.move_to_vault_folder = prefs.move_to_vault_folder;
              prefs = merged;
              prefs_version = blob.version;
            }
          }
          done(true);
        });
        return;
      }
      if (err) return failed(*err);
      prefs_version = put.version;
      store->Put("prefs_env", ToB64(put.envelope));
      store->Put("prefs_version", std::to_string(put.version));
      // Every pending prefs intent is covered by this PUT.
      for (const Intent& p : store->Intents()) {
        if (p.kind == kPrefs && p.seq <= seq) store->RemoveIntent(p.seq);
      }
      finish(false);
      done(true);
    });
    return;
  }
  if (in.kind == kEmptyTrash) {
    api->EmptyTrash([this, alive_w, finish, failed, done](const ApiError* err) {
      auto l = alive_w.lock();
      if (!l || !*l) return;
      if (err) return failed(*err);
      ListQuery q;
      q.trash = true;
      q.limit = 1000000;
      uint32_t total = 0;
      std::vector<std::string> gone;
      for (const IndexedNode& n : store->List(q, &total)) {
        gone.push_back(n.wire.node_id);
        for (const std::string& c : store->Subtree(n.wire.node_id, 1000000)) gone.push_back(c);
      }
      store->ApplyNodes({}, gone, 0);
      finish(true);
      RebuildAllOverlays();
      NotifyChanged({}, false);
      done(true);
    });
    return;
  }
  // Unknown kind (a newer build's intent): dropped.
  finish(true);
  done(true);
}

std::optional<VaultEngine::Impl::Built> VaultEngine::Impl::BuildNodeOp(const std::string& node_id,
                                                                        const std::vector<Intent>& all_intents) {
  std::vector<Intent> intents;
  for (const Intent& in : all_intents) {
    if (!skip_this_cycle.count(in.seq)) intents.push_back(in);
    else break;  // order per node: nothing after a backed-off intent
  }
  if (intents.empty()) return std::nullopt;
  std::optional<IndexedNode> base = store->Node(node_id);
  auto args_of = [](const Intent& in, std::string* blob) {
    std::string json;
    jsonu::Unpack(in.args_json, &json, blob);
    return jsonu::Parse(json).value_or(update::json::Value{});
  };
  auto parent_ready = [this](const std::string& p) {
    if (p.empty()) return true;
    auto n = store->Node(p);
    return n && n->wire.folder;
  };
  auto pending_create = [this](const std::string& p) {
    for (const Intent& in : store->Intents()) {
      if (in.node_id == p && IsCreateKind(in.kind)) return true;
    }
    return false;
  };
  Built b;
  // ---- create ----
  if (IsCreateKind(intents[0].kind)) {
    if (base) {  // applied earlier (answer lost): the rest are updates
      DropIntents({intents[0].seq});
      return std::nullopt;
    }
    const Intent& c = intents[0];
    std::string blob;
    auto a = args_of(c, &blob);
    NodeMeta m;
    std::string parent = jsonu::GetS(a, "parent");
    bool folder = false;
    std::string content_id, thumb_id;
    m.name = jsonu::GetS(a, "name");
    m.created_ms = m.modified_ms = c.created_ms;
    m.added_by = m.changed_by = Me();
    m.tags = jsonu::GetA(a, "tags");
    if (c.kind == kCreateFolder) {
      m.kind = NodeKind::kFolder;
      folder = true;
      m.source = jsonu::GetS(a, "source");
    } else if (c.kind == kCreateNote) {
      m.kind = NodeKind::kNote;
      m.note_text = blob;
      m.note_monospace = jsonu::GetB(a, "mono");
      m.source = "note";
    } else if (c.kind == kCreateLink) {
      m.kind = NodeKind::kLink;
      m.link_url = jsonu::GetS(a, "url");
      m.link_title = jsonu::GetS(a, "title");
      m.source = "link";
    } else if (c.kind == kCreateFile) {
      m.kind = NodeKind::kFile;
      m.mime = jsonu::GetS(a, "mime");
      m.size = static_cast<uint64_t>(jsonu::GetI(a, "plain"));
      m.file_mtime_ms = jsonu::GetI(a, "mtime");
      m.source = jsonu::GetS(a, "source");
      m.origin_url = jsonu::GetS(a, "origin");
      m.content.content_id = jsonu::GetS(a, "cid");
      const std::optional<Bytes> local = ReadLocalKey(env);
      if (!local) return std::nullopt;  // the keystore refuses the local key now: the intent waits
      m.content.file_key = OpenLocal(*local, FromB64(jsonu::GetS(a, "fk")), kLocalFkLabel).value_or(Bytes{});
      m.content.plain_size = m.size;
      m.content.chunk_size = kChunkSize;
      m.content.cipher_size = static_cast<uint64_t>(jsonu::GetI(a, "cipher"));
      m.content.manifest_hash = FromB64(jsonu::GetS(a, "manifest"));
      m.content.content_hash = FromB64(jsonu::GetS(a, "hash"));
      m.content.mime = m.mime;
      m.content_hash = m.content.content_hash;
      content_id = m.content.content_id;
      if (m.content.file_key.size() != kKeySize) {
        DropIntents({c.seq});
        NotifyNotice("error", "An upload could not be added: its key is missing on this device.");
        return std::nullopt;
      }
    } else {  // copy
      const std::string source = jsonu::GetS(a, "source");
      auto src = store->Node(source);
      if (!src) {
        if (pending_create(source)) return std::nullopt;  // its source is not on the server yet
        DropIntents({c.seq});
        NotifyNotice("dropped", "Couldn't copy an item: it was deleted meanwhile.");
        return std::nullopt;
      }
      auto full = FullMeta(*src);
      if (!full) {
        DropIntents({c.seq});
        return std::nullopt;
      }
      const std::string name = m.name;
      m = *full;
      m.name = name;
      m.source = "copy";
      m.created_ms = m.modified_ms = c.created_ms;
      m.added_by = m.changed_by = Me();
      folder = src->wire.folder;
      content_id = src->wire.content_id;
      thumb_id = src->wire.thumb_id;
    }
    b.seqs.push_back(c.seq);
    // Later edits of the not-yet-created node fold into the create (up to a trash / purge).
    for (size_t k = 1; k < intents.size(); ++k) {
      const Intent& in = intents[k];
      std::string blob2;
      auto a2 = args_of(in, &blob2);
      if (in.kind == kPurge) {
        // Created and deleted forever before it ever reached the server: nothing to send.
        std::vector<int64_t> seqs;
        for (const Intent& x : intents) seqs.push_back(x.seq);
        DropIntents(seqs);
        return std::nullopt;
      }
      if (in.kind == kTrash || in.kind == kRestore || in.kind == kThumb) break;
      if (in.kind == kRename) m.name = jsonu::GetS(a2, "name");
      if (in.kind == kMove) {
        parent = jsonu::GetS(a2, "parent");
        if (const std::string nm = jsonu::GetS(a2, "name"); !nm.empty()) m.name = nm;
      }
      if (in.kind == kTags) m.tags = ApplyTagSets(m.tags, jsonu::GetA(a2, "add"), jsonu::GetA(a2, "remove"));
      if (in.kind == kNoteText) {
        if (const std::string t = jsonu::GetS(a2, "title"); !t.empty()) m.name = t;
        m.note_text = blob2;
        m.note_monospace = jsonu::GetB(a2, "mono");
      }
      b.seqs.push_back(in.seq);
    }
    if (!parent_ready(parent)) {
      if (pending_create(parent)) return std::nullopt;  // the folder goes first (next round)
      parent.clear();
      NotifyNotice("moved_to_root", "The folder was deleted, so \xE2\x80\x9C" + m.name + "\xE2\x80\x9D went to the Vault's top level.");
    }
    m.tags = NormalizeTags(m.tags);
    auto envelope = SealNode(m, node_id, parent, 1, folder);
    if (!envelope) {
      DropIntents(b.seqs);
      NotifyNotice("error", "\xE2\x80\x9C" + m.name + "\xE2\x80\x9D is too large to store as a note.");
      return std::nullopt;
    }
    b.op.kind = NodeOp::Kind::kCreate;
    b.op.op_id = c.op_id;
    b.op.node_id = node_id;
    b.op.parent_id = parent;
    b.op.folder = folder;
    b.op.name_tag = Tag(parent, m.name);
    b.op.meta = *envelope;
    b.op.content_id = content_id;
    b.op.thumb_id = thumb_id;
    b.name = m.name;
    b.parent = parent;
    return b;
  }
  // ---- update / purge of a node the server knows ----
  if (!base) {
    if (pending_create(node_id)) return std::nullopt;
    // Purged meanwhile (or never seen here): note edits are kept as new notes, the rest is dropped (§7.3).
    std::vector<int64_t> seqs;
    for (const Intent& in : intents) {
      if (in.kind == kNoteText) {
        std::string blob;
        auto a = args_of(in, &blob);
        KeepBothNote(in, "", jsonu::GetS(a, "title"));
      }
      seqs.push_back(in.seq);
    }
    DropIntents(seqs);
    NotifyNotice("dropped", "An item you changed was deleted on another device.");
    return std::nullopt;
  }
  auto full = FullMeta(*base);
  if (!full) {
    std::vector<int64_t> seqs;
    for (const Intent& in : intents) seqs.push_back(in.seq);
    DropIntents(seqs);
    return std::nullopt;
  }
  NodeMeta m = *full;
  std::string parent = base->wire.parent_id;
  bool trashed = base->wire.trashed_at_ms != 0;
  std::string thumb_id = base->wire.thumb_id;
  bool user_change = false;
  std::vector<int64_t> drop;
  // The server's text: an edit based on another text lost a race (earlier edits of ours in this op do not count).
  const Bytes server_text = full->note_content.empty() ? TextHash(full->note_text) : full->note_content.content_hash;
  for (const Intent& in : intents) {
    std::string blob;
    auto a = args_of(in, &blob);
    if (in.kind == kPurge) {
      if (!b.seqs.empty()) break;  // the update first; the purge next round
      if (!trashed) {
        drop.push_back(in.seq);  // not_trashed: nothing to do
        continue;
      }
      b.op.kind = NodeOp::Kind::kPurge;
      b.op.op_id = in.op_id;
      b.op.node_id = node_id;
      b.op.expected_version = base->wire.version;
      b.seqs.push_back(in.seq);
      if (!drop.empty()) DropIntents(drop);
      return b;
    }
    if (in.kind == kRename) {
      m.name = jsonu::GetS(a, "name");
      user_change = true;
    } else if (in.kind == kMove) {
      const std::string target = jsonu::GetS(a, "parent");
      bool ok = true;
      if (!target.empty()) {
        if (!parent_ready(target)) {
          if (pending_create(target)) break;  // wait for the folder to exist
          ok = false;
        } else if (store->InTrash(target)) {
          ok = false;
        }
        // A folder never goes into itself or below itself.
        std::string cur = target;
        for (int d = 0; ok && !cur.empty() && d < kMaxDepth + 2; ++d) {
          if (cur == node_id) ok = false;
          auto p = store->Node(cur);
          cur = p ? p->wire.parent_id : std::string();
        }
      }
      if (!ok) {
        drop.push_back(in.seq);
        NotifyNotice("dropped", "Couldn't move \xE2\x80\x9C" + m.name + "\xE2\x80\x9D: the folder was deleted.", {node_id});
        continue;
      }
      parent = target;
      if (const std::string nm = jsonu::GetS(a, "name"); !nm.empty()) m.name = nm;
    } else if (in.kind == kTags) {
      m.tags = ApplyTagSets(m.tags, jsonu::GetA(a, "add"), jsonu::GetA(a, "remove"));
      user_change = true;
    } else if (in.kind == kNoteText) {
      const Bytes base_hash = FromB64(jsonu::GetS(a, "base_hash"));
      if (!base_hash.empty() && base_hash != server_text) {
        // Someone else changed the text since we read it: keep both (§7.3).
        KeepBothNote(in, parent, jsonu::GetS(a, "title").empty() ? m.name : jsonu::GetS(a, "title"));
        drop.push_back(in.seq);
        continue;
      }
      if (const std::string t = jsonu::GetS(a, "title"); !t.empty()) m.name = t;
      m.note_text = blob;
      m.note_content = {};
      m.note_monospace = jsonu::GetB(a, "mono");
      user_change = true;
    } else if (in.kind == kTrash) {
      trashed = true;
    } else if (in.kind == kRestore) {
      trashed = false;
      if (jsonu::GetB(a, "to_root")) parent.clear();
      if (const std::string nm = jsonu::GetS(a, "name"); !nm.empty()) m.name = nm;
    } else if (in.kind == kThumb) {
      const uint64_t for_version = static_cast<uint64_t>(jsonu::GetI(a, "for_version"));
      if (for_version && for_version != base->wire.version && in.conflicts > 0) {
        drop.push_back(in.seq);  // refetched once already: give up (§7.1 step 6)
        continue;
      }
      const std::optional<Bytes> local = ReadLocalKey(env);
      if (!local) break;  // the keystore refuses the local key now: this and later intents wait
      ContentRef t;
      t.content_id = jsonu::GetS(a, "cid");
      t.file_key = OpenLocal(*local, FromB64(jsonu::GetS(a, "fk")), kLocalFkLabel).value_or(Bytes{});
      t.plain_size = static_cast<uint64_t>(jsonu::GetI(a, "plain"));
      t.cipher_size = static_cast<uint64_t>(jsonu::GetI(a, "cipher"));
      t.manifest_hash = FromB64(jsonu::GetS(a, "manifest"));
      t.content_hash = FromB64(jsonu::GetS(a, "hash"));
      t.mime = "image/webp";
      if (t.file_key.size() != kKeySize || m.kind == NodeKind::kFolder) {
        drop.push_back(in.seq);
        continue;
      }
      m.thumb.content = t;
      m.thumb.width = static_cast<uint32_t>(jsonu::GetI(a, "w"));
      m.thumb.height = static_cast<uint32_t>(jsonu::GetI(a, "h"));
      thumb_id = t.content_id;
    }
    b.seqs.push_back(in.seq);
  }
  if (!drop.empty()) DropIntents(drop);
  if (b.seqs.empty()) return std::nullopt;
  if (user_change) m.modified_ms = ServerNow();
  m.changed_by = Me();
  m.tags = NormalizeTags(m.tags);
  auto envelope = SealNode(m, node_id, parent, base->wire.version + 1, base->wire.folder);
  if (!envelope) {
    DropIntents(b.seqs);
    NotifyNotice("error", "\xE2\x80\x9C" + m.name + "\xE2\x80\x9D could not be saved: too large.");
    return std::nullopt;
  }
  // The op ID names exactly the intents it carries, so a retry after a lost answer is recognised (§6.4) and a
  // later, larger set is a new op.
  std::string ids;
  for (const Intent& in : intents) {
    if (std::find(b.seqs.begin(), b.seqs.end(), in.seq) != b.seqs.end()) ids += sync::B64u(in.op_id);
  }
  b.op.kind = NodeOp::Kind::kUpdate;
  b.op.op_id = Derive16("veyra-vault/op/", ids);
  b.op.node_id = node_id;
  b.op.expected_version = base->wire.version;
  b.op.parent_id = parent;
  b.op.name_tag = Tag(parent, m.name);
  b.op.meta = *envelope;
  b.op.content_id = base->wire.content_id;
  b.op.thumb_id = thumb_id;
  b.op.trashed = trashed;
  b.name = m.name;
  b.parent = parent;
  return b;
}

void VaultEngine::Impl::FlushNodes(std::function<void()> done) {
  if (!syncing || !CanWrite() || ++outbox_rounds > 30) return done();
  // One op per node, in the order of each node's first intent (folders before what goes into them).
  std::vector<std::string> order;
  std::map<std::string, std::vector<Intent>> by_node;
  for (const Intent& in : store->Intents()) {
    if (!IsNodeKind(in.kind)) continue;
    if (!by_node.count(in.node_id)) order.push_back(in.node_id);
    by_node[in.node_id].push_back(in);
  }
  if (order.empty()) return done();
  auto built = std::make_shared<std::vector<Built>>();
  std::vector<NodeOp> ops;
  for (const std::string& id : order) {
    if (ops.size() >= static_cast<size_t>(kMaxBatchOps)) break;
    if (auto b = BuildNodeOp(id, by_node[id])) {
      ops.push_back(b->op);
      built->push_back(std::move(*b));
    }
  }
  if (ops.empty()) {
    NotifyChanged({}, false);
    return done();
  }
  std::weak_ptr<bool> a = alive;
  api->Batch(ops, [this, a, built, done](const ApiError* err, std::vector<NodeOpResult> results) {
    auto l = a.lock();
    if (!l || !*l) return;
    if (err) {
      if (err->status == 0 || err->status >= 500 || err->status == 429) return CycleFailed(*err);
      // A refused batch (400, 413): skip these intents this cycle.
      for (const Built& b : *built) {
        for (int64_t s : b.seqs) skip_this_cycle.insert(s);
      }
      return FlushNodes(done);
    }
    std::vector<std::string> changed;
    for (size_t i = 0; i < built->size() && i < results.size(); ++i) OnOpResult((*built)[i], results[i], &changed);
    if (!changed.empty()) NotifyChanged(changed.size() > 200 ? std::vector<std::string>{} : changed, false);
    NotifyStatus();
    FlushNodes(done);
  });
}

void VaultEngine::Impl::OnOpResult(const Built& b, const NodeOpResult& r, std::vector<std::string>* changed) {
  const std::string& id = b.op.node_id;
  changed->push_back(id);
  auto bump = [this, &b]() {
    for (const Intent& in : store->Intents()) {
      if (std::find(b.seqs.begin(), b.seqs.end(), in.seq) == b.seqs.end()) continue;
      Intent next = in;
      ++next.conflicts;
      ++next.attempts;
      if (next.conflicts >= kMaxConflicts) skip_this_cycle.insert(next.seq);
      store->UpdateIntent(next);
    }
  };
  if (r.status == NodeOpResult::Status::kApplied) {
    if (b.op.kind == NodeOp::Kind::kPurge || r.node.deleted) {
      std::vector<std::string> gone = store->Subtree(id, 1000000);
      gone.push_back(id);
      store->ApplyNodes({}, gone, 0);
    } else if (auto n = Decrypt(r.node)) {
      ApplyServerNodes({*n}, {}, 0);
    }
    DropIntents(b.seqs);
    return;
  }
  if (r.status == NodeOpResult::Status::kConflict) {
    if (r.error == "version_conflict" || r.error == "node_exists") {
      // Rebase: store their state; the next round re-applies our intents on top (§7.3).
      if (r.has_current) {
        if (auto n = Decrypt(r.current)) ApplyServerNodes({*n}, {}, 0);
      }
      bump();
      return;
    }
    if (r.error == "name_taken") {
      // Keep both: the first free "name (n)" (uploads, copies, moves; interactive renames were checked locally).
      int conflicts = 0;
      for (const Intent& in : store->Intents()) {
        if (in.seq == b.seqs.front()) conflicts = in.conflicts;
      }
      const std::string name = FreeName(b.parent, b.name, id, 2 + conflicts);
      bool renamed = false;
      for (const Intent& in : store->Intents()) {
        if (std::find(b.seqs.begin(), b.seqs.end(), in.seq) == b.seqs.end()) continue;
        if (IsCreateKind(in.kind) || in.kind == kRename || in.kind == kMove || in.kind == kRestore) {
          std::string json, blob;
          jsonu::Unpack(in.args_json, &json, &blob);
          // Rewrite the "name" member (all four kinds keep it at the top level).
          auto a = jsonu::Parse(json);
          if (!a) continue;
          jsonu::Obj o;
          for (const auto& [k, v] : a->object) {
            if (k == "name") continue;
            if (v.is_string()) o.S(k, v.string);
            else if (v.is_bool()) o.B(k, v.boolean);
            else if (v.type == update::json::Value::Type::kNumber) o.I(k, v.integer ? *v.integer : static_cast<int64_t>(v.number));
            else if (v.type == update::json::Value::Type::kArray) {
              std::vector<std::string> arr;
              for (const auto& e : v.array) arr.push_back(e.string);
              o.A(k, arr);
            }
          }
          o.S("name", name);
          Intent next = in;
          next.args_json = blob.empty() && in.args_json.find('\n') == std::string::npos ? o.Str()
                                                                                         : jsonu::Pack(o.Str(), blob);
          store->UpdateIntent(next);
          renamed = true;
        }
      }
      if (!renamed) {
        jsonu::Obj o;
        o.S("name", name);
        store->AddIntent(NewIntent(kRename, id, o.Str()));
      }
      bump();
      RebuildOverlay(id);
      NotifyNotice("renamed", "A file with that name already exists there, so it is called \xE2\x80\x9C" + name + "\xE2\x80\x9D.", {id});
      return;
    }
    bump();
    return;
  }
  // REJECTED
  const std::string& e = r.error;
  if (e.rfind("parent_", 0) == 0) {
    for (const Intent& in : store->Intents()) {
      if (std::find(b.seqs.begin(), b.seqs.end(), in.seq) == b.seqs.end()) continue;
      std::string json, blob;
      jsonu::Unpack(in.args_json, &json, &blob);
      auto a = jsonu::Parse(json);
      if (!a) continue;
      if (IsCreateKind(in.kind) || in.kind == kRestore) {
        // To the Vault's top level instead (§5.4, §7.1 step 4).
        jsonu::Obj o;
        for (const auto& [k, v] : a->object) {
          if (k == "parent" || k == "to_root") continue;
          if (v.is_string()) o.S(k, v.string);
          else if (v.is_bool()) o.B(k, v.boolean);
          else if (v.type == update::json::Value::Type::kNumber) o.I(k, v.integer ? *v.integer : 0);
          else if (v.type == update::json::Value::Type::kArray) {
            std::vector<std::string> arr;
            for (const auto& x : v.array) arr.push_back(x.string);
            o.A(k, arr);
          }
        }
        o.S("parent", "");
        if (in.kind == kRestore) o.B("to_root", true);
        Intent next = in;
        next.args_json = in.args_json.find('\n') == std::string::npos ? o.Str() : jsonu::Pack(o.Str(), blob);
        store->UpdateIntent(next);
      } else if (in.kind == kMove) {
        store->RemoveIntent(in.seq);
      }
    }
    RebuildOverlay(id);
    NotifyNotice("moved_to_root", "The folder was deleted, so \xE2\x80\x9C" + b.name + "\xE2\x80\x9D went to the Vault's top level.", {id});
    return;
  }
  if (e == "in_trash" || e == "not_found") {
    for (const Intent& in : store->Intents()) {
      if (std::find(b.seqs.begin(), b.seqs.end(), in.seq) == b.seqs.end()) continue;
      if (in.kind == kNoteText) {
        std::string json, blob;
        jsonu::Unpack(in.args_json, &json, &blob);
        auto a = jsonu::Parse(json).value_or(update::json::Value{});
        KeepBothNote(in, "", jsonu::GetS(a, "title"));
      }
    }
    DropIntents(b.seqs);
    if (e == "not_found") store->ApplyNodes({}, {id}, 0);
    NotifyNotice("dropped", "\xE2\x80\x9C" + b.name + "\xE2\x80\x9D was deleted or moved to the Trash on another device.", {id});
    return;
  }
  if (e == "not_trashed") {
    DropIntents(b.seqs);
    return;
  }
  if (e == "quota_exceeded" || e == "too_many_nodes" || e == "insufficient_storage") {
    storage_full = true;
    for (int64_t s : b.seqs) skip_this_cycle.insert(s);
    NotifyNotice("quota", "Server storage is full. Free space (empty the Trash) or raise the limit.");
    return;
  }
  DropIntents(b.seqs);
  if (e == "cycle" || e == "too_deep") {
    NotifyNotice("error", "Couldn't move \xE2\x80\x9C" + b.name + "\xE2\x80\x9D there.", {id});
  } else {
    NotifyNotice("error", "Couldn't save a change to \xE2\x80\x9C" + b.name + "\xE2\x80\x9D (" + e + ").", {id});
  }
}

// ================================================================ uploads: attach and commit

NodeMeta VaultEngine::Impl::FileMeta(const ContentRef& c, const UploadSource& src, const UploadTarget& tgt,
                                     const std::string& name) const {
  NodeMeta m;
  m.kind = NodeKind::kFile;
  m.name = name;
  m.mime = src.mime;
  m.size = c.plain_size;
  m.content = c;
  m.tags = NormalizeTags(tgt.tags);
  m.created_ms = m.modified_ms = ServerNow();
  m.file_mtime_ms = src.mtime_ms;
  m.source = src.source.empty() ? "upload" : src.source;
  m.origin_url = src.origin_url;
  m.added_by = m.changed_by = Me();
  m.content_hash = c.content_hash;
  return m;
}

bool VaultEngine::Impl::BuildAttach(const std::string& transfer_id, const ContentRef& content, NodeOp* node,
                                    CreateStashItem* item) {
  UploadSource src;
  UploadTarget tgt;
  if (!tm->UploadInfo(transfer_id, &src, &tgt) || !keyring) return false;
  if (tgt.is_thumbnail_for) return false;
  if (tgt.area == Area::kStash) {
    StashMeta m;
    m.kind = src.mime.rfind("image/", 0) == 0 ? StashKind::kImage : StashKind::kFile;
    m.name = src.name;
    m.mime = src.mime;
    m.size = content.plain_size;
    m.content = content;
    m.created_ms = ServerNow();
    m.added_by = Me();
    m.source = src.source.empty() ? "pick" : src.source;
    m.origin_url = src.origin_url;
    m.content_hash = content.content_hash;
    const std::string item_id = sync::B64u(Derive16("veyra-vault/stash-item/", content.content_id));
    auto envelope = SealStashMeta(m, *keyring, {acct.account_id, item_id, 1});
    if (!envelope) return false;
    item->op_id = Derive16("veyra-vault/stash-op/", content.content_id);
    item->item_id = item_id;
    item->meta = *envelope;
    item->content_id = content.content_id;
    return true;
  }
  if (!tgt.replace_node_id.empty()) {
    auto base = store->Node(tgt.replace_node_id);
    if (!base || base->wire.version != tgt.replace_base_version || base->wire.folder) return false;  // keep both
    auto full = FullMeta(*base);
    if (!full) return false;
    NodeMeta m = *full;
    m.mime = src.mime.empty() ? m.mime : src.mime;
    m.size = content.plain_size;
    m.content = content;
    m.content_hash = content.content_hash;
    m.thumb = {};  // the old thumbnail shows the old content
    m.modified_ms = ServerNow();
    m.file_mtime_ms = src.mtime_ms;
    m.changed_by = Me();
    auto envelope = SealNode(m, base->wire.node_id, base->wire.parent_id, base->wire.version + 1, false);
    if (!envelope) return false;
    node->kind = NodeOp::Kind::kUpdate;
    node->op_id = Derive16("veyra-vault/replace-op/", content.content_id);
    node->node_id = base->wire.node_id;
    node->expected_version = base->wire.version;
    node->parent_id = base->wire.parent_id;
    node->name_tag = base->wire.name_tag;
    node->meta = *envelope;
    node->content_id = content.content_id;
    node->trashed = base->wire.trashed_at_ms != 0;
    return true;
  }
  std::string parent = tgt.folder_id;
  if (!parent.empty()) {
    auto p = store->Node(parent);
    if (!p || !p->wire.folder || store->InTrash(parent)) return false;  // late attach through the outbox
  }
  const std::string name = FreeName(parent, src.name, "", 1);
  NodeMeta m = FileMeta(content, src, tgt, name);
  const std::string node_id = sync::B64u(Derive16("veyra-vault/upload-node/", content.content_id));
  auto envelope = SealNode(m, node_id, parent, 1, false);
  if (!envelope) return false;
  node->kind = NodeOp::Kind::kCreate;
  node->op_id = Derive16("veyra-vault/upload-op/", content.content_id);
  node->node_id = node_id;
  node->parent_id = parent;
  node->name_tag = Tag(parent, name);
  node->meta = *envelope;
  node->content_id = content.content_id;
  return true;
}

void VaultEngine::Impl::EnqueueCreateFile(const ContentRef& c, const UploadSource& src, const UploadTarget& tgt,
                                          const std::string& parent, const std::string& name,
                                          const std::string& node_id) {
  const Bytes local = ReadLocalKey(env).value_or(Bytes{});  // read just after the upload used it
  jsonu::Obj o;
  o.S("parent", parent).S("name", name).S("mime", src.mime).I("mtime", src.mtime_ms)
      .S("source", src.source.empty() ? "upload" : src.source).S("origin", src.origin_url).A("tags", tgt.tags);
  ContentJson(o, c, ToB64(SealLocal(local, c.file_key, kLocalFkLabel)));
  Enqueue(NewIntent(kCreateFile, node_id.empty() ? NewId() : node_id, o.Str()));
}

void VaultEngine::Impl::OnUploadCommitted(const std::string& transfer_id, const ContentRef& content,
                                          const CommitResult& result) {
  UploadSource src;
  UploadTarget tgt;
  if (!tm->UploadInfo(transfer_id, &src, &tgt)) return;
  const Bytes local = ReadLocalKey(env).value_or(Bytes{});  // read just after the upload used it
  if (tgt.is_thumbnail_for) {
    jsonu::Obj o;
    o.U("w", tgt.thumb_width).U("h", tgt.thumb_height).U("for_version", tgt.thumb_owner_version);
    ContentJson(o, content, ToB64(SealLocal(local, content.file_key, kLocalFkLabel)));
    Enqueue(NewIntent(tgt.area == Area::kStash ? kStashThumb : kThumb, tgt.thumb_owner_id, o.Str()));
    return;
  }
  if (tgt.area == Area::kStash) {
    if (result.has_stash_item) {
      if (auto s = DecryptStash(result.stash_item)) store->ApplyStash({*s}, {}, 0);
      tm->SetItemId(transfer_id, result.stash_item.item_id);
    } else if (!result.stash_error.empty()) {
      NotifyNotice(result.stash_error == "stash_full" ? "quota" : "error",
                   result.stash_error == "stash_full" ? "The Stash is full."
                                                      : "Couldn't add \xE2\x80\x9C" + src.name + "\xE2\x80\x9D to the Stash.");
    }
    NotifyStash();
    return;
  }
  const bool replace = !tgt.replace_node_id.empty();
  if (result.has_node_result) {
    const NodeOpResult& r = result.node_result;
    if (r.status == NodeOpResult::Status::kApplied) {
      if (auto n = Decrypt(r.node)) ApplyServerNodes({*n}, {}, 0);
      tm->SetItemId(transfer_id, r.node.node_id);
      NotifyChanged({r.node.node_id}, false);
      return;
    }
    if (replace && (r.error == "version_conflict" || r.error == "in_trash" || r.error == "not_found")) {
      // Someone changed the file at the same time: our version becomes a conflict copy (§7.3).
      std::string folder = "";
      std::string name = src.name;
      if (auto base = store->Node(tgt.replace_node_id)) {
        folder = base->wire.parent_id;
        name = base->meta.name;
      }
      if (r.has_current) {
        if (auto n = Decrypt(r.current)) ApplyServerNodes({*n}, {}, 0);
      }
      const int64_t now = Now();
      EnqueueCreateFile(content, src, tgt, folder,
                        FreeName(folder, ConflictName(name, acct.device_name, now, UtcOffsetMinutes(now)), "", 1), "");
      NotifyNotice("conflict", "Changed on another device at the same time \xE2\x80\x94 both versions kept.",
                   {tgt.replace_node_id});
      return;
    }
    if (r.error == "name_taken") {
      const std::string name = FreeName(tgt.folder_id, src.name, "", 2);
      EnqueueCreateFile(content, src, tgt, tgt.folder_id, name, "");
      NotifyNotice("renamed", "A file named \xE2\x80\x9C" + src.name + "\xE2\x80\x9D already exists there, so it is called \xE2\x80\x9C" + name + "\xE2\x80\x9D.");
      return;
    }
    if (r.error.rfind("parent_", 0) == 0) {
      EnqueueCreateFile(content, src, tgt, "", FreeName("", src.name, "", 1), "");
      NotifyNotice("moved_to_root", "The folder was deleted, so \xE2\x80\x9C" + src.name + "\xE2\x80\x9D went to the Vault's top level.");
      return;
    }
    if (r.error == "quota_exceeded" || r.error == "insufficient_storage") {
      storage_full = true;
      EnqueueCreateFile(content, src, tgt, tgt.folder_id, src.name, "");
      NotifyNotice("quota", "Server storage is full. Free space (empty the Trash) or raise the limit.");
      return;
    }
    EnqueueCreateFile(content, src, tgt, tgt.folder_id, src.name, "");
    return;
  }
  // Committed without an attached op: the target folder is still being created (or the base changed).
  if (replace) {
    std::string folder, name = src.name;
    if (auto base = store->Node(tgt.replace_node_id)) {
      folder = base->wire.parent_id;
      name = base->meta.name;
    }
    const int64_t now = Now();
    EnqueueCreateFile(content, src, tgt, folder,
                      FreeName(folder, ConflictName(name, acct.device_name, now, UtcOffsetMinutes(now)), "", 1), "");
    NotifyNotice("conflict", "Changed on another device at the same time \xE2\x80\x94 both versions kept.",
                 {tgt.replace_node_id});
    return;
  }
  const std::string node_id = NewId();
  EnqueueCreateFile(content, src, tgt, tgt.folder_id, FreeName(tgt.folder_id, src.name, "", 1), node_id);
  tm->SetItemId(transfer_id, node_id);
}

// ================================================================ bytes in

int VaultEngine::Impl::AddPaths(const std::vector<std::string>& paths, const Target& target, const std::string& source,
                                const std::string& origin_url, const std::vector<std::string>& top_ids) {
  struct Entry {
    int top = -1;  // index in |paths| for the dropped items themselves
    std::string path;
    std::string rel_parent;  // "" = the drop target; else the relative folder path ("a/b")
    std::string name;
    bool dir = false;
    uint64_t size = 0;
    int64_t mtime = 0;
  };
  auto found = std::make_shared<std::vector<Entry>>();
  auto skipped = std::make_shared<int>(0);
  FileIo* f = files;
  const bool stash = target.stash;
  std::weak_ptr<bool> a = alive;
  env->RunInBackground(
      [f, paths, found, skipped, stash] {
        size_t budget = 20000;
        auto skip_name = [](const std::string& n) { return n == "desktop.ini" || n == "Thumbs.db" || n == ".DS_Store"; };
        std::function<void(const std::string&, const std::string&, int)> walk = [&](const std::string& dir,
                                                                                     const std::string& rel, int depth) {
          auto list = f->List(dir);
          if (!list || depth > kMaxDepth) return;
          for (const FileIo::DirEntry& e : *list) {
            if (!budget) return;
            const std::string path = dir + "/" + e.name;
            if (e.stat.is_dir) {
              --budget;
              found->push_back({-1, path, rel, e.name, true, 0, e.stat.mtime_ms});
              walk(path, rel.empty() ? e.name : rel + "/" + e.name, depth + 1);
            } else if (e.stat.is_regular) {
              if (skip_name(e.name)) continue;
              --budget;
              found->push_back({-1, path, rel, e.name, false, e.stat.size, e.stat.mtime_ms});
            } else {
              ++*skipped;  // links, devices, pipes (§7.1)
            }
          }
        };
        for (size_t index = 0; index < paths.size(); ++index) {
          const std::string& p = paths[index];
          const int top = static_cast<int>(index);
          const FileStat st = f->Stat(p);
          std::string name = p;
          const size_t slash = name.find_last_of("/\\");
          if (slash != std::string::npos) name = name.substr(slash + 1);
          if (st.is_dir) {
            if (stash) {
              ++*skipped;
              continue;
            }
            found->push_back({top, p, "", name, true, 0, st.mtime_ms});
            walk(p, name, 1);
          } else if (st.is_regular) {
            found->push_back({top, p, "", name, false, st.size, st.mtime_ms});
          } else {
            ++*skipped;
          }
        }
      },
      [this, a, found, skipped, target, source, origin_url, top_ids] {
        auto l = a.lock();
        if (!l || !*l) return;
        std::map<std::string, std::string> folder_ids;  // relative path -> node id
        auto parent_of = [&](const std::string& rel) {
          if (rel.empty()) return target.folder_id;
          auto it = folder_ids.find(rel);
          return it == folder_ids.end() ? target.folder_id : it->second;
        };
        std::string target_name = target.stash ? "Stash" : "Vault";
        if (!target.stash && !target.folder_id.empty()) {
          if (auto t = Look(target.folder_id)) target_name = t->meta.name;
        }
        for (const Entry& e : *found) {
          const std::string parent = parent_of(e.rel_parent);
          const std::string name = FreeName(parent, RepairName(e.name), "", 1);
          if (e.dir) {
            const std::string id = NewId();
            folder_ids[e.rel_parent.empty() ? e.name : e.rel_parent + "/" + e.name] = id;
            jsonu::Obj o;
            o.S("parent", parent).S("name", name).S("source", source);
            Enqueue(NewIntent(kCreateFolder, id, o.Str()));
            continue;
          }
          if (e.size > (target.stash ? (2ull << 30) : (64ull << 30))) {
            ++*skipped;
            continue;
          }
          UploadSource src;
          src.kind = UploadSource::Kind::kPath;
          src.path = e.path;
          src.size = e.size;
          src.mtime_ms = e.mtime;
          src.name = name;
          src.mime = GuessMime(e.name);
          src.source = source;
          src.origin_url = origin_url;
          UploadTarget tgt;
          tgt.area = target.stash ? Area::kStash : Area::kVault;
          tgt.folder_id = parent;
          tgt.replace_node_id = target.replace_node_id;
          tgt.replace_base_version = target.replace_base_version;
          tgt.folder_name = target_name;
          const std::string id =
              e.top >= 0 && static_cast<size_t>(e.top) < top_ids.size() ? top_ids[static_cast<size_t>(e.top)] : "";
          tm->Upload(src, tgt, id);
        }
        if (*skipped) {
          NotifyNotice("info", std::to_string(*skipped) + (*skipped == 1 ? " item was" : " items were") +
                                   " skipped (links, special files, folders dropped on the Stash, or too large).");
        }
        NotifyStatus();
      });
  return static_cast<int>(paths.size());
}

// ================================================================ VaultEngine (public, write side)

void VaultEngine::Versions(const std::string& id, Reply<std::vector<VersionView>> done) {
  auto n = impl_->store->Node(id);
  if (!n) {
    const Failure f = F(404, "not_found", "That item is gone.");
    return done(&f, {});
  }
  std::weak_ptr<bool> a = impl_->alive;
  impl_->api->Versions(id, [this, a, id, done](const ApiError* err, std::vector<NodeVersion> vs) {
    auto l = a.lock();
    if (!l || !*l) return;
    if (err) {
      const Failure f = err->status == 0 ? F(503, "offline", "Versions need the server.")
                                         : F(500, "internal", "Couldn't load the versions.");
      return done(&f, {});
    }
    impl_->versions_cache[id] = vs;
    std::vector<VersionView> out;
    for (const NodeVersion& v : vs) {
      VersionView vv;
      vv.version = v.version;
      vv.replaced_ms = v.replaced_at_ms;
      vv.expires_ms = v.expires_at_ms;
      vv.by.device_id = v.replaced_by;
      vv.by.device_name = DeviceName(v.replaced_by);
      if (impl_->keyring) {
        if (auto m = OpenNodeMeta(v.meta, *impl_->keyring, {impl_->acct.account_id, id, v.parent_id, v.version, v.folder})) {
          vv.size = m->size;
          if (vv.by.device_name.empty()) vv.by.device_name = m->changed_by.device_name;
          std::string type;
          if (m->kind == NodeKind::kFile && ViewableInTab(m->mime, &type)) {
            std::string enc;
            for (unsigned char c : m->name) {
              if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_') {
                enc += static_cast<char>(c);
              } else {
                static const char* hex = "0123456789ABCDEF";
                enc += '%';
                enc += hex[c >> 4];
                enc += hex[c & 15];
              }
            }
            vv.file_url = "veyra://vault-file/v/" + id + "/" + std::to_string(v.version) + "/" + enc;
          }
        }
      }
      out.push_back(std::move(vv));
    }
    done(nullptr, std::move(out));
  });
}

void VaultEngine::NoteText(const std::string& id, Reply<std::pair<std::string, uint64_t>> done) {
  auto n = impl_->Look(id);
  if (!n || n->meta.kind != NodeKind::kNote) {
    const Failure f = F(404, "not_found", "That note is gone.");
    return done(&f, {});
  }
  if (n->meta.note_content.empty()) return done(nullptr, {n->meta.note_text, n->wire.version});
  auto server = impl_->store->Node(id);
  auto full = server ? impl_->FullMeta(*server) : std::nullopt;
  if (!full) {
    const Failure f = F(404, "not_found", "That note is gone.");
    return done(&f, {});
  }
  const uint64_t version = n->wire.version;
  ReadWhole(full->note_content, kMaxNoteBytes, [done, version](const TransferError& err, Bytes data) {
    if (!err.empty()) {
      const Failure f = err == "network" ? F(503, "offline", "This note needs the server.")
                                         : F(500, "internal", "The note could not be read.");
      return done(&f, {});
    }
    done(nullptr, {std::string(data.begin(), data.end()), version});
  });
}

namespace {

bool CheckFolder(VaultEngine::Impl* impl, const std::string& folder_id, Failure* f) {
  if (folder_id.empty()) return true;
  auto p = impl->Look(folder_id);
  if (!p || !p->wire.folder) {
    *f = F(404, "not_found", "That folder is gone.");
    return false;
  }
  if (impl->InTrashView(folder_id)) {
    *f = F(409, "in_trash", "That folder is in the Trash.");
    return false;
  }
  return true;
}

// Would this note fit inline in its meta envelope (§4.3: <= 64 KiB after compression)?
bool NoteFits(const VaultEngine::Impl* impl, const std::string& title, const std::string& text) {
  if (!impl->keyring) return text.size() <= kMaxInlineNoteBytes;
  NodeMeta m;
  m.kind = NodeKind::kNote;
  m.name = title;
  m.note_text = text;
  m.tags = std::vector<std::string>(kMaxTags, std::string(kMaxTagChars, 't'));  // room for tags later
  m.added_by = m.changed_by = impl->Me();
  return SealNodeMeta(m, *impl->keyring, {impl->acct.account_id, "AAAAAAAAAAAAAAAAAAAAAA", "AAAAAAAAAAAAAAAAAAAAAA", 1, false})
      .has_value();
}

}  // namespace

void VaultEngine::CreateFolder(const std::string& parent_id, const std::string& name, Reply<ItemView> done) {
  Failure f;
  if (!CheckFolder(impl_.get(), parent_id, &f)) return done(&f, {});
  const std::string problem = NameProblem(name);
  if (!problem.empty()) {
    f = F(400, "invalid_name", problem);
    return done(&f, {});
  }
  const std::string nfc = sync::NormalizeNfc(name).value_or(name);
  if (impl_->NameUsedView(parent_id, nfc, "")) {
    f = F(409, "name_taken", "A folder or file named \xE2\x80\x9C" + nfc + "\xE2\x80\x9D already exists here.");
    return done(&f, {});
  }
  const std::string id = NewId();
  jsonu::Obj o;
  o.S("parent", parent_id).S("name", nfc);
  impl_->Enqueue(impl_->NewIntent(kCreateFolder, id, o.Str()));
  auto n = impl_->Look(id);
  done(nullptr, n ? impl_->View(*n, false) : ItemView{});
}

void VaultEngine::CreateNote(const std::string& parent_id, const std::string& title_in, const std::string& text,
                             Reply<ItemView> done) {
  Failure f;
  if (!CheckFolder(impl_.get(), parent_id, &f)) return done(&f, {});
  if (text.size() > kMaxNoteBytes) {
    f = F(400, "too_large", "Notes can be at most 4 MB.");
    return done(&f, {});
  }
  std::string title = Trimmed(title_in);
  title = title.empty() ? TitleFromText(text) : RepairName(title, "Note");
  if (!NoteFits(impl_.get(), title, text)) {
    f = F(400, "too_large", "This note is too long for the Vault (about 48 KB of text after compression).");
    return done(&f, {});
  }
  title = impl_->FreeName(parent_id, title, "", 1);
  const std::string id = NewId();
  jsonu::Obj o;
  o.S("parent", parent_id).S("name", title).B("mono", false);
  impl_->Enqueue(impl_->NewIntent(kCreateNote, id, jsonu::Pack(o.Str(), text)));
  auto n = impl_->Look(id);
  done(nullptr, n ? impl_->View(*n, false) : ItemView{});
}

void VaultEngine::UpdateNote(const std::string& id, uint64_t base_version, const std::string& title_in,
                             const std::string& text, Reply<ItemView> done) {
  auto view = impl_->Look(id);
  if (!view || view->meta.kind != NodeKind::kNote) {
    const Failure f = F(404, "not_found", "That note is gone.");
    return done(&f, {});
  }
  if (impl_->InTrashView(id)) {
    const Failure f = F(409, "in_trash", "That note is in the Trash.");
    return done(&f, {});
  }
  if (text.size() > kMaxNoteBytes) {
    const Failure f = F(400, "too_large", "Notes can be at most 4 MB.");
    return done(&f, {});
  }
  std::string title = Trimmed(title_in);
  if (!title.empty()) {
    title = RepairName(title, "Note");
    if (Fold(title) != Fold(view->meta.name) && impl_->NameUsedView(view->wire.parent_id, title, id)) {
      title = impl_->FreeName(view->wire.parent_id, title, id, 2);
    }
  }
  if (!NoteFits(impl_.get(), title.empty() ? view->meta.name : title, text)) {
    const Failure f = F(400, "too_large", "This note is too long for the Vault (about 48 KB of text after compression).");
    return done(&f, {});
  }
  // The text this edit is based on, as the server had it (a different one later means a concurrent edit).
  std::string base_hash;
  if (auto server = impl_->store->Node(id)) {
    const bool has_pending_text = [&] {
      for (const Intent& in : impl_->IntentsFor(id)) {
        if (in.kind == kNoteText) return true;
      }
      return false;
    }();
    // With an earlier edit still pending, keep its base (the server text has not moved for us).
    std::string earlier;
    for (const Intent& in : impl_->IntentsFor(id)) {
      if (in.kind != kNoteText) continue;
      std::string json, blob;
      jsonu::Unpack(in.args_json, &json, &blob);
      if (auto a = jsonu::Parse(json)) earlier = jsonu::GetS(*a, "base_hash");
    }
    if (has_pending_text) {
      base_hash = earlier;
    } else {
      base_hash = ToB64(server->meta.note_content.empty() ? TextHash(server->meta.note_text)
                                                          : server->meta.note_content.content_hash);
    }
    (void)base_version;
  }
  jsonu::Obj o;
  o.S("title", title).B("mono", view->meta.note_monospace).S("base_hash", base_hash);
  impl_->Enqueue(impl_->NewIntent(kNoteText, id, jsonu::Pack(o.Str(), text), base_version));
  auto n = impl_->Look(id);
  done(nullptr, n ? impl_->View(*n, false) : ItemView{});
}

void VaultEngine::CreateLink(const std::string& parent_id, const std::string& url, const std::string& title_in,
                             Reply<ItemView> done) {
  Failure f;
  if (!CheckFolder(impl_.get(), parent_id, &f)) return done(&f, {});
  const std::string u = Trimmed(url);
  if (!IsWebUrl(u)) {
    f = F(400, "invalid_url", "Only http and https links can be saved.");
    return done(&f, {});
  }
  const std::string title = Trimmed(title_in);
  const std::string name = impl_->FreeName(parent_id, RepairName(title.empty() ? HostOf(u) : title, "Link"), "", 1);
  const std::string id = NewId();
  jsonu::Obj o;
  o.S("parent", parent_id).S("name", name).S("url", u).S("title", title);
  impl_->Enqueue(impl_->NewIntent(kCreateLink, id, o.Str()));
  auto n = impl_->Look(id);
  done(nullptr, n ? impl_->View(*n, false) : ItemView{});
}

void VaultEngine::Rename(const std::string& id, const std::string& name, Reply<ItemView> done) {
  auto n = impl_->Look(id);
  if (!n) {
    const Failure f = F(404, "not_found", "That item is gone.");
    return done(&f, {});
  }
  if (impl_->InTrashView(id)) {
    const Failure f = F(409, "in_trash", "Items in the Trash can't be renamed.");
    return done(&f, {});
  }
  const std::string problem = NameProblem(name);
  if (!problem.empty()) {
    const Failure f = F(400, "invalid_name", problem);
    return done(&f, {});
  }
  const std::string nfc = sync::NormalizeNfc(name).value_or(name);
  if (nfc == n->meta.name) return done(nullptr, impl_->View(*n, false));
  if (impl_->NameUsedView(n->wire.parent_id, nfc, id)) {
    const Failure f = F(409, "name_taken", "An item named \xE2\x80\x9C" + nfc + "\xE2\x80\x9D already exists here.");
    return done(&f, {});
  }
  jsonu::Obj o;
  o.S("name", nfc);
  impl_->Enqueue(impl_->NewIntent(kRename, id, o.Str(), n->wire.version));
  auto v = impl_->Look(id);
  done(nullptr, v ? impl_->View(*v, false) : ItemView{});
}

void VaultEngine::Move(const std::vector<std::string>& ids, const std::string& folder_id, Reply<BulkResult> done) {
  Failure f;
  if (!CheckFolder(impl_.get(), folder_id, &f)) return done(&f, {});
  BulkResult r;
  for (const std::string& id : ids) {
    auto n = impl_->Look(id);
    if (!n) {
      r.failed.push_back({id, "not_found"});
      continue;
    }
    if (impl_->InTrashView(id)) {
      r.failed.push_back({id, "in_trash"});
      continue;
    }
    if (n->wire.parent_id == folder_id) {
      ++r.done;
      continue;
    }
    // A folder never goes into itself or below itself.
    bool cycle = false;
    std::string cur = folder_id;
    for (int d = 0; !cur.empty() && d < kMaxDepth + 2; ++d) {
      if (cur == id) cycle = true;
      auto p = impl_->Look(cur);
      cur = p ? p->wire.parent_id : std::string();
    }
    if (cycle) {
      r.failed.push_back({id, "cycle"});
      continue;
    }
    jsonu::Obj o;
    o.S("parent", folder_id);
    if (impl_->NameUsedView(folder_id, n->meta.name, id)) {
      o.S("name", impl_->FreeName(folder_id, n->meta.name, id, 2));
      r.renamed.push_back(id);
    }
    impl_->Enqueue(impl_->NewIntent(kMove, id, o.Str(), n->wire.version));
    ++r.done;
  }
  done(nullptr, r);
}

void VaultEngine::Copy(const std::vector<std::string>& ids, const std::string& folder_id, Reply<BulkResult> done) {
  Failure f;
  if (!CheckFolder(impl_.get(), folder_id, &f)) return done(&f, {});
  BulkResult r;
  for (const std::string& id : ids) {
    auto n = impl_->Look(id);
    if (!n || impl_->InTrashView(id)) {
      r.failed.push_back({id, n ? "in_trash" : "not_found"});
      continue;
    }
    if (n->wire.folder) {
      // Folder copies copy the subtree (<= 10,000 nodes in v1).
      std::vector<std::string> sub = impl_->store->Subtree(id, kMaxCopyNodes + 1);
      if (sub.size() > kMaxCopyNodes) {
        r.failed.push_back({id, "too_large"});
        continue;
      }
      bool cycle = false;
      std::string cur = folder_id;
      for (int d = 0; !cur.empty() && d < kMaxDepth + 2; ++d) {
        if (cur == id) cycle = true;
        auto p = impl_->Look(cur);
        cur = p ? p->wire.parent_id : std::string();
      }
      if (cycle) {
        r.failed.push_back({id, "cycle"});
        continue;
      }
    }
    const std::string name = impl_->FreeName(folder_id, n->meta.name, "", 1);
    if (name != n->meta.name) r.renamed.push_back(id);
    std::map<std::string, std::string> mapped;  // old id -> new id
    const std::string top = NewId();
    mapped[id] = top;
    jsonu::Obj o;
    o.S("parent", folder_id).S("name", name).S("source", id);
    impl_->Enqueue(impl_->NewIntent(kCopy, top, o.Str()));
    if (n->wire.folder) {
      // Breadth first: every parent is copied before its children.
      for (const std::string& child : impl_->store->Subtree(id, kMaxCopyNodes)) {
        auto c = impl_->store->Node(child);
        if (!c || c->wire.trashed_at_ms || !mapped.count(c->wire.parent_id)) continue;
        const std::string nid = NewId();
        mapped[child] = nid;
        jsonu::Obj co;
        co.S("parent", mapped[c->wire.parent_id]).S("name", c->meta.name).S("source", child);
        impl_->Enqueue(impl_->NewIntent(kCopy, nid, co.Str()));
      }
    }
    ++r.done;
  }
  done(nullptr, r);
}

void VaultEngine::Trash(const std::vector<std::string>& ids, Reply<BulkResult> done) {
  BulkResult r;
  for (const std::string& id : ids) {
    auto n = impl_->Look(id);
    if (!n) {
      r.failed.push_back({id, "not_found"});
      continue;
    }
    if (n->wire.trashed_at_ms) {
      ++r.done;
      continue;
    }
    if (impl_->InTrashView(id)) {
      r.failed.push_back({id, "in_trash"});
      continue;
    }
    impl_->Enqueue(impl_->NewIntent(kTrash, id, "{}", n->wire.version));
    ++r.done;
  }
  done(nullptr, r);
}

void VaultEngine::Restore(const std::vector<std::string>& ids, Reply<BulkResult> done) {
  BulkResult r;
  for (const std::string& id : ids) {
    auto n = impl_->Look(id);
    if (!n || !n->wire.trashed_at_ms) {
      r.failed.push_back({id, n ? "not_trashed" : "not_found"});
      continue;
    }
    jsonu::Obj o;
    std::string parent = n->wire.parent_id;
    if (!parent.empty()) {
      auto p = impl_->Look(parent);
      if (!p || !p->wire.folder || impl_->InTrashView(parent)) {
        o.B("to_root", true);
        parent.clear();
        r.moved_to_root.push_back(id);
      }
    }
    if (impl_->NameUsedView(parent, n->meta.name, id)) {
      o.S("name", impl_->FreeName(parent, n->meta.name, id, 2));
      r.renamed.push_back(id);
    }
    impl_->Enqueue(impl_->NewIntent(kRestore, id, o.Str(), n->wire.version));
    ++r.done;
  }
  done(nullptr, r);
}

void VaultEngine::Purge(const std::vector<std::string>& ids, Reply<BulkResult> done) {
  BulkResult r;
  for (const std::string& id : ids) {
    auto n = impl_->Look(id);
    if (!n || !n->wire.trashed_at_ms) {
      r.failed.push_back({id, n ? "not_trashed" : "not_found"});
      continue;
    }
    impl_->Enqueue(impl_->NewIntent(kPurge, id, "{}", n->wire.version));
    ++r.done;
  }
  done(nullptr, r);
}

void VaultEngine::EmptyTrash(Reply<BulkResult> done) {
  BulkResult r;
  ListQuery q;
  q.trash = true;
  q.limit = 1000000;
  uint32_t total = 0;
  r.done = static_cast<int>(List(q, &total, nullptr).size());
  impl_->Enqueue(impl_->NewIntent(kEmptyTrash, "trash", "{}"));
  done(nullptr, r);
}

void VaultEngine::SetTags(const std::vector<std::string>& ids, const std::vector<std::string>& add,
                          const std::vector<std::string>& remove, Reply<BulkResult> done) {
  BulkResult r;
  const std::vector<std::string> a = NormalizeTags(add), rm = NormalizeTags(remove);
  if (a.empty() && rm.empty()) {
    const Failure f = F(400, "bad_args", "No tags to add or remove.");
    return done(&f, {});
  }
  for (const std::string& id : ids) {
    auto n = impl_->Look(id);
    if (!n) {
      r.failed.push_back({id, "not_found"});
      continue;
    }
    if (impl_->InTrashView(id)) {
      r.failed.push_back({id, "in_trash"});
      continue;
    }
    if (ApplyTagSets(n->meta.tags, a, rm).size() > kMaxTags) {
      r.failed.push_back({id, "too_many_tags"});
      continue;
    }
    jsonu::Obj o;
    o.A("add", a).A("remove", rm);
    impl_->Enqueue(impl_->NewIntent(kTags, id, o.Str(), n->wire.version));
    ++r.done;
  }
  done(nullptr, r);
}

void VaultEngine::SetPin(const Pin& pin, bool pinned, ReplyOk done) {
  auto same = [&pin](const Pin& p) {
    if (p.kind != pin.kind) return false;
    if (p.kind == Pin::Kind::kFolder) return p.node_id == pin.node_id;
    return Fold(p.tag).value_or(p.tag) == Fold(pin.tag).value_or(pin.tag);
  };
  std::vector<Pin>& pins = impl_->prefs.pins;
  const bool has = std::any_of(pins.begin(), pins.end(), same);
  if (pinned && !has) {
    if (pins.size() >= 64) {
      const Failure f = F(400, "too_large", "At most 64 pins.");
      return done(&f);
    }
    Pin p = pin;
    p.pinned_ms = impl_->ServerNow();
    pins.push_back(p);
  } else if (!pinned && has) {
    pins.erase(std::remove_if(pins.begin(), pins.end(), same), pins.end());
  } else {
    return done(nullptr);
  }
  impl_->Enqueue(impl_->NewIntent(kPrefs, "prefs", "{}"));
  done(nullptr);
}

void VaultEngine::ReorderPins(const std::vector<Pin>& order, ReplyOk done) {
  std::vector<Pin> next;
  std::vector<Pin> old = impl_->prefs.pins;
  for (const Pin& want : order) {
    for (auto it = old.begin(); it != old.end(); ++it) {
      const bool match = it->kind == want.kind &&
                         (it->kind == Pin::Kind::kFolder ? it->node_id == want.node_id
                                                         : Fold(it->tag).value_or(it->tag) == Fold(want.tag).value_or(want.tag));
      if (match) {
        next.push_back(*it);
        old.erase(it);
        break;
      }
    }
  }
  for (const Pin& rest : old) next.push_back(rest);
  impl_->prefs.pins = next;
  impl_->Enqueue(impl_->NewIntent(kPrefs, "prefs", "{}"));
  done(nullptr);
}

void VaultEngine::RestoreVersion(const std::string& id, uint64_t version, Reply<ItemView> done) {
  auto base = impl_->store->Node(id);
  auto it = impl_->versions_cache.find(id);
  const NodeVersion* nv = nullptr;
  if (it != impl_->versions_cache.end()) {
    for (const NodeVersion& v : it->second) {
      if (v.version == version) nv = &v;
    }
  }
  if (!base || !nv || !impl_->keyring) {
    const Failure f = F(404, "not_found", "That version is gone.");
    return done(&f, {});
  }
  auto old = OpenNodeMeta(nv->meta, *impl_->keyring, {impl_->acct.account_id, id, nv->parent_id, nv->version, nv->folder});
  auto full = impl_->FullMeta(*base);
  if (!old || !full) {
    const Failure f = F(500, "internal", "That version could not be read.");
    return done(&f, {});
  }
  NodeMeta m = *full;
  m.content = old->content;
  m.thumb = old->thumb;
  m.size = old->size;
  m.mime = old->mime;
  m.content_hash = old->content_hash;
  m.modified_ms = impl_->ServerNow();
  m.changed_by = impl_->Me();
  auto envelope = impl_->SealNode(m, id, base->wire.parent_id, base->wire.version + 1, false);
  if (!envelope) {
    const Failure f = F(500, "internal", "That version could not be restored.");
    return done(&f, {});
  }
  NodeOp op;
  op.kind = NodeOp::Kind::kUpdate;
  op.op_id = NewOpId();
  op.node_id = id;
  op.expected_version = base->wire.version;
  op.parent_id = base->wire.parent_id;
  op.name_tag = base->wire.name_tag;
  op.meta = *envelope;
  op.content_id = nv->content_id;
  op.thumb_id = nv->thumb_id;
  op.trashed = base->wire.trashed_at_ms != 0;
  std::weak_ptr<bool> a = impl_->alive;
  impl_->api->Batch({op}, [this, a, done](const ApiError* err, std::vector<NodeOpResult> res) {
    auto l = a.lock();
    if (!l || !*l) return;
    if (err || res.empty()) {
      const Failure f = err && err->status == 0 ? F(503, "offline", "Restoring a version needs the server.")
                                                : F(500, "internal", "That version could not be restored.");
      return done(&f, {});
    }
    if (res[0].status != NodeOpResult::Status::kApplied) {
      if (res[0].has_current) {
        if (auto n = impl_->Decrypt(res[0].current)) impl_->ApplyServerNodes({*n}, {}, 0);
      }
      const Failure f = F(409, "conflict", "The file changed meanwhile; try again.");
      return done(&f, {});
    }
    auto n = impl_->Decrypt(res[0].node);
    if (!n) {
      const Failure f = F(500, "internal", "The server's answer failed its integrity check.");
      return done(&f, {});
    }
    impl_->ApplyServerNodes({*n}, {}, 0);
    done(nullptr, impl_->View(*n, false));
  });
}

int VaultEngine::AddNative(const NativeInput& input, const Target& target, std::string source,
                           std::vector<std::string>* transfer_ids) {
  int queued = 0;
  if (!input.paths.empty()) {
    // The uploads' IDs are known now (the folder walk runs in the background): a file path keeps its ID.
    std::vector<std::string> ids;
    for (size_t i = 0; i < input.paths.size(); ++i) ids.push_back(NewId());
    queued += impl_->AddPaths(input.paths, target, source, input.origin_url, ids);
    if (transfer_ids) transfer_ids->insert(transfer_ids->end(), ids.begin(), ids.end());
  }
  for (const NativeInput::Blob& b : input.blobs) {
    std::string tid;
    Failure f;
    const std::string mime = b.mime.empty() ? GuessMime(b.name, b.data.data(), b.data.size()) : b.mime;
    const bool ok = UploadBegin(target, b.name, b.data.size(), mime, impl_->ServerNow(), &tid, &f) &&
                    UploadChunk(tid, 0, b.data, &f) && UploadEnd(tid, &f);
    if (transfer_ids) transfer_ids->push_back(ok ? tid : std::string());
    if (ok) ++queued;
  }
  const auto ignore = [](const Failure*, auto) {};
  if (!input.link_url.empty() && IsWebUrl(input.link_url)) {
    if (target.stash) {
      StashAddText(input.link_url, ignore);
    } else {
      CreateLink(target.folder_id, input.link_url, input.link_title, ignore);
    }
    ++queued;
  } else if (!input.text.empty()) {
    if (target.stash) {
      StashAddText(input.text, ignore);
    } else {
      CreateNote(target.folder_id, "", input.text, ignore);
    }
    ++queued;
  }
  return queued;
}

bool VaultEngine::UploadBegin(const Target& target, const std::string& name, uint64_t size, const std::string& mime,
                              int64_t last_modified_ms, std::string* transfer_id, Failure* failure) {
  if (size > kMaxSliceUpload) {
    *failure = F(400, "too_large", "Files sent this way can be at most 2 GB.");
    return false;
  }
  if (!target.stash && !target.folder_id.empty() && !CheckFolder(impl_.get(), target.folder_id, failure)) return false;
  UploadSource src;
  src.kind = UploadSource::Kind::kSpool;
  src.size = size;
  src.mtime_ms = last_modified_ms;
  src.name = RepairName(name, "Untitled");
  src.mime = mime.empty() ? GuessMime(src.name) : mime;
  src.source = "drop";
  UploadTarget tgt;
  tgt.area = target.stash ? Area::kStash : Area::kVault;
  tgt.folder_id = target.folder_id;
  tgt.replace_node_id = target.replace_node_id;
  tgt.replace_base_version = target.replace_base_version;
  tgt.folder_name = target.stash ? "Stash" : "Vault";
  if (!target.stash && !target.folder_id.empty()) {
    if (auto t = impl_->Look(target.folder_id)) tgt.folder_name = t->meta.name;
  }
  *transfer_id = impl_->tm->BeginSpool(src, tgt);
  return true;
}

bool VaultEngine::UploadChunk(const std::string& transfer_id, uint64_t offset, const Bytes& data, Failure* failure) {
  if (!impl_->tm->AppendSpool(transfer_id, offset, data)) {
    *failure = F(400, "bad_args", "That upload does not take these bytes (wrong offset or too many).");
    return false;
  }
  return true;
}

bool VaultEngine::UploadEnd(const std::string& transfer_id, Failure* failure) {
  if (!impl_->tm->EndSpool(transfer_id)) {
    *failure = F(400, "bad_args", "That upload is not complete.");
    return false;
  }
  return true;
}

void VaultEngine::UploadCancel(const std::string& transfer_id) { impl_->tm->Cancel(transfer_id); }

void VaultEngine::SetThumbnail(const std::string& id, uint64_t version, Bytes webp, uint32_t width, uint32_t height,
                               bool stash, ReplyOk done) {
  if (webp.empty() || webp.size() > kThumbMaxBytes || width == 0 || height == 0 || width > kThumbMaxSide ||
      height > kThumbMaxSide) {
    const Failure f = F(400, "bad_args", "Thumbnails are WebP images up to 64 KB and 320 pixels.");
    return done(&f);
  }
  if (stash) {
    auto item = impl_->store->StashItem(id);
    if (!item || !item->meta.thumb.content.empty()) return done(nullptr);  // gone or has one: ignored
  } else {
    auto n = impl_->store->Node(id);
    if (!n || n->wire.folder || (version && n->wire.version != version)) return done(nullptr);
  }
  UploadSource src;
  src.kind = UploadSource::Kind::kSpool;
  src.size = webp.size();
  src.name = "thumbnail.webp";
  src.mime = "image/webp";
  src.source = "thumb";
  UploadTarget tgt;
  tgt.area = stash ? Area::kStash : Area::kVault;
  tgt.is_thumbnail_for = true;
  tgt.thumb_owner_id = id;
  tgt.thumb_owner_version = version;
  tgt.thumb_width = width;
  tgt.thumb_height = height;
  tgt.folder_name = "Thumbnail";
  const std::string tid = impl_->tm->BeginSpool(src, tgt);
  impl_->tm->AppendSpool(tid, 0, webp);
  impl_->tm->EndSpool(tid);
  done(nullptr);
}

std::string VaultEngine::ViewerUrl(const std::string& id, uint64_t version, bool stash) const {
  if (stash) {
    auto s = impl_->store->StashItem(id);
    return s ? impl_->StashViewOf(*s).file_url : std::string();
  }
  if (version) {
    auto it = impl_->versions_cache.find(id);
    if (it == impl_->versions_cache.end()) return {};
    for (const NodeVersion& v : it->second) {
      if (v.version != version || !impl_->keyring) continue;
      auto m = OpenNodeMeta(v.meta, *impl_->keyring, {impl_->acct.account_id, id, v.parent_id, v.version, v.folder});
      if (!m || !ViewableInTab(m->mime, nullptr)) return {};
      IndexedNode n;
      n.wire.node_id = id;
      n.wire.version = v.version;
      n.meta = *m;
      std::string url = impl_->ViewerUrl(n);
      if (url.rfind("veyra://vault-file/n/", 0) == 0) url.replace(19, 1, "v");
      return url;
    }
    return {};
  }
  auto n = impl_->store->Node(id);
  return n ? impl_->ViewerUrl(*n) : std::string();
}

bool VaultEngine::ResolveViewerPath(const std::string& path_in, ContentRef* content, std::string* served_type,
                                    std::string* file_name) const {
  std::string path = path_in;
  if (!path.empty() && path.front() == '/') path.erase(0, 1);
  std::vector<std::string> parts;
  size_t start = 0;
  while (start <= path.size()) {
    const size_t slash = path.find('/', start);
    parts.push_back(path.substr(start, slash == std::string::npos ? std::string::npos : slash - start));
    if (slash == std::string::npos) break;
    start = slash + 1;
  }
  if (parts.size() < 2 || !IsValidId(parts[1]) || !impl_->keyring) return false;
  const std::string& kind = parts[0];
  const std::string& id = parts[1];
  if (kind == "n" || kind == "t") {
    auto n = impl_->store->Node(id);
    if (!n || impl_->integrity_ids.count(id)) return false;
    auto m = impl_->FullMeta(*n);
    if (!m) return false;
    if (kind == "t") {
      if (m->thumb.content.empty()) return false;
      *content = m->thumb.content;
      *served_type = "image/webp";
      *file_name = "thumbnail.webp";
      return true;
    }
    if (m->kind != NodeKind::kFile || !ViewableInTab(m->mime, served_type)) return false;
    *content = m->content;
    *file_name = m->name;
    return true;
  }
  if (kind == "v" && parts.size() >= 3) {
    auto it = impl_->versions_cache.find(id);
    if (it == impl_->versions_cache.end()) return false;
    const uint64_t version = std::strtoull(parts[2].c_str(), nullptr, 10);
    for (const NodeVersion& v : it->second) {
      if (v.version != version) continue;
      auto m = OpenNodeMeta(v.meta, *impl_->keyring, {impl_->acct.account_id, id, v.parent_id, v.version, v.folder});
      if (!m || m->kind != NodeKind::kFile || !ViewableInTab(m->mime, served_type)) return false;
      *content = m->content;
      *file_name = m->name;
      return true;
    }
    return false;
  }
  if (kind == "s" || kind == "ts") {
    auto s = impl_->store->StashItem(id);
    if (!s) return false;
    auto m = impl_->FullStashMeta(*s);
    if (!m) return false;
    if (kind == "ts") {
      if (m->thumb.content.empty()) return false;
      *content = m->thumb.content;
      *served_type = "image/webp";
      *file_name = "thumbnail.webp";
      return true;
    }
    if (m->content.empty() || !ViewableInTab(m->mime, served_type)) return false;
    *content = m->content;
    *file_name = m->name;
    return true;
  }
  return false;
}

void VaultEngine::ReadChunk(const ContentRef& content, uint32_t index,
                            std::function<void(const TransferError& error, std::shared_ptr<const Bytes> plain)> done) {
  impl_->tm->ReadChunk(content, index, std::move(done));
}

namespace {

// Reads chunk after chunk; each callback holds the state (the state never holds a callback: no cycle).
struct WholeRead {
  TransferManager* tm = nullptr;
  ContentRef content;
  uint32_t next = 0, count = 0;
  Bytes out;
  std::function<void(const TransferError&, Bytes)> done;
};

void ReadNext(std::shared_ptr<WholeRead> st) {
  if (st->next >= st->count) return st->done({}, std::move(st->out));
  const uint32_t i = st->next;
  st->tm->ReadChunk(st->content, i, [st](const TransferError& err, std::shared_ptr<const Bytes> plain) {
    if (!err.empty() || !plain) return st->done(err.empty() ? "integrity" : err, {});
    st->out.insert(st->out.end(), plain->begin(), plain->end());
    ++st->next;
    ReadNext(st);
  });
}

}  // namespace

void VaultEngine::ReadWhole(const ContentRef& content, uint64_t max_bytes,
                            std::function<void(const TransferError& error, Bytes data)> done) {
  if (content.plain_size > max_bytes || !impl_->tm) return done("server", {});
  auto st = std::make_shared<WholeRead>();
  st->tm = impl_->tm.get();
  st->content = content;
  st->count = ChunkCount(content.plain_size);
  st->out.reserve(static_cast<size_t>(content.plain_size));
  st->done = std::move(done);
  ReadNext(st);
}

void VaultEngine::ClipboardPayload(const std::string& id, bool stash,
                                   std::function<void(const Failure*, std::string kind, std::string text, Bytes image,
                                                      std::string mime)> done) {
  constexpr uint64_t kMaxImage = 32ull << 20;
  auto not_viewable = [&done] {
    const Failure f = F(409, "not_viewable", "Only text, links and images can be copied.");
    done(&f, "", "", {}, "");
  };
  auto read_image = [this, done](const ContentRef& c, const std::string& mime) {
    ReadWhole(c, kMaxImage, [done, mime](const TransferError& err, Bytes data) {
      if (!err.empty()) {
        const Failure f = err == "network" ? F(503, "offline", "Copying this image needs the server.")
                                           : F(500, "internal", "The image could not be read.");
        return done(&f, "", "", {}, "");
      }
      done(nullptr, "image", "", std::move(data), mime);
    });
  };
  if (stash) {
    auto s = impl_->store->StashItem(id);
    if (!s) {
      auto ov = impl_->stash_overlay.find(id);
      if (ov == impl_->stash_overlay.end()) {
        const Failure f = F(404, "not_found", "That item is gone.");
        return done(&f, "", "", {}, "");
      }
      s = ov->second;
    }
    if (s->meta.kind == StashKind::kText) return done(nullptr, "text", s->meta.text, {}, "");
    if (s->meta.kind == StashKind::kLink) return done(nullptr, "link", s->meta.url, {}, "");
    auto m = impl_->FullStashMeta(*s);
    if (!m || m->mime.rfind("image/", 0) != 0 || m->size > kMaxImage) return not_viewable();
    return read_image(m->content, m->mime);
  }
  auto n = impl_->Look(id);
  if (!n) {
    const Failure f = F(404, "not_found", "That item is gone.");
    return done(&f, "", "", {}, "");
  }
  if (n->meta.kind == NodeKind::kLink) return done(nullptr, "link", n->meta.link_url, {}, "");
  if (n->meta.kind == NodeKind::kNote) {
    return NoteText(id, [done](const Failure* f, std::pair<std::string, uint64_t> t) {
      if (f) return done(f, "", "", {}, "");
      done(nullptr, "text", t.first, {}, "");
    });
  }
  if (n->meta.kind != NodeKind::kFile || n->meta.mime.rfind("image/", 0) != 0 || n->meta.size > kMaxImage) {
    return not_viewable();
  }
  auto server = impl_->store->Node(id);
  auto full = server ? impl_->FullMeta(*server) : std::nullopt;
  if (!full) return not_viewable();
  read_image(full->content, full->mime);
}

void VaultEngine::Download(const std::vector<std::string>& ids, const std::string& dir, bool stash, Reply<int> done) {
  int started = 0;
  for (const std::string& id : ids) {
    if (stash) {
      auto s = impl_->store->StashItem(id);
      auto m = s ? impl_->FullStashMeta(*s) : std::nullopt;
      if (!m || m->content.empty()) continue;
      impl_->tm->Download(m->content, dir, RepairName(m->name, "Download"), id);
      ++started;
      continue;
    }
    auto n = impl_->store->Node(id);
    auto m = n ? impl_->FullMeta(*n) : std::nullopt;
    if (!m || m->kind != NodeKind::kFile) continue;
    const std::string tid = impl_->tm->Download(m->content, dir, RepairName(m->name, "Download"), id);
    impl_->store->Put("dl:" + tid, id + ":" + std::to_string(n->wire.version));
    ++started;
  }
  if (!started) {
    const Failure f = F(409, "not_viewable", "Only files can be downloaded (folders and notes can't, in this version).");
    return done(&f, 0);
  }
  done(nullptr, started);
}

void VaultEngine::DownloadVersion(const std::string& id, uint64_t version, const std::string& dir, Reply<int> done) {
  auto it = impl_->versions_cache.find(id);
  if (it != impl_->versions_cache.end() && impl_->keyring) {
    for (const NodeVersion& v : it->second) {
      if (v.version != version) continue;
      auto m = OpenNodeMeta(v.meta, *impl_->keyring, {impl_->acct.account_id, id, v.parent_id, v.version, v.folder});
      if (!m || m->kind != NodeKind::kFile) break;
      impl_->tm->Download(m->content, dir, RepairName(m->name, "Download"), id);
      return done(nullptr, 1);
    }
  }
  const Failure f = F(404, "not_found", "That version is gone.");
  done(&f, 0);
}

// ---------------------------------------------------------------- stash

void VaultEngine::StashAddText(const std::string& text_in, Reply<StashView> done) {
  const std::string text = text_in;
  const std::string trimmed = Trimmed(text);
  if (trimmed.empty()) {
    const Failure f = F(400, "bad_args", "Nothing to stash.");
    return done(&f, {});
  }
  if (text.size() > kMaxNoteBytes) {
    const Failure f = F(400, "too_large", "Text can be at most 4 MB.");
    return done(&f, {});
  }
  if (text.size() > kMaxStashTextBytes) {
    // Longer text becomes a file item (§4.4).
    const int64_t now = impl_->Now();
    char when[32];
    const std::time_t t = static_cast<std::time_t>(now / 1000);
    std::tm local{};
#if defined(_WIN32)
    localtime_s(&local, &t);
#else
    localtime_r(&t, &local);
#endif
    std::strftime(when, sizeof when, "%Y-%m-%d %H-%M", &local);
    const std::string name = std::string("Pasted text ") + when + ".txt";
    Target target;
    target.stash = true;
    std::string tid;
    Failure f;
    if (!UploadBegin(target, name, text.size(), "text/plain;charset=utf-8", now, &tid, &f) ||
        !UploadChunk(tid, 0, sync::ToBytes(text), &f) || !UploadEnd(tid, &f)) {
      return done(&f, {});
    }
    StashView v;
    v.id = tid;
    v.transfer_id = tid;
    v.kind = StashKind::kFile;
    v.title = v.name = name;
    v.size = text.size();
    v.state = StashView::State::kUploading;
    return done(nullptr, v);
  }
  const std::string id = NewId();
  jsonu::Obj o;
  std::string blob;
  if (IsWebUrl(trimmed) && trimmed.find('\n') == std::string::npos) {
    o.S("kind", "link").S("url", trimmed).S("title", "").S("source", "type");
  } else {
    o.S("kind", "text").S("source", "type");
    blob = text;
  }
  impl_->Enqueue(impl_->NewIntent(kStashCreate, id, jsonu::Pack(o.Str(), blob)));
  auto it = impl_->stash_overlay.find(id);
  done(nullptr, it == impl_->stash_overlay.end() ? StashView{} : impl_->StashViewOf(it->second));
}

void VaultEngine::StashDelete(const std::string& id, ReplyOk done) {
  // A placeholder of an upload: cancel it. A create not sent yet: forget it.
  for (const TransferView& t : Transfers()) {
    if (t.id == id) {
      CancelTransfer(id);
      return done(nullptr);
    }
  }
  for (const Intent& in : impl_->store->Intents()) {
    if (in.node_id == id && in.kind == kStashCreate) {
      impl_->store->RemoveIntent(in.seq);
      impl_->RebuildStashOverlay();
      impl_->NotifyStash();
      return done(nullptr);
    }
  }
  if (!impl_->store->StashItem(id)) {
    const Failure f = F(404, "not_found", "That item is gone.");
    return done(&f);
  }
  impl_->Enqueue(impl_->NewIntent(kStashDelete, id, "{}"));
  done(nullptr);
}

void VaultEngine::StashClear(Reply<int> done) {
  int64_t now = 0;
  int count = 0;
  for (const StashView& v : StashList(&now)) count += v.transfer_id.empty() ? 1 : 0;
  std::vector<int64_t> drop;
  for (const Intent& in : impl_->store->Intents()) {
    if (in.kind == kStashCreate) drop.push_back(in.seq);
  }
  for (int64_t s : drop) impl_->store->RemoveIntent(s);
  impl_->Enqueue(impl_->NewIntent(kStashClear, "stash", "{}"));
  done(nullptr, count);
}

void VaultEngine::StashToVault(const std::string& id, const std::string& folder_id, Reply<ItemView> done) {
  auto item = impl_->store->StashItem(id);
  if (!item) {
    const Failure f = F(404, "not_found", "That item is gone (or still on its way to the server).");
    return done(&f, {});
  }
  std::string folder = folder_id.empty() ? impl_->prefs.move_to_vault_folder : folder_id;
  if (!folder.empty()) {
    auto p = impl_->Look(folder);
    if (!p || !p->wire.folder || impl_->InTrashView(folder)) folder.clear();
  }
  const StashMeta& m = item->meta;
  std::string name;
  switch (m.kind) {
    case StashKind::kText: name = TitleFromText(m.text); break;
    case StashKind::kLink: name = RepairName(m.title.empty() ? HostOf(m.url) : m.title, "Link"); break;
    default: name = RepairName(m.name, "File"); break;
  }
  name = impl_->FreeName(folder, name, "", 1);
  const std::string node_id = NewId();
  jsonu::Obj o;
  o.S("folder", folder).S("node", node_id).S("name", name);
  impl_->Enqueue(impl_->NewIntent(kStashToVault, id, o.Str()));
  if (!folder_id.empty() && folder_id != impl_->prefs.move_to_vault_folder) {
    impl_->prefs.move_to_vault_folder = folder_id;  // the last "Move to Vault" folder (§4.5)
    impl_->Enqueue(impl_->NewIntent(kPrefs, "prefs", "{}"));
  }
  auto n = impl_->Look(node_id);
  done(nullptr, n ? impl_->View(*n, false) : ItemView{});
}

void VaultEngine::SetStashTtl(uint32_t ttl_seconds, Reply<uint32_t> done) {
  // The server's range (VaultInfo limits; 600 s .. 30 days by default, lower on test servers).
  const uint32_t min_ttl = impl_->have_info && impl_->info.stash_min_ttl_seconds ? impl_->info.stash_min_ttl_seconds : 600;
  const uint32_t max_ttl = impl_->have_info && impl_->info.stash_max_ttl_seconds ? impl_->info.stash_max_ttl_seconds : 2592000;
  if (ttl_seconds < min_ttl || ttl_seconds > max_ttl) {
    const Failure f = F(400, "bad_args", "The Stash lifetime is 10 minutes to 30 days.");
    return done(&f, 0);
  }
  std::weak_ptr<bool> a = impl_->alive;
  impl_->api->PutStashTtl(ttl_seconds, [this, a, done](const ApiError* err, uint32_t ttl) {
    auto l = a.lock();
    if (!l || !*l) return;
    if (err) {
      const Failure f = err->status == 0 ? F(503, "offline", "Changing the Stash lifetime needs the server.")
                                         : F(500, "internal", "The server refused the new lifetime.");
      return done(&f, 0);
    }
    impl_->ttl_seconds = ttl;
    impl_->store->Put("stash_ttl", std::to_string(ttl));
    impl_->NotifyStash();
    impl_->Kick();
    done(nullptr, ttl);
  });
}

}  // namespace veyra::vault
