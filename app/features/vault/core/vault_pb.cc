#include "app/features/vault/core/vault_pb.h"

#include "app/features/sync/core/pb.h"

namespace veyra::vault::pb {

namespace {

using W = sync::pb::Writer;

// A field reader that also hands out the raw bytes of each field (unknown fields are kept in metas).
class R {
 public:
  explicit R(const Bytes& b) : p_(b.data()), end_(b.data() + b.size()) {}
  R(const uint8_t* p, size_t n) : p_(p), end_(p + n) {}

  bool Next() {
    if (!ok_ || p_ >= end_) return false;
    start_ = p_;
    uint64_t tag = 0;
    if (!Raw(&tag) || (tag >> 3) == 0 || (tag >> 3) > 0x1fffffff) return Fail();
    field_ = static_cast<uint32_t>(tag >> 3);
    wt_ = static_cast<int>(tag & 7);
    v_ = 0;
    val_ = nullptr;
    n_ = 0;
    switch (wt_) {
      case 0:
        if (!Raw(&v_)) return Fail();
        break;
      case 1:
        if (end_ - p_ < 8) return Fail();
        p_ += 8;
        break;
      case 5:
        if (end_ - p_ < 4) return Fail();
        p_ += 4;
        break;
      case 2: {
        uint64_t n = 0;
        if (!Raw(&n) || n > static_cast<uint64_t>(end_ - p_)) return Fail();
        val_ = p_;
        n_ = static_cast<size_t>(n);
        p_ += n;
        break;
      }
      default:
        return Fail();
    }
    return true;
  }
  uint32_t f() const { return field_; }
  uint64_t U() {
    if (wt_ != 0) ok_ = false;
    return v_;
  }
  uint32_t U32() { return static_cast<uint32_t>(U()); }
  int64_t I() { return static_cast<int64_t>(U()); }
  bool B() { return U() != 0; }
  std::string S() {
    if (wt_ != 2) {
      ok_ = false;
      return {};
    }
    return std::string(reinterpret_cast<const char*>(val_), n_);
  }
  Bytes Y() {
    if (wt_ != 2) {
      ok_ = false;
      return {};
    }
    return Bytes(val_, val_ + n_);
  }
  void Keep(Bytes* unknown) const { unknown->insert(unknown->end(), start_, p_); }
  bool ok() const { return ok_; }

