#include "app/features/vault/core/transfers.h"

#include <algorithm>
#include <deque>
#include <list>
#include <map>
#include <set>

#include "app/features/sync/core/protocol_crypto.h"
#include "app/features/vault/core/chunk_layout.h"
#include "app/features/vault/core/json_util.h"
#include "app/features/vault/core/vault_crypto.h"
#include "app/features/vault/core/vault_store.h"
#include "app/services/crypto/crypto.h"

namespace veyra::vault {

namespace {

constexpr int kMaxRetryMs = 60 * 1000;
constexpr int64_t kQuotaRetryMs = 5 * 60 * 1000;
constexpr size_t kViewerCacheBytes = 32u << 20;  // §11.4: decrypted-chunk LRU of the scheme handler
constexpr size_t kMaxFinished = 50;
constexpr char kFkLabel[] = "veyra-vault/v1/local-fk/";

std::string Join(const std::string& a, const std::string& b) {
  if (a.empty()) return b;
  return a.back() == '/' || a.back() == '\\' ? a + b : a + "/" + b;
}

TransferError ErrorFor(const ApiError& e) {
  if (e.status == 0 || e.status == 429 || (e.status >= 500 && e.status != 507)) return "network";
  if (e.status == 507) return e.code == "quota_exceeded" ? "quota" : "disk_full";
  if (e.code == "integrity") return "integrity";
  return "server";
}

bool Retryable(const ApiError& e) {
  return e.status == 0 || e.status == 429 || (e.status >= 500 && e.status != 507) ||
         (e.status == 401 && e.code == "token_expired");
}

}  // namespace

struct TransferManager::Impl {
  struct Job {
    std::string id;
    TransferDirection dir = TransferDirection::kUp;
    TransferView view;
    int gen = 0;            // bumped by cancel / restart: older callbacks are ignored
    int attempts = 0;
    int64_t retry_at = 0;
    bool active = false;    // counts toward the 3 files at once
    std::deque<std::pair<int64_t, uint64_t>> samples;  // speed

    // ---- upload ----
    UploadSource src;
    UploadTarget tgt;
    bool spool = false;
    bool spool_open = false;    // BeginSpool..EndSpool
    uint64_t spool_received = 0;
    Bytes spool_buf;
    std::string content_id;
    Bytes fk;
    uint32_t n = 0;
    std::vector<Bytes> shas;
    std::vector<bool> received;
    bool created = false, creating = false;
    uint32_t next_read = 0;
    bool reading = false;
    int in_flight = 0;
    std::shared_ptr<ContentHasher> hasher;
    Bytes content_hash;
    bool committing = false;
    int64_t created_ms = 0;
    std::map<uint32_t, int> hash_retries;
    std::set<uint32_t> resend;   // path uploads: chunks to read and send again without hashing
    std::set<uint32_t> refetch;  // downloads: chunks to fetch again

    // ---- download ----
    ContentRef expected;
    std::string dir_path, file_name;
    std::shared_ptr<StagedFile> staged;
    bool staging = false;
    std::map<uint32_t, Bytes> ready;
    std::set<uint32_t> fetching;
    uint32_t next_fetch = 0, next_write = 0;
    bool writing = false, finishing = false;
    std::vector<Bytes> down_shas;
  };
  using JobPtr = std::shared_ptr<Job>;

  sync::Env* env;
  VaultApi* api;
  FileIo* files;
  VaultStore* store;
  Delegate* delegate;
  std::string spool_dir, cache_dir;
  std::shared_ptr<bool> alive = std::make_shared<bool>(true);

  std::list<JobPtr> jobs;  // creation order
  bool stopped = false;
  bool online = true, metered = false, pause_all = false, metered_large_wait = true;
  int device_in_flight = 0;
  bool pump_scheduled = false;
  Bytes local_key;

  // Ciphertext cache (§11.3), LRU by use.
  uint64_t cache_limit = 512ull << 20;
  uint64_t cache_total = 0;
  uint64_t cache_tick = 0;
  std::map<std::string, std::pair<uint64_t, uint64_t>> cache_index;  // "<hex>/<i>" -> size, tick
  bool cache_scanned = false;

  // Decrypted chunks for the viewer.
  std::list<std::pair<std::string, std::shared_ptr<const Bytes>>> plain_lru;
  size_t plain_bytes = 0;
  std::map<std::string, std::vector<std::function<void(const TransferError&, std::shared_ptr<const Bytes>)>>>
      reads_pending;

  // ------------------------------------------------------------ helpers

  int64_t Now() { return env->NowMs(); }

  // The device-local key (keystore item vault.local). A new one only when the item definitely does not
  // exist (or holds no key); empty while the keystore refuses the read (kError): then nothing is sealed,
  // stored or dropped, and the next call tries again (replacing the item would strand every record
  // sealed under it).
  const Bytes& LocalKey() {
    if (local_key.size() != kKeySize) {
      veyra::crypto::KeystoreItem k = env->KeyRead(kLocalKeyName);
      if (k.ok() && k.value.size() == kKeySize) {
        local_key = std::move(k.value);
      } else if (!k.error()) {
        veyra::crypto::Wipe(k.value);
        local_key = NewKey();
        env->KeyPut(kLocalKeyName, local_key);
      } else {
        local_key.clear();
      }
    }
    return local_key;
  }

  JobPtr Find(const std::string& id) {
    for (const JobPtr& j : jobs) {
      if (j->id == id) return j;
    }
    return nullptr;
  }

  std::string SpoolPath(const Job& j, uint32_t i) const {
    return Join(Join(spool_dir, IdToHex(j.content_id)), std::to_string(i));
  }
  std::string CacheKey(const std::string& content_id, uint32_t i) const {
    return IdToHex(content_id) + "/" + std::to_string(i);
  }
  std::string CachePath(const std::string& key) const { return Join(cache_dir, key); }

  void Notify(Job& j) {
    if (j.dir == TransferDirection::kUp) {
      uint64_t done = 0;
      for (uint32_t i = 0; i < j.n && i < j.received.size(); ++i) {
        if (j.received[i]) done += ChunkPlainSize(j.src.size, i);
      }
      if (j.spool_open) done = 0;
      j.view.done = std::min(done, j.view.size);
    }
    const int64_t now = Now();
    j.samples.push_back({now, j.view.done});
    while (j.samples.size() > 2 && now - j.samples.front().first > 5000) j.samples.pop_front();
    if (j.view.state == TransferState::kRunning && j.samples.size() >= 2 &&
        j.samples.back().first > j.samples.front().first) {
      const uint64_t bytes = j.samples.back().second - std::min(j.samples.back().second, j.samples.front().second);
      j.view.speed = bytes * 1000 / static_cast<uint64_t>(j.samples.back().first - j.samples.front().first);
    } else if (j.view.state != TransferState::kRunning) {
      j.view.speed = 0;
    }
    if (delegate) delegate->OnTransferChanged(j.view);
  }

