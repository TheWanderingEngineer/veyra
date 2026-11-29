// An in-memory fake of the Veyra Vault and Stash server (docs/VAULT_SPEC.md §5, §6, §8, §9) as a sync::Transport,
// plus a manual-clock Env and a fake AccountLink, for tests/unit/vault_*_test.cc. It enforces what the client relies
// on: CAS versions, op_id replays, unique name tags among live nodes, parent / cycle / trash checks, versions kept on
// content changes, trash subtree purge with tombstones, upload geometry, chunk SHA-256 and lengths, manifest checks,
// commit with an attached op in one step, stash lifetime and expiry, change feeds with paging and 410 after
// compaction. Failure injection: offline, dropped answers (applied but lost), chunk errors, stalls.

#pragma once

#include <algorithm>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "app/features/sync/core/env.h"
#include "app/features/sync/core/pb.h"
#include "app/features/sync/core/protocol_crypto.h"
#include "app/features/vault/core/account_link.h"
#include "app/features/vault/core/chunk_layout.h"
#include "app/features/vault/core/vault_crypto.h"
#include "app/features/vault/core/vault_pb.h"

namespace vault_test {

using veyra::vault::Bytes;
namespace v = veyra::vault;
namespace vpb = veyra::vault::pb;

class FakeEnv : public veyra::sync::Env {
 public:
  int64_t NowMs() override { return now_; }
  void PostDelayed(int64_t delay_ms, std::function<void()> task) override {
    std::lock_guard<std::mutex> l(m_);
    tasks_.push_back({now_ + std::max<int64_t>(0, delay_ms), seq_++, std::move(task)});
  }
  void PostToMain(std::function<void()> task) override { PostDelayed(0, std::move(task)); }
  void RunInBackground(std::function<void()> work, std::function<void()> reply) override {
    work();
    PostDelayed(0, std::move(reply));
  }
  bool KeyPut(std::string_view name, const Bytes& secret) override {
    keys_[std::string(name)] = secret;
    return true;
  }
  veyra::crypto::KeystoreItem KeyRead(std::string_view name) override {
    veyra::crypto::KeystoreItem item;
    if (keystore_locked) {
      item.status = veyra::crypto::KeystoreStatus::kError;
      return item;
    }
    auto it = keys_.find(std::string(name));
    if (it == keys_.end()) return item;
    item.status = veyra::crypto::KeystoreStatus::kOk;
    item.value = it->second;
    return item;
  }
  bool keystore_locked = false;  // every read is refused (kError), as a Keychain after an update
  bool KeyDelete(std::string_view name) override {
    keys_.erase(std::string(name));
    return true;
  }
  std::string Platform() override { return "test-x64"; }

  // Runs due tasks; advances the clock to the next task only up to |until|.
  void RunUntil(int64_t until) {
    for (int guard = 0; guard < 2000000; ++guard) {
      Task t;
      {
        std::lock_guard<std::mutex> l(m_);
        if (tasks_.empty()) break;
        auto it = std::min_element(tasks_.begin(), tasks_.end(), [](const Task& a, const Task& b) {
          return a.at != b.at ? a.at < b.at : a.seq < b.seq;
        });
        if (it->at > until) break;
        t = std::move(*it);
        tasks_.erase(it);
      }
      if (t.at > now_) now_ = t.at;
      t.fn();
    }
    if (until > now_) now_ = until;
  }
  void RunFor(int64_t ms) { RunUntil(now_ + ms); }

  std::map<std::string, Bytes> keys_;
  int64_t now_ = 1'795'000'000'000;

 private:
  struct Task {
    int64_t at = 0;
    uint64_t seq = 0;
    std::function<void()> fn;
  };
  std::mutex m_;
  std::vector<Task> tasks_;
  uint64_t seq_ = 0;
};

class FakeAccount : public v::AccountLink {
 public:
  FakeAccount(std::string device_id, std::string device_name) {
    info_.signed_in = true;
    info_.server = "http://fake";
    info_.server_id = "SERVER";
    info_.account_id = "ACCOUNT";
    info_.device_id = std::move(device_id);
    info_.device_name = std::move(device_name);
    info_.epoch = 1;
    info_.server_has_vault = true;
  }
  v::AccountInfo Info() const override { return info_; }
  std::optional<Bytes> Ark(uint32_t epoch) const override {
    auto it = arks_->find(epoch);
    if (it == arks_->end() || (epoch != info_.epoch && epoch + 1 != info_.epoch)) return std::nullopt;
    return it->second;
  }
  void Token(std::function<void(const std::string&, const std::string&)> done) override {
    done("", "tok-" + info_.device_id);
  }
  void ForgetToken() override {}
  std::map<std::string, std::string> DeviceNames() const override { return {}; }
  bool Metered() const override { return metered_; }
  bool MeteredPauseAll() const override { return false; }
  void AddObserver(Observer* o) override { observers_.insert(o); }
  void RemoveObserver(Observer* o) override { observers_.erase(o); }

