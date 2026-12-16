// Covers: SYNC-002 (outbox survives restarts), SYNC-003 (events / polling), SYNC-007 (op IDs), SYNC-008 (HLC),
// SYNC-028 (rollback detection), SYNC-041 (conflicts merge through the adapter), 7.0/7.3/7.5/7.6/7.7 account flows,
// token refresh. The engine (app/features/sync/core/engine.h) runs against an in-memory fake of the Veyra Sync
// server (same wire format and checks as server/veyra-sync for the calls used here) and fake adapters, on a
// manual clock: no network, no OS keystore.

#include "app/features/sync/core/engine.h"

#include <algorithm>
#include <deque>
#include <filesystem>
#include <map>
#include <mutex>
#include <set>

#include "app/features/sync/core/api.h"
#include "app/features/sync/core/pb.h"
#include "app/features/sync/core/protocol_crypto.h"
#include "app/services/crypto/crypto.h"
#include "app/services/util/utf8_path.h"
#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra::sync;

namespace {

constexpr char kPassword[] = "violet tram 42 sings";
constexpr char kSyncId[] = "k7q29xmd";

// ------------------------------------------------------------------ fake environment

class FakeEnv : public Env {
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
    auto it = keys_.find(std::string(name));
    if (it == keys_.end()) return item;
    item.status = veyra::crypto::KeystoreStatus::kOk;
    item.value = it->second;
    return item;
  }
  bool KeyDelete(std::string_view name) override {
    keys_.erase(std::string(name));
    return true;
  }
  std::string Platform() override { return "test-x64"; }