  void SetState(Job& j, TransferState s, TransferError err = {}) {
    j.view.state = s;
    j.view.error = std::move(err);
    if (s == TransferState::kDone || s == TransferState::kFailed || s == TransferState::kCancelled) {
      j.view.ended_ms = Now();
      if (j.active) j.active = false;
    }
    Notify(j);
  }

  // ------------------------------------------------------------ persistence of uploads

  void Persist(const Job& j) {
    if (j.dir != TransferDirection::kUp || j.view.state == TransferState::kDone ||
        j.view.state == TransferState::kCancelled) {
      return;
    }
    jsonu::Obj o;
    o.I("v", 1).S("cid", j.content_id).I("area", static_cast<int>(j.tgt.area)).U("size", j.src.size)
        .I("mtime", j.src.mtime_ms).B("spool", j.spool).B("spool_open", j.spool_open).S("path", j.src.path)
        .S("name", j.src.name).S("mime", j.src.mime).S("origin", j.src.origin_url).S("source", j.src.source)
        .S("folder", j.tgt.folder_id).S("replace", j.tgt.replace_node_id).U("rbase", j.tgt.replace_base_version)
        .A("tags", j.tgt.tags).B("thumb_for", j.tgt.is_thumbnail_for).S("owner", j.tgt.thumb_owner_id)
        .U("owner_v", j.tgt.thumb_owner_version).U("tw", j.tgt.thumb_width).U("th", j.tgt.thumb_height)
        .S("fname", j.tgt.folder_name).S("hash", sync::B64(j.content_hash)).I("created", j.created_ms)
        .S("item", j.view.item_id).B("failed", j.view.state == TransferState::kFailed).S("err", j.view.error);
    Bytes shas;
    for (const Bytes& s : j.shas) {
      if (s.size() == 32) {
        sync::Append(shas, s);
      } else {
        shas.insert(shas.end(), 32, 0);
      }
    }
    const Bytes& local = LocalKey();
    if (local.size() != kKeySize) return;  // keystore refused: keep the stored record as it is
    TransferRecord r;
    r.id = j.id;
    r.json = jsonu::Pack(o.Str(), sync::B64(shas));
    r.sealed_fk = SealLocal(local, j.fk, std::string(kFkLabel) + j.id);
    store->PutTransfer(r);
  }

  JobPtr Restore(const TransferRecord& r) {
    std::string json, blob;
    jsonu::Unpack(r.json, &json, &blob);
    auto v = jsonu::Parse(json);
    if (!v) return nullptr;
    auto fk = OpenLocal(LocalKey(), r.sealed_fk, std::string(kFkLabel) + r.id);
    if (!fk || fk->size() != kKeySize) return nullptr;
    auto j = std::make_shared<Job>();
    j->id = r.id;
    j->dir = TransferDirection::kUp;
    j->fk = *fk;
    j->content_id = jsonu::GetS(*v, "cid");
    j->tgt.area = jsonu::GetI(*v, "area") == 2 ? Area::kStash : Area::kVault;
    j->src.size = static_cast<uint64_t>(jsonu::GetI(*v, "size"));
    j->src.mtime_ms = jsonu::GetI(*v, "mtime");
    j->spool = jsonu::GetB(*v, "spool");
    j->spool_open = jsonu::GetB(*v, "spool_open");
    j->src.kind = j->spool ? UploadSource::Kind::kSpool : UploadSource::Kind::kPath;
    j->src.path = jsonu::GetS(*v, "path");
    j->src.name = jsonu::GetS(*v, "name");
    j->src.mime = jsonu::GetS(*v, "mime");
    j->src.origin_url = jsonu::GetS(*v, "origin");
    j->src.source = jsonu::GetS(*v, "source");
    j->tgt.folder_id = jsonu::GetS(*v, "folder");
    j->tgt.replace_node_id = jsonu::GetS(*v, "replace");
    j->tgt.replace_base_version = static_cast<uint64_t>(jsonu::GetI(*v, "rbase"));
    j->tgt.tags = jsonu::GetA(*v, "tags");
    j->tgt.is_thumbnail_for = jsonu::GetB(*v, "thumb_for");
    j->tgt.thumb_owner_id = jsonu::GetS(*v, "owner");
    j->tgt.thumb_owner_version = static_cast<uint64_t>(jsonu::GetI(*v, "owner_v"));
    j->tgt.thumb_width = static_cast<uint32_t>(jsonu::GetI(*v, "tw"));
    j->tgt.thumb_height = static_cast<uint32_t>(jsonu::GetI(*v, "th"));
    j->tgt.folder_name = jsonu::GetS(*v, "fname");
    j->content_hash = sync::FromB64(jsonu::GetS(*v, "hash")).value_or(Bytes{});
    j->created_ms = jsonu::GetI(*v, "created");
    j->n = ChunkCount(j->src.size);
    if (!IsValidId(j->content_id) || j->n > kMaxChunks) return nullptr;
    j->shas.assign(j->n, Bytes{});
    j->received.assign(j->n, false);
    auto raw = sync::FromB64(blob).value_or(Bytes{});
    for (uint32_t i = 0; i < j->n && (i + 1) * 32 <= raw.size(); ++i) {
      Bytes s(raw.begin() + i * 32, raw.begin() + (i + 1) * 32);
      if (std::any_of(s.begin(), s.end(), [](uint8_t c) { return c != 0; })) j->shas[i] = s;
    }
    InitView(*j);
    j->view.item_id = jsonu::GetS(*v, "item");
    if (jsonu::GetB(*v, "failed")) {
      j->view.state = TransferState::kFailed;
      j->view.error = jsonu::GetS(*v, "err");
    }
    return j;
  }

  void InitView(Job& j) {
    j.view.id = j.id;
    j.view.direction = j.dir;
    j.view.area = j.tgt.area;
    j.view.name = j.dir == TransferDirection::kUp ? j.src.name : j.file_name;
    j.view.size = j.dir == TransferDirection::kUp ? j.src.size : j.expected.plain_size;
    j.view.target_name = j.dir == TransferDirection::kUp ? j.tgt.folder_name : "Downloads";
    j.view.started_ms = j.created_ms ? j.created_ms : Now();
    j.view.state = TransferState::kQueued;
  }

  void Forget(Job& j) {
    if (j.dir == TransferDirection::kUp) {
      store->RemoveTransfer(j.id);
      if (j.spool) {
        const std::string dir = Join(spool_dir, IdToHex(j.content_id));
        FileIo* f = files;
        env->RunInBackground([f, dir] { f->RemoveTree(dir); }, [] {});
      }
    }
  }

  // ------------------------------------------------------------ scheduling

  void SchedulePump(int64_t delay = 0) {
    if (pump_scheduled && delay == 0) return;
    if (delay == 0) pump_scheduled = true;
    std::weak_ptr<bool> a = alive;
    env->PostDelayed(delay, [this, a, delay] {
      auto l = a.lock();
      if (!l || !*l) return;
      if (delay == 0) pump_scheduled = false;
      Pump();
    });
  }

  bool Gated(const Job& j) const {
    if (pause_all) return true;
    return metered && metered_large_wait && j.view.size > kMeteredWaitBytes;
  }