  void Notify() {
    auto copy = observers_;
    for (Observer* o : copy) o->OnAccountChanged();
  }
  // Every device of the account shares the ARKs (by epoch).
  std::shared_ptr<std::map<uint32_t, Bytes>> arks_ = std::make_shared<std::map<uint32_t, Bytes>>();
  v::AccountInfo info_;
  bool metered_ = false;
  std::set<Observer*> observers_;
};

class FakeVaultServer : public veyra::sync::Transport {
 public:
  explicit FakeVaultServer(FakeEnv* env) : env_(env) {}

  void Send(const std::string&, const veyra::sync::HttpRequest& req,
            std::function<void(veyra::sync::HttpResponse)> done) override {
    ++requests_;
    if (req.method == "PUT" && req.path.find("/chunks/") != std::string::npos) ++chunk_puts_;
    veyra::sync::HttpResponse r;
    if (offline_ || (offline_after_ >= 0 && requests_ > offline_after_)) {
      r.net_error = "offline";
    } else {
      r = Handle(req);
      if (drop_answers_ > 0) {  // applied, but the answer never arrives
        --drop_answers_;
        r = veyra::sync::HttpResponse{};
        r.net_error = "lost";
      }
    }
    env_->PostDelayed(latency_ms_, [done = std::move(done), r = std::move(r)]() mutable { done(std::move(r)); });
  }

  std::unique_ptr<Stream> OpenEvents(const std::string&, const std::string&, std::function<void(int)> on_open,
                                     std::function<void(std::string_view)>, std::function<void()> on_end) override {
    env_->PostDelayed(1, [on_open, on_end] {
      on_open(503);
      on_end();
    });
    return std::make_unique<Stream>();
  }

  // ---- state ----
  struct NodeRec {
    v::WireNode n;
    Bytes last_op;
    bool purged = false;
  };
  struct Content {
    v::Area area = v::Area::kVault;
    uint64_t cipher_size = 0;
    uint32_t count = 0;
    std::map<uint32_t, Bytes> chunks;
    bool committed = false;
    bool aborted = false;
    Bytes manifest;
  };
  struct StashRec {
    v::WireStashItem s;
    Bytes last_op;
  };

  uint64_t vault_seq_ = 0, stash_seq_ = 0, vault_purged_ = 0, stash_purged_ = 0;
  std::map<std::string, NodeRec> nodes_;
  std::map<std::string, std::vector<v::NodeVersion>> versions_;
  std::map<std::string, Content> contents_;
  std::map<std::string, StashRec> stash_;
  uint32_t ttl_ = 86400;
  v::VersionedBlob keyring_, prefs_;
  bool vault_enabled_ = true;

  // ---- failure injection ----
  bool offline_ = false;
  int offline_after_ = -1;          // requests beyond this count fail (network)
  int drop_answers_ = 0;
  int fail_chunk_puts_ = 0;         // next N chunk PUTs answer |fail_chunk_status_|
  int fail_chunk_status_ = 503;
  std::string fail_chunk_code_ = "internal";
  int corrupt_chunk_gets_ = 0;      // next N chunk GETs flip a byte (header sha stays the original)
  bool quota_full_ = false;
  int latency_ms_ = 1;
  int requests_ = 0, chunk_puts_ = 0;

  // Compaction: tombstones go, purged_seq rises (clients below it get 410).
  void Compact() {
    for (auto it = nodes_.begin(); it != nodes_.end();) {
      if (it->second.purged) {
        it = nodes_.erase(it);
      } else {
        ++it;
      }
    }
    vault_purged_ = vault_seq_;
  }

  // The server's stash expiry job (§9).
  void ExpireStash() {
    const int64_t now = env_->NowMs();
    for (auto& [id, r] : stash_) {
      if (!r.s.deleted && r.s.created_at_ms + static_cast<int64_t>(ttl_) * 1000 <= now) {
        r.s.deleted = true;
        r.s.seq = ++stash_seq_;
        if (!r.s.content_id.empty()) contents_.erase(r.s.content_id);
      }
    }
  }