  // Runs due tasks; advances the clock to the next task only up to |until|.
  void RunUntil(int64_t until) {
    for (int guard = 0; guard < 200000; ++guard) {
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
  int64_t now_ = 1'790'000'000'000;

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

// ------------------------------------------------------------------ fake server

class FakeServer : public Transport {
 public:
  explicit FakeServer(FakeEnv* env) : env_(env) {}

  void Send(const std::string&, const HttpRequest& req, std::function<void(HttpResponse)> done) override {
    ++requests_;
    HttpResponse r = offline_ ? HttpResponse{0, {}, "offline"} : Handle(req);
    env_->PostDelayed(1, [done = std::move(done), r = std::move(r)]() mutable { done(std::move(r)); });
  }
  std::unique_ptr<Stream> OpenEvents(const std::string&, const std::string&, std::function<void(int)> on_open,
                                     std::function<void(std::string_view)>, std::function<void()> on_end) override {
    // No live stream in these tests: the engine falls back to polling.
    env_->PostDelayed(1, [on_open, on_end] {
      on_open(503);
      on_end();
    });
    return std::make_unique<Stream>();
  }

  struct Rec {
    uint64_t version = 0, seq = 0;
    bool deleted = false;
    Bytes payload;
  };
  struct Coll {
    uint64_t seq = 0, purged = 0;
    std::map<std::string, Rec> recs;
  };
  struct Dev {
    std::string id;
    api::DeviceInfo info;
    Bytes cert;
    bool revoked = false;
  };
  struct Account {
    std::string id, username;
    api::KeyBundle bundle;
    uint64_t keys_version = 1;
    std::map<std::string, Dev> devices;
    std::map<std::string, Coll> colls;
    std::map<std::string, api::SealedKey> sealed;  // by device ID
  };

  std::string server_id_ = "SSSSSSSSSSSSSSSSSSSSSS";
  std::map<std::string, Account> accounts_;  // by account ID
  std::map<std::string, std::pair<std::string, std::string>> tokens_;  // token -> (account, device)
  std::set<Bytes> challenges_;
  bool offline_ = false;
  int requests_ = 0;
  int conflicts_ = 0;

  Account* ByUsername(const std::string& u) {
    for (auto& [id, a] : accounts_) {
      if (a.username == u) return &a;
    }
    return nullptr;
  }
  void ExpireAllTokens() { expired_ = true; }

 private:
  static HttpResponse Ok(const Bytes& b) { return {200, b, ""}; }
  static HttpResponse Err(int status, const std::string& code) {
    pb::Writer w;
    w.String(1, code);
    w.String(2, code);
    return {status, w.Take(), ""};
  }
  std::string NewId() { return B64u(veyra::crypto::RandomBytes(16)); }

  HttpResponse Handle(const HttpRequest& req) {
    const std::string& p = req.path;
    const std::string m = req.method;
    if (m == "GET" && p == "/v1/info") {
      pb::Writer w;
      w.String(1, server_id_);
      w.Varint(2, 1);
      w.String(5, "open");
      return Ok(w.Take());
    }
    if (m == "POST" && p == "/v1/accounts/register") {
      // RegisterRequest: username 1, device 2, bundle 3, cert 4.
      std::string username;
      api::DeviceInfo dev;
      api::KeyBundle bundle;
      Bytes cert;
      pb::Reader r(req.body);
      while (r.Next()) {
        if (r.field() == 1) username = r.String();
        if (r.field() == 2) dev.Decode(r.Bytes());
        if (r.field() == 3) bundle.Decode(r.Bytes());
        if (r.field() == 4) cert = r.Bytes();
      }
      if (ByUsername(username)) return Err(409, "username_taken");
      if (!bundle.has_login || !bundle.has_recovery || bundle.vault_wrap.size() != 72) return Err(400, "bad_request");
      Account a;
      a.id = NewId();
      a.username = username;
      a.bundle = bundle;
      Dev d{NewId(), dev, cert};
      a.devices[d.id] = d;
      const std::string aid = a.id, did = d.id;
      accounts_[aid] = a;
      return Ok(Enroll(aid, did, username));
    }
    if (m == "GET" && p.rfind("/v1/login/params?username=", 0) == 0) {
      Account* a = ByUsername(p.substr(26));
      pb::Writer w;
      w.Varint(1, 1);
      w.Varint(2, a ? a->bundle.login.opslimit : 2);
      w.Varint(3, a ? a->bundle.login.memlimit : 65536);
      w.Bytes(4, a ? a->bundle.login.salt : Bytes(16, 9));
      return Ok(w.Take());
    }
    if (m == "GET" && p.rfind("/v1/recovery/params?username=", 0) == 0) {
      Account* a = ByUsername(p.substr(29));
      if (!a) return Err(404, "not_found");
      pb::Writer w;
      w.Varint(1, 1);
      w.Varint(2, a->bundle.recovery.opslimit);
      w.Varint(3, a->bundle.recovery.memlimit);
      w.Bytes(4, a->bundle.recovery.salt);
      return Ok(w.Take());
    }
    if (m == "POST" && (p == "/v1/enroll/login/challenge" || p == "/v1/enroll/recovery/challenge" ||
                        p == "/v1/auth/challenge")) {
      const Bytes ch = veyra::crypto::RandomBytes(32);
      challenges_.insert(ch);
      pb::Writer w;
      w.Bytes(1, ch);
      w.Int64(2, env_->NowMs() + 60000);
      return Ok(w.Take());
    }
    if (m == "POST" && p == "/v1/enroll/login") {
      std::string username;
      Bytes ch, sig;
      api::DeviceInfo dev;
      pb::Reader r(req.body);
      while (r.Next()) {
        if (r.field() == 1) username = r.String();
        if (r.field() == 2) ch = r.Bytes();
        if (r.field() == 3) dev.Decode(r.Bytes());
        if (r.field() == 4) sig = r.Bytes();
      }
      Account* a = ByUsername(username);
      if (!a || !challenges_.erase(ch) ||
          !Verify(a->bundle.login.auth_pub, LoginEnrollMessage(server_id_, username, ch, dev.sign_pub, dev.box_pub), sig)) {
        return Err(401, "login_failed");
      }
      Dev d{NewId(), dev, {}};
      a->devices[d.id] = d;
      return Ok(Enroll(a->id, d.id, username));
    }
    if (m == "POST" && p == "/v1/enroll/recovery") {
      std::string username;
      Bytes ch, sig;
      api::DeviceInfo dev;
      pb::Reader r(req.body);
      while (r.Next()) {
        if (r.field() == 5) username = r.String();
        if (r.field() == 2) ch = r.Bytes();
        if (r.field() == 3) dev.Decode(r.Bytes());
        if (r.field() == 4) sig = r.Bytes();
      }
      Account* a = ByUsername(username);
      if (!a || !challenges_.erase(ch) ||
          !Verify(a->bundle.recovery.auth_pub,
                  RecoveryEnrollUsernameMessage(server_id_, username, ch, dev.sign_pub, dev.box_pub), sig)) {
        return Err(401, "bad_signature");
      }
      Dev d{NewId(), dev, {}};
      a->devices[d.id] = d;
      return Ok(Enroll(a->id, d.id, username));
    }
    if (m == "POST" && p == "/v1/auth/token") {
      std::string did;
      Bytes ch, sig;
      pb::Reader r(req.body);
      while (r.Next()) {
        if (r.field() == 1) did = r.String();
        if (r.field() == 2) ch = r.Bytes();
        if (r.field() == 3) sig = r.Bytes();
      }
      for (auto& [aid, a] : accounts_) {
        auto d = a.devices.find(did);
        if (d == a.devices.end()) continue;
        if (d->second.revoked) return Err(401, "device_revoked");
        if (!challenges_.erase(ch) || !Verify(d->second.info.sign_pub, AuthMessage(server_id_, did, ch), sig)) {
          return Err(401, "bad_signature");
        }
        const std::string tok = NewId();
        tokens_[tok] = {aid, did};
        expired_ = false;
        pb::Writer w;
        w.String(1, tok);
        w.Int64(2, env_->NowMs() + 3600 * 1000);
        w.String(3, aid);
        w.String(4, a.username);
        return Ok(w.Take());
      }
      return Err(401, "unauthorized");
    }
    // Everything below needs a bearer token.
    auto t = tokens_.find(req.bearer);
    if (t == tokens_.end()) return Err(401, "unauthorized");
    if (expired_) return Err(401, "token_expired");
    auto acc = accounts_.find(t->second.first);
    if (acc == accounts_.end()) return Err(401, "unauthorized");
    Account& a = acc->second;
    Dev& me = a.devices[t->second.second];
    if (me.revoked) return Err(401, "device_revoked");
    if (m == "GET" && p == "/v1/keys") {
      pb::Writer w;
      w.Varint(1, a.keys_version);
      w.Message(2, a.bundle.Encode());
      auto sk = a.sealed.find(me.id);
      if (sk != a.sealed.end() && sk->second.epoch == a.bundle.epoch) w.Message(3, sk->second.Encode());
      return Ok(w.Take());
    }
    if (m == "PUT" && p == "/v1/keys") {
      uint64_t expected = 0;
      api::KeyBundle nb;
      Bytes lsig, rsig;
      std::vector<api::SealedKey> sealed;
      pb::Reader r(req.body);
      while (r.Next()) {
        if (r.field() == 1) expected = r.Varint();
        if (r.field() == 2) nb.Decode(r.Bytes());
        if (r.field() == 3) {
          api::SealedKey sk;
          if (sk.Decode(r.Bytes())) sealed.push_back(sk);
        }
        if (r.field() == 4) lsig = r.Bytes();
        if (r.field() == 5) rsig = r.Bytes();
      }
      if (drop_put_keys_ == 2) {  // Lost before it reached the server.
        drop_put_keys_ = 0;
        return HttpResponse{0, {}, "connection reset"};
      }
      if (expected != a.keys_version) return Err(409, "conflict");
      // Server rules (7.6): the login slot must stay; a changed salt or auth key needs a signature
      // (below); a re-wrapped ARK alone (rotation) does not.
      if (a.bundle.has_login && !nb.has_login) return Err(400, "bad_request");
      if (nb.login.salt != a.bundle.login.salt && nb.login.auth_pub == a.bundle.login.auth_pub) return Err(403, "forbidden");
      for (const api::SealedKey& sk : sealed) {
        auto d = a.devices.find(sk.device_id);
        if (d != a.devices.end() && !d->second.revoked) a.sealed[sk.device_id] = sk;
      }
      ++put_keys_;
      if (nb.login.auth_pub != a.bundle.login.auth_pub) {
        const bool ok = Verify(a.bundle.login.auth_pub, LoginChangeMessage(server_id_, a.id, nb.login.auth_pub, false), lsig) ||
                        Verify(a.bundle.recovery.auth_pub, LoginChangeMessage(server_id_, a.id, nb.login.auth_pub, true), rsig);
        if (!ok) return Err(403, "forbidden");
      }
      a.bundle = nb;
      ++a.keys_version;
      if (drop_put_keys_ == 1) {  // Applied, but the answer is lost.
        drop_put_keys_ = 0;
        return HttpResponse{0, {}, "connection reset"};
      }
      pb::Writer w;
      w.Varint(1, a.keys_version);
      return Ok(w.Take());
    }
    if (m == "PUT" && p == "/v1/devices/self/cert") {
      pb::Reader r(req.body);
      while (r.Next()) {
        if (r.field() == 1) me.cert = r.Bytes();
      }
      return Ok({});
    }
    if (m == "GET" && p == "/v1/devices") {
      pb::Writer w;
      for (auto& [id, d] : a.devices) {
        pb::Writer dw;
        dw.String(1, id);
        dw.String(2, d.info.name);
        dw.Bytes(4, d.info.sign_pub);
        dw.Bytes(5, d.info.box_pub);
        dw.Bytes(6, d.cert);
        dw.Bool(9, d.revoked);
        w.Message(1, dw.Take());
      }
      return Ok(w.Take());
    }
    if (m == "DELETE" && p.rfind("/v1/devices/", 0) == 0) {
      std::string id = p.substr(12);
      if (id == "self") id = me.id;
      auto d = a.devices.find(id);
      if (d == a.devices.end()) return Err(404, "not_found");
      d->second.revoked = true;
      a.sealed.erase(id);
      return Ok({});
    }
    if (m == "DELETE" && p == "/v1/account") {
      Bytes sig;
      pb::Reader r(req.body);
      while (r.Next()) {
        if (r.field() == 1) sig = r.Bytes();
      }
      if (!Verify(a.bundle.login.auth_pub, AccountDeleteMessage(server_id_, a.id), sig)) return Err(401, "bad_signature");
      accounts_.erase(acc);
      return Ok({});
    }
    if (m == "GET" && p == "/v1/collections") {
      pb::Writer w;
      for (auto& [name, c] : a.colls) {
        pb::Writer cw;
        cw.String(1, name);
        cw.Varint(2, c.seq);
        cw.Varint(3, c.purged);
        w.Message(1, cw.Take());
      }
      return Ok(w.Take());
    }
    if (p.rfind("/v1/collections/", 0) == 0) {
      const std::string rest = p.substr(16);
      const size_t slash = rest.find('/');
      const std::string name = rest.substr(0, slash);
      Coll& c = a.colls[name];
      if (m == "DELETE" && slash == std::string::npos) {  // Reset (6): seq kept, purged_seq = seq.
        c.recs.clear();
        c.purged = c.seq;
        ++resets_;
        return Ok({});
      }
      if (m == "GET" && rest.find("/changes?since=") != std::string::npos) {
        const uint64_t since = std::stoull(rest.substr(rest.find("since=") + 6));
        // Server 0.2.1: later pages of a full read carry the first page's purge horizon.
        const size_t pp = rest.find("&purged=");
        const bool same_horizon = pp != std::string::npos && std::stoull(rest.substr(pp + 8)) == c.purged;
        if (pp != std::string::npos) ++purged_params_;
        if (since > 0 && since < c.purged && !(same_horizon && !legacy_410_)) return Err(410, "resync_required");
        std::vector<std::pair<uint64_t, std::string>> order;
        for (auto& [rid, rec] : c.recs) {
          if (rec.seq > since) order.push_back({rec.seq, rid});
        }
        std::sort(order.begin(), order.end());
        api::ChangesResponse resp;
        resp.seq = c.seq;
        resp.purged_seq = c.purged;
        uint64_t next = since;
        for (auto& [seq, rid] : order) {
          if (resp.records.size() >= page_) {
            resp.more = true;
            break;
          }
          const Rec& rec = c.recs[rid];
          api::Record out;
          out.record_id = rid;
          out.version = rec.version;
          out.seq = rec.seq;
          out.deleted = rec.deleted;
          out.payload = rec.payload;
          resp.records.push_back(out);
          next = seq;
        }
        resp.next_since = resp.more ? next : std::max(since, c.seq);
        return Ok(resp.Encode());
      }
      if (m == "POST" && rest.size() > slash && rest.substr(slash) == "/batch") {
        api::BatchRequest br;
        if (!br.Decode(req.body)) return Err(400, "bad_request");
        api::BatchResponse resp;
        for (const api::WriteOp& op : br.ops) {
          api::WriteResult res;
          res.op_id = op.op_id;
          auto it = c.recs.find(op.record_id);
          const uint64_t have = it == c.recs.end() ? 0 : it->second.version;
          if (have != op.expected_version) {
            ++conflicts_;
            res.status = api::WriteResult::kConflict;
            if (it != c.recs.end()) {
              res.has_current = true;
              res.current.record_id = op.record_id;
              res.current.version = it->second.version;
              res.current.seq = it->second.seq;
              res.current.deleted = it->second.deleted;
              res.current.payload = it->second.payload;
            }
          } else {
            Rec& rec = c.recs[op.record_id];
            rec.version = have + 1;
            rec.seq = ++c.seq;
            rec.deleted = op.deleted;
            rec.payload = op.payload;
            res.status = api::WriteResult::kApplied;
            res.version = rec.version;
            res.seq = rec.seq;
          }
          resp.results.push_back(res);
        }
        resp.seq = c.seq;
        return Ok(resp.Encode());
      }
    }
    return Err(404, "not_found");
  }

  static Bytes Enroll(const std::string& aid, const std::string& did, const std::string& username) {
    pb::Writer w;
    w.String(1, aid);
    w.String(2, did);
    w.String(3, username);
    return w.Take();
  }

  FakeEnv* env_;
  bool expired_ = false;

 public:
  size_t page_ = 500;
  int drop_put_keys_ = 0;  // 1: PUT /v1/keys applied, answer lost; 2: lost before applying
  int put_keys_ = 0;
  int resets_ = 0;
  bool legacy_410_ = false;  // a 0.2.0 server: ignores |purged| and answers 410 on every page
  int purged_params_ = 0;
};

// ------------------------------------------------------------------ fake adapter (settings-like, per-key LWW)

// PlainRecord{schema 1, deleted 2, hlc 3, device_id 4, setting 14 {key 1, value_json 2}}.
Bytes MakeRecord(const std::string& key, const std::string& value, bool deleted, uint64_t hlc,
                 const std::string& device) {
  pb::Writer s;
  s.String(1, key);
  s.String(2, value);
  pb::Writer w;
  w.Varint(1, 1);
  w.Bool(2, deleted);
  w.Varint(3, hlc);
  w.String(4, device);
  w.Message(14, s.Take());
  return w.Take();
}

struct Parsed {
  std::string key, value, device;
  bool deleted = false;
  uint64_t hlc = 0;
};

Parsed ParseRecord(const Bytes& b) {
  Parsed p;
  pb::Reader r(b);
  while (r.Next()) {
    if (r.field() == 2) p.deleted = r.Bool();
    if (r.field() == 3) p.hlc = r.Varint();
    if (r.field() == 4) p.device = r.String();
    if (r.field() == 14) {
      const Bytes setting = r.Bytes();  // pb::Reader keeps a pointer: no temporary.
      pb::Reader s(setting);
      while (s.Next()) {
        if (s.field() == 1) p.key = s.String();
        if (s.field() == 2) p.value = s.String();
      }
    }
  }
  return p;
}

class FakeAdapter : public CollectionAdapter {
 public:
  std::string type() const override { return type_; }
  void Start(SyncClock* clock, std::function<void(OutgoingRecord)> sink) override {
    clock_ = clock;
    sink_ = std::move(sink);
    ++starts;
  }
  void Stop() override {
    sink_ = nullptr;
    ++stops;
  }
  void ApplyRemoteResult(std::vector<IncomingRecord> records, std::function<void(ApplyResult)> done) override {
    if (unavailable) {  // The store is closed: nothing applied (collection_adapter.h).
      ++refused;
      done(ApplyResult{{}, false});
      return;
    }
    for (const IncomingRecord& in : records) {
      const Parsed p = ParseRecord(in.plain_record);
      auto it = items.find(p.key);
      if (it == items.end() || Wins(p, ParseRecord(it->second))) items[p.key] = in.plain_record;
      ++applied;
    }
    done(ApplyResult{});
  }
  OutgoingRecord MergeConflict(const OutgoingRecord& local, const IncomingRecord& server) override {
    ++merges;
    const Parsed l = ParseRecord(local.plain_record), s = ParseRecord(server.plain_record);
    const Bytes& win = Wins(s, l) ? server.plain_record : local.plain_record;
    return OutgoingRecord{local.natural_id, win, ParseRecord(win).deleted, 0};
  }
  void CollectAll(std::function<void(std::vector<OutgoingRecord>)> done) override {
    std::vector<OutgoingRecord> out;
    for (auto& [k, v] : items) out.push_back({k, v, ParseRecord(v).deleted, 0});
    done(out);
  }

  // A local edit.
  void Set(const std::string& key, const std::string& value) {
    items[key] = MakeRecord(key, value, false, clock_->Now(), clock_->device_id());
    if (sink_) sink_({key, items[key], false, 0});
  }
  std::string Get(const std::string& key) const {
    auto it = items.find(key);
    return it == items.end() ? "" : ParseRecord(it->second).value;
  }
  void Seed(const std::string& key, const std::string& value, uint64_t hlc) {
    items[key] = MakeRecord(key, value, false, hlc, "seed");
  }

  static bool Wins(const Parsed& a, const Parsed& b) { return Hlc::Newer(a.hlc, a.device, b.hlc, b.device); }

  std::map<std::string, Bytes> items;
  int starts = 0, stops = 0, applied = 0, merges = 0, refused = 0;
  bool unavailable = false;
  std::string type_ = "settings";

 private:
  SyncClock* clock_ = nullptr;
  std::function<void(OutgoingRecord)> sink_;
};

// ------------------------------------------------------------------ a device

EngineConfig TestConfig(const std::string& db) {
  EngineConfig c;
  c.db_path = db;
  c.default_server = "http://fake:1/";
  c.device_name = "Test device";
  c.kdf_opslimit = 1;
  c.kdf_memlimit = 64 * 1024;
  c.strict_kdf_limits = false;
  return c;
}

// One install: the shared clock and task queue, its own keystore (kept across a restart of the same
// install through |keystore|).
class DeviceEnv : public Env {
 public:
  DeviceEnv(FakeEnv* env, std::map<std::string, Bytes>* keystore) : env_(env), keys_(keystore) {}
  int64_t NowMs() override { return env_->NowMs(); }
  void PostDelayed(int64_t d, std::function<void()> t) override { env_->PostDelayed(d, std::move(t)); }
  void PostToMain(std::function<void()> t) override { env_->PostToMain(std::move(t)); }
  void RunInBackground(std::function<void()> w, std::function<void()> r) override {
    env_->RunInBackground(std::move(w), std::move(r));
  }
  bool KeyPut(std::string_view n, const Bytes& s) override {
    (*keys_)[std::string(n)] = s;
    return true;
  }
  veyra::crypto::KeystoreItem KeyRead(std::string_view n) override {
    veyra::crypto::KeystoreItem item;
    if (locked) {  // the OS keystore refuses every read (macOS Keychain after an update, Deny, locked)
      item.status = veyra::crypto::KeystoreStatus::kError;
      item.os_error = -25293;
      return item;
    }
    auto it = keys_->find(std::string(n));
    if (it == keys_->end()) return item;
    item.status = veyra::crypto::KeystoreStatus::kOk;
    item.value = it->second;
    return item;
  }
  bool KeyDelete(std::string_view n) override {
    if (locked) return false;
    keys_->erase(std::string(n));
    return true;
  }
  bool locked = false;
  std::string Platform() override { return "test-x64"; }

 private:
  FakeEnv* env_;
  std::map<std::string, Bytes>* keys_;
};

struct Device {
  Device(FakeEnv* env, FakeServer* server, const std::string& db = ":memory:",
         std::map<std::string, Bytes>* keystore = nullptr, const std::string& type = "settings",
         bool keystore_locked = false)
      : keys(keystore ? keystore : &own_keys),
        denv(MakeEnv(env, keys, keystore_locked)),
        engine(std::make_unique<Engine>(denv.get(), server, TestConfig(db))),
        env_(env) {
    auto a = std::make_unique<FakeAdapter>();
    a->type_ = type;
    adapter = a.get();
    std::vector<std::unique_ptr<CollectionAdapter>> v;
    v.push_back(std::move(a));
    engine->Start();
    engine->store_for_testing().Flush();
    env->RunFor(10);
    engine->AttachProfile("Default", std::move(v), [] { return std::string(kSyncId); });
    engine->SetProfileSync("Default", true, {type});
  }
  static std::unique_ptr<DeviceEnv> MakeEnv(FakeEnv* env, std::map<std::string, Bytes>* keys, bool locked) {
    auto e = std::make_unique<DeviceEnv>(env, keys);
    e->locked = locked;
    return e;
  }
  void Run(int64_t ms = 2000) {
    env_->RunFor(ms);
    engine->store_for_testing().Flush();
    env_->RunFor(10);
  }
  std::map<std::string, Bytes> own_keys;
  std::map<std::string, Bytes>* keys;
  std::unique_ptr<DeviceEnv> denv;
  std::unique_ptr<Engine> engine;
  FakeAdapter* adapter = nullptr;
  FakeEnv* env_;
};

const std::string kWire = std::string("settings_") + kSyncId;


}  // namespace

TEST(SyncEngine, RegisterUploadsFirstSyncAndSecondDeviceSignsIn) {
  FakeEnv env;
  FakeServer server(&env);
  Device a(&env, &server);
  a.adapter->Seed("theme", "\"dark\"", 5);
  a.adapter->Seed("zoom", "110", 6);
  std::string why;
  ASSERT_TRUE(a.engine->Register("http://fake:1/", "Alice", kPassword, kPassword, &why)) << why;
  a.Run();
  EXPECT_EQ(a.engine->flow().step, "recovery_kit") << a.engine->flow().error;
  EXPECT_TRUE(a.engine->signed_in());
  EXPECT_EQ(a.engine->Status().username, "alice");
  const std::string kit_key = a.engine->flow().recovery_key;
  EXPECT_EQ(kit_key.size(), 39u);
  EXPECT_NE(a.engine->flow().kit_text.find(kit_key), std::string::npos);
  EXPECT_TRUE(a.keys->count("sync.recovery-pending"));
  EXPECT_TRUE(a.engine->ConfirmRecoveryKitSaved());
  EXPECT_FALSE(a.keys->count("sync.recovery-pending"));
  EXPECT_EQ(a.adapter->starts, 1);  // Started once signed in.
  // First sync uploaded both local items (encrypted, keyed-hash record IDs).
  auto* acct = server.ByUsername("alice");
  ASSERT_NE(acct, nullptr);
  EXPECT_EQ(acct->colls[kWire].recs.size(), 2u);
  EXPECT_EQ(a.engine->outbox_size_for_testing(), 0);
  EXPECT_EQ(acct->devices.size(), 1u);
  EXPECT_EQ(acct->bundle.login.opslimit, 1u);

  // A second install signs in with the same username and password: it downloads and merges.
  Device b(&env, &server);
  b.adapter->Seed("font", "\"serif\"", 7);
  ASSERT_TRUE(b.engine->SignIn("http://fake:1/", "ALICE", kPassword, &why)) << why;
  b.Run();
  EXPECT_EQ(b.engine->flow().step, "done") << b.engine->flow().error;
  EXPECT_EQ(b.adapter->Get("theme"), "\"dark\"");
  EXPECT_EQ(b.adapter->Get("zoom"), "110");
  EXPECT_EQ(acct->colls[kWire].recs.size(), 3u);  // B's own item went up in its first-sync merge.
  // Both device certificates are valid under the ARK.
  std::vector<DeviceView> list;
  b.engine->ListDevices([&](const ApiError* err, std::vector<DeviceView> d) {
    EXPECT_EQ(err, nullptr);
    list = std::move(d);
  });
  b.Run(100);
  ASSERT_EQ(list.size(), 2u);
  EXPECT_TRUE(list[0].verified && list[1].verified);

  // A local change on B reaches A at its next sync (polling fallback: no event stream here).
  b.adapter->Set("theme", "\"light\"");
  b.Run();
  a.engine->SyncNow();
  a.Run();
  EXPECT_EQ(a.adapter->Get("theme"), "\"light\"");
  EXPECT_EQ(a.adapter->Get("font"), "\"serif\"");
}

TEST(SyncEngine, WrongPasswordAndWeakPasswordAndTakenUsername) {
  FakeEnv env;
  FakeServer server(&env);
  Device a(&env, &server);
  std::string why;
  EXPECT_FALSE(a.engine->Register("http://fake:1/", "bob", "short", "short", &why));
  EXPECT_FALSE(why.empty());
  EXPECT_FALSE(a.engine->Register("http://fake:1/", "bob", "password123", "password123", &why));
  EXPECT_FALSE(a.engine->Register("http://fake:1/", "bob", kPassword, "different one 42!", &why));
  EXPECT_FALSE(a.engine->Register("http://fake:1/", "b", kPassword, kPassword, &why));
  ASSERT_TRUE(a.engine->Register("http://fake:1/", "bob", kPassword, kPassword, &why));
  a.Run();
  a.engine->ConfirmRecoveryKitSaved();

  Device b(&env, &server);
  ASSERT_TRUE(b.engine->Register("http://fake:1/", "bob", kPassword, kPassword, &why));
  b.Run();
  EXPECT_EQ(b.engine->flow().step, "error");
  EXPECT_NE(b.engine->flow().error.find("taken"), std::string::npos);
  b.engine->DismissFlow();
  ASSERT_TRUE(b.engine->SignIn("http://fake:1/", "bob", "violet tram 42 singz", &why));
  b.Run();
  EXPECT_EQ(b.engine->flow().step, "error");
  EXPECT_EQ(b.engine->flow().error, "Wrong username or password.");
  EXPECT_FALSE(b.engine->signed_in());
}

TEST(SyncEngine, ConcurrentEditsConflictAndConverge) {
  FakeEnv env;
  FakeServer server(&env);
  Device a(&env, &server);
  std::string why;
  ASSERT_TRUE(a.engine->Register("http://fake:1/", "carol", kPassword, kPassword, &why));
  a.Run();
  a.engine->ConfirmRecoveryKitSaved();
  a.adapter->Set("k", "\"a1\"");
  a.Run();
  Device b(&env, &server);
  ASSERT_TRUE(b.engine->SignIn("http://fake:1/", "carol", kPassword, &why));
  b.Run();
  ASSERT_EQ(b.adapter->Get("k"), "\"a1\"");

  // Both edit the same key while the server is unreachable; B's edit is later (higher HLC).
  server.offline_ = true;
  a.adapter->Set("k", "\"from-a\"");
  a.Run(1000);
  env.RunFor(5);
  b.adapter->Set("k", "\"from-b\"");
  b.Run(1000);
  EXPECT_EQ(a.engine->Status().state, "offline");
  EXPECT_EQ(a.engine->Status().pending_changes, 1);
  server.offline_ = false;
  a.engine->SyncNow();
  a.Run();
  b.engine->SyncNow();
  b.Run();
  // B's upload conflicted with A's (expected version stale) or was re-based; the adapter merged.
  EXPECT_GE(b.adapter->merges + a.adapter->merges, 1);
  a.engine->SyncNow();
  a.Run();
  EXPECT_EQ(a.adapter->Get("k"), "\"from-b\"");
  EXPECT_EQ(b.adapter->Get("k"), "\"from-b\"");
  EXPECT_EQ(a.engine->outbox_size_for_testing(), 0);
  EXPECT_EQ(b.engine->outbox_size_for_testing(), 0);
}

TEST(SyncEngine, TokenRefreshAfterExpiry) {
  FakeEnv env;
  FakeServer server(&env);
  Device a(&env, &server);
  std::string why;
  ASSERT_TRUE(a.engine->Register("http://fake:1/", "dave", kPassword, kPassword, &why));
  a.Run();
  const int fetches = a.engine->api_for_testing().token_fetches();
  server.ExpireAllTokens();  // The server says token_expired although our copy is still valid.
  a.adapter->Set("x", "1");
  a.Run();
  EXPECT_EQ(a.engine->api_for_testing().token_fetches(), fetches + 1);
  EXPECT_EQ(server.ByUsername("dave")->colls[kWire].recs.size(), 1u);
  EXPECT_EQ(a.engine->Status().state, "ok");
  // Close to expiry (less than a minute left): fetched again before use.
  env.RunFor(3600 * 1000 - 30 * 1000);
  a.adapter->Set("y", "2");
  a.Run();
  EXPECT_EQ(a.engine->api_for_testing().token_fetches(), fetches + 2);
}

TEST(SyncEngine, RollbackDetected) {
  FakeEnv env;
  FakeServer server(&env);
  Device a(&env, &server);
  std::string why;
  ASSERT_TRUE(a.engine->Register("http://fake:1/", "erin", kPassword, kPassword, &why));
  a.Run();
  for (int i = 0; i < 3; ++i) a.adapter->Set("k" + std::to_string(i), "1");
  a.Run();
  EXPECT_FALSE(a.engine->Status().rollback_warning);
  // The server "restores a backup": head and versions go back.
  auto& coll = server.ByUsername("erin")->colls[kWire];
  coll.seq = 1;
  for (auto& [rid, rec] : coll.recs) rec.seq = 1;
  a.engine->SyncNow();
  a.Run();
  EXPECT_TRUE(a.engine->Status().rollback_warning);
  bool logged = false;
  for (const LogEntry& e : a.engine->log()) logged = logged || e.kind == "rollback";
  EXPECT_TRUE(logged);
}

TEST(SyncEngine, OutboxSurvivesRestart) {
  const auto dir = std::filesystem::temp_directory_path() / "veyra_sync_engine_test";
  std::filesystem::remove_all(dir);
  std::filesystem::create_directories(dir);
  const std::string db = veyra::PathToUtf8(dir / "sync.db");
  std::map<std::string, Bytes> keystore;  // The install's OS keystore, kept across the restart.
  FakeEnv env;
  FakeServer server(&env);
  {
    Device a(&env, &server, db, &keystore);
    std::string why;
    ASSERT_TRUE(a.engine->Register("http://fake:1/", "frank", kPassword, kPassword, &why));
    a.Run();
    server.offline_ = true;
    a.adapter->Set("pending", "\"yes\"");
    a.Run(500);
    EXPECT_EQ(a.engine->outbox_size_for_testing(), 1);
    a.engine->Shutdown();
  }
  server.offline_ = false;
  {
    // Same sync.db and keystore: the account comes back signed in, the outbox is sent.
    Device a(&env, &server, db, &keystore);
    EXPECT_TRUE(a.engine->signed_in());
    EXPECT_EQ(a.engine->Status().username, "frank");
    a.Run();
    EXPECT_EQ(a.engine->outbox_size_for_testing(), 0);
    EXPECT_EQ(server.ByUsername("frank")->colls[kWire].recs.size(), 1u);
    a.engine->Shutdown();
  }
  std::filesystem::remove_all(dir);
}

TEST(SyncEngine, PagedDownloadAndResync410) {
  FakeEnv env;
  FakeServer server(&env);
  server.page_ = 3;
  Device a(&env, &server);
  std::string why;
  ASSERT_TRUE(a.engine->Register("http://fake:1/", "gina", kPassword, kPassword, &why));
  a.Run();
  for (int i = 0; i < 10; ++i) a.adapter->Set("k" + std::to_string(i), std::to_string(i));
  a.Run();
  Device b(&env, &server);
  ASSERT_TRUE(b.engine->SignIn("http://fake:1/", "gina", kPassword, &why));
  b.Run();
  EXPECT_EQ(b.adapter->items.size(), 10u);
  // Compaction past B's position: 410, full resync with merge, nothing lost or duplicated.
  auto& coll = server.ByUsername("gina")->colls[kWire];
  a.adapter->Set("k0", "\"new\"");
  a.Run();
  coll.purged = coll.seq;
  // An older server answers 410 again for page 2 of the full resync (for every 0 < since < purged_seq,
  // ignoring |purged|): the engine restarts twice, then stops with an error instead of looping.
  server.legacy_410_ = true;
  b.engine->SyncNow();
  b.Run();
  int resyncs = 0, restarts = 0;
  for (const LogEntry& e : b.engine->log()) {
    resyncs += e.message == "Server asked for a full resync.";
    restarts += e.message.find("starting it again") != std::string::npos;
  }
  EXPECT_EQ(resyncs, 1);
  EXPECT_GE(restarts, 2);  // Two per sync cycle (a retry cycle may have run as well).
  EXPECT_EQ(b.engine->Status().state, "error");
  // Server 0.2.1: the later pages carry the first page's purge horizon and are served; the full resync
  // completes and merges with small pages.
  server.legacy_410_ = false;
  b.engine->SyncNow();
  b.Run();
  EXPECT_GT(server.purged_params_, 0);
  EXPECT_EQ(b.adapter->Get("k0"), "\"new\"");
  EXPECT_EQ(coll.recs.size(), 10u);
  EXPECT_EQ(b.engine->Status().state, "ok");
  EXPECT_EQ(b.adapter->items.size(), 10u);
}

TEST(SyncEngine, ChangePasswordRecoveryResetAndDelete) {
  FakeEnv env;
  FakeServer server(&env);
  Device a(&env, &server);
  std::string why;
  ASSERT_TRUE(a.engine->Register("http://fake:1/", "hana", kPassword, kPassword, &why));
  a.Run();
  const std::string recovery = a.engine->flow().recovery_key;
  a.engine->ConfirmRecoveryKitSaved();
  a.engine->DismissFlow();

  // Wrong current password: refused before anything is sent.
  ASSERT_TRUE(a.engine->ChangePassword("not the password 1", "amber falcon 77 rides", "amber falcon 77 rides", &why));
  a.Run();
  EXPECT_EQ(a.engine->flow().error, "The current password is wrong.");
  a.engine->DismissFlow();
  ASSERT_TRUE(a.engine->ChangePassword(kPassword, "amber falcon 77 rides", "amber falcon 77 rides", &why)) << why;
  a.Run();
  EXPECT_EQ(a.engine->flow().step, "done") << a.engine->flow().error;
  a.engine->DismissFlow();

  // The old password no longer signs in; the new one does.
  Device b(&env, &server);
  ASSERT_TRUE(b.engine->SignIn("http://fake:1/", "hana", kPassword, &why));
  b.Run();
  EXPECT_EQ(b.engine->flow().step, "error");
  b.engine->DismissFlow();
  ASSERT_TRUE(b.engine->SignIn("http://fake:1/", "hana", "amber falcon 77 rides", &why));
  b.Run();
  EXPECT_EQ(b.engine->flow().step, "done") << b.engine->flow().error;

  // Forgot password: a third device enrolls with username + recovery key and sets a new password.
  Device c(&env, &server);
  ASSERT_TRUE(c.engine->Recover("http://fake:1/", "hana", recovery, &why)) << why;
  c.Run();
  ASSERT_EQ(c.engine->flow().step, "new_password") << c.engine->flow().error;
  EXPECT_TRUE(c.engine->signed_in());
  ASSERT_TRUE(c.engine->SetNewPassword("quiet harbor 12 lamps", "quiet harbor 12 lamps", &why)) << why;
  c.Run();
  EXPECT_EQ(c.engine->flow().step, "done") << c.engine->flow().error;
  c.engine->DismissFlow();

  // Delete account (needs the current password): the server forgets it; the device is signed out.
  ASSERT_TRUE(c.engine->DeleteAccount("quiet harbor 12 lamps", &why));
  c.Run();
  EXPECT_EQ(c.engine->flow().step, "done") << c.engine->flow().error;
  EXPECT_EQ(server.ByUsername("hana"), nullptr);
  EXPECT_FALSE(c.engine->signed_in());

  // The other devices find out at their next request (the account is gone): signed out.
  a.engine->SyncNow();
  a.Run();
  EXPECT_FALSE(a.engine->signed_in());
  EXPECT_EQ(a.engine->Status().state, "removed");
}

TEST(SyncEngine, RemovedDeviceIsSignedOutAndAdaptersStop) {
  FakeEnv env;
  FakeServer server(&env);
  Device a(&env, &server);
  std::string why;
  ASSERT_TRUE(a.engine->Register("http://fake:1/", "ivan", kPassword, kPassword, &why));
  a.Run();
  Device b(&env, &server);
  ASSERT_TRUE(b.engine->SignIn("http://fake:1/", "ivan", kPassword, &why));
  b.Run();
  const std::string b_id = b.engine->Status().device_id;
  bool removed = false;
  a.engine->RemoveDevice(b_id, [&](const ApiError* err) { removed = err == nullptr; });
  a.Run(100);
  EXPECT_TRUE(removed);
  const int stops = b.adapter->stops;
  b.adapter->Set("x", "1");
  b.Run();
  EXPECT_FALSE(b.engine->signed_in());
  EXPECT_EQ(b.engine->Status().state, "removed");
  EXPECT_GT(b.adapter->stops, stops);
  // Sign out of A: the server marks it revoked, local keys are gone.
  ApiError result;
  bool done = false;
  a.engine->SignOut([&](const ApiError* err) {
    done = true;
    if (err) result = *err;
  });
  a.Run(100);
  EXPECT_TRUE(done);
  EXPECT_FALSE(a.engine->signed_in());
  EXPECT_EQ(a.engine->Status().state, "signed_out");
}

TEST(SyncEngine, ProfileSwitchesChooseCollections) {
  FakeEnv env;
  FakeServer server(&env);
  Device a(&env, &server);
  std::string why;
  ASSERT_TRUE(a.engine->Register("http://fake:1/", "jane", kPassword, kPassword, &why));
  a.Run();
  EXPECT_EQ(a.engine->Status().collections, std::vector<std::string>{kWire});
  a.engine->SetProfileSync("Default", true, {"bookmarks"});  // "settings" off: adapter stopped.
  EXPECT_TRUE(a.engine->Status().collections.empty());
  EXPECT_GE(a.adapter->stops, 1);
  a.engine->SetProfileSync("Default", true, {"settings", "nonsense"});
  EXPECT_EQ(a.engine->ProfileSettings("Default").types, std::vector<std::string>{"settings"});
  EXPECT_EQ(a.engine->Status().collections.size(), 1u);
  a.engine->SetProfileSync("Default", false, {"settings"});
  EXPECT_TRUE(a.engine->Status().collections.empty());
  // Defaults: on with every type (a profile syncs once it has a sync ID).
  // ... sharedgroups, readinglist, clipboard, ambient, pinnedtabs, spaces
  EXPECT_TRUE(a.engine->ProfileSettings("NeverSeen").types.size() == 11);
  EXPECT_TRUE(a.engine->ProfileSettings("NeverSeen").enabled);  // Syncs once linked (sync ID).
}

// A second account-wide adapter (send_tab, SYNC-012): synced under its type name like "profiles",
// independent of the profile switches, stopped when signed out.
TEST(SyncEngine, AccountWideAdapterSyncsUnderItsTypeName) {
  class AccountFake : public FakeAdapter {
   public:
    std::string type() const override { return "send_tab"; }
    bool per_profile() const override { return false; }
  };
  FakeEnv env;
  FakeServer server(&env);
  Device a(&env, &server);
  auto owned = std::make_unique<AccountFake>();
  AccountFake* st = owned.get();
  a.engine->AddAccountAdapter(std::move(owned));
  a.engine->AddAccountAdapter(nullptr);                          // ignored
  a.engine->AddAccountAdapter(std::make_unique<FakeAdapter>());  // a per-profile type: ignored
  EXPECT_EQ(st->starts, 0);  // Not signed in yet.
  std::string why;
  ASSERT_TRUE(a.engine->Register("http://fake:1/", "sendtab", kPassword, kPassword, &why)) << why;
  a.Run();
  EXPECT_EQ(st->starts, 1);
  const std::vector<std::string> colls = a.engine->Status().collections;
  EXPECT_NE(std::find(colls.begin(), colls.end(), "send_tab"), colls.end());
  st->Set("m1", "\"https://a.test/\"");
  a.Run();
  EXPECT_EQ(server.ByUsername("sendtab")->colls["send_tab"].recs.size(), 1u);
  // The profile's switches do not touch it.
  a.engine->SetProfileSync("Default", false, {});
  EXPECT_EQ(a.engine->Status().collections, std::vector<std::string>{"send_tab"});
  bool done = false;
  a.engine->SignOut([&](const ApiError*) { done = true; });
  a.Run(100);
  EXPECT_TRUE(done);
  EXPECT_GE(st->stops, 1);
  EXPECT_TRUE(a.engine->Status().collections.empty());
}

// ------------------------------------------------------------------ key rotation (3.6, SYNC-027)

namespace {

std::string RegisterConfirmed(Device& d, const std::string& user) {
  std::string why;
  EXPECT_TRUE(d.engine->Register("http://fake:1/", user, kPassword, kPassword, &why)) << why;
  d.Run();
  const std::string key = d.engine->flow().recovery_key;
  d.engine->ConfirmRecoveryKitSaved();
  d.engine->DismissFlow();
  return key;
}

void SignInDone(Device& d, const std::string& user) {
  std::string why;
  ASSERT_TRUE(d.engine->SignIn("http://fake:1/", user, kPassword, &why)) << why;
  d.Run();
  ASSERT_EQ(d.engine->flow().step, "done") << d.engine->flow().error;
  d.engine->DismissFlow();
}

// Every record of |coll| is sealed under |epoch|.
bool AllUnderEpoch(const FakeServer::Coll& coll, uint32_t epoch) {
  for (const auto& [rid, r] : coll.recs) {
    if (EnvelopeEpoch(r.payload) != epoch) return false;
  }
  return true;
}

}  // namespace

// Covers: SYNC-027 (A removes C and rotates; B follows; C is locked out; new recovery kit; the login
// slot is re-wrapped so the password still signs in; the vault key rotates with the ARK).
TEST(SyncRotation, RemoveDeviceAndRotateThreeDevices) {
  FakeEnv env;
  FakeServer server(&env);
  Device a(&env, &server), b(&env, &server), c(&env, &server);
  const std::string old_kit = RegisterConfirmed(a, "rota");
  a.adapter->Set("theme", "\"dark\"");
  a.Run();
  SignInDone(b, "rota");
  SignInDone(c, "rota");
  ASSERT_EQ(b.adapter->Get("theme"), "\"dark\"");
  auto* acct = server.ByUsername("rota");
  const api::KeyBundle before = acct->bundle;
  const std::string c_id = c.engine->Status().device_id;

  // Wrong password: refused after the derivation, nothing sent.
  std::string why;
  ASSERT_TRUE(a.engine->RotateKeys("not the password 9", c_id, &why)) << why;
  a.Run();
  EXPECT_EQ(a.engine->flow().error, "The password is wrong.");
  EXPECT_EQ(acct->bundle.epoch, 1u);
  EXPECT_EQ(server.put_keys_, 0);
  a.engine->DismissFlow();
  EXPECT_FALSE(a.engine->Status().rotation_pending);

  ASSERT_TRUE(a.engine->RotateKeys(kPassword, c_id, &why)) << why;
  a.Run();
  ASSERT_EQ(a.engine->flow().step, "recovery_kit") << a.engine->flow().error;
  const std::string new_kit = a.engine->flow().recovery_key;
  EXPECT_NE(new_kit, old_kit);
  EXPECT_NE(a.engine->flow().kit_text.find(new_kit), std::string::npos);
  EXPECT_TRUE(a.engine->Status().recovery_kit_pending);
  EXPECT_TRUE(a.engine->ConfirmRecoveryKitSaved());
  EXPECT_EQ(a.engine->Status().epoch, 2u);
  EXPECT_FALSE(a.engine->Status().rotation_pending);
  // The bundle: epoch 2, new key check / recovery slot / vault wrap, login slot params unchanged.
  EXPECT_EQ(acct->bundle.epoch, 2u);
  EXPECT_NE(acct->bundle.key_check, before.key_check);
  EXPECT_NE(acct->bundle.recovery.auth_pub, before.recovery.auth_pub);
  EXPECT_NE(acct->bundle.vault_wrap, before.vault_wrap);
  EXPECT_EQ(acct->bundle.login.auth_pub, before.login.auth_pub);
  EXPECT_EQ(acct->bundle.login.salt, before.login.salt);
  EXPECT_NE(acct->bundle.login.wrapped_ark, before.login.wrapped_ark);
  // Sealed to A and B, never to the removed C.
  EXPECT_TRUE(acct->devices[c_id].revoked);
  EXPECT_EQ(acct->sealed.count(c_id), 0u);
  EXPECT_EQ(acct->sealed.count(b.engine->Status().device_id), 1u);
  EXPECT_EQ(acct->sealed.count(a.engine->Status().device_id), 1u);
  // Every collection was reset and uploaded again under epoch 2.
  EXPECT_GE(server.resets_, 1);
  ASSERT_EQ(acct->colls[kWire].recs.size(), 1u);
  EXPECT_TRUE(AllUnderEpoch(acct->colls[kWire], 2));

  // B follows at its next key check (no event stream here: "Sync now").
  b.adapter->Set("zoom", "120");  // made before B knows the new key (uploaded under epoch 1)
  b.Run();
  b.engine->SyncNow();
  b.Run();
  EXPECT_EQ(b.engine->Status().epoch, 2u);
  EXPECT_EQ(b.engine->Status().state, "ok") << b.engine->Status().message;
  a.engine->SyncNow();
  a.Run();
  EXPECT_EQ(a.adapter->Get("zoom"), "120");
  EXPECT_EQ(b.adapter->Get("theme"), "\"dark\"");
  // Both certificates are valid (B re-certified itself under the new ARK).
  std::vector<DeviceView> list;
  a.engine->ListDevices([&](const ApiError*, std::vector<DeviceView> d) { list = std::move(d); });
  a.Run(100);
  for (const DeviceView& v : list) {
    if (!v.revoked) EXPECT_TRUE(v.verified) << v.device_id;
  }
  // C is locked out.
  c.adapter->Set("x", "1");
  c.Run();
  EXPECT_FALSE(c.engine->signed_in());

  // The old recovery key no longer works; the new one does, and the password still signs in.
  Device d(&env, &server), e(&env, &server);
  ASSERT_TRUE(d.engine->Recover("http://fake:1/", "rota", old_kit, &why));
  d.Run();
  EXPECT_EQ(d.engine->flow().step, "error");
  d.engine->DismissFlow();
  ASSERT_TRUE(d.engine->Recover("http://fake:1/", "rota", new_kit, &why)) << why;
  d.Run();
  EXPECT_EQ(d.engine->flow().step, "new_password") << d.engine->flow().error;
  d.engine->CancelFlow();
  d.Run();
  EXPECT_EQ(d.adapter->Get("theme"), "\"dark\"");
  SignInDone(e, "rota");
  EXPECT_EQ(e.engine->Status().epoch, 2u);
  EXPECT_EQ(e.adapter->Get("zoom"), "120");
}

// Covers: SYNC-027 crash safety: the PUT reached the server but its answer was lost (and the
// browser restarted): the next key check finishes the rotation without the password.
TEST(SyncRotation, AppliedButAnswerLostIsFinishedAfterRestart) {
  const auto dir = std::filesystem::temp_directory_path() / "veyra_sync_rotation_test";
  std::filesystem::remove_all(dir);
  std::filesystem::create_directories(dir);
  const std::string db = veyra::PathToUtf8(dir / "sync.db");
  std::map<std::string, Bytes> keystore;
  FakeEnv env;
  FakeServer server(&env);
  {
    Device a(&env, &server, db, &keystore);
    RegisterConfirmed(a, "crashy");
    a.adapter->Set("k", "\"v\"");
    a.Run();
    server.drop_put_keys_ = 1;
    std::string why;
    ASSERT_TRUE(a.engine->RotateKeys(kPassword, "", &why)) << why;
    a.Run(500);
    EXPECT_EQ(a.engine->flow().step, "error");
    EXPECT_EQ(server.ByUsername("crashy")->bundle.epoch, 2u);  // applied
    EXPECT_TRUE(a.engine->Status().rotation_pending);
    a.engine->Shutdown();
  }
  {
    Device a(&env, &server, db, &keystore);
    a.adapter->Seed("k", "\"v\"", 5);  // the fake adapter's store is in memory: the same local data
    a.Run();
    EXPECT_EQ(a.engine->Status().epoch, 2u);
    EXPECT_FALSE(a.engine->Status().rotation_pending);
    EXPECT_TRUE(a.engine->Status().recovery_kit_pending);  // the new kit still has to be saved
    EXPECT_FALSE(a.engine->PendingKitText().empty());
    auto& coll = server.ByUsername("crashy")->colls[kWire];
    ASSERT_EQ(coll.recs.size(), 1u);
    EXPECT_TRUE(AllUnderEpoch(coll, 2));
    EXPECT_FALSE(keystore.count("sync.rotation"));
    a.engine->Shutdown();
  }
  std::filesystem::remove_all(dir);
}

// Covers: SYNC-027: the PUT never reached the server: the prepared keys are dropped, the rotation
// is reported as not finished, and running it again works.
TEST(SyncRotation, LostBeforeTheServerIsRetried) {
  FakeEnv env;
  FakeServer server(&env);
  Device a(&env, &server);
  RegisterConfirmed(a, "lostkeys");
  a.adapter->Set("k", "\"v\"");
  a.Run();
  server.drop_put_keys_ = 2;
  std::string why;
  ASSERT_TRUE(a.engine->RotateKeys(kPassword, "", &why)) << why;
  a.Run(20000);  // The retry's key check finds the old epoch on the server.
  EXPECT_EQ(server.ByUsername("lostkeys")->bundle.epoch, 1u);
  EXPECT_EQ(a.engine->Status().epoch, 1u);
  EXPECT_TRUE(a.engine->Status().rotation_pending);
  EXPECT_FALSE(a.keys->count("sync.rotation"));
  a.engine->DismissFlow();
  ASSERT_TRUE(a.engine->RotateKeys(kPassword, "", &why)) << why;
  a.Run();
  EXPECT_EQ(a.engine->flow().step, "recovery_kit") << a.engine->flow().error;
  EXPECT_EQ(a.engine->Status().epoch, 2u);
  EXPECT_FALSE(a.engine->Status().rotation_pending);
  EXPECT_TRUE(AllUnderEpoch(server.ByUsername("lostkeys")->colls[kWire], 2));
}

// ------------------------------------------------------------------ compression (3.2, SYNC-013)

TEST(SyncEngine, LargeBodiesAreCompressedAndReadBack) {
  FakeEnv env;
  FakeServer server(&env);
  Device a(&env, &server), b(&env, &server);
  RegisterConfirmed(a, "zippy");
  const std::string big = "\"" + std::string(4000, 'a') + "\"";
  a.adapter->Set("big", big);
  a.adapter->Set("small", "1");
  a.Run();
  auto& coll = server.ByUsername("zippy")->colls[kWire];
  ASSERT_EQ(coll.recs.size(), 2u);
  size_t largest = 0;
  for (const auto& [rid, r] : coll.recs) largest = std::max(largest, r.payload.size());
  // 4 KB of 'a' would need a 4096-byte bucket uncompressed; compressed it fits a small one.
  EXPECT_LT(largest, 512u);
  SignInDone(b, "zippy");
  EXPECT_EQ(b.adapter->Get("big"), big);
  EXPECT_EQ(b.adapter->Get("small"), "1");
}

// ------------------------------------------------------------------ store unavailable (SYNC-002)

TEST(SyncEngine, StoreUnavailableKeepsLastSeqAndRetries) {
  FakeEnv env;
  FakeServer server(&env);
  Device a(&env, &server), b(&env, &server);
  RegisterConfirmed(a, "closedstore");
  SignInDone(b, "closedstore");
  b.adapter->unavailable = true;
  const uint64_t before = b.engine->collection_for_testing(kWire)->last_seq;
  a.adapter->Set("k", "\"v1\"");
  a.Run();
  b.engine->SyncNow();
  b.Run(1000);
  EXPECT_GE(b.adapter->refused, 1);
  EXPECT_EQ(b.engine->collection_for_testing(kWire)->last_seq, before);
  EXPECT_EQ(b.adapter->Get("k"), "");
  bool noted = false;
  for (const CollectionDiagnostics& d : b.engine->Internals().collections) noted = noted || !d.last_error.empty();
  EXPECT_TRUE(noted);
  b.adapter->unavailable = false;
  b.Run(10000);  // backoff retry
  EXPECT_EQ(b.adapter->Get("k"), "\"v1\"");
  EXPECT_GT(b.engine->collection_for_testing(kWire)->last_seq, before);
}

// ------------------------------------------------------------------ metered networks (SYNC-014)

TEST(SyncEngine, MeteredNetworkDefersHistoryUntilUnmetered) {
  FakeEnv env;
  FakeServer server(&env);
  Device a(&env, &server, ":memory:", nullptr, "history");
  RegisterConfirmed(a, "meter");
  const std::string wire = std::string("history_") + kSyncId;
  a.engine->SetNetworkMetered(true);
  EXPECT_TRUE(a.engine->Status().on_metered);
  a.adapter->Set("https://example.com/", "1");
  a.Run();
  EXPECT_EQ(a.engine->outbox_size_for_testing(), 1);
  EXPECT_EQ(a.engine->Status().deferred, std::vector<std::string>{wire});
  EXPECT_EQ(server.ByUsername("meter")->colls[wire].recs.size(), 0u);
  // "Everything" also on metered networks: sent at once.
  std::string why;
  ASSERT_TRUE(a.engine->SetMeteredMode("all", &why));
  a.Run();
  EXPECT_EQ(a.engine->outbox_size_for_testing(), 0);
  ASSERT_TRUE(a.engine->SetMeteredMode("except_history", &why));
  EXPECT_FALSE(a.engine->SetMeteredMode("sometimes", &why));
  a.adapter->Set("https://example.org/", "1");
  a.Run();
  EXPECT_EQ(a.engine->outbox_size_for_testing(), 1);
  a.engine->SetNetworkMetered(false);
  a.Run();
  EXPECT_EQ(a.engine->outbox_size_for_testing(), 0);
  EXPECT_EQ(server.ByUsername("meter")->colls[wire].recs.size(), 2u);
  EXPECT_TRUE(a.engine->Status().deferred.empty());
}

TEST(SyncEngine, MeteredNetworkKeepsSettingsSyncingButNoneStopsAll) {
  FakeEnv env;
  FakeServer server(&env);
  Device a(&env, &server);
  RegisterConfirmed(a, "meter2");
  a.engine->SetNetworkMetered(true);
  a.adapter->Set("k", "1");
  a.Run();
  EXPECT_EQ(a.engine->outbox_size_for_testing(), 0);  // settings are not history
  std::string why;
  ASSERT_TRUE(a.engine->SetMeteredMode("none", &why));
  a.adapter->Set("k", "2");
  a.Run();
  EXPECT_EQ(a.engine->outbox_size_for_testing(), 1);
  ASSERT_TRUE(a.engine->SetMeteredMode("except_history", &why));
  a.Run();
  EXPECT_EQ(a.engine->outbox_size_for_testing(), 0);
}

// ------------------------------------------------------------------ diagnostics / reset (SYNC-010, SYNC-046)

TEST(SyncEngine, InternalsAndResetCollection) {
  FakeEnv env;
  FakeServer server(&env);
  Device a(&env, &server), b(&env, &server);
  RegisterConfirmed(a, "resetter");
  for (int i = 0; i < 3; ++i) a.adapter->Set("k" + std::to_string(i), "1");
  a.Run();
  SignInDone(b, "resetter");
  const EngineInternals in = a.engine->Internals();
  ASSERT_EQ(in.collections.size(), 1u);
  EXPECT_EQ(in.collections[0].name, kWire);
  EXPECT_EQ(in.collections[0].records, 3);
  EXPECT_EQ(in.collections[0].pending, 0);
  EXPECT_EQ(in.server_id, server.server_id_);
  std::string why;
  EXPECT_FALSE(a.engine->ResetCollection("bookmarks_zzzzzzzz", &why));
  // B adds an item A never downloads before the reset.
  b.adapter->Set("only-b", "1");
  b.Run();
  ASSERT_TRUE(a.engine->ResetCollection(kWire, &why)) << why;
  a.Run();
  auto& coll = server.ByUsername("resetter")->colls[kWire];
  EXPECT_EQ(server.resets_, 1);
  EXPECT_EQ(coll.recs.size(), 3u);  // A's copy
  // B is behind the purge horizon: 410, full resync, its item goes back up.
  b.adapter->Set("k0", "2");
  b.Run();
  b.engine->SyncNow();
  b.Run();
  a.engine->SyncNow();
  a.Run();
  EXPECT_EQ(coll.recs.size(), 4u);
  EXPECT_EQ(a.adapter->Get("only-b"), "1");
  EXPECT_EQ(a.engine->Status().state, "ok");
}

// ------------------------------------------------------------------ keystore refusals and lost keys

namespace {

struct TempDb {
  explicit TempDb(const char* name) : dir(std::filesystem::temp_directory_path() / name) {
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    path = veyra::PathToUtf8(dir / "sync.db");
  }
  ~TempDb() {
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
  }
  std::filesystem::path dir;
  std::string path;
};

bool Revoked(FakeServer& server, const std::string& user, const std::string& device_id) {
  auto* acct = server.ByUsername(user);
  if (!acct) return false;
  auto it = acct->devices.find(device_id);
  return it != acct->devices.end() && it->second.revoked;
}

}  // namespace

TEST(SyncEngineKeystore, RefusedKeysKeepTheEnrollmentAndTryAgain) {
  TempDb db("veyra_sync_keystore_locked");
  std::map<std::string, Bytes> keystore;
  FakeEnv env;
  FakeServer server(&env);
  std::string device_id;
  {
    Device a(&env, &server, db.path, &keystore);
    std::string why;
    ASSERT_TRUE(a.engine->Register("http://fake:1/", "locky", kPassword, kPassword, &why)) << why;
    a.Run();
    ASSERT_TRUE(a.engine->signed_in());
    ASSERT_TRUE(a.engine->ConfirmRecoveryKitSaved());
    device_id = a.engine->Status().device_id;
    a.engine->Shutdown();
  }
  const auto items_before = keystore;
  {
    // The next start: the OS keystore refuses every read (macOS Keychain after an update).
    Device a(&env, &server, db.path, &keystore, "settings", /*keystore_locked=*/true);
    a.Run();
    EXPECT_FALSE(a.engine->signed_in());
    EXPECT_TRUE(a.engine->keys_locked());
    const EngineStatus s = a.engine->Status();
    EXPECT_EQ(s.state, "error");
    EXPECT_TRUE(s.keys_locked);
    EXPECT_EQ(s.message, kKeysLockedMessage);
    EXPECT_EQ(s.device_id, device_id);  // the enrollment is kept
    EXPECT_EQ(s.username, "locky");
    EXPECT_EQ(keystore, items_before);  // nothing deleted
    EXPECT_FALSE(Revoked(server, "locky", device_id));
    EXPECT_TRUE(a.engine->previous_device_id_for_testing().empty());
    EXPECT_EQ(a.adapter->starts, 0);  // nothing syncs
    // Other account flows are refused (they would replace the enrollment).
    std::string why;
    EXPECT_FALSE(a.engine->SignIn("http://fake:1/", "locky", kPassword, &why));
    EXPECT_EQ(why, "Sign out first.");
    bool listed = false;
    std::string list_code;
    a.engine->ListDevices([&](const ApiError* err, std::vector<DeviceView>) {
      listed = true;
      list_code = err ? err->code : "";
    });
    EXPECT_TRUE(listed);
    EXPECT_EQ(list_code, "keys_locked");
    // "Try again" while still refused: unchanged.
    a.engine->SyncNow();
    a.Run();
    EXPECT_TRUE(a.engine->keys_locked());
    EXPECT_EQ(a.engine->Status().device_id, device_id);
    EXPECT_EQ(keystore, items_before);
    // Readable again: "Try again" signs back in with the same enrollment and syncs.
    a.denv->locked = false;
    a.engine->SyncNow();
    a.Run();
    EXPECT_TRUE(a.engine->signed_in());
    EXPECT_FALSE(a.engine->keys_locked());
    EXPECT_FALSE(a.engine->Status().keys_locked);
    EXPECT_EQ(a.engine->Status().device_id, device_id);
    EXPECT_EQ(a.engine->Status().state, "ok");
    EXPECT_EQ(a.engine->Status().message, "");
    EXPECT_EQ(a.adapter->starts, 1);
    a.adapter->Set("after-unlock", "1");
    a.Run();
    EXPECT_EQ(server.ByUsername("locky")->colls[kWire].recs.size(), 1u);
    a.engine->Shutdown();
  }
  {
    // And at a plain restart.
    Device a(&env, &server, db.path, &keystore);
    a.Run();
    EXPECT_TRUE(a.engine->signed_in());
    EXPECT_EQ(a.engine->Status().device_id, device_id);
    a.engine->Shutdown();
  }
}

TEST(SyncEngineKeystore, MissingKeysSignOutAndTheOldEnrollmentIsRemovedAfterSignIn) {
  TempDb db("veyra_sync_keystore_missing");
  std::map<std::string, Bytes> keystore;
  FakeEnv env;
  FakeServer server(&env);
  std::string old_id;
  {
    Device a(&env, &server, db.path, &keystore);
    std::string why;
    ASSERT_TRUE(a.engine->Register("http://fake:1/", "lostkeys", kPassword, kPassword, &why)) << why;
    a.Run();
    old_id = a.engine->Status().device_id;
    a.engine->Shutdown();
  }
  keystore.clear();  // the keys are really gone (another OS user, a cleared keystore)
  {
    Device a(&env, &server, db.path, &keystore);
    a.Run();
    EXPECT_FALSE(a.engine->signed_in());
    EXPECT_FALSE(a.engine->keys_locked());
    EXPECT_EQ(a.engine->Status().state, "signed_out");
    EXPECT_NE(a.engine->Status().message.find("missing"), std::string::npos);
    EXPECT_EQ(a.engine->previous_device_id_for_testing(), old_id);
    EXPECT_FALSE(Revoked(server, "lostkeys", old_id));  // the server still lists it
    a.engine->Shutdown();
  }
  {
    // Remembered across a restart (sync.db kv), then removed once this install signs in again.
    Device a(&env, &server, db.path, &keystore);
    a.Run();
    EXPECT_EQ(a.engine->previous_device_id_for_testing(), old_id);
    std::string why;
    ASSERT_TRUE(a.engine->SignIn("http://fake:1/", "lostkeys", kPassword, &why)) << why;
    a.Run();
    ASSERT_TRUE(a.engine->signed_in());
    const std::string new_id = a.engine->Status().device_id;
    EXPECT_NE(new_id, old_id);
    EXPECT_TRUE(Revoked(server, "lostkeys", old_id));
    EXPECT_FALSE(Revoked(server, "lostkeys", new_id));
    EXPECT_TRUE(a.engine->previous_device_id_for_testing().empty());
    bool logged = false;
    for (const LogEntry& e : a.engine->log()) logged = logged || e.message.find("previous enrollment") != std::string::npos;
    EXPECT_TRUE(logged);
    a.engine->Shutdown();
  }
  {
    Device a(&env, &server, db.path, &keystore);
    a.Run();
    EXPECT_TRUE(a.engine->signed_in());
    EXPECT_TRUE(a.engine->previous_device_id_for_testing().empty());
    a.engine->Shutdown();
  }
}

TEST(SyncEngineKeystore, SignOutWhileLockedRemovesTheOldEnrollmentAfterTheNextSignIn) {
  TempDb db("veyra_sync_keystore_signout");
  std::map<std::string, Bytes> keystore;
  FakeEnv env;
  FakeServer server(&env);
  std::string old_id;
  {
    Device a(&env, &server, db.path, &keystore);
    std::string why;
    ASSERT_TRUE(a.engine->Register("http://fake:1/", "lockout", kPassword, kPassword, &why)) << why;
    a.Run();
    old_id = a.engine->Status().device_id;
    a.engine->Shutdown();
  }
  Device a(&env, &server, db.path, &keystore, "settings", /*keystore_locked=*/true);
  a.Run();
  ASSERT_TRUE(a.engine->keys_locked());
  bool done = false;
  std::string code;
  a.engine->SignOut([&](const ApiError* err) {
    done = true;
    code = err ? err->code : "";
  });
  a.Run(100);
  EXPECT_TRUE(done);
  EXPECT_EQ(code, "keys_locked");  // the server could not be told
  EXPECT_FALSE(a.engine->keys_locked());
  EXPECT_EQ(a.engine->Status().state, "signed_out");
  EXPECT_EQ(a.engine->previous_device_id_for_testing(), old_id);
  a.denv->locked = false;
  std::string why;
  ASSERT_TRUE(a.engine->SignIn("http://fake:1/", "lockout", kPassword, &why)) << why;
  a.Run();
  ASSERT_TRUE(a.engine->signed_in());
  EXPECT_TRUE(Revoked(server, "lockout", old_id));
  EXPECT_TRUE(a.engine->previous_device_id_for_testing().empty());
  a.engine->Shutdown();
}

TEST(SyncEngineKeystore, PreviousDeviceOfAnotherAccountIsLeftAlone) {
  TempDb db("veyra_sync_keystore_other");
  std::map<std::string, Bytes> keystore;
  FakeEnv env;
  FakeServer server(&env);
  std::string old_id;
  {
    Device a(&env, &server, db.path, &keystore);
    std::string why;
    ASSERT_TRUE(a.engine->Register("http://fake:1/", "first", kPassword, kPassword, &why)) << why;
    a.Run();
    old_id = a.engine->Status().device_id;
    a.engine->Shutdown();
  }
  keystore.clear();
  Device a(&env, &server, db.path, &keystore);
  a.Run();
  ASSERT_EQ(a.engine->previous_device_id_for_testing(), old_id);
  std::string why;
  ASSERT_TRUE(a.engine->Register("http://fake:1/", "second", kPassword, kPassword, &why)) << why;
  a.Run();
  ASSERT_TRUE(a.engine->signed_in());
  EXPECT_FALSE(Revoked(server, "first", old_id));                // not this account's device
  EXPECT_EQ(a.engine->previous_device_id_for_testing(), old_id);  // kept for when "first" comes back
  a.engine->Shutdown();
}

TEST(SyncEngineKeystore, OldCopiesOfTheSameDevice) {
  auto dev = [](const char* id, const char* name, const char* platform, int64_t created, int64_t seen,
                bool current = false, bool revoked = false) {
    DeviceView v;
    v.device_id = id;
    v.name = name;
    v.platform = platform;
    v.created_at_ms = created;
    v.last_seen_ms = seen;
    v.current = current;
    v.revoked = revoked;
    return v;
  };
  std::vector<DeviceView> list = {
      dev("mac-new", "Veyra on Dont-pry", "macos-arm64", 1000, 5000, /*current=*/true),
      dev("mac-old", "Veyra on Dont-pry", "macos-arm64", 100, 990),  // last active before mac-new existed
      dev("mac-older", "Veyra on Dont-pry", "macos-arm64", 50, 0),   // never seen: its creation counts
      dev("mac-revoked", "Veyra on Dont-pry", "macos-arm64", 10, 20, false, /*revoked=*/true),
      dev("pc", "Veyra on TheLostPC", "windows-x64", 10, 9000),
      dev("pc-twin", "Veyra on TheLostPC", "windows-x64", 2000, 9500),  // same name, both in use
      dev("pc-name-on-mac", "Veyra on TheLostPC", "macos-arm64", 3000, 3000),
      dev("laptop-old", "Laptop", "windows-x64", 10, 400),
      dev("laptop", "Laptop", "windows-x64", 500, 8000),
  };
  const int64_t day = kOldCopyIdleMs;
  for (DeviceView& d : list) {  // the times above, a few days ago
    d.created_at_ms += 10 * day;
    if (d.last_seen_ms) d.last_seen_ms += 10 * day;
  }
  // A device added a minute after another one with the same name whose last_seen lags (two installs side by
  // side): not an old copy while it may still be in use.
  list.push_back(dev("twin-a", "Veyra on Box", "windows-x64", 20 * day, 20 * day + 1000));
  list.push_back(dev("twin-b", "Veyra on Box", "windows-x64", 20 * day + 60000, 20 * day + 60000));
  MarkOldCopies(list, 20 * day + 120000);
  EXPECT_EQ(list[list.size() - 2].replaced_by, "");
  // ...but once twin-a has been idle for longer than kOldCopyIdleMs it is.
  MarkOldCopies(list, 21 * day + 2000);
  EXPECT_EQ(list[list.size() - 2].replaced_by, "twin-b");
  std::map<std::string, std::string> by;
  for (const DeviceView& d : list) by[d.device_id] = d.replaced_by;
  EXPECT_EQ(by["mac-new"], "");  // this device is never an old copy
  EXPECT_EQ(by["mac-old"], "mac-new");
  EXPECT_EQ(by["mac-older"], "mac-new");  // the newest copy, not mac-old
  EXPECT_EQ(by["mac-revoked"], "");       // removed already
  EXPECT_EQ(by["pc"], "");                // still used after pc-twin was added
  EXPECT_EQ(by["pc-twin"], "");
  EXPECT_EQ(by["pc-name-on-mac"], "");    // another platform
  EXPECT_EQ(by["laptop-old"], "laptop");  // another device's old copy (hidden on every device)
  EXPECT_EQ(by["laptop"], "");
}
