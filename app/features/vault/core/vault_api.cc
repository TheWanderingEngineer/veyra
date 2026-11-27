#include "app/features/vault/core/vault_api.h"

#include <cctype>

#include "app/features/sync/core/api_client.h"
#include "app/features/sync/core/protocol_crypto.h"
#include "app/features/vault/core/vault_crypto.h"
#include "app/features/vault/core/vault_pb.h"

namespace veyra::vault {

namespace {

constexpr int kChunkTimeoutMs = 10 * 60 * 1000;  // §6.1: chunk routes allow 10 minutes.
constexpr int kDefaultTimeoutMs = 2 * 60 * 1000;
constexpr char kOctets[] = "application/octet-stream";

ApiError FromSync(const sync::ApiError& e) { return {e.status, e.code, e.message, e.retry_after_seconds}; }

ApiError Bad(const char* what) { return {200, "bad_response", std::string("Unreadable answer: ") + what, 0}; }

std::string HeaderValue(const sync::HttpResponse& r, std::string_view name) {
  for (const auto& [k, v] : r.headers) {
    if (k.size() != name.size()) continue;
    bool eq = true;
    for (size_t i = 0; i < k.size() && eq; ++i) {
      eq = std::tolower(static_cast<unsigned char>(k[i])) == std::tolower(static_cast<unsigned char>(name[i]));
    }
    if (eq) return v;
  }
  return {};
}

std::string Q(uint64_t since, uint32_t limit, uint64_t purged) {
  std::string q = "?since=" + std::to_string(since) + "&limit=" + std::to_string(limit);
  if (purged) q += "&purged=" + std::to_string(purged);
  return q;
}

}  // namespace

VaultApi::VaultApi(sync::Transport* transport, AccountLink* account) : transport_(transport), account_(account) {}

VaultApi::~VaultApi() { *alive_ = false; }

namespace {

struct CallSpec {
  std::string method;
  std::string path;
  bool has_body = false;
  Bytes body;
  std::string content_type;
  int timeout_ms = kDefaultTimeoutMs;
  std::vector<std::pair<std::string, std::string>> headers;
  // Chunk PUTs move their 4 MiB body into the request (no copy kept for a retry): the transfer manager retries.
  bool retry = true;
};

}  // namespace

// One authenticated request with a single retry after 401 token_expired. |done| gets the raw response on 2xx.
static void Call(sync::Transport* transport, AccountLink* account, std::weak_ptr<bool> alive, CallSpec spec,
                 std::function<void(const ApiError*, sync::HttpResponse)> done, int attempt = 0) {
  const AccountInfo info = account->Info();
  if (!info.signed_in || info.server.empty()) {
    ApiError e{0, "signed_out", "Not signed in to Veyra Sync.", 0};
    done(&e, {});
    return;
  }
  account->Token([transport, account, alive, spec = std::move(spec), done = std::move(done), attempt,
                  server = info.server](const std::string& err_code, const std::string& token) mutable {
    auto a = alive.lock();
    if (!a || !*a) return;
    if (!err_code.empty()) {
      ApiError e{err_code == "network" ? 0 : 401, err_code, "No access to the sync server (" + err_code + ").", 0};
      done(&e, {});
      return;
    }
    sync::HttpRequest req;
    req.method = spec.method;
    req.path = spec.path;
    req.has_body = spec.has_body;
    if (spec.retry && attempt == 0) {
      req.body = spec.body;
    } else {
      req.body = std::move(spec.body);
    }
    req.bearer = token;
    req.headers = spec.headers;
    req.content_type = spec.content_type;
    req.timeout_ms = spec.timeout_ms;
    transport->Send(server, req, [transport, account, alive, spec = std::move(spec), done = std::move(done),
                                  attempt](sync::HttpResponse r) mutable {
      auto a2 = alive.lock();
      if (!a2 || !*a2) return;
      if (r.status / 100 == 2) {
        done(nullptr, std::move(r));
        return;
      }
      const ApiError e = FromSync(sync::MakeApiError(r));
      if (e.status == 401 && e.code == "token_expired") account->ForgetToken();
      if (e.status == 401 && e.code == "token_expired" && attempt == 0 && spec.retry) {
        Call(transport, account, alive, std::move(spec), std::move(done), 1);
        return;
      }
      done(&e, {});
    });
  });
}

#define VAULT_CALL(spec, ...) Call(transport_, account_, alive_, spec, __VA_ARGS__)

void VaultApi::Info(Done<VaultInfo> done) {
  VAULT_CALL(CallSpec{"GET", "/v1/vault/info"}, [done](const ApiError* err, sync::HttpResponse r) {
    if (err) return done(err, {});
    auto v = pb::DecodeVaultInfo(r.body);
    if (!v) {
      const ApiError e = Bad("vault info");
      return done(&e, {});
    }
    done(nullptr, std::move(*v));
  });
}

namespace {

void BlobReply(const ApiError* err, const sync::HttpResponse& r, const VaultApi::Done<VersionedBlob>& done) {
  if (err) return done(err, {});
  auto v = pb::DecodeVersionedBlob(r.body);
  if (!v) {
    const ApiError e = Bad("versioned object");
    return done(&e, {});
  }
  done(nullptr, std::move(*v));
}

}  // namespace

void VaultApi::GetKeyring(Done<VersionedBlob> done) {
  VAULT_CALL(CallSpec{"GET", "/v1/vault/keyring"},
             [done](const ApiError* err, sync::HttpResponse r) { BlobReply(err, r, done); });
}

void VaultApi::PutKeyring(uint64_t expected_version, const Bytes& envelope, Done<VersionedBlob> done) {
  CallSpec s{"PUT", "/v1/vault/keyring", true, pb::EncodePutBlob(expected_version, envelope)};
  VAULT_CALL(std::move(s), [done](const ApiError* err, sync::HttpResponse r) { BlobReply(err, r, done); });
}

void VaultApi::GetPrefs(Done<VersionedBlob> done) {
  VAULT_CALL(CallSpec{"GET", "/v1/vault/prefs"},
             [done](const ApiError* err, sync::HttpResponse r) { BlobReply(err, r, done); });
}

void VaultApi::PutPrefs(uint64_t expected_version, const Bytes& envelope, Done<VersionedBlob> done) {
  CallSpec s{"PUT", "/v1/vault/prefs", true, pb::EncodePutBlob(expected_version, envelope)};
  VAULT_CALL(std::move(s), [done](const ApiError* err, sync::HttpResponse r) { BlobReply(err, r, done); });
}

void VaultApi::CreateUpload(const std::string& content_id, Area area, uint64_t cipher_size, uint32_t chunk_count,
                            Done<UploadStatus> done) {
  CallSpec s{"POST", "/v1/vault/uploads", true,
             pb::EncodeCreateUpload({content_id, area, cipher_size, chunk_count})};
  VAULT_CALL(std::move(s), [done](const ApiError* err, sync::HttpResponse r) {
    if (err) return done(err, {});
    auto st = pb::DecodeUploadStatus(r.body);
    if (!st) {
      const ApiError e = Bad("upload status");
      return done(&e, {});
    }
    done(nullptr, std::move(*st));
  });
}

void VaultApi::GetUpload(const std::string& content_id, Done<UploadStatus> done) {
  VAULT_CALL(CallSpec{"GET", "/v1/vault/uploads/" + content_id}, [done](const ApiError* err, sync::HttpResponse r) {
    if (err) return done(err, {});
    auto st = pb::DecodeUploadStatus(r.body);
    if (!st) {
      const ApiError e = Bad("upload status");
      return done(&e, {});
    }
    done(nullptr, std::move(*st));
  });
}

void VaultApi::PutChunk(const std::string& content_id, uint32_t index, Bytes chunk, const Bytes& sha256,
                        DoneOk done) {
  CallSpec s;
  s.method = "PUT";
  s.path = "/v1/vault/uploads/" + content_id + "/chunks/" + std::to_string(index);
  s.has_body = true;
  s.body = std::move(chunk);
  s.content_type = kOctets;
  s.timeout_ms = kChunkTimeoutMs;
  s.retry = false;
  s.headers.emplace_back("Veyra-Chunk-Sha256", sync::B64u(sha256));
  VAULT_CALL(std::move(s), [done](const ApiError* err, sync::HttpResponse) { done(err); });
}

void VaultApi::Commit(const std::string& content_id, const Bytes& manifest_hash, const NodeOp* node,
                      const vault::CreateStashItem* stash_item, Done<CommitResult> done) {
  pb::CommitRequest c;
  c.manifest_hash = manifest_hash;
  if (node) {
    c.has_node = true;
    c.node = *node;
  } else if (stash_item) {
    c.has_stash_item = true;
    c.stash_item = *stash_item;
  }
  CallSpec s{"POST", "/v1/vault/uploads/" + content_id + "/commit", true, pb::EncodeCommitRequest(c)};
  VAULT_CALL(std::move(s), [done](const ApiError* err, sync::HttpResponse r) {
    if (err) return done(err, {});
    auto res = pb::DecodeCommitResponse(r.body);
    if (!res) {
      const ApiError e = Bad("commit");
      return done(&e, {});
    }
    done(nullptr, std::move(*res));
  });
}

void VaultApi::AbortUpload(const std::string& content_id, DoneOk done) {
  VAULT_CALL(CallSpec{"DELETE", "/v1/vault/uploads/" + content_id},
             [done](const ApiError* err, sync::HttpResponse) { done(err); });
}

void VaultApi::GetChunk(const std::string& content_id, uint32_t index, Done<Bytes> done) {
  CallSpec s{"GET", "/v1/vault/contents/" + content_id + "/chunks/" + std::to_string(index)};
  s.timeout_ms = kChunkTimeoutMs;
  VAULT_CALL(std::move(s), [done](const ApiError* err, sync::HttpResponse r) {
    if (err) return done(err, {});
    const std::string header = HeaderValue(r, "Veyra-Chunk-Sha256");
    auto want = sync::FromB64u(header);
    if (!want || want->size() != 32 || *want != Sha256(r.body.data(), r.body.size())) {
      const ApiError e{r.status, "integrity", "A downloaded chunk did not match its checksum.", 0};
      return done(&e, {});
    }
    done(nullptr, std::move(r.body));
  });
}

void VaultApi::GetSmallContents(const std::vector<std::string>& content_ids, Done<std::vector<SmallContent>> done) {
  CallSpec s{"POST", "/v1/vault/contents/small", true, pb::EncodeSmallRequest(content_ids)};
  VAULT_CALL(std::move(s), [done](const ApiError* err, sync::HttpResponse r) {
    if (err) return done(err, {});
    auto items = pb::DecodeSmallResponse(r.body);
    if (!items) {
      const ApiError e = Bad("small contents");
      return done(&e, {});
    }
    // Each one must match its own checksum; others are dropped (fetched one by one later).
    std::vector<SmallContent> ok;
    for (SmallContent& c : *items) {
      if (c.chunk_sha256.size() == 32 && c.chunk_sha256 == Sha256(c.chunk.data(), c.chunk.size())) {
        ok.push_back(std::move(c));
      }
    }
    done(nullptr, std::move(ok));
  });
}

void VaultApi::Changes(uint64_t since, uint32_t limit, uint64_t purged, Done<Page<WireNode>> done) {
  VAULT_CALL(CallSpec{"GET", "/v1/vault/changes" + Q(since, limit, purged)},
             [done](const ApiError* err, sync::HttpResponse r) {
               if (err) return done(err, {});
               auto p = pb::DecodeVaultChanges(r.body);
               if (!p) {
                 const ApiError e = Bad("vault changes");
                 return done(&e, {});
               }
               done(nullptr, std::move(*p));
             });
}

void VaultApi::GetNode(const std::string& node_id, Done<WireNode> done) {
  VAULT_CALL(CallSpec{"GET", "/v1/vault/nodes/" + node_id}, [done](const ApiError* err, sync::HttpResponse r) {
    if (err) return done(err, {});
    WireNode n;
    if (!pb::DecodeWireNode(r.body, &n)) {
      const ApiError e = Bad("node");
      return done(&e, {});
    }
    done(nullptr, std::move(n));
  });
}

void VaultApi::Versions(const std::string& node_id, Done<std::vector<NodeVersion>> done) {
  VAULT_CALL(CallSpec{"GET", "/v1/vault/nodes/" + node_id + "/versions"},
             [done](const ApiError* err, sync::HttpResponse r) {
               if (err) return done(err, {});
               auto v = pb::DecodeVersions(r.body);
               if (!v) {
                 const ApiError e = Bad("versions");
                 return done(&e, {});
               }
               done(nullptr, std::move(*v));
             });
}

void VaultApi::Batch(const std::vector<NodeOp>& ops, Done<std::vector<NodeOpResult>> done) {
  CallSpec s{"POST", "/v1/vault/nodes/batch", true, pb::EncodeBatchRequest(ops)};
  const size_t n = ops.size();
  VAULT_CALL(std::move(s), [done, n](const ApiError* err, sync::HttpResponse r) {
    if (err) return done(err, {});
    auto res = pb::DecodeBatchResponse(r.body);
    if (!res || res->size() != n) {
      const ApiError e = Bad("batch");
      return done(&e, {});
    }
    done(nullptr, std::move(*res));
  });
}

void VaultApi::EmptyTrash(DoneOk done) {
  VAULT_CALL(CallSpec{"DELETE", "/v1/vault/trash"}, [done](const ApiError* err, sync::HttpResponse) { done(err); });
}

void VaultApi::StashChanges(uint64_t since, uint32_t limit, uint64_t purged, Done<Page<WireStashItem>> done) {
  VAULT_CALL(CallSpec{"GET", "/v1/stash/changes" + Q(since, limit, purged)},
             [done](const ApiError* err, sync::HttpResponse r) {
               if (err) return done(err, {});
               auto p = pb::DecodeStashChanges(r.body);
               if (!p) {
                 const ApiError e = Bad("stash changes");
                 return done(&e, {});
               }
               done(nullptr, std::move(*p));
             });
}

namespace {

void StashReply(const ApiError* err, const sync::HttpResponse& r, const VaultApi::Done<WireStashItem>& done) {
  if (err) return done(err, {});
  WireStashItem s;
  if (!pb::DecodeStashItem(r.body, &s)) {
    const ApiError e = Bad("stash item");
    return done(&e, {});
  }
  done(nullptr, std::move(s));
}

}  // namespace

void VaultApi::CreateStashItem(const vault::CreateStashItem& item, Done<WireStashItem> done) {
  CallSpec s{"POST", "/v1/stash/items", true, pb::EncodeCreateStashItem(item)};
  VAULT_CALL(std::move(s), [done](const ApiError* err, sync::HttpResponse r) { StashReply(err, r, done); });
}

void VaultApi::UpdateStashThumb(const std::string& item_id, const Bytes& op_id, uint64_t expected_version,
                                const Bytes& meta, const std::string& thumb_id, Done<WireStashItem> done) {
  CallSpec s{"PATCH", "/v1/stash/items/" + item_id, true,
             pb::EncodeUpdateStashItem({op_id, expected_version, meta, thumb_id})};
  VAULT_CALL(std::move(s), [done](const ApiError* err, sync::HttpResponse r) { StashReply(err, r, done); });
}

void VaultApi::DeleteStashItem(const std::string& item_id, DoneOk done) {
  VAULT_CALL(CallSpec{"DELETE", "/v1/stash/items/" + item_id},
             [done](const ApiError* err, sync::HttpResponse) { done(err); });
}

void VaultApi::ClearStash(DoneOk done) {
  VAULT_CALL(CallSpec{"DELETE", "/v1/stash/items"}, [done](const ApiError* err, sync::HttpResponse) { done(err); });
}

void VaultApi::StashToVault(const std::string& item_id, const NodeOp& create, Done<NodeOpResult> done) {
  CallSpec s{"POST", "/v1/stash/items/" + item_id + "/to-vault", true, pb::EncodeStashToVault(create)};
  VAULT_CALL(std::move(s), [done](const ApiError* err, sync::HttpResponse r) {
    if (err) return done(err, {});
    NodeOpResult res;
    if (!pb::DecodeNodeOpResult(r.body, &res)) {
      const ApiError e = Bad("to-vault");
      return done(&e, {});
    }
    done(nullptr, std::move(res));
  });
}

void VaultApi::GetStashTtl(Done<uint32_t> done) {
  VAULT_CALL(CallSpec{"GET", "/v1/stash/settings"}, [done](const ApiError* err, sync::HttpResponse r) {
    if (err) return done(err, 0);
    auto s = pb::DecodeStashSettings(r.body);
    if (!s) {
      const ApiError e = Bad("stash settings");
      return done(&e, 0);
    }
    done(nullptr, s->ttl_seconds);
  });
}

void VaultApi::PutStashTtl(uint32_t ttl_seconds, Done<uint32_t> done) {
  CallSpec s{"PUT", "/v1/stash/settings", true, pb::EncodePutStashSettings(ttl_seconds)};
  VAULT_CALL(std::move(s), [done](const ApiError* err, sync::HttpResponse r) {
    if (err) return done(err, 0);
    auto st = pb::DecodeStashSettings(r.body);
    if (!st) {
      const ApiError e = Bad("stash settings");
      return done(&e, 0);
    }
    done(nullptr, st->ttl_seconds);
  });
}

std::unique_ptr<sync::Transport::Stream> VaultApi::OpenEvents(std::function<void(int status)> on_open,
                                                             std::function<void(std::string_view chunk)> on_data,
                                                             std::function<void()> on_end,
                                                             const std::string& bearer) {
  const AccountInfo info = account_->Info();
  return transport_->OpenEventsAt(info.server, "/v1/events?topics=vault", bearer, std::move(on_open),
                                  std::move(on_data), std::move(on_end));
}

#undef VAULT_CALL

}  // namespace veyra::vault
