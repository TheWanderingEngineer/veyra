// Calls of the sync API (docs/SYNC_PROTOCOL.md 9) over a Transport, with device authentication (8):
// bearer tokens fetched with the device signing key (challenge -> Ed25519 -> token), cached in memory
// only, refreshed a minute before expiry and once more after 401 token_expired. Concurrent callers
// share one token fetch. Main sequence only. No CEF dependency.

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "app/features/sync/core/env.h"

namespace veyra::sync {

struct ApiError {
  int status = 0;        // HTTP status; 0 = no answer (network)
  std::string code;      // server error code ("token_expired", "login_failed", ...) or "network"
  std::string message;
  uint32_t retry_after_seconds = 0;
};

class ApiClient {
 public:
  // |err| is null on success.
  using Done = std::function<void(const ApiError* err, const Bytes& body)>;

  ApiClient(Transport* transport, Env* env);
  ~ApiClient();

  void SetServer(const std::string& base_url);  // "http://host:port" (trailing "/" removed)
  const std::string& server() const { return base_url_; }
  // The enrolled device, for authenticated calls. |sign_sk| is the 64-byte Ed25519 secret key.
  void SetDevice(const std::string& server_id, const std::string& device_id, const Bytes& sign_sk);
  void ClearDevice();
  bool has_device() const { return !device_id_.empty(); }

  // |body| is sent when |has_body|. |auth|: bearer token required.
  void Call(const std::string& method, const std::string& path, const Bytes* body, bool auth,
            Done done, std::vector<std::pair<std::string, std::string>> headers = {});
  // A valid access token ("" with an error).
  void Token(std::function<void(const ApiError*, const std::string&)> done);
  void ForgetToken();
  // Called when the server says the device was revoked (401 device_revoked) or the account is gone.
  void SetOnRevoked(std::function<void(const std::string& code)> cb) { on_revoked_ = std::move(cb); }
  // Called with the account username of each new token (TokenResponse.username, may be "").
  void SetOnUsername(std::function<void(const std::string&)> cb) { on_username_ = std::move(cb); }

  // Fake transports in tests: number of token fetches so far.
  int token_fetches() const { return token_fetches_; }

 private:
  void Send(const std::string& method, const std::string& path, const Bytes* body,
            const std::string& bearer, std::vector<std::pair<std::string, std::string>> headers,
            Done done);
  void FinishToken(const ApiError* err);

  Transport* transport_;
  Env* env_;
  std::string base_url_;
  std::string server_id_;
  std::string device_id_;
  Bytes sign_sk_;
  std::string token_;
  int64_t token_expires_ms_ = 0;
  bool fetching_token_ = false;
  std::vector<std::function<void(const ApiError*, const std::string&)>> token_waiters_;
  std::function<void(const std::string&)> on_revoked_;
  std::function<void(const std::string&)> on_username_;
  int token_fetches_ = 0;
  int generation_ = 0;  // Bumped by SetServer/SetDevice/ClearDevice: older answers are ignored.
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

// Parses an error body (protobuf Error) into |err| for a non-2xx answer.
ApiError MakeApiError(const HttpResponse& r);

}  // namespace veyra::sync