  void Pump() {
    if (stopped) return;
    int active_files = 0;
    for (const JobPtr& j : jobs) active_files += j->active ? 1 : 0;
    const int64_t now = Now();
    int64_t next_retry = 0;
    for (const JobPtr& jp : jobs) {
      Job& j = *jp;
      const TransferState s = j.view.state;
      if (s == TransferState::kDone || s == TransferState::kFailed || s == TransferState::kCancelled) continue;
      if (j.spool_open) continue;  // still receiving its bytes
      if (j.retry_at > now) {
        next_retry = next_retry ? std::min(next_retry, j.retry_at) : j.retry_at;
        continue;
      }
      if (!online) {
        if (s != TransferState::kWaitingNetwork) SetState(j, TransferState::kWaitingNetwork, "network");
        continue;
      }
      if (Gated(j)) {
        if (s != TransferState::kWaitingMetered) SetState(j, TransferState::kWaitingMetered);
        continue;
      }
      if (!j.active) {
        if (active_files >= kMaxParallelFiles) {
          if (s != TransferState::kQueued) SetState(j, TransferState::kQueued);
          continue;
        }
        j.active = true;
        ++active_files;
      }
      if (j.view.state != TransferState::kRunning && j.view.state != TransferState::kVerifying) {
        SetState(j, TransferState::kRunning);
      }
      if (j.dir == TransferDirection::kUp) {
        StepUpload(jp);
      } else {
        StepDownload(jp);
      }
    }
    if (next_retry) SchedulePump(std::max<int64_t>(1, next_retry - now));
    // Finished jobs: keep the last few for the tray (not persisted).
    size_t finished = 0;
    for (auto it = jobs.rbegin(); it != jobs.rend(); ++it) {
      const TransferState s = (*it)->view.state;
      if (s == TransferState::kDone || s == TransferState::kCancelled) ++finished;
    }
    while (finished > kMaxFinished) {
      for (auto it = jobs.begin(); it != jobs.end(); ++it) {
        const TransferState s = (*it)->view.state;
        if (s == TransferState::kDone || s == TransferState::kCancelled) {
          jobs.erase(it);
          --finished;
          break;
        }
      }
    }
  }

  void Backoff(Job& j, const TransferError& err) {
    ++j.attempts;
    const int64_t delay = std::min<int64_t>(kMaxRetryMs, 1000LL << std::min(j.attempts, 6));
    j.retry_at = Now() + delay;
    j.active = false;
    SetState(j, TransferState::kWaitingNetwork, err);
    SchedulePump(delay);
  }

  void Fail(Job& j, const TransferError& err) {
    j.active = false;
    j.reading = false;
    SetState(j, TransferState::kFailed, err);
    Persist(j);
    if (j.dir == TransferDirection::kDown && j.staged) {
      auto staged = j.staged;
      j.staged.reset();
      env->RunInBackground([staged] { staged->Discard(); }, [] {});
    }
    SchedulePump();
  }

  // Common handling of a failed request of |j| (|gen| = the job's generation when it was sent).
  void OnApiError(const JobPtr& j, const ApiError& e) {
    if (Retryable(e)) return Backoff(*j, "network");
    if (e.status == 507) {
      j->retry_at = Now() + kQuotaRetryMs;
      j->active = false;
      SetState(*j, TransferState::kPaused, ErrorFor(e));
      SchedulePump(kQuotaRetryMs);
      return;
    }
    Fail(*j, ErrorFor(e));
  }

  // ------------------------------------------------------------ uploads

  void Restart(const JobPtr& j) {
    // A new content ID and key: the old upload (if any) is dropped on the server.
    if (j->created || !j->content_id.empty()) api->AbortUpload(j->content_id, [](const ApiError*) {});
    ++j->gen;
    j->content_id = NewId();
    j->fk = NewKey();
    j->shas.assign(j->n, Bytes{});
    j->received.assign(j->n, false);
    j->created = j->creating = false;
    j->next_read = 0;
    j->reading = false;
    j->in_flight = 0;
    j->hasher.reset();
    j->content_hash.clear();
    j->resend.clear();
    j->committing = false;
    Persist(*j);
  }

  void StepUpload(const JobPtr& j) {
    if (j->committing || j->view.state != TransferState::kRunning) return;
    if (!j->created) {
      if (j->creating) return;
      j->creating = true;
      const int gen = j->gen;
      std::weak_ptr<bool> a = alive;
      api->CreateUpload(j->content_id, j->tgt.area, CipherSize(j->src.size), j->n,
                        [this, a, j, gen](const ApiError* err, UploadStatus st) {
                          auto l = a.lock();
                          if (!l || !*l || gen != j->gen) return;
                          j->creating = false;
                          if (err) {
                            if (err->status == 409 && (err->code == "upload_mismatch" || err->code == "chunk_mismatch")) {
                              if (j->spool) return Fail(*j, "server");
                              Restart(j);
                              return SchedulePump();
                            }
                            return OnApiError(j, *err);
                          }
                          j->attempts = 0;
                          j->created = true;
                          for (uint32_t i = 0; i < j->n; ++i) {
                            const bool got = i < st.received.size() && st.received[i];
                            if (got && j->shas[i].size() != 32) {
                              // The server has a chunk whose checksum we lost: start over (§6.3 chunk_mismatch).
                              if (j->spool) return Fail(*j, "server");
                              Restart(j);
                              return SchedulePump();
                            }
                            j->received[i] = got;
                            if (!got) j->shas[i].clear();
                          }
                          if (st.state == UploadStatus::State::kCommitted) {
                            std::fill(j->received.begin(), j->received.end(), true);
                          }
                          if (!j->spool) {
                            j->resend.clear();
                            if (j->content_hash.size() == 32) {
                              // Hashed already (a commit found chunks missing): send just those again.
                              for (uint32_t i = 0; i < j->n; ++i) {
                                if (!j->received[i]) j->resend.insert(i);
                              }
                              j->next_read = j->n;
                            } else {
                              j->hasher = std::make_shared<ContentHasher>();
                              j->next_read = 0;
                            }
                          }
                          Notify(*j);
                          StepUpload(j);
                        });
      return;
    }
    // Chunks to send.
    if (j->spool) {
      for (uint32_t i = 0; i < j->n; ++i) {
        if (j->in_flight >= kMaxParallelChunksPerFile || device_in_flight >= kMaxParallelChunksPerDevice) break;
        if (j->received[i] || j->shas[i].size() == 1) continue;  // size 1 = in flight marker
        j->shas[i] = Bytes{0};
        SendSpoolChunk(j, i);
      }
    } else if (!j->reading) {
      const bool slot = j->in_flight < kMaxParallelChunksPerFile && device_in_flight < kMaxParallelChunksPerDevice;
      if (!j->resend.empty()) {
        if (slot) {
          const uint32_t i = *j->resend.begin();
          j->resend.erase(j->resend.begin());
          ReadPathChunk(j, i, true, false);
        }
      } else if (j->next_read < j->n) {
        const uint32_t i = j->next_read;
        const bool need = !j->received[i];
        if (!need || slot) ReadPathChunk(j, i, need, true);
      }
    }
    // Everything sent and hashed: commit.
    const bool all = std::all_of(j->received.begin(), j->received.end(), [](bool b) { return b; });
    if (all && j->in_flight == 0 && !j->reading && (j->spool || (j->next_read >= j->n && j->resend.empty()))) {
      if (!j->spool && j->hasher) {
        j->content_hash = j->hasher->Finish();
        j->hasher.reset();
      }
      if (j->content_hash.size() != 32) {
        // A resumed upload whose source was not re-read (cannot happen for paths): read again.
        if (!j->spool) {
          j->hasher = std::make_shared<ContentHasher>();
          j->next_read = 0;
          return StepUpload(j);
        }
        return Fail(*j, "integrity");
      }
      CommitUpload(j);
    }
  }