  const v::WireNode* Node(const std::string& id) const {
    auto it = nodes_.find(id);
    return it == nodes_.end() || it->second.purged ? nullptr : &it->second.n;
  }
  size_t LiveNodes() const {
    size_t n = 0;
    for (const auto& [id, r] : nodes_) n += r.purged ? 0 : 1;
    return n;
  }
  size_t CommittedContents() const {
    size_t n = 0;
    for (const auto& [id, c] : contents_) n += c.committed ? 1 : 0;
    return n;
  }

 private:
  using Req = veyra::sync::HttpRequest;
  using Resp = veyra::sync::HttpResponse;

  static Resp Ok(Bytes body) {
    Resp r;
    r.status = 200;
    r.body = std::move(body);
    return r;
  }
  static Resp Err(int status, const std::string& code) {
    veyra::sync::pb::Writer w;
    w.String(1, code);
    w.String(2, code);
    Resp r;
    r.status = status;
    r.body = w.Take();
    return r;
  }
  std::string DeviceOf(const Req& req) const { return req.bearer.rfind("tok-", 0) == 0 ? req.bearer.substr(4) : ""; }
  static bool Starts(const std::string& s, const std::string& p) { return s.rfind(p, 0) == 0; }
  static std::vector<std::string> Split(const std::string& path) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : path.substr(0, path.find('?'))) {
      if (c == '/') {
        if (!cur.empty()) out.push_back(cur);
        cur.clear();
      } else {
        cur += c;
      }
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
  }
  static uint64_t QueryNum(const std::string& path, const std::string& key) {
    const size_t q = path.find('?');
    if (q == std::string::npos) return 0;
    std::string rest = path.substr(q + 1);
    size_t pos = 0;
    while (pos < rest.size()) {
      size_t amp = rest.find('&', pos);
      std::string kv = rest.substr(pos, amp == std::string::npos ? std::string::npos : amp - pos);
      const size_t eq = kv.find('=');
      if (eq != std::string::npos && kv.substr(0, eq) == key) return std::stoull(kv.substr(eq + 1));
      if (amp == std::string::npos) break;
      pos = amp + 1;
    }
    return 0;
  }

  bool InTrash(const std::string& id) const {
    std::string cur = id;
    for (int d = 0; !cur.empty() && d < 70; ++d) {
      const v::WireNode* n = Node(cur);
      if (!n) return false;
      if (n->trashed_at_ms) return true;
      cur = n->parent_id;
    }
    return false;
  }
  // A live node (not purged, not itself a trash root) holding |tag| in |parent|.
  std::string NameHolder(const std::string& parent, const std::string& tag, const std::string& except) const {
    for (const auto& [id, r] : nodes_) {
      if (r.purged || id == except || r.n.trashed_at_ms) continue;
      if (r.n.parent_id == parent && r.n.name_tag == tag) return id;
    }
    return {};
  }
  std::string ParentProblem(const std::string& parent) const {
    if (parent.empty()) return {};
    const v::WireNode* p = Node(parent);
    if (!p) return "parent_not_found";
    if (!p->folder) return "parent_not_folder";
    if (InTrash(parent)) return "parent_trashed";
    return {};
  }
  bool ContentOk(const std::string& cid, v::Area area) const {
    if (cid.empty()) return true;
    auto it = contents_.find(cid);
    return it != contents_.end() && it->second.committed && it->second.area == area;
  }
  uint64_t Stored(const v::WireNode& n) const {
    uint64_t s = 0;
    for (const std::string* c : {&n.content_id, &n.thumb_id}) {
      auto it = contents_.find(*c);
      if (it != contents_.end()) s += it->second.cipher_size;
    }
    return s;
  }