 private:
  bool Fail() {
    ok_ = false;
    return false;
  }
  bool Raw(uint64_t* v) {
    uint64_t r = 0;
    for (int shift = 0; shift < 64; shift += 7) {
      if (p_ >= end_) return false;
      const uint8_t b = *p_++;
      r |= static_cast<uint64_t>(b & 0x7f) << shift;
      if (!(b & 0x80)) {
        *v = r;
        return true;
      }
    }
    return false;
  }
  const uint8_t* p_;
  const uint8_t* end_;
  const uint8_t* start_ = nullptr;
  uint32_t field_ = 0;
  int wt_ = 0;
  uint64_t v_ = 0;
  const uint8_t* val_ = nullptr;
  size_t n_ = 0;
  bool ok_ = true;
};

Bytes Done(W& w, const Bytes& unknown = {}) {
  Bytes out = w.Take();
  out.insert(out.end(), unknown.begin(), unknown.end());
  return out;
}

Bytes EncDevice(const DeviceRef& d) {
  W w;
  w.String(1, d.device_id);
  w.String(2, d.device_name);
  return w.Take();
}
bool DecDevice(const Bytes& b, DeviceRef* d) {
  R r(b);
  while (r.Next()) {
    if (r.f() == 1) d->device_id = r.S();
    else if (r.f() == 2) d->device_name = r.S();
  }
  return r.ok();
}
bool EmptyDevice(const DeviceRef& d) { return d.device_id.empty() && d.device_name.empty(); }

Bytes EncThumb(const Thumbnail& t) {
  W w;
  if (!t.content.empty()) w.Message(1, EncodeContentRef(t.content));
  w.Varint(2, t.width);
  w.Varint(3, t.height);
  return w.Take();
}
bool DecThumb(const Bytes& b, Thumbnail* t) {
  R r(b);
  while (r.Next()) {
    if (r.f() == 1) {
      if (!DecodeContentRef(r.Y(), &t->content)) return false;
    } else if (r.f() == 2) {
      t->width = r.U32();
    } else if (r.f() == 3) {
      t->height = r.U32();
    }
  }
  return r.ok();
}

int AreaNum(Area a) { return static_cast<int>(a); }
Area AreaOf(uint64_t v) { return v == 2 ? Area::kStash : Area::kVault; }

}  // namespace

// ---------------------------------------------------------------- meta.proto

Bytes EncodeKeyring(const Keyring& k) {
  W w;
  for (const KeyGeneration& g : k.gens) {
    W gw;
    gw.Varint(1, g.gen);
    gw.Bytes(2, g.key);
    gw.Int64(3, g.created_ms);
    gw.Varint(4, g.ark_epoch);
    w.Message(1, gw.Take());
  }
  w.Varint(2, k.current_gen);
  w.Bytes(3, k.tag_key);
  w.Int64(4, k.created_ms);
  return w.Take();
}

std::optional<Keyring> DecodeKeyring(const Bytes& b) {
  Keyring k;
  R r(b);
  while (r.Next()) {
    switch (r.f()) {
      case 1: {
        KeyGeneration g;
        const Bytes sub = r.Y();
        R gr(sub);
        while (gr.Next()) {
          if (gr.f() == 1) g.gen = gr.U32();
          else if (gr.f() == 2) g.key = gr.Y();
          else if (gr.f() == 3) g.created_ms = gr.I();
          else if (gr.f() == 4) g.ark_epoch = gr.U32();
        }
        if (!gr.ok()) return std::nullopt;
        k.gens.push_back(std::move(g));
        break;
      }
      case 2: k.current_gen = r.U32(); break;
      case 3: k.tag_key = r.Y(); break;
      case 4: k.created_ms = r.I(); break;
      default: break;
    }
  }
  if (!r.ok()) return std::nullopt;
  return k;
}

Bytes EncodeContentRef(const ContentRef& c) {
  W w;
  w.String(1, c.content_id);
  w.Bytes(2, c.file_key);
  w.Varint(3, c.plain_size);
  w.Varint(4, c.chunk_size);
  w.Varint(5, c.cipher_size);
  w.Bytes(6, c.manifest_hash);
  w.Bytes(7, c.content_hash);
  w.String(8, c.mime);
  return w.Take();
}

bool DecodeContentRef(const Bytes& b, ContentRef* c) {
  c->chunk_size = 0;
  R r(b);
  while (r.Next()) {
    switch (r.f()) {
      case 1: c->content_id = r.S(); break;
      case 2: c->file_key = r.Y(); break;
      case 3: c->plain_size = r.U(); break;
      case 4: c->chunk_size = r.U32(); break;
      case 5: c->cipher_size = r.U(); break;
      case 6: c->manifest_hash = r.Y(); break;
      case 7: c->content_hash = r.Y(); break;
      case 8: c->mime = r.S(); break;
      default: break;
    }
  }
  return r.ok();
}

Bytes EncodeNodeMeta(const NodeMeta& m) {
  W w;
  w.Varint(1, static_cast<uint64_t>(m.kind));
  w.String(2, m.name);
  w.String(3, m.mime);
  w.Varint(4, m.size);
  if (!m.content.empty()) w.Message(5, EncodeContentRef(m.content));
  if (!m.thumb.content.empty()) w.Message(6, EncThumb(m.thumb));
  if (m.kind == NodeKind::kNote || !m.note_text.empty() || !m.note_content.empty() || m.note_monospace) {
    W nw;
    nw.String(1, m.note_text);
    if (!m.note_content.empty()) nw.Message(2, EncodeContentRef(m.note_content));
    nw.Bool(3, m.note_monospace);
    w.Message(7, nw.Take());
  }
  if (m.kind == NodeKind::kLink || !m.link_url.empty() || !m.link_title.empty() || !m.link_description.empty()) {
    W lw;
    lw.String(1, m.link_url);
    lw.String(2, m.link_title);
    lw.String(3, m.link_description);
    w.Message(8, lw.Take());
  }
  // Repeated strings keep empty entries (Go writes every element).
  for (const std::string& t : m.tags) w.Message(9, Bytes(t.begin(), t.end()));
  w.Int64(10, m.created_ms);
  w.Int64(11, m.modified_ms);
  w.Int64(12, m.file_mtime_ms);
  w.String(13, m.source);
  w.String(14, m.origin_url);
  if (!EmptyDevice(m.added_by)) w.Message(15, EncDevice(m.added_by));
  if (!EmptyDevice(m.changed_by)) w.Message(16, EncDevice(m.changed_by));
  w.Bytes(17, m.content_hash);
  return Done(w, m.unknown_fields);
}

std::optional<NodeMeta> DecodeNodeMeta(const Bytes& b) {
  NodeMeta m;
  R r(b);
  while (r.Next()) {
    switch (r.f()) {
      case 1: {
        const uint64_t k = r.U();
        m.kind = k <= 4 ? static_cast<NodeKind>(k) : NodeKind::kUnknown;
        break;
      }
      case 2: m.name = r.S(); break;
      case 3: m.mime = r.S(); break;
      case 4: m.size = r.U(); break;
      case 5:
        if (!DecodeContentRef(r.Y(), &m.content)) return std::nullopt;
        break;
      case 6:
        if (!DecThumb(r.Y(), &m.thumb)) return std::nullopt;
        break;
      case 7: {
        const Bytes sub = r.Y();
        R nr(sub);
        while (nr.Next()) {
          if (nr.f() == 1) m.note_text = nr.S();
          else if (nr.f() == 2) {
            if (!DecodeContentRef(nr.Y(), &m.note_content)) return std::nullopt;
          } else if (nr.f() == 3) m.note_monospace = nr.B();
        }
        if (!nr.ok()) return std::nullopt;
        break;
      }
      case 8: {
        const Bytes sub = r.Y();
        R lr(sub);
        while (lr.Next()) {
          if (lr.f() == 1) m.link_url = lr.S();
          else if (lr.f() == 2) m.link_title = lr.S();
          else if (lr.f() == 3) m.link_description = lr.S();
        }
        if (!lr.ok()) return std::nullopt;
        break;
      }
      case 9: m.tags.push_back(r.S()); break;
      case 10: m.created_ms = r.I(); break;
      case 11: m.modified_ms = r.I(); break;
      case 12: m.file_mtime_ms = r.I(); break;
      case 13: m.source = r.S(); break;
      case 14: m.origin_url = r.S(); break;
      case 15:
        if (!DecDevice(r.Y(), &m.added_by)) return std::nullopt;
        break;
      case 16:
        if (!DecDevice(r.Y(), &m.changed_by)) return std::nullopt;
        break;
      case 17: m.content_hash = r.Y(); break;
      default: r.Keep(&m.unknown_fields); break;
    }
  }
  if (!r.ok()) return std::nullopt;
  return m;
}

Bytes EncodeStashMeta(const StashMeta& m) {
  W w;
  w.Varint(1, static_cast<uint64_t>(m.kind));
  w.String(2, m.text);
  w.String(3, m.url);
  w.String(4, m.title);
  w.String(5, m.name);
  w.String(6, m.mime);
  w.Varint(7, m.size);
  if (!m.content.empty()) w.Message(8, EncodeContentRef(m.content));
  if (!m.thumb.content.empty()) w.Message(9, EncThumb(m.thumb));
  w.Int64(10, m.created_ms);
  if (!EmptyDevice(m.added_by)) w.Message(11, EncDevice(m.added_by));
  w.String(12, m.source);
  w.String(13, m.origin_url);
  w.Bytes(14, m.content_hash);
  return Done(w, m.unknown_fields);
}

std::optional<StashMeta> DecodeStashMeta(const Bytes& b) {
  StashMeta m;
  R r(b);
  while (r.Next()) {
    switch (r.f()) {
      case 1: {
        const uint64_t k = r.U();
        m.kind = k <= 4 ? static_cast<StashKind>(k) : StashKind::kUnknown;
        break;
      }
      case 2: m.text = r.S(); break;
      case 3: m.url = r.S(); break;
      case 4: m.title = r.S(); break;
      case 5: m.name = r.S(); break;
      case 6: m.mime = r.S(); break;
      case 7: m.size = r.U(); break;
      case 8:
        if (!DecodeContentRef(r.Y(), &m.content)) return std::nullopt;
        break;
      case 9:
        if (!DecThumb(r.Y(), &m.thumb)) return std::nullopt;
        break;
      case 10: m.created_ms = r.I(); break;
      case 11:
        if (!DecDevice(r.Y(), &m.added_by)) return std::nullopt;
        break;
      case 12: m.source = r.S(); break;
      case 13: m.origin_url = r.S(); break;
      case 14: m.content_hash = r.Y(); break;
      default: r.Keep(&m.unknown_fields); break;
    }
  }
  if (!r.ok()) return std::nullopt;
  return m;
}

Bytes EncodePrefs(const VaultPrefs& p) {
  W w;
  for (const Pin& pin : p.pins) {
    W pw;
    pw.Varint(1, static_cast<uint64_t>(pin.kind));
    pw.String(2, pin.node_id);
    pw.String(3, pin.tag);
    pw.Int64(4, pin.pinned_ms);
    w.Message(1, pw.Take());
  }
  w.String(2, p.move_to_vault_folder);
  return w.Take();
}

std::optional<VaultPrefs> DecodePrefs(const Bytes& b) {
  VaultPrefs p;
  R r(b);
  while (r.Next()) {
    if (r.f() == 1) {
      Pin pin;
      const Bytes sub = r.Y();
      R pr(sub);
      while (pr.Next()) {
        if (pr.f() == 1) pin.kind = pr.U() == 2 ? Pin::Kind::kTag : Pin::Kind::kFolder;
        else if (pr.f() == 2) pin.node_id = pr.S();
        else if (pr.f() == 3) pin.tag = pr.S();
        else if (pr.f() == 4) pin.pinned_ms = pr.I();
      }
      if (!pr.ok()) return std::nullopt;
      p.pins.push_back(std::move(pin));
    } else if (r.f() == 2) {
      p.move_to_vault_folder = r.S();
    }
  }
  if (!r.ok()) return std::nullopt;
  return p;
}

// ---------------------------------------------------------------- api.proto

Bytes EncodeUsage(const Usage& u) {
  W w;
  w.Varint(1, u.vault_bytes);
  w.Varint(2, u.trash_bytes);
  w.Varint(3, u.versions_bytes);
  w.Varint(4, u.stash_bytes);
  w.Varint(5, u.uploads_bytes);
  w.Varint(6, u.used_bytes);
  w.Varint(7, u.quota_bytes);
  w.Varint(8, u.disk_total_bytes);
  w.Varint(9, u.disk_free_bytes);
  w.Varint(10, u.reserve_bytes);
  w.Varint(11, u.available_bytes);
  w.Varint(12, u.capacity_bytes);
  w.Varint(13, u.stash_quota_bytes);
  w.Varint(14, u.damaged_contents);
  return w.Take();
}

bool DecodeUsage(const Bytes& b, Usage* u) {
  R r(b);
  while (r.Next()) {
    switch (r.f()) {
      case 1: u->vault_bytes = r.U(); break;
      case 2: u->trash_bytes = r.U(); break;
      case 3: u->versions_bytes = r.U(); break;
      case 4: u->stash_bytes = r.U(); break;
      case 5: u->uploads_bytes = r.U(); break;
      case 6: u->used_bytes = r.U(); break;
      case 7: u->quota_bytes = r.U(); break;
      case 8: u->disk_total_bytes = r.U(); break;
      case 9: u->disk_free_bytes = r.U(); break;
      case 10: u->reserve_bytes = r.U(); break;
      case 11: u->available_bytes = r.U(); break;
      case 12: u->capacity_bytes = r.U(); break;
      case 13: u->stash_quota_bytes = r.U(); break;
      case 14: u->damaged_contents = r.U32(); break;
      default: break;
    }
  }
  return r.ok();
}

Bytes EncodeVaultInfo(const VaultInfo& v) {
  W w;
  w.Bool(1, v.enabled);
  W lw;
  lw.Varint(1, v.chunk_size);
  lw.Varint(2, v.max_file_bytes);
  lw.Varint(3, v.max_stash_item_bytes);
  lw.Varint(5, v.max_batch_ops);
  lw.Varint(10, v.trash_retention_seconds);
  lw.Varint(11, v.version_retention_seconds);
  lw.Varint(12, v.max_versions);
  lw.Varint(13, v.max_parallel_chunks);
  lw.Varint(15, v.stash_min_ttl_seconds);
  lw.Varint(16, v.stash_max_ttl_seconds);
  lw.Varint(17, v.stash_default_ttl_seconds);
  w.Message(2, lw.Take());
  w.Message(3, EncodeUsage(v.usage));
  w.Varint(4, v.vault_seq);
  w.Varint(5, v.stash_seq);
  w.Varint(6, v.keyring_version);
  w.Varint(7, v.prefs_version);
  w.Int64(8, v.now_ms);
  w.Varint(9, v.stash_ttl_seconds);
  return w.Take();
}

std::optional<VaultInfo> DecodeVaultInfo(const Bytes& b) {
  VaultInfo v;
  R r(b);
  while (r.Next()) {
    switch (r.f()) {
      case 1: v.enabled = r.B(); break;
      case 2: {
        const Bytes sub = r.Y();
        R lr(sub);
        while (lr.Next()) {
          switch (lr.f()) {
            case 1: v.chunk_size = lr.U32(); break;
            case 2: v.max_file_bytes = lr.U(); break;
            case 3: v.max_stash_item_bytes = lr.U(); break;
            case 5: v.max_batch_ops = lr.U32(); break;
            case 10: v.trash_retention_seconds = lr.U32(); break;
            case 11: v.version_retention_seconds = lr.U32(); break;
            case 12: v.max_versions = lr.U32(); break;
            case 13: v.max_parallel_chunks = lr.U32(); break;
            case 15: v.stash_min_ttl_seconds = lr.U32(); break;
            case 16: v.stash_max_ttl_seconds = lr.U32(); break;
            case 17: v.stash_default_ttl_seconds = lr.U32(); break;
            default: break;
          }
        }
        if (!lr.ok()) return std::nullopt;
        break;
      }
      case 3:
        if (!DecodeUsage(r.Y(), &v.usage)) return std::nullopt;
        break;
      case 4: v.vault_seq = r.U(); break;
      case 5: v.stash_seq = r.U(); break;
      case 6: v.keyring_version = r.U(); break;
      case 7: v.prefs_version = r.U(); break;
      case 8: v.now_ms = r.I(); break;
      case 9: v.stash_ttl_seconds = r.U32(); break;
      default: break;
    }
  }
  if (!r.ok()) return std::nullopt;
  return v;
}

Bytes EncodeVersionedBlob(const VersionedBlob& v) {
  W w;
  w.Varint(1, v.version);
  w.Bytes(2, v.envelope);
  w.Int64(3, v.modified_at_ms);
  w.String(4, v.modified_by);
  return w.Take();
}

std::optional<VersionedBlob> DecodeVersionedBlob(const Bytes& b) {
  VersionedBlob v;
  R r(b);
  while (r.Next()) {
    switch (r.f()) {
      case 1: v.version = r.U(); break;
      case 2: v.envelope = r.Y(); break;
      case 3: v.modified_at_ms = r.I(); break;
      case 4: v.modified_by = r.S(); break;
      default: break;
    }
  }
  if (!r.ok()) return std::nullopt;
  return v;
}

Bytes EncodePutBlob(uint64_t expected_version, const Bytes& envelope) {
  W w;
  w.Varint(1, expected_version);
  w.Bytes(2, envelope);
  return w.Take();
}

bool DecodePutBlob(const Bytes& b, uint64_t* expected_version, Bytes* envelope) {
  R r(b);
  while (r.Next()) {
    if (r.f() == 1) *expected_version = r.U();
    else if (r.f() == 2) *envelope = r.Y();
  }
  return r.ok();
}

Bytes EncodeCreateUpload(const CreateUploadRequest& c) {
  W w;
  w.String(1, c.content_id);
  w.Varint(2, AreaNum(c.area));
  w.Varint(3, c.cipher_size);
  w.Varint(4, c.chunk_count);
  return w.Take();
}

std::optional<CreateUploadRequest> DecodeCreateUpload(const Bytes& b) {
  CreateUploadRequest c;
  c.area = Area::kVault;
  uint64_t area = 0;
  R r(b);
  while (r.Next()) {
    switch (r.f()) {
      case 1: c.content_id = r.S(); break;
      case 2: area = r.U(); break;
      case 3: c.cipher_size = r.U(); break;
      case 4: c.chunk_count = r.U32(); break;
      default: break;
    }
  }
  if (!r.ok() || (area != 1 && area != 2)) return std::nullopt;
  c.area = AreaOf(area);
  return c;
}

Bytes EncodeUploadStatus(const UploadStatus& s) {
  W w;
  w.String(1, s.content_id);
  w.Varint(2, AreaNum(s.area));
  w.Varint(3, s.cipher_size);
  w.Varint(4, s.chunk_count);
  w.Varint(5, static_cast<uint64_t>(s.state));
  w.Bytes(6, EncodeBitmap(s.received));
  w.Varint(7, s.received_count);
  w.Int64(8, s.expires_at_ms);
  return w.Take();
}

std::optional<UploadStatus> DecodeUploadStatus(const Bytes& b) {
  UploadStatus s;
  Bytes bitmap;
  R r(b);
  while (r.Next()) {
    switch (r.f()) {
      case 1: s.content_id = r.S(); break;
      case 2: s.area = AreaOf(r.U()); break;
      case 3: s.cipher_size = r.U(); break;
      case 4: s.chunk_count = r.U32(); break;
      case 5: {
        const uint64_t st = r.U();
        s.state = st == 2 ? UploadStatus::State::kCommitted
                          : st == 3 ? UploadStatus::State::kAborted : UploadStatus::State::kUploading;
        break;
      }
      case 6: bitmap = r.Y(); break;
      case 7: s.received_count = r.U32(); break;
      case 8: s.expires_at_ms = r.I(); break;
      default: break;
    }
  }
  if (!r.ok()) return std::nullopt;
  s.received = DecodeBitmap(bitmap, s.chunk_count);
  return s;
}

Bytes EncodeChunkAck(uint32_t index, uint32_t received_count, bool replayed) {
  W w;
  w.Varint(1, index);
  w.Varint(2, received_count);
  w.Bool(3, replayed);
  return w.Take();
}

Bytes EncodeWireNode(const WireNode& n) {
  W w;
  w.String(1, n.node_id);
  w.String(2, n.parent_id);
  w.Bool(3, n.folder);
  w.Varint(4, n.version);
  w.Varint(5, n.seq);
  w.String(6, n.name_tag);
  w.Bytes(7, n.meta);
  w.Varint(8, n.meta_gen);
  w.String(9, n.content_id);
  w.String(10, n.thumb_id);
  w.Varint(11, n.stored_bytes);
  w.Int64(12, n.trashed_at_ms);
  w.Int64(13, n.purge_at_ms);
  w.Int64(14, n.created_at_ms);
  w.Int64(15, n.modified_at_ms);
  w.String(16, n.created_by);
  w.String(17, n.modified_by);
  w.Varint(18, n.versions);
  w.Bool(19, n.deleted);
  w.Bool(20, n.damaged);
  return w.Take();
}

bool DecodeWireNode(const Bytes& b, WireNode* n) {
  R r(b);
  while (r.Next()) {
    switch (r.f()) {
      case 1: n->node_id = r.S(); break;
      case 2: n->parent_id = r.S(); break;
      case 3: n->folder = r.B(); break;
      case 4: n->version = r.U(); break;
      case 5: n->seq = r.U(); break;
      case 6: n->name_tag = r.S(); break;
      case 7: n->meta = r.Y(); break;
      case 8: n->meta_gen = r.U32(); break;
      case 9: n->content_id = r.S(); break;
      case 10: n->thumb_id = r.S(); break;
      case 11: n->stored_bytes = r.U(); break;
      case 12: n->trashed_at_ms = r.I(); break;
      case 13: n->purge_at_ms = r.I(); break;
      case 14: n->created_at_ms = r.I(); break;
      case 15: n->modified_at_ms = r.I(); break;
      case 16: n->created_by = r.S(); break;
      case 17: n->modified_by = r.S(); break;
      case 18: n->versions = r.U32(); break;
      case 19: n->deleted = r.B(); break;
      case 20: n->damaged = r.B(); break;
      default: break;
    }
  }
  return r.ok();
}

Bytes EncodeNodeOp(const NodeOp& op) {
  W w;
  w.Bytes(1, op.op_id);
  W o;
  switch (op.kind) {
    case NodeOp::Kind::kCreate:
      o.String(1, op.node_id);
      o.String(2, op.parent_id);
      o.Bool(3, op.folder);
      o.String(4, op.name_tag);
      o.Bytes(5, op.meta);
      o.String(6, op.content_id);
      o.String(7, op.thumb_id);
      w.Message(2, o.Take());
      break;
    case NodeOp::Kind::kUpdate:
      o.String(1, op.node_id);
      o.Varint(2, op.expected_version);
      o.String(3, op.parent_id);
      o.String(4, op.name_tag);
      o.Bytes(5, op.meta);
      o.String(6, op.content_id);
      o.String(7, op.thumb_id);
      o.Bool(8, op.trashed);
      w.Message(3, o.Take());
      break;
    case NodeOp::Kind::kPurge:
      o.String(1, op.node_id);
      o.Varint(2, op.expected_version);
      w.Message(4, o.Take());
      break;
  }
  return w.Take();
}

bool DecodeNodeOp(const Bytes& b, NodeOp* op) {
  R r(b);
  bool any = false;
  while (r.Next()) {
    if (r.f() == 1) {
      op->op_id = r.Y();
      continue;
    }
    if (r.f() < 2 || r.f() > 4) continue;
    any = true;
    op->kind = r.f() == 2 ? NodeOp::Kind::kCreate : r.f() == 3 ? NodeOp::Kind::kUpdate : NodeOp::Kind::kPurge;
    const Bytes sub = r.Y();
    R o(sub);
    while (o.Next()) {
      const uint32_t f = o.f();
      if (op->kind == NodeOp::Kind::kCreate) {
        if (f == 1) op->node_id = o.S();
        else if (f == 2) op->parent_id = o.S();
        else if (f == 3) op->folder = o.B();
        else if (f == 4) op->name_tag = o.S();
        else if (f == 5) op->meta = o.Y();
        else if (f == 6) op->content_id = o.S();
        else if (f == 7) op->thumb_id = o.S();
      } else if (op->kind == NodeOp::Kind::kUpdate) {
        if (f == 1) op->node_id = o.S();
        else if (f == 2) op->expected_version = o.U();
        else if (f == 3) op->parent_id = o.S();
        else if (f == 4) op->name_tag = o.S();
        else if (f == 5) op->meta = o.Y();
        else if (f == 6) op->content_id = o.S();
        else if (f == 7) op->thumb_id = o.S();
        else if (f == 8) op->trashed = o.B();
      } else {
        if (f == 1) op->node_id = o.S();
        else if (f == 2) op->expected_version = o.U();
      }
    }
    if (!o.ok()) return false;
  }
  return r.ok() && any;
}

Bytes EncodeNodeOpResult(const NodeOpResult& res) {
  W w;
  w.Bytes(1, res.op_id);
  w.Varint(2, static_cast<uint64_t>(res.status));
  if (res.status == NodeOpResult::Status::kApplied) w.Message(3, EncodeWireNode(res.node));
  if (res.has_current) w.Message(4, EncodeWireNode(res.current));
  w.String(5, res.error);
  w.String(6, res.existing_node_id);
  w.Bool(7, res.replayed);
  w.Varint(8, res.purged_nodes);
  return w.Take();
}

bool DecodeNodeOpResult(const Bytes& b, NodeOpResult* res) {
  R r(b);
  while (r.Next()) {
    switch (r.f()) {
      case 1: res->op_id = r.Y(); break;
      case 2: {
        const uint64_t s = r.U();
        res->status = s == 1   ? NodeOpResult::Status::kApplied
                      : s == 2 ? NodeOpResult::Status::kConflict
                               : NodeOpResult::Status::kRejected;
        break;
      }
      case 3:
        if (!DecodeWireNode(r.Y(), &res->node)) return false;
        break;
      case 4:
        res->has_current = true;
        if (!DecodeWireNode(r.Y(), &res->current)) return false;
        break;
      case 5: res->error = r.S(); break;
      case 6: res->existing_node_id = r.S(); break;
      case 7: res->replayed = r.B(); break;
      case 8: res->purged_nodes = r.U32(); break;
      default: break;
    }
  }
  return r.ok();
}

Bytes EncodeBatchRequest(const std::vector<NodeOp>& ops) {
  W w;
  for (const NodeOp& op : ops) w.Message(1, EncodeNodeOp(op));
  return w.Take();
}

std::optional<std::vector<NodeOp>> DecodeBatchRequest(const Bytes& b) {
  std::vector<NodeOp> ops;
  R r(b);
  while (r.Next()) {
    if (r.f() != 1) continue;
    NodeOp op;
    if (!DecodeNodeOp(r.Y(), &op)) return std::nullopt;
    ops.push_back(std::move(op));
  }
  if (!r.ok()) return std::nullopt;
  return ops;
}

Bytes EncodeBatchResponse(const std::vector<NodeOpResult>& results, uint64_t seq) {
  W w;
  for (const NodeOpResult& res : results) w.Message(1, EncodeNodeOpResult(res));
  w.Varint(2, seq);
  return w.Take();
}

std::optional<std::vector<NodeOpResult>> DecodeBatchResponse(const Bytes& b, uint64_t* seq) {
  std::vector<NodeOpResult> out;
  R r(b);
  while (r.Next()) {
    if (r.f() == 1) {
      NodeOpResult res;
      if (!DecodeNodeOpResult(r.Y(), &res)) return std::nullopt;
      out.push_back(std::move(res));
    } else if (r.f() == 2 && seq) {
      *seq = r.U();
    }
  }
  if (!r.ok()) return std::nullopt;
  return out;
}

Bytes EncodeStashItem(const WireStashItem& s) {
  W w;
  w.String(1, s.item_id);
  w.Varint(2, s.version);
  w.Varint(3, s.seq);
  w.Bytes(4, s.meta);
  w.Varint(5, s.meta_gen);
  w.String(6, s.content_id);
  w.String(7, s.thumb_id);
  w.Varint(8, s.stored_bytes);
  w.Int64(9, s.created_at_ms);
  w.Int64(10, s.expires_at_ms);
  w.String(11, s.created_by);
  w.Bool(12, s.deleted);
  return w.Take();
}

bool DecodeStashItem(const Bytes& b, WireStashItem* s) {
  R r(b);
  while (r.Next()) {
    switch (r.f()) {
      case 1: s->item_id = r.S(); break;
      case 2: s->version = r.U(); break;
      case 3: s->seq = r.U(); break;
      case 4: s->meta = r.Y(); break;
      case 5: s->meta_gen = r.U32(); break;
      case 6: s->content_id = r.S(); break;
      case 7: s->thumb_id = r.S(); break;
      case 8: s->stored_bytes = r.U(); break;
      case 9: s->created_at_ms = r.I(); break;
      case 10: s->expires_at_ms = r.I(); break;
      case 11: s->created_by = r.S(); break;
      case 12: s->deleted = r.B(); break;
      default: break;
    }
  }
  return r.ok();
}

Bytes EncodeCreateStashItem(const CreateStashItem& c) {
  W w;
  w.Bytes(1, c.op_id);
  w.String(2, c.item_id);
  w.Bytes(3, c.meta);
  w.String(4, c.content_id);
  w.String(5, c.thumb_id);
  return w.Take();
}

bool DecodeCreateStashItem(const Bytes& b, CreateStashItem* c) {
  R r(b);
  while (r.Next()) {
    switch (r.f()) {
      case 1: c->op_id = r.Y(); break;
      case 2: c->item_id = r.S(); break;
      case 3: c->meta = r.Y(); break;
      case 4: c->content_id = r.S(); break;
      case 5: c->thumb_id = r.S(); break;
      default: break;
    }
  }
  return r.ok();
}

Bytes EncodeCommitRequest(const CommitRequest& c) {
  W w;
  w.Bytes(1, c.manifest_hash);
  if (c.has_node) w.Message(2, EncodeNodeOp(c.node));
  if (c.has_stash_item) w.Message(3, EncodeCreateStashItem(c.stash_item));
  return w.Take();
}

std::optional<CommitRequest> DecodeCommitRequest(const Bytes& b) {
  CommitRequest c;
  R r(b);
  while (r.Next()) {
    if (r.f() == 1) {
      c.manifest_hash = r.Y();
    } else if (r.f() == 2) {
      c.has_node = true;
      if (!DecodeNodeOp(r.Y(), &c.node)) return std::nullopt;
    } else if (r.f() == 3) {
      c.has_stash_item = true;
      if (!DecodeCreateStashItem(r.Y(), &c.stash_item)) return std::nullopt;
    }
  }
  if (!r.ok()) return std::nullopt;
  return c;
}

Bytes EncodeContentInfo(const ContentInfo& c) {
  W w;
  w.String(1, c.content_id);
  w.Varint(2, AreaNum(c.area));
  w.Varint(3, static_cast<uint64_t>(c.state));
  w.Varint(4, c.cipher_size);
  w.Varint(5, c.chunk_count);
  w.Bytes(6, c.manifest_hash);
  w.Bytes(7, c.chunk_hashes);
  w.Int64(8, c.committed_at_ms);
  return w.Take();
}

bool DecodeContentInfo(const Bytes& b, ContentInfo* c) {
  R r(b);
  while (r.Next()) {
    switch (r.f()) {
      case 1: c->content_id = r.S(); break;
      case 2: c->area = AreaOf(r.U()); break;
      case 3: c->state = static_cast<int>(r.U()); break;
      case 4: c->cipher_size = r.U(); break;
      case 5: c->chunk_count = r.U32(); break;
      case 6: c->manifest_hash = r.Y(); break;
      case 7: c->chunk_hashes = r.Y(); break;
      case 8: c->committed_at_ms = r.I(); break;
      default: break;
    }
  }
  return r.ok();
}

Bytes EncodeCommitResponse(const ContentInfo& content, const CommitResult& res) {
  W w;
  w.Message(1, EncodeContentInfo(content));
  if (res.has_node_result) w.Message(2, EncodeNodeOpResult(res.node_result));
  if (res.has_stash_item) w.Message(3, EncodeStashItem(res.stash_item));
  w.String(4, res.stash_error);
  return w.Take();
}

std::optional<CommitResult> DecodeCommitResponse(const Bytes& b) {
  CommitResult c;
  R r(b);
  while (r.Next()) {
    if (r.f() == 2) {
      c.has_node_result = true;
      if (!DecodeNodeOpResult(r.Y(), &c.node_result)) return std::nullopt;
    } else if (r.f() == 3) {
      c.has_stash_item = true;
      if (!DecodeStashItem(r.Y(), &c.stash_item)) return std::nullopt;
    } else if (r.f() == 4) {
      c.stash_error = r.S();
    }
  }
  if (!r.ok()) return std::nullopt;
  return c;
}

Bytes EncodeSmallRequest(const std::vector<std::string>& ids) {
  W w;
  for (const std::string& id : ids) w.Message(1, Bytes(id.begin(), id.end()));
  return w.Take();
}

std::optional<std::vector<std::string>> DecodeSmallRequest(const Bytes& b) {
  std::vector<std::string> ids;
  R r(b);
  while (r.Next()) {
    if (r.f() == 1) ids.push_back(r.S());
  }
  if (!r.ok()) return std::nullopt;
  return ids;
}

Bytes EncodeSmallResponse(const std::vector<SmallContent>& items, const std::vector<std::string>& missing) {
  W w;
  for (const SmallContent& s : items) {
    W sw;
    sw.String(1, s.content_id);
    sw.Bytes(2, s.chunk);
    sw.Bytes(3, s.chunk_sha256);
    w.Message(1, sw.Take());
  }
  for (const std::string& id : missing) w.Message(2, Bytes(id.begin(), id.end()));
  return w.Take();
}

std::optional<std::vector<SmallContent>> DecodeSmallResponse(const Bytes& b) {
  std::vector<SmallContent> out;
  R r(b);
  while (r.Next()) {
    if (r.f() != 1) continue;
    SmallContent s;
    const Bytes sub = r.Y();
    R sr(sub);
    while (sr.Next()) {
      if (sr.f() == 1) s.content_id = sr.S();
      else if (sr.f() == 2) s.chunk = sr.Y();
      else if (sr.f() == 3) s.chunk_sha256 = sr.Y();
    }
    if (!sr.ok()) return std::nullopt;
    out.push_back(std::move(s));
  }
  if (!r.ok()) return std::nullopt;
  return out;
}

Bytes EncodeVersions(const std::vector<NodeVersion>& v) {
  W w;
  for (const NodeVersion& n : v) {
    W nw;
    nw.Varint(1, n.version);
    nw.String(2, n.parent_id);
    nw.Bool(3, n.folder);
    nw.Bytes(4, n.meta);
    nw.String(5, n.content_id);
    nw.String(6, n.thumb_id);
    nw.Varint(7, n.stored_bytes);
    nw.Int64(8, n.replaced_at_ms);
    nw.String(9, n.replaced_by);
    nw.Int64(10, n.expires_at_ms);
    w.Message(1, nw.Take());
  }
  return w.Take();
}

std::optional<std::vector<NodeVersion>> DecodeVersions(const Bytes& b) {
  std::vector<NodeVersion> out;
  R r(b);
  while (r.Next()) {
    if (r.f() != 1) continue;
    NodeVersion n;
    const Bytes sub = r.Y();
    R nr(sub);
    while (nr.Next()) {
      switch (nr.f()) {
        case 1: n.version = nr.U(); break;
        case 2: n.parent_id = nr.S(); break;
        case 3: n.folder = nr.B(); break;
        case 4: n.meta = nr.Y(); break;
        case 5: n.content_id = nr.S(); break;
        case 6: n.thumb_id = nr.S(); break;
        case 7: n.stored_bytes = nr.U(); break;
        case 8: n.replaced_at_ms = nr.I(); break;
        case 9: n.replaced_by = nr.S(); break;
        case 10: n.expires_at_ms = nr.I(); break;
        default: break;
      }
    }
    if (!nr.ok()) return std::nullopt;
    out.push_back(std::move(n));
  }
  if (!r.ok()) return std::nullopt;
  return out;
}

Bytes EncodeVaultChanges(const Page<WireNode>& p) {
  W w;
  for (const WireNode& n : p.items) w.Message(1, EncodeWireNode(n));
  w.Bool(2, p.more);
  w.Varint(3, p.next_since);
  w.Varint(4, p.head_seq);
  w.Varint(5, p.purged_seq);
  w.Int64(6, p.now_ms);
  return w.Take();
}

std::optional<Page<WireNode>> DecodeVaultChanges(const Bytes& b) {
  Page<WireNode> p;
  R r(b);
  while (r.Next()) {
    switch (r.f()) {
      case 1: {
        WireNode n;
        if (!DecodeWireNode(r.Y(), &n)) return std::nullopt;
        p.items.push_back(std::move(n));
        break;
      }
      case 2: p.more = r.B(); break;
      case 3: p.next_since = r.U(); break;
      case 4: p.head_seq = r.U(); break;
      case 5: p.purged_seq = r.U(); break;
      case 6: p.now_ms = r.I(); break;
      default: break;
    }
  }
  if (!r.ok()) return std::nullopt;
  return p;
}

Bytes EncodeStashChanges(const Page<WireStashItem>& p) {
  W w;
  for (const WireStashItem& s : p.items) w.Message(1, EncodeStashItem(s));
  w.Bool(2, p.more);
  w.Varint(3, p.next_since);
  w.Varint(4, p.head_seq);
  w.Varint(5, p.purged_seq);
  w.Int64(6, p.now_ms);
  w.Varint(7, p.ttl_seconds);
  return w.Take();
}

std::optional<Page<WireStashItem>> DecodeStashChanges(const Bytes& b) {
  Page<WireStashItem> p;
  R r(b);
  while (r.Next()) {
    switch (r.f()) {
      case 1: {
        WireStashItem s;
        if (!DecodeStashItem(r.Y(), &s)) return std::nullopt;
        p.items.push_back(std::move(s));
        break;
      }
      case 2: p.more = r.B(); break;
      case 3: p.next_since = r.U(); break;
      case 4: p.head_seq = r.U(); break;
      case 5: p.purged_seq = r.U(); break;
      case 6: p.now_ms = r.I(); break;
      case 7: p.ttl_seconds = r.U32(); break;
      default: break;
    }
  }
  if (!r.ok()) return std::nullopt;
  return p;
}

Bytes EncodeUpdateStashItem(const UpdateStashItemRequest& u) {
  W w;
  w.Bytes(1, u.op_id);
  w.Varint(2, u.expected_version);
  w.Bytes(3, u.meta);
  w.String(4, u.thumb_id);
  return w.Take();
}

std::optional<UpdateStashItemRequest> DecodeUpdateStashItem(const Bytes& b) {
  UpdateStashItemRequest u;
  R r(b);
  while (r.Next()) {
    switch (r.f()) {
      case 1: u.op_id = r.Y(); break;
      case 2: u.expected_version = r.U(); break;
      case 3: u.meta = r.Y(); break;
      case 4: u.thumb_id = r.S(); break;
      default: break;
    }
  }
  if (!r.ok()) return std::nullopt;
  return u;
}

Bytes EncodeStashToVault(const NodeOp& create) {
  W w;
  w.Message(1, EncodeNodeOp(create));
  return w.Take();
}

std::optional<NodeOp> DecodeStashToVault(const Bytes& b) {
  NodeOp op;
  bool found = false;
  R r(b);
  while (r.Next()) {
    if (r.f() == 1) {
      found = DecodeNodeOp(r.Y(), &op);
      if (!found) return std::nullopt;
    }
  }
  if (!r.ok() || !found) return std::nullopt;
  return op;
}

Bytes EncodeStashSettings(const StashSettings& s) {
  W w;
  w.Varint(1, s.ttl_seconds);
  w.Varint(2, s.default_ttl_seconds);
  w.Varint(3, s.min_ttl_seconds);
  w.Varint(4, s.max_ttl_seconds);
  w.Int64(5, s.modified_at_ms);
  return w.Take();
}

std::optional<StashSettings> DecodeStashSettings(const Bytes& b) {
  StashSettings s;
  R r(b);
  while (r.Next()) {
    switch (r.f()) {
      case 1: s.ttl_seconds = r.U32(); break;
      case 2: s.default_ttl_seconds = r.U32(); break;
      case 3: s.min_ttl_seconds = r.U32(); break;
      case 4: s.max_ttl_seconds = r.U32(); break;
      case 5: s.modified_at_ms = r.I(); break;
      default: break;
    }
  }
  if (!r.ok()) return std::nullopt;
  return s;
}

Bytes EncodePutStashSettings(uint32_t ttl_seconds) {
  W w;
  w.Varint(1, ttl_seconds);
  return w.Take();
}

std::optional<uint32_t> DecodePutStashSettings(const Bytes& b) {
  uint32_t ttl = 0;
  R r(b);
  while (r.Next()) {
    if (r.f() == 1) ttl = r.U32();
  }
  if (!r.ok()) return std::nullopt;
  return ttl;
}

Bytes EncodeCounts(uint32_t a, uint32_t b, uint64_t seq) {
  W w;
  w.Varint(1, a);
  w.Varint(2, b);
  w.Varint(3, seq);
  return w.Take();
}

Bytes EncodeClearStash(uint32_t deleted, uint64_t seq) {
  W w;
  w.Varint(1, deleted);
  w.Varint(2, seq);
  return w.Take();
}

bool DecodeClearStash(const Bytes& b, uint32_t* deleted) {
  R r(b);
  while (r.Next()) {
    if (r.f() == 1) *deleted = r.U32();
  }
  return r.ok();
}

Bytes EncodeBitmap(const std::vector<bool>& bits) {
  Bytes out((bits.size() + 7) / 8, 0);
  for (size_t i = 0; i < bits.size(); ++i) {
    if (bits[i]) out[i / 8] |= static_cast<uint8_t>(1u << (i % 8));
  }
  // proto3: an all-zero bitmap is still meaningful in length, but Go would write it as given; keep it.
  return out;
}

std::vector<bool> DecodeBitmap(const Bytes& b, uint32_t count) {
  std::vector<bool> bits(count, false);
  for (uint32_t i = 0; i < count; ++i) {
    if (i / 8 < b.size() && (b[i / 8] >> (i % 8)) & 1) bits[i] = true;
  }
  return bits;
}

}  // namespace veyra::vault::pb