  void ReadPathChunk(const JobPtr& j, uint32_t i, bool need, bool hash) {
    j->reading = true;
    const int gen = j->gen;
    struct Out {
      bool ok = false;
      bool missing = false;
      FileStat stat;  // on a read failure: did the source change?
      Bytes cipher, sha;
    };
    auto out = std::make_shared<Out>();
    auto hasher = hash ? j->hasher : nullptr;
    const std::string path = j->src.path;
    const uint64_t size = j->src.size;
    const Bytes fk = j->fk;
    const std::string cid = j->content_id;
    const uint32_t n = j->n;
    FileIo* f = files;
    if (need) {
      ++j->in_flight;
      ++device_in_flight;
    }
    std::weak_ptr<bool> a = alive;
    env->RunInBackground(
        [f, out, hasher, path, size, fk, cid, n, i, need] {
          auto file = f->OpenRead(path);
          if (!file) {
            out->stat = f->Stat(path);
            out->missing = !out->stat.exists;
            return;
          }
          Bytes plain(static_cast<size_t>(ChunkPlainSize(size, i)));
          if (!file->ReadAt(static_cast<uint64_t>(i) * kChunkSize, plain.data(), plain.size())) {
            file.reset();
            out->stat = f->Stat(path);
            return;
          }
          if (hasher) hasher->Update(plain.data(), plain.size());
          if (need) {
            out->cipher = SealChunk(fk, {cid, i, n, size}, plain.data(), plain.size());
            out->sha = Sha256(out->cipher.data(), out->cipher.size());
          }
          veyra::crypto::Wipe(plain);
          out->ok = true;
        },
        [this, a, j, gen, out, i, need, hash] {
          auto l = a.lock();
          if (!l || !*l) return;
          if (gen != j->gen) {
            if (need) --device_in_flight;
            return;
          }
          j->reading = false;
          if (!out->ok) {
            if (need) {
              --j->in_flight;
              --device_in_flight;
            }
            if (out->stat.exists && out->stat.is_regular &&
                (out->stat.size != j->src.size || out->stat.mtime_ms != j->src.mtime_ms)) {
              // §7.1 step 3: the file changed while uploading: start over with the new bytes.
              j->src.size = out->stat.size;
              j->src.mtime_ms = out->stat.mtime_ms;
              j->n = ChunkCount(out->stat.size);
              j->view.size = out->stat.size;
              Restart(j);
              SetState(*j, TransferState::kRunning, "source_changed");
              return SchedulePump();
            }
            return Fail(*j, out->missing ? "source_missing" : "local_disk");
          }
          if (hash) j->next_read = i + 1;
          if (need) PutChunk(j, i, std::move(out->cipher), out->sha);
          StepUpload(j);  // the next chunk is read while this one is on its way
        });
  }

  void SendSpoolChunk(const JobPtr& j, uint32_t i) {
    ++j->in_flight;
    ++device_in_flight;
    const int gen = j->gen;
    auto data = std::make_shared<std::optional<Bytes>>();
    const std::string path = SpoolPath(*j, i);
    FileIo* f = files;
    std::weak_ptr<bool> a = alive;
    env->RunInBackground([f, data, path] { *data = f->ReadWhole(path, kMaxChunkCipher); },
                         [this, a, j, gen, data, i] {
                           auto l = a.lock();
                           if (!l || !*l) return;
                           if (gen != j->gen) {
                             --device_in_flight;
                             return;
                           }
                           if (!*data) {
                             --j->in_flight;
                             --device_in_flight;
                             return Fail(*j, "local_disk");
                           }
                           Bytes sha = Sha256((*data)->data(), (*data)->size());
                           PutChunk(j, i, std::move(**data), sha);
                         });
  }

  void PutChunk(const JobPtr& j, uint32_t i, Bytes cipher, Bytes sha) {
    const int gen = j->gen;
    const std::string cid = j->content_id;
    std::weak_ptr<bool> a = alive;
    api->PutChunk(cid, i, std::move(cipher), sha, [this, a, j, gen, cid, i, sha](const ApiError* err) {
      auto l = a.lock();
      if (!l || !*l) return;
      --device_in_flight;
      if (gen != j->gen) {
        // Still the same upload on the server (a retry or stop happened meanwhile): keep what arrived.
        if (!err && cid == j->content_id && i < j->n) {
          j->shas[i] = sha;
          j->received[i] = true;
          Persist(*j);
        }
        return;
      }
      --j->in_flight;
      if (err) {
        if (j->spool) j->shas[i].clear();
        if (err->status == 422 && err->code == "chunk_hash_mismatch" && ++j->hash_retries[i] <= 3) {
          // Damaged in transit: send it again.
          if (!j->spool) j->resend.insert(i);
          return SchedulePump();
        }
        if (err->status == 409 && err->code == "chunk_mismatch") {
          if (j->spool) return Fail(*j, "server");
          Restart(j);
          return SchedulePump();
        }
        if (err->status == 404) {  // The upload expired on the server: create it again.
          ++j->gen;
          j->created = j->creating = false;
          j->reading = false;
          j->in_flight = 0;
          if (!j->spool) {
            j->hasher.reset();
            j->content_hash.clear();
            j->resend.clear();
            j->next_read = 0;
          }
          std::fill(j->shas.begin(), j->shas.end(), Bytes{});
          std::fill(j->received.begin(), j->received.end(), false);
          return SchedulePump();
        }
        if (!j->spool) j->resend.insert(i);
        return OnApiError(j, *err);
      }
      j->attempts = 0;
      j->shas[i] = sha;
      j->received[i] = true;
      Persist(*j);
      Notify(*j);
      StepUpload(j);
      SchedulePump();  // a device slot is free
    });
  }