  v::NodeOpResult ApplyOp(const v::NodeOp& op, const std::string& device) {
    v::NodeOpResult r;
    r.op_id = op.op_id;
    const int64_t now = env_->NowMs();
    auto it = nodes_.find(op.node_id);
    NodeRec* rec = it == nodes_.end() || it->second.purged ? nullptr : &it->second;
    if (rec && !op.op_id.empty() && rec->last_op == op.op_id) {
      r.status = v::NodeOpResult::Status::kApplied;
      r.replayed = true;
      r.node = rec->n;
      return r;
    }
    auto conflict = [&](const char* code) {
      r.status = v::NodeOpResult::Status::kConflict;
      r.error = code;
      if (rec) {
        r.has_current = true;
        r.current = rec->n;
      }
      return r;
    };
    auto reject = [&](const std::string& code) {
      r.status = v::NodeOpResult::Status::kRejected;
      r.error = code;
      return r;
    };
    if (op.kind == v::NodeOp::Kind::kCreate) {
      if (rec) return conflict("node_exists");
      if (!v::IsValidId(op.node_id)) return reject("bad_request");
      if (auto p = ParentProblem(op.parent_id); !p.empty()) return reject(p);
      if (op.folder && !op.content_id.empty()) return reject("bad_request");
      if (!ContentOk(op.content_id, v::Area::kVault) || !ContentOk(op.thumb_id, v::Area::kVault)) {
        return reject("content_not_found");
      }
      if (op.meta.size() > v::kMaxMetaEnvelope) return reject("meta_too_large");
      if (std::string h = NameHolder(op.parent_id, op.name_tag, ""); !h.empty()) {
        r.status = v::NodeOpResult::Status::kConflict;
        r.error = "name_taken";
        r.existing_node_id = h;
        return r;
      }
      NodeRec n;
      n.n.node_id = op.node_id;
      n.n.parent_id = op.parent_id;
      n.n.folder = op.folder;
      n.n.version = 1;
      n.n.seq = ++vault_seq_;
      n.n.name_tag = op.name_tag;
      n.n.meta = op.meta;
      n.n.meta_gen = v::EnvelopeGen(op.meta).value_or(0);
      n.n.content_id = op.content_id;
      n.n.thumb_id = op.thumb_id;
      n.n.created_at_ms = n.n.modified_at_ms = now;
      n.n.created_by = n.n.modified_by = device;
      n.n.stored_bytes = Stored(n.n);
      n.last_op = op.op_id;
      nodes_[op.node_id] = n;
      r.status = v::NodeOpResult::Status::kApplied;
      r.node = n.n;
      return r;
    }
    if (!rec) return reject("not_found");
    if (op.expected_version != rec->n.version) return conflict("version_conflict");
    if (op.kind == v::NodeOp::Kind::kPurge) {
      if (!rec->n.trashed_at_ms) return reject("not_trashed");
      uint32_t count = 0;
      std::vector<std::string> todo{op.node_id};
      while (!todo.empty()) {
        const std::string cur = todo.back();
        todo.pop_back();
        for (auto& [id, x] : nodes_) {
          if (!x.purged && x.n.parent_id == cur) todo.push_back(id);
        }
        NodeRec& x = nodes_[cur];
        x.purged = true;
        x.n = v::WireNode{};
        x.n.node_id = cur;
        x.n.deleted = true;
        x.n.seq = ++vault_seq_;
        versions_.erase(cur);
        ++count;
      }
      r.status = v::NodeOpResult::Status::kApplied;
      r.node = nodes_[op.node_id].n;
      r.purged_nodes = count;
      return r;
    }
    // update
    const std::string parent_before = rec->n.parent_id;
    if (InTrash(rec->n.parent_id)) return reject("in_trash");
    if (op.parent_id != rec->n.parent_id) {
      if (auto p = ParentProblem(op.parent_id); !p.empty()) return reject(p);
      std::string cur = op.parent_id;
      for (int d = 0; !cur.empty() && d < 70; ++d) {
        if (cur == op.node_id) return reject("cycle");
        const v::WireNode* p = Node(cur);
        cur = p ? p->parent_id : std::string();
      }
    }
    if (!op.trashed && rec->n.trashed_at_ms && !op.parent_id.empty()) {
      if (auto p = ParentProblem(op.parent_id); !p.empty()) return reject(p);
    }
    if (!ContentOk(op.content_id, v::Area::kVault) || !ContentOk(op.thumb_id, v::Area::kVault)) {
      return reject("content_not_found");
    }
    if (rec->n.folder && !op.content_id.empty()) return reject("bad_request");
    const bool will_be_live = !op.trashed;
    if (will_be_live) {
      if (std::string h = NameHolder(op.parent_id, op.name_tag, op.node_id); !h.empty()) {
        r.status = v::NodeOpResult::Status::kConflict;
        r.error = "name_taken";
        r.existing_node_id = h;
        r.has_current = true;
        r.current = rec->n;
        return r;
      }
    }
    if (op.content_id != rec->n.content_id) {
      v::NodeVersion ver;
      ver.version = rec->n.version;
      ver.parent_id = rec->n.parent_id;
      ver.folder = rec->n.folder;
      ver.meta = rec->n.meta;
      ver.content_id = rec->n.content_id;
      ver.thumb_id = rec->n.thumb_id;
      ver.stored_bytes = rec->n.stored_bytes;
      ver.replaced_at_ms = now;
      ver.replaced_by = device;
      ver.expires_at_ms = now + 30LL * 86400 * 1000;
      auto& list = versions_[op.node_id];
      list.insert(list.begin(), ver);
      if (list.size() > 20) list.resize(20);
    }
    rec->n.parent_id = op.parent_id;
    rec->n.name_tag = op.name_tag;
    rec->n.meta = op.meta;
    rec->n.meta_gen = v::EnvelopeGen(op.meta).value_or(0);
    rec->n.content_id = op.content_id;
    rec->n.thumb_id = op.thumb_id;
    if (op.trashed && !rec->n.trashed_at_ms) {
      rec->n.trashed_at_ms = now;
      rec->n.purge_at_ms = now + 30LL * 86400 * 1000;
    } else if (!op.trashed) {
      rec->n.trashed_at_ms = rec->n.purge_at_ms = 0;
    }
    rec->n.version += 1;
    rec->n.seq = ++vault_seq_;
    rec->n.modified_at_ms = now;
    rec->n.modified_by = device;
    rec->n.versions = static_cast<uint32_t>(versions_[op.node_id].size());
    rec->n.stored_bytes = Stored(rec->n);
    rec->last_op = op.op_id;
    (void)parent_before;
    r.status = v::NodeOpResult::Status::kApplied;
    r.node = rec->n;
    return r;
  }

