#include "app/features/sync/core/api_client.h"

#include "app/features/sync/core/api.h"
#include "app/features/sync/core/protocol_crypto.h"
#include "app/services/crypto/crypto.h"

namespace veyra::sync {

ApiError MakeApiError(const HttpResponse& r) {
  ApiError e;
  e.status = r.status;
  if (r.status == 0) {
    e.code = "network";
    e.message = r.net_error.empty() ? "The sync server could not be reached." : r.net_error;
    return e;
  }
  api::Error pe;
  if (!r.body.empty() && pe.Decode(r.body)) {
    e.code = pe.code;
    e.message = pe.message;
    e.retry_after_seconds = pe.retry_after_seconds;
  }
  if (e.code.empty()) e.code = "http_" + std::to_string(r.status);
  if (e.message.empty()) e.message = "The sync server answered HTTP " + std::to_string(r.status) + ".";
  return e;
}

ApiClient::ApiClient(Transport* transport, Env* env) : transport_(transport), env_(env) {}

ApiClient::~ApiClient() {
  *alive_ = false;
  veyra::crypto::Wipe(sign_sk_);
}

void ApiClient::SetServer(const std::string& base_url) {
  std::string url = base_url;
  while (!url.empty() && url.back() == '/') url.pop_back();
  if (url != base_url_) {
    base_url_ = url;
    ForgetToken();
    ++generation_;
  }
}

void ApiClient::SetDevice(const std::string& server_id, const std::string& device_id,
                          const Bytes& sign_sk) {
  server_id_ = server_id;
  device_id_ = device_id;
  veyra::crypto::Wipe(sign_sk_);
  sign_sk_ = sign_sk;
  ForgetToken();
  ++generation_;
}

void ApiClient::ClearDevice() {
  server_id_.clear();
  device_id_.clear();
  veyra::crypto::Wipe(sign_sk_);
  ForgetToken();
  ++generation_;
}

void ApiClient::ForgetToken() {
  veyra::crypto::Wipe(token_);
  token_expires_ms_ = 0;
}

void ApiClient::Send(const std::string& method, const std::string& path, const Bytes* body,
                     const std::string& bearer,
                     std::vector<std::pair<std::string, std::string>> headers, Done done) {
  HttpRequest req;
  req.method = method;
  req.path = path;
  if (body) {
    req.body = *body;
    req.has_body = true;
  }
  req.bearer = bearer;
  req.headers = std::move(headers);
  std::weak_ptr<bool> alive = alive_;
  const int gen = generation_;
  transport_->Send(base_url_, req, [this, alive, gen, done = std::move(done)](HttpResponse r) {
    auto a = alive.lock();
    if (!a || !*a) return;
    if (gen != generation_) {
      ApiError e{0, "cancelled", "Cancelled.", 0};
      done(&e, {});
      return;
    }
    if (r.status / 100 == 2) {
      done(nullptr, r.body);
      return;
    }
    const ApiError e = MakeApiError(r);
    done(&e, {});
  });
}

void ApiClient::Call(const std::string& method, const std::string& path, const Bytes* body,
                     bool auth, Done done, std::vector<std::pair<std::string, std::string>> headers) {
  if (base_url_.empty()) {
    ApiError e{0, "no_server", "No sync server is set.", 0};
    done(&e, {});
    return;
  }
  if (!auth) {
    Send(method, path, body, "", std::move(headers), std::move(done));
    return;
  }
  std::optional<Bytes> body_copy;
  if (body) body_copy = *body;
  Token([this, method, path, body_copy, headers, done = std::move(done)](
            const ApiError* err, const std::string& token) mutable {
    if (err) {
      done(err, {});
      return;
    }
    Send(method, path, body_copy ? &*body_copy : nullptr, token, headers,
         [this, method, path, body_copy, headers, done](const ApiError* err2, const Bytes& b) mutable {
           if (err2 && err2->status == 401 && err2->code == "token_expired") {
             // Expired between our check and the server's: one retry with a new token.
             ForgetToken();
             Token([this, method, path, body_copy, headers, done](const ApiError* e3,
                                                                    const std::string& t) {
               if (e3) {
                 done(e3, {});
                 return;
               }
               Send(method, path, body_copy ? &*body_copy : nullptr, t, headers, done);
             });
             return;
           }
           if (err2 && err2->status == 401 &&
               (err2->code == "device_revoked" || err2->code == "unauthorized") && on_revoked_) {
             on_revoked_(err2->code);
           }
           done(err2, b);
         });
  });
}

void ApiClient::Token(std::function<void(const ApiError*, const std::string&)> done) {
  if (device_id_.empty() || sign_sk_.size() != 64) {
    ApiError e{0, "not_enrolled", "This device is not signed in to sync.", 0};
    done(&e, "");
    return;
  }
  if (!token_.empty() && token_expires_ms_ - env_->NowMs() > 60 * 1000) {
    done(nullptr, token_);
    return;
  }
  token_waiters_.push_back(std::move(done));
  if (fetching_token_) return;
  fetching_token_ = true;
  ++token_fetches_;
  api::ChallengeRequest creq;
  creq.device_id = device_id_;
  const Bytes cbody = creq.Encode();
  Send("POST", "/v1/auth/challenge", &cbody, "", {}, [this](const ApiError* err, const Bytes& b) {
    if (err) {
      FinishToken(err);
      return;
    }
    api::ChallengeResponse ch;
    if (!ch.Decode(b) || ch.challenge.empty()) {
      ApiError e{200, "bad_response", "The sync server sent an unreadable answer.", 0};
      FinishToken(&e);
      return;
    }
    api::TokenRequest treq;
    treq.device_id = device_id_;
    treq.challenge = ch.challenge;
    treq.signature = Sign(sign_sk_, AuthMessage(server_id_, device_id_, ch.challenge));
    const Bytes tbody = treq.Encode();
    Send("POST", "/v1/auth/token", &tbody, "", {}, [this](const ApiError* err2, const Bytes& tb) {
      if (err2) {
        if (err2->status == 401 && err2->code == "device_revoked" && on_revoked_) {
          on_revoked_(err2->code);
        }
        FinishToken(err2);
        return;
      }
      api::TokenResponse tr;
      if (!tr.Decode(tb) || tr.access_token.empty()) {
        ApiError e{200, "bad_response", "The sync server sent an unreadable answer.", 0};
        FinishToken(&e);
        return;
      }
      token_ = tr.access_token;
      token_expires_ms_ = tr.expires_at_ms;
      if (on_username_) on_username_(tr.username);
      FinishToken(nullptr);
    });
  });
}

void ApiClient::FinishToken(const ApiError* err) {
  fetching_token_ = false;
  auto waiters = std::move(token_waiters_);
  token_waiters_.clear();
  for (auto& w : waiters) w(err, err ? std::string() : token_);
}

}  // namespace veyra::sync