  void CommitUpload(const JobPtr& j) {
    j->committing = true;
    SetState(*j, TransferState::kVerifying);
    const int gen = j->gen;
    auto st = std::make_shared<FileStat>();
    const bool is_path = !j->spool;
    const std::string path = j->src.path;
    FileIo* f = files;
    std::weak_ptr<bool> a = alive;
    env->RunInBackground(
        [f, st, is_path, path] {
          if (is_path) *st = f->Stat(path);
        },
        [this, a, j, gen, st, is_path] {
          auto l = a.lock();
          if (!l || !*l || gen != j->gen) return;
          if (is_path) {
            if (!st->exists) {
              j->committing = false;
              return Fail(*j, "source_missing");
            }
            if (st->size != j->src.size || st->mtime_ms != j->src.mtime_ms) {
              // §7.1 step 3: changed while uploading: start over with the new bytes.
              j->src.size = st->size;
              j->src.mtime_ms = st->mtime_ms;
              j->n = ChunkCount(st->size);
              j->view.size = st->size;
              Restart(j);
              j->committing = false;
              SetState(*j, TransferState::kRunning, "source_changed");  // the engine shows a notice
              return SchedulePump();
            }
          }
          ContentRef c;
          c.content_id = j->content_id;
          c.file_key = j->fk;
          c.plain_size = j->src.size;
          c.chunk_size = kChunkSize;
          c.cipher_size = CipherSize(j->src.size);
          c.manifest_hash = ManifestHash(j->n, c.cipher_size, j->shas);
          c.content_hash = j->content_hash;
          c.mime = j->src.mime;
          NodeOp node;
          CreateStashItem item;
          const bool attach = delegate && delegate->BuildAttach(j->id, c, &node, &item);
          const bool is_node = attach && !node.node_id.empty();
          const bool is_item = attach && !is_node && !item.item_id.empty();
          api->Commit(j->content_id, c.manifest_hash, is_node ? &node : nullptr, is_item ? &item : nullptr,
                      [this, a, j, gen, c](const ApiError* err, CommitResult res) {
                        auto l2 = a.lock();
                        if (!l2 || !*l2 || gen != j->gen) return;
                        j->committing = false;
                        if (err) {
                          if (err->status == 409 && err->code == "chunks_missing") {
                            j->created = false;  // GET the status again through CreateUpload (idempotent)
                            SetState(*j, TransferState::kRunning);
                            return SchedulePump();
                          }
                          if (err->status == 422) {  // manifest_mismatch
                            if (j->spool) return Fail(*j, "integrity");
                            Restart(j);
                            SetState(*j, TransferState::kRunning);
                            return SchedulePump();
                          }
                          SetState(*j, TransferState::kRunning);
                          return OnApiError(j, *err);
                        }
                        j->view.done = j->view.size;
                        Forget(*j);
                        SetState(*j, TransferState::kDone);
                        if (delegate) delegate->OnUploadCommitted(j->id, c, res);
                        SchedulePump();
                      });
        });
  }

  // ------------------------------------------------------------ downloads

  void StepDownload(const JobPtr& j) {
    if (j->finishing || j->view.state != TransferState::kRunning) return;
    if (!j->staged) {
      if (j->staging) return;
      j->staging = true;
      const int gen = j->gen;
      auto staged = std::make_shared<std::shared_ptr<StagedFile>>();
      auto space = std::make_shared<uint64_t>(0);
      FileIo* f = files;
      const std::string dir = j->dir_path, name = j->file_name;
      const uint64_t size = j->expected.plain_size;
      std::weak_ptr<bool> a = alive;
      env->RunInBackground(
          [f, staged, space, dir, name, size] {
            *space = f->FreeSpace(dir);
            if (*space && *space < size + (16u << 20)) return;
            *staged = std::shared_ptr<StagedFile>(f->CreateStaged(dir, name, size).release());
          },
          [this, a, j, gen, staged, space, size] {
            auto l = a.lock();
            if (!l || !*l || gen != j->gen) return;
            j->staging = false;
            (void)size;
            if (!*staged) return Fail(*j, "local_disk");
            j->staged = *staged;
            j->hasher = std::make_shared<ContentHasher>();
            StepDownload(j);
          });
      return;
    }
    const uint32_t n = ChunkCount(j->expected.plain_size);
    // Downloads keep up to 6 chunks on the way and at most 8 (32 MiB) fetched or waiting to be written.
    while (j->fetching.size() < static_cast<size_t>(kMaxParallelChunksPerDevice) &&
           j->fetching.size() + j->ready.size() < 8 && device_in_flight < kMaxParallelChunksPerDevice) {
      if (!j->refetch.empty()) {
        const uint32_t i = *j->refetch.begin();
        j->refetch.erase(j->refetch.begin());
        FetchForDownload(j, i);
      } else if (j->next_fetch < n) {
        FetchForDownload(j, j->next_fetch++);
      } else {
        break;
      }
    }
    if (!j->writing && j->ready.count(j->next_write)) {
      j->writing = true;
      const uint32_t i = j->next_write;
      auto plain = std::make_shared<Bytes>(std::move(j->ready[i]));
      j->ready.erase(i);
      auto staged = j->staged;
      auto hasher = j->hasher;
      auto ok = std::make_shared<bool>(false);
      const int gen = j->gen;
      std::weak_ptr<bool> a = alive;
      env->RunInBackground(
          [staged, hasher, plain, ok, i] {
            hasher->Update(plain->data(), plain->size());
            *ok = staged->WriteAt(static_cast<uint64_t>(i) * kChunkSize, plain->data(), plain->size());
            veyra::crypto::Wipe(*plain);
          },
          [this, a, j, gen, ok, i, plain] {
            auto l = a.lock();
            if (!l || !*l || gen != j->gen) return;
            j->writing = false;
            if (!*ok) return Fail(*j, "local_disk");
            j->next_write = i + 1;
            j->view.done = std::min<uint64_t>(j->expected.plain_size, static_cast<uint64_t>(j->next_write) * kChunkSize);
            Notify(*j);
            StepDownload(j);
          });
    }
    if (j->next_write >= n && !j->writing) FinishDownload(j);
  }

  void FetchForDownload(const JobPtr& j, uint32_t i) {
    j->fetching.insert(i);
    const int gen = j->gen;
    std::weak_ptr<bool> a = alive;
    const bool cache_it = j->expected.plain_size <= cache_limit / 4;
    FetchCipher(j->expected.content_id, i, cache_it,
                [this, a, j, gen, i](const TransferError& err, std::shared_ptr<const Bytes> cipher) {
                  auto l = a.lock();
                  if (!l || !*l || gen != j->gen) return;
                  if (!err.empty()) {
                    j->fetching.erase(i);
                    if (err == "network") {
                      j->refetch.insert(i);  // fetched again after the pause
                      return Backoff(*j, err);
                    }
                    return Fail(*j, err);
                  }
                  if (j->down_shas.size() < ChunkCount(j->expected.plain_size)) {
                    j->down_shas.resize(ChunkCount(j->expected.plain_size));
                  }
                  j->down_shas[i] = Sha256(cipher->data(), cipher->size());
                  OpenInBackground(j->expected, i, cipher,
                                   [this, a, j, gen, i](std::optional<Bytes> plain) {
                                     auto l2 = a.lock();
                                     if (!l2 || !*l2 || gen != j->gen) return;
                                     j->fetching.erase(i);
                                     if (!plain) return Fail(*j, "integrity");
                                     j->ready[i] = std::move(*plain);
                                     StepDownload(j);
                                     SchedulePump();
                                   });
                });
  }