  Resp CreateStash(const v::CreateStashItem& c, const std::string& device, std::string* error) {
    auto it = stash_.find(c.item_id);
    if (it != stash_.end()) {
      if (it->second.last_op == c.op_id) return Ok(vpb::EncodeStashItem(it->second.s));
      *error = "version_conflict";
      return Err(409, "version_conflict");
    }
    if (!c.content_id.empty() && !ContentOk(c.content_id, v::Area::kStash)) {
      *error = "content_not_found";
      return Err(400, "content_not_found");
    }
    StashRec r;
    r.s.item_id = c.item_id;
    r.s.version = 1;
    r.s.seq = ++stash_seq_;
    r.s.meta = c.meta;
    r.s.meta_gen = v::EnvelopeGen(c.meta).value_or(0);
    r.s.content_id = c.content_id;
    r.s.thumb_id = c.thumb_id;
    r.s.created_at_ms = env_->NowMs();
    r.s.expires_at_ms = r.s.created_at_ms + static_cast<int64_t>(ttl_) * 1000;
    r.s.created_by = device;
    r.last_op = c.op_id;
    stash_[c.item_id] = r;
    return Ok(vpb::EncodeStashItem(r.s));
  }

  Resp Handle(const Req& req) {
    const std::vector<std::string> p = Split(req.path);
    const std::string device = DeviceOf(req);
    if (p.size() < 2 || p[0] != "v1") return Err(404, "not_found");
    if (!vault_enabled_ && (p[1] == "vault" || p[1] == "stash")) return Err(404, "http_404");
    if (p[1] == "vault") {
      const std::string r = p.size() > 2 ? p[2] : "";
      if (r == "info" && req.method == "GET") {
        v::VaultInfo vi;
        vi.enabled = true;
        vi.vault_seq = vault_seq_;
        vi.stash_seq = stash_seq_;
        vi.keyring_version = keyring_.version;
        vi.prefs_version = prefs_.version;
        vi.now_ms = env_->NowMs();
        vi.stash_ttl_seconds = ttl_;
        vi.usage.capacity_bytes = 1ull << 40;
        vi.usage.available_bytes = quota_full_ ? 0 : 1ull << 39;
        return Ok(vpb::EncodeVaultInfo(vi));
      }
      if (r == "keyring" || r == "prefs") {
        v::VersionedBlob& b = r == "keyring" ? keyring_ : prefs_;
        if (req.method == "GET") return b.version ? Ok(vpb::EncodeVersionedBlob(b)) : Err(404, "not_found");
        uint64_t expected = 0;
        Bytes envelope;
        vpb::DecodePutBlob(req.body, &expected, &envelope);
        if (expected != b.version) return Err(409, "version_conflict");
        b.version = expected + 1;
        b.envelope = envelope;
        b.modified_at_ms = env_->NowMs();
        b.modified_by = device;
        return Ok(vpb::EncodeVersionedBlob(b));
      }
      if (r == "uploads") return Uploads(req, p, device);
      if (r == "contents") return Contents(req, p);
      if (r == "changes") {
        const uint64_t since = QueryNum(req.path, "since"), limit = std::max<uint64_t>(1, QueryNum(req.path, "limit"));
        const uint64_t purged = QueryNum(req.path, "purged");
        if (since > 0 && since < vault_purged_ && purged != vault_purged_) return Err(410, "resync_required");
        std::vector<v::WireNode> all;
        for (const auto& [id, rec] : nodes_) {
          if (rec.n.seq > since) all.push_back(rec.n);
        }
        std::sort(all.begin(), all.end(), [](const v::WireNode& a, const v::WireNode& b) { return a.seq < b.seq; });
        v::Page<v::WireNode> page;
        for (const v::WireNode& n : all) {
          if (page.items.size() >= limit) {
            page.more = true;
            break;
          }
          page.items.push_back(n);
        }
        page.next_since = page.items.empty() ? std::max(since, vault_seq_) : page.items.back().seq;
        if (!page.more) page.next_since = vault_seq_;
        page.head_seq = vault_seq_;
        page.purged_seq = vault_purged_;
        page.now_ms = env_->NowMs();
        return Ok(vpb::EncodeVaultChanges(page));
      }
      if (r == "nodes" && p.size() == 4 && p[3] == "batch") {
        auto ops = vpb::DecodeBatchRequest(req.body);
        if (!ops || ops->size() > 200) return Err(400, "bad_request");
        std::vector<v::NodeOpResult> res;
        for (const v::NodeOp& op : *ops) res.push_back(ApplyOp(op, device));
        return Ok(vpb::EncodeBatchResponse(res, vault_seq_));
      }
      if (r == "nodes" && p.size() == 5 && p[4] == "versions") {
        auto it = versions_.find(p[3]);
        return Ok(vpb::EncodeVersions(it == versions_.end() ? std::vector<v::NodeVersion>{} : it->second));
      }
      if (r == "nodes" && p.size() == 4) {
        auto it = nodes_.find(p[3]);
        if (it == nodes_.end()) return Err(404, "not_found");
        return Ok(vpb::EncodeWireNode(it->second.n));
      }
      if (r == "trash" && req.method == "DELETE") {
        std::vector<std::string> roots;
        for (const auto& [id, rec] : nodes_) {
          if (!rec.purged && rec.n.trashed_at_ms) roots.push_back(id);
        }
        for (const std::string& id : roots) {
          v::NodeOp op;
          op.kind = v::NodeOp::Kind::kPurge;
          op.node_id = id;
          op.expected_version = nodes_[id].n.version;
          ApplyOp(op, device);
        }
        return Ok(vpb::EncodeCounts(static_cast<uint32_t>(roots.size()), 0, vault_seq_));
      }
      return Err(404, "not_found");
    }
    if (p[1] == "stash") {
      const std::string r = p.size() > 2 ? p[2] : "";
      if (r == "settings") {
        if (req.method == "PUT") {
          auto ttl = vpb::DecodePutStashSettings(req.body);
          if (!ttl || *ttl < min_ttl_ || *ttl > 2592000) return Err(400, "bad_request");
          ttl_ = *ttl;
          ++stash_seq_;  // §9: the settings PUT bumps the stash seq
        }
        vpb::StashSettings s;
        s.ttl_seconds = ttl_;
        s.default_ttl_seconds = 86400;
        s.min_ttl_seconds = min_ttl_;
        s.max_ttl_seconds = 2592000;
        return Ok(vpb::EncodeStashSettings(s));
      }
      if (r == "changes") {
        const uint64_t since = QueryNum(req.path, "since"), limit = std::max<uint64_t>(1, QueryNum(req.path, "limit"));
        std::vector<v::WireStashItem> all;
        for (const auto& [id, rec] : stash_) {
          if (rec.s.seq > since) {
            v::WireStashItem s = rec.s;
            s.expires_at_ms = s.created_at_ms + static_cast<int64_t>(ttl_) * 1000;
            all.push_back(s);
          }
        }
        std::sort(all.begin(), all.end(), [](const auto& a, const auto& b) { return a.seq < b.seq; });
        v::Page<v::WireStashItem> page;
        for (const auto& s : all) {
          if (page.items.size() >= limit) {
            page.more = true;
            break;
          }
          page.items.push_back(s);
        }
        page.next_since = page.more ? page.items.back().seq : stash_seq_;
        page.head_seq = stash_seq_;
        page.now_ms = env_->NowMs();
        page.ttl_seconds = ttl_;
        return Ok(vpb::EncodeStashChanges(page));
      }
      if (r == "items" && p.size() == 3) {
        if (req.method == "POST") {
          v::CreateStashItem c;
          if (!vpb::DecodeCreateStashItem(req.body, &c)) return Err(400, "bad_request");
          std::string error;
          return CreateStash(c, device, &error);
        }
        if (req.method == "DELETE") {
          uint32_t n = 0;
          for (auto& [id, rec] : stash_) {
            if (rec.s.deleted) continue;
            rec.s.deleted = true;
            rec.s.seq = ++stash_seq_;
            ++n;
          }
          return Ok(vpb::EncodeClearStash(n, stash_seq_));
        }
      }
      if (r == "items" && p.size() >= 4) {
        auto it = stash_.find(p[3]);
        if (p.size() == 5 && p[4] == "to-vault") {
          if (it == stash_.end() || it->second.s.deleted) return Err(404, "not_found");
          auto op = vpb::DecodeStashToVault(req.body);
          if (!op) return Err(400, "bad_request");
          if (op->content_id != it->second.s.content_id || op->thumb_id != it->second.s.thumb_id) {
            return Err(400, "bad_request");
          }
          // The contents move to the Vault area (no upload).
          for (const std::string* c : {&op->content_id, &op->thumb_id}) {
            if (!c->empty()) contents_[*c].area = v::Area::kVault;
          }
          v::NodeOpResult res = ApplyOp(*op, device);
          if (res.status == v::NodeOpResult::Status::kApplied) {
            it->second.s.deleted = true;
            it->second.s.seq = ++stash_seq_;
          } else {
            for (const std::string* c : {&op->content_id, &op->thumb_id}) {
              if (!c->empty()) contents_[*c].area = v::Area::kStash;
            }
          }
          return Ok(vpb::EncodeNodeOpResult(res));
        }
        if (it == stash_.end()) return Err(404, "not_found");
        if (req.method == "DELETE") {
          if (!it->second.s.deleted) {
            it->second.s.deleted = true;
            it->second.s.seq = ++stash_seq_;
          }
          return Ok(vpb::EncodeStashItem(it->second.s));
        }
        if (req.method == "PATCH") {
          auto u = vpb::DecodeUpdateStashItem(req.body);
          if (!u) return Err(400, "bad_request");
          if (u->expected_version != it->second.s.version) return Err(409, "version_conflict");
          it->second.s.meta = u->meta;
          it->second.s.thumb_id = u->thumb_id;
          it->second.s.version += 1;
          it->second.s.seq = ++stash_seq_;
          return Ok(vpb::EncodeStashItem(it->second.s));
        }
      }
      return Err(404, "not_found");
    }
    return Err(404, "not_found");
  }

