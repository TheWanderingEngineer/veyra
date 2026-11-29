// What the sync engine needs from its surroundings, as interfaces so the engine (core/) stays CEF-free
// and unit-testable: HTTP + event stream (CefURLRequest in the browser, a fake server in tests), timers,
// a background thread for Argon2id, and the OS keystore.
//
// Threading: the engine runs on one "main" sequence (the browser UI thread). Transport callbacks,
// timer tasks and RunInBackground replies must arrive on that sequence; PostToMain may be called from
// any thread.

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "app/services/crypto/crypto.h"

namespace veyra::sync {

using Bytes = std::vector<uint8_t>;

struct HttpRequest {
  std::string method;  // GET, POST, PUT, DELETE
  std::string path;    // "/v1/..." including the query
  Bytes body;          // application/x-protobuf when not empty (or when a body is required)
  bool has_body = false;
  std::string bearer;  // Authorization: Bearer <token> when not empty
  std::vector<std::pair<std::string, std::string>> headers;
  // Additive (Veyra Vault, docs/VAULT_SPEC.md 6.1): the body's Content-Type ("" = application/x-protobuf) and a
  // per-request time limit (0 = none, as before; chunk transfers use minutes). Sync requests leave both unset.
  std::string content_type;
  int timeout_ms = 0;
};

struct HttpResponse {
  int status = 0;         // 0: no HTTP answer (network error, cancelled)
  Bytes body;
  std::string net_error;  // short reason when status == 0
  // Response headers (names as the server sent them; look up case-insensitively). Vault: Veyra-Chunk-Sha256.
  std::vector<std::pair<std::string, std::string>> headers;
};

class Transport {
 public:
  virtual ~Transport() = default;
  // One request to |base_url| (no trailing slash) + path. Implementations send
  // Veyra-Sync-Protocol: 1 and Accept: application/x-protobuf, and never cookies, stored credentials
  // or the HTTP cache. |done| runs exactly once on the main sequence (not if the transport is
  // destroyed first).
  virtual void Send(const std::string& base_url, const HttpRequest& request,
                    std::function<void(HttpResponse)> done) = 0;

  class Stream {
   public:
    virtual ~Stream() = default;  // Closes the stream; no callback after that.
  };
  // GET /v1/events (Server-Sent Events). |on_open| gets the HTTP status once headers arrive (200 =
  // streaming), |on_data| chunks of the body as they arrive, |on_end| once when it ends.
  virtual std::unique_ptr<Stream> OpenEvents(const std::string& base_url,
                                             const std::string& bearer,
                                             std::function<void(int status)> on_open,
                                             std::function<void(std::string_view chunk)> on_data,
                                             std::function<void()> on_end) = 0;
  // The same for another event path with a query ("/v1/events?topics=vault", VAULT_SPEC 8.2). The default
  // ignores |path| (transports that only know /v1/events); CefTransport and the vault test fakes override it.
  virtual std::unique_ptr<Stream> OpenEventsAt(const std::string& base_url, const std::string& path,
                                               const std::string& bearer,
                                               std::function<void(int status)> on_open,
                                               std::function<void(std::string_view chunk)> on_data,
                                               std::function<void()> on_end) {
    (void)path;
    return OpenEvents(base_url, bearer, std::move(on_open), std::move(on_data), std::move(on_end));
  }
};

class Env {
 public:
  virtual ~Env() = default;
  virtual int64_t NowMs() = 0;  // wall clock, ms since the Unix epoch
  // Runs |task| on the main sequence after |delay_ms| (0 = soon). Tasks still pending when the
  // engine is destroyed must be harmless (the engine guards them).
  virtual void PostDelayed(int64_t delay_ms, std::function<void()> task) = 0;
  // Thread-safe.
  virtual void PostToMain(std::function<void()> task) = 0;
  // Runs |work| on a background thread, then |reply| on the main sequence.
  virtual void RunInBackground(std::function<void()> work, std::function<void()> reply) = 0;

  // OS keystore (app/services/crypto/crypto.h in the browser). KeyRead tells "no such item"
  // (kNotFound) from "could not read it now" (kError: access refused, keychain locked, ...); callers
  // never wipe, regenerate or sign out on kError.
  virtual bool KeyPut(std::string_view name, const Bytes& secret) = 0;
  virtual veyra::crypto::KeystoreItem KeyRead(std::string_view name) = 0;
  virtual bool KeyDelete(std::string_view name) = 0;

  // This device's platform name for the server ("windows-x64", "macos-arm64").
  virtual std::string Platform() = 0;
};

}  // namespace veyra::sync