  void FinishDownload(const JobPtr& j) {
    j->finishing = true;
    SetState(*j, TransferState::kVerifying);
    const uint32_t n = ChunkCount(j->expected.plain_size);
    const Bytes manifest = ManifestHash(n, CipherSize(j->expected.plain_size), j->down_shas);
    const Bytes hash = j->hasher->Finish();
    const bool manifest_ok = j->expected.manifest_hash.empty() || manifest == j->expected.manifest_hash;
    const bool hash_ok = j->expected.content_hash.empty() || hash == j->expected.content_hash;
    if (!manifest_ok || !hash_ok) {
      j->finishing = false;
      return Fail(*j, "integrity");
    }
    auto staged = j->staged;
    auto path = std::make_shared<std::optional<std::string>>();
    const int gen = j->gen;
    std::weak_ptr<bool> a = alive;
    env->RunInBackground([staged, path] { *path = staged->Commit(); },
                         [this, a, j, gen, path] {
                           auto l = a.lock();
                           if (!l || !*l || gen != j->gen) return;
                           j->finishing = false;
                           j->staged.reset();
                           if (!*path) return Fail(*j, "local_disk");
                           j->view.saved_path = **path;
                           j->view.done = j->view.size;
                           SetState(*j, TransferState::kDone);
                           SchedulePump();
                         });
  }

  // ------------------------------------------------------------ chunk reads (cache, server)

  void OpenInBackground(const ContentRef& c, uint32_t i, std::shared_ptr<const Bytes> cipher,
                        std::function<void(std::optional<Bytes>)> done) {
    auto out = std::make_shared<std::optional<Bytes>>();
    const Bytes fk = c.file_key;
    const std::string cid = c.content_id;
    const uint64_t size = c.plain_size;
    std::weak_ptr<bool> a = alive;
    env->RunInBackground(
        [out, cipher, fk, cid, size, i] {
          *out = OpenChunk(fk, {cid, i, ChunkCount(size), size}, cipher->data(), cipher->size());
        },
        [a, out, done = std::move(done)] {
          auto l = a.lock();
          if (!l || !*l) return;
          done(std::move(*out));
        });
  }

  void FetchCipher(const std::string& content_id, uint32_t i, bool cache_it,
                   std::function<void(const TransferError&, std::shared_ptr<const Bytes>)> done) {
    const std::string key = CacheKey(content_id, i);
    std::weak_ptr<bool> a = alive;
    if (cache_index.count(key) || !cache_scanned) {
      auto data = std::make_shared<std::optional<Bytes>>();
      const std::string path = CachePath(key);
      FileIo* f = files;
      env->RunInBackground([f, data, path] { *data = f->ReadWhole(path, kMaxChunkCipher); },
                           [this, a, data, key, content_id, i, cache_it, done = std::move(done)]() mutable {
                             auto l = a.lock();
                             if (!l || !*l) return;
                             if (*data) {
                               TouchCache(key, (*data)->size());
                               return done({}, std::make_shared<const Bytes>(std::move(**data)));
                             }
                             cache_index.erase(key);
                             FetchFromServer(content_id, i, cache_it, std::move(done));
                           });
      return;
    }
    FetchFromServer(content_id, i, cache_it, std::move(done));
  }

  void FetchFromServer(const std::string& content_id, uint32_t i, bool cache_it,
                       std::function<void(const TransferError&, std::shared_ptr<const Bytes>)> done) {
    ++device_in_flight;
    std::weak_ptr<bool> a = alive;
    api->GetChunk(content_id, i, [this, a, content_id, i, cache_it, done = std::move(done)](const ApiError* err,
                                                                                           Bytes body) {
      auto l = a.lock();
      if (!l || !*l) return;
      --device_in_flight;
      if (err) return done(ErrorFor(*err), nullptr);
      auto shared = std::make_shared<const Bytes>(std::move(body));
      if (cache_it) StoreCache(CacheKey(content_id, i), shared);
      done({}, shared);
      SchedulePump();
    });
  }

  void TouchCache(const std::string& key, uint64_t size) {
    auto& e = cache_index[key];
    if (!e.first) cache_total += size;
    e.first = size;
    e.second = ++cache_tick;
  }

  void StoreCache(const std::string& key, std::shared_ptr<const Bytes> data) {
    if (cache_limit == 0 || data->size() > cache_limit) return;
    TouchCache(key, data->size());
    const std::string path = CachePath(key);
    FileIo* f = files;
    env->RunInBackground([f, path, data] { f->WriteWhole(path, *data); }, [] {});
    Evict();
  }

  void Evict() {
    std::vector<std::string> gone;
    while (cache_total > cache_limit && !cache_index.empty()) {
      auto oldest = std::min_element(cache_index.begin(), cache_index.end(), [](const auto& x, const auto& y) {
        return x.second.second < y.second.second;
      });
      cache_total -= std::min(cache_total, oldest->second.first);
      gone.push_back(CachePath(oldest->first));
      cache_index.erase(oldest);
    }
    if (gone.empty()) return;
    FileIo* f = files;
    env->RunInBackground(
        [f, gone] {
          for (const std::string& p : gone) f->Remove(p);
        },
        [] {});
  }

  void ScanCache() {
    struct Entry {
      std::string key;
      uint64_t size;
      int64_t mtime;
    };
    auto found = std::make_shared<std::vector<Entry>>();
    FileIo* f = files;
    const std::string dir = cache_dir;
    std::weak_ptr<bool> a = alive;
    env->RunInBackground(
        [f, dir, found] {
          auto tops = f->List(dir);
          if (!tops) return;
          for (const FileIo::DirEntry& d : *tops) {
            if (!d.stat.is_dir) continue;
            auto chunks = f->List(Join(dir, d.name));
            if (!chunks) continue;
            for (const FileIo::DirEntry& c : *chunks) {
              if (c.stat.is_regular) found->push_back({d.name + "/" + c.name, c.stat.size, c.stat.mtime_ms});
            }
          }
        },
        [this, a, found] {
          auto l = a.lock();
          if (!l || !*l) return;
          std::sort(found->begin(), found->end(), [](const Entry& x, const Entry& y) { return x.mtime < y.mtime; });
          for (const Entry& e : *found) {
            if (!cache_index.count(e.key)) TouchCache(e.key, e.size);
          }
          cache_scanned = true;
          Evict();
        });
  }