  Resp Uploads(const Req& req, const std::vector<std::string>& p, const std::string& device) {
    if (p.size() == 3 && req.method == "POST") {
      auto c = vpb::DecodeCreateUpload(req.body);
      if (!c || !v::IsValidId(c->content_id) || !v::PlausibleGeometry(c->cipher_size, c->chunk_count)) {
        return Err(400, "bad_request");
      }
      if (quota_full_) return Err(507, "quota_exceeded");
      auto it = contents_.find(c->content_id);
      if (it != contents_.end()) {
        if (it->second.cipher_size != c->cipher_size || it->second.count != c->chunk_count ||
            it->second.area != c->area) {
          return Err(409, "upload_mismatch");
        }
      } else {
        Content& n = contents_[c->content_id];
        n.area = c->area;
        n.cipher_size = c->cipher_size;
        n.count = c->chunk_count;
      }
      return Ok(vpb::EncodeUploadStatus(Status(c->content_id)));
    }
    if (p.size() < 4) return Err(404, "not_found");
    const std::string cid = p[3];
    auto it = contents_.find(cid);
    if (it == contents_.end() || it->second.aborted) return Err(404, "not_found");
    Content& c = it->second;
    if (p.size() == 4 && req.method == "GET") return Ok(vpb::EncodeUploadStatus(Status(cid)));
    if (p.size() == 4 && req.method == "DELETE") {
      if (c.committed) return Err(409, "upload_committed");
      c.aborted = true;
      return Ok(vpb::EncodeUploadStatus(Status(cid)));
    }
    if (p.size() == 6 && p[4] == "chunks" && req.method == "PUT") {
      if (fail_chunk_puts_ > 0) {
        --fail_chunk_puts_;
        return Err(fail_chunk_status_, fail_chunk_code_);
      }
      const uint32_t index = static_cast<uint32_t>(std::stoul(p[5]));
      if (index >= c.count) return Err(400, "bad_request");
      const uint64_t want = index + 1 < c.count ? v::kChunkStride : c.cipher_size - (c.count - 1) * v::kChunkStride;
      if (req.body.size() != want) return Err(400, "bad_chunk_length");
      if (req.content_type != "application/octet-stream") return Err(400, "bad_request");
      std::string header;
      for (const auto& [k, val] : req.headers) {
        if (k == "Veyra-Chunk-Sha256") header = val;
      }
      const Bytes sha = v::Sha256(req.body.data(), req.body.size());
      if (veyra::sync::B64u(sha) != header) return Err(422, "chunk_hash_mismatch");
      auto have = c.chunks.find(index);
      if (have != c.chunks.end()) {
        if (v::Sha256(have->second.data(), have->second.size()) == sha) {
          return Ok(vpb::EncodeChunkAck(index, static_cast<uint32_t>(c.chunks.size()), true));
        }
        return Err(409, "chunk_mismatch");
      }
      c.chunks[index] = req.body;
      return Ok(vpb::EncodeChunkAck(index, static_cast<uint32_t>(c.chunks.size()), false));
    }
    if (p.size() == 5 && p[4] == "commit" && req.method == "POST") {
      auto cr = vpb::DecodeCommitRequest(req.body);
      if (!cr) return Err(400, "bad_request");
      if (!c.committed) {
        if (c.chunks.size() != c.count) return Err(409, "chunks_missing");
        std::vector<Bytes> shas;
        for (uint32_t i = 0; i < c.count; ++i) shas.push_back(v::Sha256(c.chunks[i].data(), c.chunks[i].size()));
        if (v::ManifestHash(c.count, c.cipher_size, shas) != cr->manifest_hash) return Err(422, "manifest_mismatch");
        c.committed = true;
        c.manifest = cr->manifest_hash;
      }
      v::CommitResult res;
      if (cr->has_node) {
        res.has_node_result = true;
        res.node_result = ApplyOp(cr->node, device);
      } else if (cr->has_stash_item) {
        std::string error;
        Resp s = CreateStash(cr->stash_item, device, &error);
        if (s.status == 200) {
          res.has_stash_item = true;
          vpb::DecodeStashItem(s.body, &res.stash_item);
        } else {
          res.stash_error = error;
        }
      }
      vpb::ContentInfo info;
      info.content_id = cid;
      info.area = c.area;
      info.state = 2;
      info.cipher_size = c.cipher_size;
      info.chunk_count = c.count;
      info.manifest_hash = c.manifest;
      return Ok(vpb::EncodeCommitResponse(info, res));
    }
    return Err(404, "not_found");
  }