  void ReadChunk(const ContentRef& c, uint32_t index,
                 std::function<void(const TransferError&, std::shared_ptr<const Bytes>)> done) {
    const std::string key = CacheKey(c.content_id, index);
    for (auto it = plain_lru.begin(); it != plain_lru.end(); ++it) {
      if (it->first == key) {
        auto data = it->second;
        plain_lru.splice(plain_lru.begin(), plain_lru, it);
        return done({}, data);
      }
    }
    auto& waiters = reads_pending[key];
    waiters.push_back(std::move(done));
    if (waiters.size() > 1) return;  // already on its way
    std::weak_ptr<bool> a = alive;
    FetchCipher(c.content_id, index, true,
                [this, a, c, index, key](const TransferError& err, std::shared_ptr<const Bytes> cipher) {
                  auto l = a.lock();
                  if (!l || !*l) return;
                  if (!err.empty()) return FinishRead(key, err, nullptr);
                  OpenInBackground(c, index, cipher, [this, a, key](std::optional<Bytes> plain) {
                    auto l2 = a.lock();
                    if (!l2 || !*l2) return;
                    if (!plain) return FinishRead(key, "integrity", nullptr);
                    auto data = std::make_shared<const Bytes>(std::move(*plain));
                    plain_lru.emplace_front(key, data);
                    plain_bytes += data->size();
                    while (plain_bytes > kViewerCacheBytes && plain_lru.size() > 1) {
                      plain_bytes -= plain_lru.back().second->size();
                      plain_lru.pop_back();
                    }
                    FinishRead(key, {}, data);
                  });
                });
  }

  void FinishRead(const std::string& key, const TransferError& err, std::shared_ptr<const Bytes> data) {
    auto waiters = std::move(reads_pending[key]);
    reads_pending.erase(key);
    for (auto& w : waiters) w(err, data);
  }
};

// ---------------------------------------------------------------- public surface

TransferManager::TransferManager(sync::Env* env, VaultApi* api, FileIo* files, VaultStore* store, Delegate* delegate,
                                 std::string spool_dir, std::string cache_dir)
    : impl_(std::make_unique<Impl>()) {
  impl_->env = env;
  impl_->api = api;
  impl_->files = files;
  impl_->store = store;
  impl_->delegate = delegate;
  impl_->spool_dir = std::move(spool_dir);
  impl_->cache_dir = std::move(cache_dir);
}

TransferManager::~TransferManager() {
  *impl_->alive = false;
  for (const auto& j : impl_->jobs) {
    if (j->staged) j->staged->Discard();
  }
}

void TransferManager::Resume() {
  impl_->stopped = false;
  if (!impl_->cache_scanned) impl_->ScanCache();
  // The keystore refuses the local key now: the records stay for the next start (not resumed, not dropped).
  const bool key_readable = impl_->LocalKey().size() == kKeySize;
  for (const TransferRecord& r : impl_->store->Transfers()) {
    if (impl_->Find(r.id)) continue;
    if (!key_readable) break;
    auto j = impl_->Restore(r);
    if (!j) {
      impl_->store->RemoveTransfer(r.id);
      continue;
    }
    if (j->spool && j->spool_open) {
      // Its bytes came from the page or the clipboard and stopped arriving: they cannot be read again.
      j->spool_open = false;
      j->view.state = TransferState::kFailed;
      j->view.error = "source_missing";
    }
    impl_->jobs.push_back(j);
    impl_->Notify(*j);
  }
  impl_->SchedulePump();
}

void TransferManager::Stop() {
  impl_->stopped = true;
  for (const auto& j : impl_->jobs) {
    ++j->gen;
    j->active = false;
    j->reading = j->creating = j->committing = j->staging = j->writing = j->finishing = false;
    j->in_flight = 0;
    j->fetching.clear();
    j->ready.clear();
    if (j->dir == TransferDirection::kUp && j->view.state != TransferState::kDone &&
        j->view.state != TransferState::kFailed && j->view.state != TransferState::kCancelled) {
      j->view.state = TransferState::kQueued;
      j->created = false;
      j->hasher.reset();
      j->next_read = 0;
    }
  }
  // Downloads are not resumed after a stop: their staged files go.
  for (auto it = impl_->jobs.begin(); it != impl_->jobs.end();) {
    if ((*it)->dir == TransferDirection::kDown) {
      if ((*it)->staged) (*it)->staged->Discard();
      it = impl_->jobs.erase(it);
    } else {
      ++it;
    }
  }
}

std::string TransferManager::Upload(const UploadSource& source, const UploadTarget& target, const std::string& id) {
  auto j = std::make_shared<Impl::Job>();
  j->id = id.empty() ? NewId() : id;
  j->dir = TransferDirection::kUp;
  j->src = source;
  j->src.kind = UploadSource::Kind::kPath;
  j->tgt = target;
  j->content_id = NewId();
  j->fk = NewKey();
  j->n = ChunkCount(source.size);
  j->shas.assign(j->n, Bytes{});
  j->received.assign(j->n, false);
  j->created_ms = impl_->Now();
  impl_->InitView(*j);
  impl_->Persist(*j);  // §7.1 step 1: stored before the first request.
  impl_->jobs.push_back(j);
  impl_->Notify(*j);
  impl_->SchedulePump();
  return j->id;
}

std::string TransferManager::BeginSpool(const UploadSource& source, const UploadTarget& target) {
  auto j = std::make_shared<Impl::Job>();
  j->id = NewId();
  j->dir = TransferDirection::kUp;
  j->src = source;
  j->src.kind = UploadSource::Kind::kSpool;
  j->spool = true;
  j->spool_open = true;
  j->tgt = target;
  j->content_id = NewId();
  j->fk = NewKey();
  j->n = ChunkCount(source.size);
  j->shas.assign(j->n, Bytes{});
  j->received.assign(j->n, false);
  j->hasher = std::make_shared<ContentHasher>();
  j->created_ms = impl_->Now();
  impl_->InitView(*j);
  impl_->Persist(*j);
  impl_->jobs.push_back(j);
  impl_->Notify(*j);
  return j->id;
}

bool TransferManager::AppendSpool(const std::string& transfer_id, uint64_t offset, const Bytes& data) {
  auto j = impl_->Find(transfer_id);
  if (!j || !j->spool_open || offset != j->spool_received || j->spool_received + data.size() > j->src.size) {
    return false;
  }
  j->spool_received += data.size();
  j->spool_buf.insert(j->spool_buf.end(), data.begin(), data.end());
  // Seal every full chunk that is not the last one. Sealing (a few ms per 4 MiB) and the write happen here on the
  // caller's sequence in order; the bridge sends at most 1 MiB per call, so this stays short.
  while (j->spool_buf.size() >= kChunkSize) {
    const uint32_t i = static_cast<uint32_t>((j->spool_received - j->spool_buf.size()) / kChunkSize);
    if (i + 1 >= j->n) break;  // the last chunk is sealed by EndSpool (padding)
    j->hasher->Update(j->spool_buf.data(), kChunkSize);
    Bytes ct = SealChunk(j->fk, {j->content_id, i, j->n, j->src.size}, j->spool_buf.data(), kChunkSize);
    j->spool_buf.erase(j->spool_buf.begin(), j->spool_buf.begin() + kChunkSize);
    if (!impl_->files->WriteWhole(impl_->SpoolPath(*j, i), ct)) {
      j->spool_open = false;
      impl_->Fail(*j, "local_disk");
      return false;
    }
  }
  return true;
}

bool TransferManager::EndSpool(const std::string& transfer_id) {
  auto j = impl_->Find(transfer_id);
  if (!j || !j->spool_open || j->spool_received != j->src.size) return false;
  const uint32_t last = j->n - 1;
  j->hasher->Update(j->spool_buf.data(), j->spool_buf.size());
  Bytes ct = SealChunk(j->fk, {j->content_id, last, j->n, j->src.size}, j->spool_buf.data(), j->spool_buf.size());
  veyra::crypto::Wipe(j->spool_buf);
  if (!impl_->files->WriteWhole(impl_->SpoolPath(*j, last), ct)) {
    j->spool_open = false;
    impl_->Fail(*j, "local_disk");
    return false;
  }
  j->content_hash = j->hasher->Finish();
  j->hasher.reset();
  j->spool_open = false;
  impl_->Persist(*j);
  impl_->SchedulePump();
  return true;
}

std::string TransferManager::Download(const ContentRef& expected, const std::string& dir,
                                      const std::string& file_name, const std::string& item_id) {
  auto j = std::make_shared<Impl::Job>();
  j->id = NewId();
  j->dir = TransferDirection::kDown;
  j->expected = expected;
  j->dir_path = dir;
  j->file_name = file_name;
  j->created_ms = impl_->Now();
  impl_->InitView(*j);
  j->view.item_id = item_id;
  impl_->jobs.push_back(j);
  impl_->Notify(*j);
  impl_->SchedulePump();
  return j->id;
}

void TransferManager::ReadChunk(const ContentRef& content, uint32_t index,
                                std::function<void(const TransferError& error, std::shared_ptr<const Bytes> plain)> done) {
  if (index >= ChunkCount(content.plain_size) || content.file_key.size() != kKeySize) {
    return done("integrity", nullptr);
  }
  impl_->ReadChunk(content, index, std::move(done));
}

void TransferManager::Cancel(const std::string& transfer_id) {
  auto j = impl_->Find(transfer_id);
  if (!j) return;
  const TransferState s = j->view.state;
  if (s == TransferState::kDone || s == TransferState::kCancelled) return;
  ++j->gen;
  j->spool_open = false;
  if (j->dir == TransferDirection::kUp) {
    if (j->created || j->view.state != TransferState::kQueued) {
      impl_->api->AbortUpload(j->content_id, [](const ApiError*) {});
    }
    impl_->Forget(*j);
  } else if (j->staged) {
    auto staged = j->staged;
    j->staged.reset();
    impl_->env->RunInBackground([staged] { staged->Discard(); }, [] {});
  }
  j->in_flight = 0;
  impl_->SetState(*j, TransferState::kCancelled, "cancelled");
  impl_->SchedulePump();
}

void TransferManager::Retry(const std::string& transfer_id) {
  auto j = impl_->Find(transfer_id);
  if (!j) return;
  const TransferState s = j->view.state;
  if (s == TransferState::kDone || s == TransferState::kCancelled || s == TransferState::kRunning) return;
  if (s == TransferState::kFailed && j->dir == TransferDirection::kUp && j->spool &&
      j->view.error == "source_missing") {
    return;  // nothing left to send
  }
  ++j->gen;
  j->attempts = 0;
  j->retry_at = 0;
  j->created = j->creating = j->reading = j->committing = false;
  j->in_flight = 0;
  if (j->dir == TransferDirection::kUp && !j->spool) {
    j->hasher.reset();
    j->resend.clear();
    j->next_read = 0;
  }
  if (j->dir == TransferDirection::kDown) {
    j->staged.reset();
    j->staging = j->writing = j->finishing = false;
    j->ready.clear();
    j->fetching.clear();
    j->refetch.clear();
    j->next_fetch = j->next_write = 0;
    j->down_shas.clear();
  }
  j->view.error.clear();
  j->view.state = TransferState::kQueued;
  impl_->Persist(*j);
  impl_->Notify(*j);
  impl_->SchedulePump();
}

std::vector<TransferView> TransferManager::List() const {
  std::vector<TransferView> out;
  for (const auto& j : impl_->jobs) out.push_back(j->view);
  return out;
}

void TransferManager::OnNetworkChanged(bool online, bool metered, bool pause_all) {
  const bool back = online && !impl_->online;
  impl_->online = online;
  impl_->metered = metered;
  impl_->pause_all = pause_all;
  if (back) Kick();
  impl_->SchedulePump();
}

void TransferManager::SetCacheLimit(uint64_t bytes) {
  impl_->cache_limit = bytes;
  impl_->Evict();
}

void TransferManager::ClearCache() {
  impl_->cache_index.clear();
  impl_->cache_total = 0;
  impl_->plain_lru.clear();
  impl_->plain_bytes = 0;
  FileIo* f = impl_->files;
  const std::string dir = impl_->cache_dir;
  impl_->env->RunInBackground([f, dir] { f->RemoveTree(dir); }, [] {});
}

uint64_t TransferManager::CacheBytes() const { return impl_->cache_total; }

void TransferManager::SetMeteredLargeWait(bool wait) {
  impl_->metered_large_wait = wait;
  impl_->SchedulePump();
}

void TransferManager::SetItemId(const std::string& transfer_id, const std::string& item_id) {
  if (auto j = impl_->Find(transfer_id)) {
    j->view.item_id = item_id;
    impl_->Notify(*j);
  }
}

void TransferManager::Kick() {
  for (const auto& j : impl_->jobs) {
    if (j->view.state == TransferState::kWaitingNetwork || j->view.state == TransferState::kPaused) {
      j->retry_at = 0;
      j->attempts = 0;
    }
  }
  impl_->SchedulePump();
}

void TransferManager::Counts(int* running, int* queued, int* failed) const {
  *running = *queued = *failed = 0;
  for (const auto& j : impl_->jobs) {
    switch (j->view.state) {
      case TransferState::kRunning:
      case TransferState::kVerifying: ++*running; break;
      case TransferState::kFailed: ++*failed; break;
      case TransferState::kDone:
      case TransferState::kCancelled: break;
      default: ++*queued; break;
    }
  }
}

std::string TransferManager::SavedPath(const std::string& transfer_id) const {
  for (const auto& j : impl_->jobs) {
    if (j->id == transfer_id) return j->view.saved_path;
  }
  return {};
}

bool TransferManager::UploadInfo(const std::string& transfer_id, UploadSource* source, UploadTarget* target) const {
  for (const auto& j : impl_->jobs) {
    if (j->id != transfer_id || j->dir != TransferDirection::kUp) continue;
    if (source) *source = j->src;
    if (target) *target = j->tgt;
    return true;
  }
  return false;
}

size_t TransferManager::SpoolFilesForTesting() const {
  auto tops = impl_->files->List(impl_->spool_dir);
  size_t n = 0;
  if (!tops) return 0;
  for (const FileIo::DirEntry& d : *tops) {
    if (auto c = impl_->files->List(Join(impl_->spool_dir, d.name))) n += c->size();
  }
  return n;
}

}  // namespace veyra::vault