  v::UploadStatus Status(const std::string& cid) {
    const Content& c = contents_[cid];
    v::UploadStatus s;
    s.content_id = cid;
    s.area = c.area;
    s.cipher_size = c.cipher_size;
    s.chunk_count = c.count;
    s.state = c.committed ? v::UploadStatus::State::kCommitted
                          : c.aborted ? v::UploadStatus::State::kAborted : v::UploadStatus::State::kUploading;
    s.received.assign(c.count, false);
    for (const auto& [i, b] : c.chunks) {
      if (i < c.count) s.received[i] = true;
    }
    s.received_count = static_cast<uint32_t>(c.chunks.size());
    return s;
  }

  Resp Contents(const Req& req, const std::vector<std::string>& p) {
    if (p.size() == 4 && p[3] == "small" && req.method == "POST") {
      auto ids = vpb::DecodeSmallRequest(req.body);
      if (!ids) return Err(400, "bad_request");
      std::vector<v::SmallContent> items;
      std::vector<std::string> missing;
      for (const std::string& id : *ids) {
        auto it = contents_.find(id);
        if (it == contents_.end() || !it->second.committed || it->second.count != 1) {
          missing.push_back(id);
          continue;
        }
        const Bytes& ch = it->second.chunks[0];
        items.push_back({id, ch, v::Sha256(ch.data(), ch.size())});
      }
      return Ok(vpb::EncodeSmallResponse(items, missing));
    }
    if (p.size() == 6 && p[4] == "chunks" && req.method == "GET") {
      auto it = contents_.find(p[3]);
      if (it == contents_.end() || !it->second.committed) return Err(404, "not_found");
      const uint32_t index = static_cast<uint32_t>(std::stoul(p[5]));
      auto ch = it->second.chunks.find(index);
      if (ch == it->second.chunks.end()) return Err(404, "not_found");
      Resp r = Ok(ch->second);
      r.headers.emplace_back("veyra-chunk-sha256", veyra::sync::B64u(v::Sha256(ch->second.data(), ch->second.size())));
      if (corrupt_chunk_gets_ > 0) {
        --corrupt_chunk_gets_;
        r.body[r.body.size() / 2] ^= 0x01;
      }
      return r;
    }
    return Err(404, "not_found");
  }

 public:
  uint32_t min_ttl_ = 600;

 private:
  FakeEnv* env_;
};

}  // namespace vault_test
