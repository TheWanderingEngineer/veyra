// Engine: account flows (docs/SYNC_PROTOCOL.md 7.0 register, 7.2 pairing, 7.3 recovery, 7.4 revocation,
// 7.5 sign in, 7.6 change / forgot password, 7.7 delete account). Argon2id runs on a background thread
// (Env::RunInBackground) while the flow shows step "deriving".

#include <algorithm>
#include <cstdio>

#include "app/features/sync/core/account_rules.h"
#include "app/features/sync/core/engine.h"
#include "app/features/sync/core/engine_internal.h"
#include "app/services/crypto/crypto.h"

namespace veyra::sync {

namespace {

constexpr char kNoMemory[] =
    "Couldn't derive the keys (Argon2id needs 256 MB of free memory). Close some tabs and try again.";

std::string FormatCode(const std::string& code) {
  return code.size() == 8 ? code.substr(0, 4) + "-" + code.substr(4) : code;
}

std::string FormatSas(const std::string& sas) {
  return sas.size() == 6 ? sas.substr(0, 3) + " " + sas.substr(3) : sas;
}

// yyyy-mm-dd (UTC) of a Unix time in ms.
std::string Date(int64_t ms) {
  int64_t z = ms / 86400000 + 719468;
  const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  const int64_t doe = z - era * 146097;
  const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  int64_t y = yoe + era * 400;
  const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const int64_t mp = (5 * doy + 2) / 153;
  const int64_t d = doy - (153 * mp + 2) / 5 + 1;
  const int64_t m = mp < 10 ? mp + 3 : mp - 9;
  if (m <= 2) ++y;
  char buf[16];
  std::snprintf(buf, sizeof buf, "%04d-%02d-%02d", static_cast<int>(y), static_cast<int>(m),
                static_cast<int>(d));
  return buf;
}

bool IsAccountId(const std::string& s) {
  if (s.size() != 22) return false;
  bool upper = false;
  for (char c : s) {
    if (c >= 'A' && c <= 'Z') upper = true;
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
          c == '_')) {
      return false;
    }
  }
  return upper;
}

bool IsB64uId(const std::string& s) {
  if (s.empty() || s.size() > 64) return false;
  for (char c : s) {
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
          c == '_')) {
      return false;
    }
  }
  return true;
}

api::KeySlot MakeSlot(const PassKeys& k, const Bytes& salt, uint64_t ops, uint64_t mem,
                      const Bytes& ark, const char* label, uint32_t epoch) {
  api::KeySlot s;
  s.kdf = kKdfArgon2id13;
  s.opslimit = ops;
  s.memlimit = mem;
  s.salt = salt;
  s.wrapped_ark = WrapKey(k.wrap_key, ark, label, epoch);
  s.auth_pub = k.auth.pub;
  return s;
}

}  // namespace

// ---------------------------------------------------------------- flow helpers

bool Engine::BeginFlow(const std::string& kind, std::string* why) {
  if (!loaded_) {
    *why = "Sync is still starting.";
    return false;
  }
  if (!flow_.kind.empty() && flow_.step != "done" && flow_.step != "error") {
    *why = "Another sync action is still running.";
    return false;
  }
  ++flow_generation_;
  pairing_.reset();
  flow_ = FlowState{};
  flow_.kind = kind;
  flow_.step = "working";
  Notify();
  return true;
}

void Engine::FlowStep(const std::string& step, double progress) {
  flow_.step = step;
  flow_.progress = progress;
  Notify();
}

void Engine::FlowFail(const std::string& message) {
  flow_.step = "error";
  flow_.error = message;
  flow_.progress = 0;
  pairing_.reset();
  Notify();
}

void Engine::FlowFailApi(const ApiError& err, const std::string& fallback) {
  FlowFail(FlowErrorText(err, fallback));
}

void Engine::DismissFlow() {
  if (flow_.step == "recovery_kit") return;  // Must be confirmed (ConfirmRecoveryKitSaved).
  if (!flow_.kind.empty() && flow_.step != "done" && flow_.step != "error") return;
  flow_ = FlowState{};
  Notify();
}

void Engine::CancelFlow() {
  if (flow_.step == "recovery_kit") return;
  if (pairing_) {
    auto p = pairing_;
    if (p->initiator) {
      api_.Call("POST", "/v1/pairing/" + p->pairing_id + "/cancel", nullptr, true,
                [](const ApiError*, const Bytes&) {});
    } else if (!p->join_token.empty()) {
      api_.Call("POST", "/v1/pairing/" + p->pairing_id + "/cancel", nullptr, false,
                [](const ApiError*, const Bytes&) {}, {{"Veyra-Join-Token", p->join_token}});
    }
  }
  pairing_.reset();
  pending_reset_.reset();
  ++flow_generation_;
  flow_ = FlowState{};
  Notify();
}

bool Engine::KdfParamsOk(uint64_t ops, uint64_t mem) const {
  if (!config_.strict_kdf_limits) return ops >= 1 && ops <= 64 && mem >= 8192 && mem <= (4ull << 30);
  return ops >= 2 && ops <= 16 && mem >= (64ull << 20) && mem <= (1ull << 30);
}

void Engine::FetchInfo(const std::string& server, std::function<void(const api::ServerInfo&)> next) {
  const int gen = flow_generation_;
  api_.SetServer(server);
  api_.Call("GET", "/v1/info", nullptr, false, [this, gen, next](const ApiError* err, const Bytes& b) {
    if (gen != flow_generation_) return;
    if (err) {
      FlowFailApi(*err, "");
      return;
    }
    api::ServerInfo info;
    if (!info.Decode(b) || info.server_id.empty()) {
      FlowFail("That address doesn't answer like a Veyra Sync server.");
      return;
    }
    bool v1 = false;
    for (uint32_t v : info.protocol_versions) v1 = v1 || v == 1;
    if (!v1) {
      FlowFail("This sync server speaks a different protocol version.");
      return;
    }
    next(info);
  });
}

std::string Engine::KitText(const std::string& recovery_key) const {
  std::string t = "Veyra Sync recovery kit\n\n";
  t += "Server:        " + account_.server + "\n";
  t += "Server ID:     " + account_.server_id + "\n";
  t += "Account ID:    " + account_.account_id + "\n";
  if (!account_.username.empty()) t += "Username:      " + account_.username + "\n";
  t += "Recovery key:  " + recovery_key + "\n";
  t += "Created:       " + Date(env_->NowMs()) + "\n\n";
  t += "This key resets a forgotten password and lets a new device join without another one.\n";
  t += "Keep it somewhere safe and offline.\n\n";
  t += "If you lose every device and this key, your synced data cannot be recovered by anyone.\n";
  return t;
}

std::string Engine::PendingKitText() const {
  return pending_recovery_key_.empty() ? std::string() : KitText(pending_recovery_key_);
}

bool Engine::ConfirmRecoveryKitSaved() {
  if (pending_recovery_key_.empty() && flow_.step != "recovery_kit") return false;
  env_->KeyDelete(kKeyRecoveryPending);
  veyra::crypto::Wipe(pending_recovery_key_);
  veyra::crypto::Wipe(flow_.recovery_key);
  veyra::crypto::Wipe(flow_.kit_text);
  if (flow_.step == "recovery_kit") flow_.step = "done";
  Notify();
  return true;
}

// ---------------------------------------------------------------- enrollment completion

void Engine::FinishEnrollment(std::shared_ptr<Enrollment> e, const Bytes& wrap_key,
                              const std::string& slot) {
  const int gen = flow_generation_;
  api_.SetDevice(e->server_id, e->device_id, e->sign.sk);
  FlowStep("working", 0.8);
  // The device is enrolled on the server from here on: undo that if the rest fails.
  auto abandon = [this, e](const std::string& message) {
    api_.Call("DELETE", "/v1/devices/self", nullptr, true, [](const ApiError*, const Bytes&) {});
    FlowFail(message);
  };
  api_.Call("GET", "/v1/keys", nullptr, true,
            [this, gen, e, wrap_key, slot, abandon](const ApiError* err, const Bytes& body) {
              if (gen != flow_generation_) return;
              api::GetKeysResponse keys;
              if (err || !keys.Decode(body)) {
                abandon(err ? FlowErrorText(*err, "") : "The sync server sent an unreadable key bundle.");
                return;
              }
              const api::KeyBundle& b = keys.bundle;
              const bool login = slot == "login";
              const api::KeySlot& s = login ? b.login : b.recovery;
              if (login ? !b.has_login : !b.has_recovery) {
                abandon("This account has no such key slot.");
                return;
              }
              auto ark = UnwrapKey(wrap_key, s.wrapped_ark, login ? kLoginWrapLabel : kRecoveryWrapLabel,
                                   b.epoch);
              if (!ark || ark->size() != kKeySize || KeyCheck(*ark) != b.key_check) {
                abandon("The account key didn't check out (key check mismatch).");
                return;
              }
              e->ark = *ark;
              e->epoch = b.epoch;
              e->has_login_slot = b.has_login;
              if (b.vault_wrap.size() == 72) {
                e->vault = UnwrapKey(VaultWrapKey(e->ark), b.vault_wrap, kVaultWrapLabel, b.epoch)
                               .value_or(Bytes{});
              }
              api::SetCertRequest cert;
              cert.cert = DeviceCert(e->ark, e->sign.pub, e->box.pub);
              const Bytes cb = cert.Encode();
              api_.Call("PUT", "/v1/devices/self/cert", &cb, true,
                        [this, gen, e, abandon](const ApiError* err2, const Bytes&) {
                          if (gen != flow_generation_) return;
                          if (err2) {
                            abandon(FlowErrorText(*err2, ""));
                            return;
                          }
                          Adopt(*e);
                          if (flow_.kind == "recover" && e->has_login_slot) {
                            pending_reset_ = e;
                            FlowStep("new_password");
                          } else {
                            FlowStep("done", 1);
                          }
                        });
            });
}

// ---------------------------------------------------------------- register (7.0)

bool Engine::Register(const std::string& server, const std::string& username,
                      const std::string& password, const std::string& password_again,
                      std::string* why) {
  if (signed_in() || keys_locked_) {
    *why = "Sign out first.";
    return false;
  }
  const std::string user = NormalizeUsername(username);
  if (user.empty()) {
    *why = "Usernames are 3 to 32 characters: letters, digits, '.', '_' or '-', starting with a letter or digit.";
    return false;
  }
  if (password != password_again) {
    *why = "The passwords don't match.";
    return false;
  }
  auto nfc = NormalizeNfc(password);
  if (!nfc) {
    *why = "The password contains invalid characters.";
    return false;
  }
  const PasswordCheck check = CheckPassword(*nfc, user);
  if (!check.ok) {
    *why = check.problem;
    return false;
  }
  if (!SetServer(server, why)) return false;
  if (!BeginFlow("register", why)) return false;
  api_.ClearDevice();
  const int gen = flow_generation_;
  std::string pw = *nfc;
  veyra::crypto::Wipe(*nfc);
  FetchInfo(server, [this, gen, user, pw, server](const api::ServerInfo& info) {
    if (info.registration == "closed") {
      FlowFail("This sync server doesn't accept new accounts.");
      return;
    }
    auto e = std::make_shared<Enrollment>();
    e->server = server;
    e->server_id = info.server_id;
    e->username = user;
    e->device_name = config_.device_name;
    e->epoch = 1;
    FlowStep("deriving", 0.2);
    const uint64_t ops = config_.kdf_opslimit, mem = config_.kdf_memlimit;
    env_->RunInBackground(
        [e, pw, ops, mem]() mutable {
          e->sign = GenerateSignKeyPair();
          e->box = GenerateBoxKeyPair();
          e->ark = veyra::crypto::RandomBytes(kKeySize);
          e->vault = veyra::crypto::RandomBytes(kKeySize);
          Bytes raw = veyra::crypto::RandomBytes(20);
          e->recovery_key = EncodeRecoveryKey(raw);
          veyra::crypto::Wipe(raw);
          e->recovery_salt = veyra::crypto::RandomBytes(kSaltSize);
          e->login_salt = veyra::crypto::RandomBytes(kSaltSize);
          auto r = DeriveRecovery(e->recovery_key, e->recovery_salt, ops, mem);
          auto l = DeriveLogin(pw, e->login_salt, ops, mem);
          veyra::crypto::Wipe(pw);
          if (r && l) {
            e->recovery = std::move(*r);
            e->login = std::move(*l);
            e->derive_ok = true;
          }
        },
        Guard([this, gen, e, ops, mem] {
          if (gen != flow_generation_) return;
          if (!e->derive_ok) {
            FlowFail(kNoMemory);
            return;
          }
          FlowStep("working", 0.7);
          api::RegisterRequest req;
          req.username = e->username;
          req.device = {e->device_name, env_->Platform(), e->sign.pub, e->box.pub};
          req.bundle.epoch = e->epoch;
          req.bundle.has_recovery = true;
          req.bundle.recovery = MakeSlot(e->recovery, e->recovery_salt, ops, mem, e->ark,
                                         kRecoveryWrapLabel, e->epoch);
          req.bundle.key_check = KeyCheck(e->ark);
          req.bundle.vault_wrap = WrapKey(VaultWrapKey(e->ark), e->vault, kVaultWrapLabel, e->epoch);
          req.bundle.has_login = true;
          req.bundle.login =
              MakeSlot(e->login, e->login_salt, ops, mem, e->ark, kLoginWrapLabel, e->epoch);
          req.cert = DeviceCert(e->ark, e->sign.pub, e->box.pub);
          const Bytes body = req.Encode();
          api_.Call("POST", "/v1/accounts/register", &body, false,
                    [this, gen, e](const ApiError* err, const Bytes& b) {
                      if (gen != flow_generation_) return;
                      api::EnrollResponse resp;
                      if (err) {
                        FlowFailApi(*err, "");
                        return;
                      }
                      if (!resp.Decode(b) || resp.device_id.empty() || resp.account_id.empty()) {
                        FlowFail("The sync server sent an unreadable answer.");
                        return;
                      }
                      e->account_id = resp.account_id;
                      e->device_id = resp.device_id;
                      if (!resp.username.empty()) e->username = resp.username;
                      Adopt(*e);
                      // Keep the key until the user confirms the kit is saved (survives a restart).
                      pending_recovery_key_ = e->recovery_key;
                      env_->KeyPut(kKeyRecoveryPending, ToBytes(e->recovery_key));
                      flow_.recovery_key = e->recovery_key;
                      flow_.kit_text = KitText(e->recovery_key);
                      veyra::crypto::Wipe(e->recovery_key);
                      FlowStep("recovery_kit", 1);
                    });
        }));
  });
  return true;
}

// ---------------------------------------------------------------- sign in (7.5)

bool Engine::SignIn(const std::string& server, const std::string& username,
                    const std::string& password, std::string* why) {
  if (signed_in() || keys_locked_) {
    *why = "Sign out first.";
    return false;
  }
  const std::string user = NormalizeUsername(username);
  if (user.empty()) {
    *why = "Enter your username.";
    return false;
  }
  auto nfc = NormalizeNfc(password);
  if (!nfc || nfc->empty()) {
    *why = "Enter your password.";
    return false;
  }
  if (!SetServer(server, why)) return false;
  if (!BeginFlow("signin", why)) return false;
  api_.ClearDevice();
  const int gen = flow_generation_;
  std::string pw = *nfc;
  veyra::crypto::Wipe(*nfc);
  FetchInfo(server, [this, gen, user, pw, server](const api::ServerInfo& info) {
    auto e = std::make_shared<Enrollment>();
    e->server = server;
    e->server_id = info.server_id;
    e->username = user;
    e->device_name = config_.device_name;
    api_.Call("GET", "/v1/login/params?username=" + user, nullptr, false,
              [this, gen, e, pw](const ApiError* err, const Bytes& b) {
                if (gen != flow_generation_) return;
                api::KdfParams p;
                if (err) {
                  FlowFailApi(*err, "");
                  return;
                }
                if (!p.Decode(b) || p.kdf != kKdfArgon2id13 || p.salt.size() != kSaltSize ||
                    !KdfParamsOk(p.opslimit, p.memlimit)) {
                  FlowFail("The sync server asked for unsafe key-derivation settings; not signing in.");
                  return;
                }
                FlowStep("deriving", 0.2);
                env_->RunInBackground(
                    [e, pw, p]() mutable {
                      e->sign = GenerateSignKeyPair();
                      e->box = GenerateBoxKeyPair();
                      auto l = DeriveLogin(pw, p.salt, p.opslimit, p.memlimit);
                      veyra::crypto::Wipe(pw);
                      if (l) {
                        e->login = std::move(*l);
                        e->derive_ok = true;
                      }
                    },
                    Guard([this, gen, e] {
                      if (gen != flow_generation_) return;
                      if (!e->derive_ok) {
                        FlowFail(kNoMemory);
                        return;
                      }
                      FlowStep("working", 0.6);
                      api::UsernameRequest creq;
                      creq.username = e->username;
                      const Bytes cb = creq.Encode();
                      api_.Call("POST", "/v1/enroll/login/challenge", &cb, false,
                                [this, gen, e](const ApiError* err2, const Bytes& b2) {
                                  if (gen != flow_generation_) return;
                                  api::ChallengeResponse ch;
                                  if (err2) {
                                    FlowFailApi(*err2, "");
                                    return;
                                  }
                                  if (!ch.Decode(b2) || ch.challenge.empty()) {
                                    FlowFail("The sync server sent an unreadable answer.");
                                    return;
                                  }
                                  api::EnrollLoginRequest req;
                                  req.username = e->username;
                                  req.challenge = ch.challenge;
                                  req.device = {e->device_name, env_->Platform(), e->sign.pub, e->box.pub};
                                  req.signature = Sign(
                                      e->login.auth.sk,
                                      LoginEnrollMessage(e->server_id, e->username, ch.challenge,
                                                         e->sign.pub, e->box.pub));
                                  const Bytes rb = req.Encode();
                                  api_.Call("POST", "/v1/enroll/login", &rb, false,
                                            [this, gen, e](const ApiError* err3, const Bytes& b3) {
                                              if (gen != flow_generation_) return;
                                              api::EnrollResponse resp;
                                              if (err3) {
                                                FlowFailApi(*err3, "");
                                                return;
                                              }
                                              if (!resp.Decode(b3) || resp.device_id.empty()) {
                                                FlowFail("The sync server sent an unreadable answer.");
                                                return;
                                              }
                                              e->account_id = resp.account_id;
                                              e->device_id = resp.device_id;
                                              if (!resp.username.empty()) e->username = resp.username;
                                              FinishEnrollment(e, e->login.wrap_key, "login");
                                            });
                                });
                    }));
              });
  });
  return true;
}

// ---------------------------------------------------------------- recovery (7.3)

bool Engine::Recover(const std::string& server, const std::string& who,
                     const std::string& recovery_key, std::string* why) {
  if (signed_in() || keys_locked_) {
    *why = "Sign out first.";
    return false;
  }
  auto norm = NormalizeRecoveryKey(recovery_key);
  if (!norm) {
    *why = "A recovery key has 32 characters (8 groups of 4), like 7H2K-…";
    return false;
  }
  std::string account_id, user;
  if (IsAccountId(who)) {
    account_id = who;
  } else {
    user = NormalizeUsername(who);
    if (user.empty()) {
      *why = "Enter your username (or the account ID from the recovery kit).";
      return false;
    }
  }
  if (!SetServer(server, why)) return false;
  if (!BeginFlow("recover", why)) return false;
  api_.ClearDevice();
  const int gen = flow_generation_;
  std::string key = *norm;
  veyra::crypto::Wipe(*norm);
  FetchInfo(server, [this, gen, user, account_id, key, server](const api::ServerInfo& info) {
    auto e = std::make_shared<Enrollment>();
    e->server = server;
    e->server_id = info.server_id;
    e->username = user;
    e->account_id = account_id;
    e->device_name = config_.device_name;
    const std::string q = user.empty() ? "account_id=" + account_id : "username=" + user;
    api_.Call("GET", "/v1/recovery/params?" + q, nullptr, false,
              [this, gen, e, key](const ApiError* err, const Bytes& b) {
                if (gen != flow_generation_) return;
                api::KdfParams p;
                if (err) {
                  FlowFailApi(*err, err->status == 404 ? "No account with that ID on this server." : "");
                  return;
                }
                if (!p.Decode(b) || p.kdf != kKdfArgon2id13 || p.salt.size() != kSaltSize ||
                    !KdfParamsOk(p.opslimit, p.memlimit)) {
                  FlowFail("The sync server asked for unsafe key-derivation settings; stopped.");
                  return;
                }
                FlowStep("deriving", 0.2);
                env_->RunInBackground(
                    [e, key, p]() mutable {
                      e->sign = GenerateSignKeyPair();
                      e->box = GenerateBoxKeyPair();
                      auto r = DeriveRecovery(key, p.salt, p.opslimit, p.memlimit);
                      veyra::crypto::Wipe(key);
                      if (r) {
                        e->recovery = std::move(*r);
                        e->derive_ok = true;
                      }
                    },
                    Guard([this, gen, e] {
                      if (gen != flow_generation_) return;
                      if (!e->derive_ok) {
                        FlowFail(kNoMemory);
                        return;
                      }
                      FlowStep("working", 0.6);
                      api::RecoveryChallengeRequest creq;
                      creq.account_id = e->account_id;
                      creq.username = e->username;
                      const Bytes cb = creq.Encode();
                      api_.Call("POST", "/v1/enroll/recovery/challenge", &cb, false,
                                [this, gen, e](const ApiError* err2, const Bytes& b2) {
                                  if (gen != flow_generation_) return;
                                  api::ChallengeResponse ch;
                                  if (err2) {
                                    FlowFailApi(*err2, "");
                                    return;
                                  }
                                  if (!ch.Decode(b2) || ch.challenge.empty()) {
                                    FlowFail("The sync server sent an unreadable answer.");
                                    return;
                                  }
                                  api::EnrollRecoveryRequest req;
                                  req.account_id = e->account_id;
                                  req.username = e->username;
                                  req.challenge = ch.challenge;
                                  req.device = {e->device_name, env_->Platform(), e->sign.pub, e->box.pub};
                                  const Bytes msg =
                                      e->username.empty()
                                          ? RecoveryEnrollMessage(e->server_id, e->account_id,
                                                                  ch.challenge, e->sign.pub, e->box.pub)
                                          : RecoveryEnrollUsernameMessage(e->server_id, e->username,
                                                                          ch.challenge, e->sign.pub,
                                                                          e->box.pub);
                                  req.signature = Sign(e->recovery.auth.sk, msg);
                                  const Bytes rb = req.Encode();
                                  api_.Call("POST", "/v1/enroll/recovery", &rb, false,
                                            [this, gen, e](const ApiError* err3, const Bytes& b3) {
                                              if (gen != flow_generation_) return;
                                              api::EnrollResponse resp;
                                              if (err3) {
                                                FlowFailApi(*err3, "");
                                                return;
                                              }
                                              if (!resp.Decode(b3) || resp.device_id.empty()) {
                                                FlowFail("The sync server sent an unreadable answer.");
                                                return;
                                              }
                                              e->account_id = resp.account_id;
                                              e->device_id = resp.device_id;
                                              if (!resp.username.empty()) e->username = resp.username;
                                              FinishEnrollment(e, e->recovery.wrap_key, "recovery");
                                            });
                                });
                    }));
              });
  });
  return true;
}

bool Engine::SetNewPassword(const std::string& password, const std::string& password_again,
                            std::string* why) {
  if (!pending_reset_ || flow_.kind != "recover" || flow_.step != "new_password" || !signed_in()) {
    *why = "Nothing to reset.";
    return false;
  }
  if (password != password_again) {
    *why = "The passwords don't match.";
    return false;
  }
  auto nfc = NormalizeNfc(password);
  if (!nfc) {
    *why = "The password contains invalid characters.";
    return false;
  }
  const PasswordCheck check = CheckPassword(*nfc, account_.username);
  if (!check.ok) {
    *why = check.problem;
    return false;
  }
  FlowStep("deriving", 0.2);
  const Bytes signer = pending_reset_->recovery.auth.sk;
  ChangeLoginSlot(signer, true, *nfc, [this] {
    pending_reset_.reset();
    FlowStep("done", 1);
  });
  veyra::crypto::Wipe(*nfc);
  return true;
}

// ---------------------------------------------------------------- change password (7.6)

void Engine::ChangeLoginSlot(const Bytes& signer_sk, bool reset, const std::string& password_nfc,
                             std::function<void()> done) {
  const int gen = flow_generation_;
  std::string pw = password_nfc;
  api_.Call("GET", "/v1/keys", nullptr, true,
            [this, gen, signer_sk, reset, pw, done](const ApiError* err, const Bytes& body) {
              if (gen != flow_generation_) return;
              auto keys = std::make_shared<api::GetKeysResponse>();
              if (err) {
                FlowFailApi(*err, "");
                return;
              }
              if (!keys->Decode(body) || keys->bundle.epoch != account_.epoch) {
                FlowFail("The account key changed on the server; try again after the next sync.");
                return;
              }
              auto e = std::make_shared<Enrollment>();
              e->login_salt = veyra::crypto::RandomBytes(kSaltSize);
              const uint64_t ops = config_.kdf_opslimit, mem = config_.kdf_memlimit;
              FlowStep("deriving", 0.4);
              env_->RunInBackground(
                  [e, pw, ops, mem]() mutable {
                    auto l = DeriveLogin(pw, e->login_salt, ops, mem);
                    veyra::crypto::Wipe(pw);
                    if (l) {
                      e->login = std::move(*l);
                      e->derive_ok = true;
                    }
                  },
                  Guard([this, gen, e, keys, signer_sk, reset, ops, mem, done] {
                    if (gen != flow_generation_) return;
                    if (!e->derive_ok) {
                      FlowFail(kNoMemory);
                      return;
                    }
                    FlowStep("working", 0.8);
                    api::PutKeysRequest req;
                    req.expected_version = keys->version;
                    req.bundle = keys->bundle;
                    req.bundle.has_login = true;
                    req.bundle.login = MakeSlot(e->login, e->login_salt, ops, mem, ark_,
                                                kLoginWrapLabel, keys->bundle.epoch);
                    const Bytes sig = Sign(signer_sk, LoginChangeMessage(account_.server_id,
                                                                         account_.account_id,
                                                                         e->login.auth.pub, reset));
                    if (reset) {
                      req.recovery_change_sig = sig;
                    } else {
                      req.login_change_sig = sig;
                    }
                    const Bytes body2 = req.Encode();
                    api_.Call("PUT", "/v1/keys", &body2, true,
                              [this, gen, done](const ApiError* err2, const Bytes&) {
                                if (gen != flow_generation_) return;
                                if (err2) {
                                  FlowFailApi(*err2, err2->status == 409
                                                         ? "The account changed at the same time; try again."
                                                         : "");
                                  return;
                                }
                                AddLog("info", "", "The account password was changed.");
                                done();
                              });
                  }));
            });
}

bool Engine::ChangePassword(const std::string& current, const std::string& password,
                            const std::string& password_again, std::string* why) {
  if (!signed_in()) {
    *why = "Not signed in.";
    return false;
  }
  if (password != password_again) {
    *why = "The new passwords don't match.";
    return false;
  }
  auto cur = NormalizeNfc(current);
  auto nfc = NormalizeNfc(password);
  if (!cur || !nfc) {
    *why = "The password contains invalid characters.";
    return false;
  }
  const PasswordCheck check = CheckPassword(*nfc, account_.username);
  if (!check.ok) {
    *why = check.problem;
    return false;
  }
  if (!BeginFlow("change_password", why)) return false;
  const int gen = flow_generation_;
  std::string cur_pw = *cur, new_pw = *nfc;
  veyra::crypto::Wipe(*cur);
  veyra::crypto::Wipe(*nfc);
  api_.Call("GET", "/v1/keys", nullptr, true,
            [this, gen, cur_pw, new_pw](const ApiError* err, const Bytes& body) {
              if (gen != flow_generation_) return;
              api::GetKeysResponse keys;
              if (err) {
                FlowFailApi(*err, "");
                return;
              }
              if (!keys.Decode(body) || !keys.bundle.has_login) {
                FlowFail("This account has no password (it was created without one).");
                return;
              }
              const api::KeySlot slot = keys.bundle.login;
              if (!KdfParamsOk(slot.opslimit, slot.memlimit)) {
                FlowFail("The sync server asked for unsafe key-derivation settings; stopped.");
                return;
              }
              auto e = std::make_shared<Enrollment>();
              FlowStep("deriving", 0.1);
              env_->RunInBackground(
                  [e, cur_pw, slot]() mutable {
                    auto l = DeriveLogin(cur_pw, slot.salt, slot.opslimit, slot.memlimit);
                    veyra::crypto::Wipe(cur_pw);
                    if (l) {
                      e->login = std::move(*l);
                      e->derive_ok = true;
                    }
                  },
                  Guard([this, gen, e, slot, new_pw] {
                    if (gen != flow_generation_) return;
                    if (!e->derive_ok) {
                      FlowFail(kNoMemory);
                      return;
                    }
                    if (e->login.auth.pub != slot.auth_pub) {
                      FlowFail("The current password is wrong.");
                      return;
                    }
                    ChangeLoginSlot(e->login.auth.sk, false, new_pw, [this] { FlowStep("done", 1); });
                  }));
            });
  return true;
}

// ---------------------------------------------------------------- delete account (7.7)

bool Engine::DeleteAccount(const std::string& password, std::string* why) {
  if (!signed_in()) {
    *why = "Not signed in.";
    return false;
  }
  auto nfc = NormalizeNfc(password);
  if (!nfc || nfc->empty()) {
    *why = "Enter the account password.";
    return false;
  }
  if (!BeginFlow("delete", why)) return false;
  const int gen = flow_generation_;
  std::string pw = *nfc;
  veyra::crypto::Wipe(*nfc);
  api_.Call("GET", "/v1/keys", nullptr, true, [this, gen, pw](const ApiError* err, const Bytes& body) {
    if (gen != flow_generation_) return;
    api::GetKeysResponse keys;
    if (err) {
      FlowFailApi(*err, "");
      return;
    }
    if (!keys.Decode(body) || !keys.bundle.has_login) {
      FlowFail("This account has no password; it can't be deleted from here.");
      return;
    }
    const api::KeySlot slot = keys.bundle.login;
    if (!KdfParamsOk(slot.opslimit, slot.memlimit)) {
      FlowFail("The sync server asked for unsafe key-derivation settings; stopped.");
      return;
    }
    auto e = std::make_shared<Enrollment>();
    FlowStep("deriving", 0.2);
    env_->RunInBackground(
        [e, pw, slot]() mutable {
          auto l = DeriveLogin(pw, slot.salt, slot.opslimit, slot.memlimit);
          veyra::crypto::Wipe(pw);
          if (l) {
            e->login = std::move(*l);
            e->derive_ok = true;
          }
        },
        Guard([this, gen, e, slot] {
          if (gen != flow_generation_) return;
          if (!e->derive_ok) {
            FlowFail(kNoMemory);
            return;
          }
          if (e->login.auth.pub != slot.auth_pub) {
            FlowFail("The password is wrong.");
            return;
          }
          FlowStep("working", 0.8);
          api::DeleteAccountRequest req;
          req.signature =
              Sign(e->login.auth.sk, AccountDeleteMessage(account_.server_id, account_.account_id));
          const Bytes body2 = req.Encode();
          leaving_ = true;  // The server ends our own stream with "revoked": not a removal.
          api_.Call("DELETE", "/v1/account", &body2, true, [this, gen](const ApiError* err2, const Bytes&) {
            leaving_ = false;
            if (gen != flow_generation_) return;
            if (err2) {
              FlowFailApi(*err2, "");
              return;
            }
            WipeLocal(false);
            FlowStep("done", 1);
          });
        }));
  });
  return true;
}

// ---------------------------------------------------------------- devices (7.4)

void MarkOldCopies(std::vector<DeviceView>& devices, int64_t now_ms) {
  for (DeviceView& d : devices) {
    d.replaced_by.clear();
    if (d.revoked || d.current) continue;
    const int64_t last_active = std::max(d.last_seen_ms, d.created_at_ms);
    if (now_ms - last_active <= kOldCopyIdleMs) continue;  // maybe in use, its last_seen just lags
    const DeviceView* newest = nullptr;
    for (const DeviceView& n : devices) {
      if (&n == &d || n.revoked || n.name != d.name || n.platform != d.platform) continue;
      if (n.created_at_ms <= last_active) continue;  // d was still used after n was added
      if (!newest || n.created_at_ms > newest->created_at_ms) newest = &n;
    }
    if (newest) d.replaced_by = newest->device_id;
  }
}

void Engine::ListDevices(std::function<void(const ApiError*, std::vector<DeviceView>)> done) {
  if (keys_locked_) {
    ApiError e{0, "keys_locked", "Veyra couldn't unlock its sync keys, so the device list can't be shown.", 0};
    done(&e, {});
    return;
  }
  if (!signed_in()) {
    ApiError e{0, "not_enrolled", "Not signed in.", 0};
    done(&e, {});
    return;
  }
  api_.Call("GET", "/v1/devices", nullptr, true, [this, done](const ApiError* err, const Bytes& body) {
    if (err) {
      done(err, {});
      return;
    }
    api::DevicesResponse resp;
    if (!resp.Decode(body)) {
      ApiError e{200, "bad_response", "The sync server sent an unreadable answer.", 0};
      done(&e, {});
      return;
    }
    std::vector<DeviceView> out;
    for (const api::Device& d : resp.devices) {
      DeviceView v;
      v.device_id = d.device_id;
      v.name = d.name;
      v.platform = d.platform;
      v.created_at_ms = d.created_at_ms;
      v.last_seen_ms = d.last_seen_ms;
      v.current = d.current || d.device_id == account_.device_id;
      v.revoked = d.revoked;
      // After a rotation (3.6) a device re-certifies itself once it has the new ARK; until then its
      // certificate under the previous ARK still counts (revoked devices are never verified).
      v.verified = VerifyDeviceCert(ark_, d.sign_pub, d.box_pub, d.cert) ||
                   (!d.revoked && !prev_ark_.empty() && VerifyDeviceCert(prev_ark_, d.sign_pub, d.box_pub, d.cert));
      v.enrolled_via = d.enrolled_via;
      out.push_back(std::move(v));
    }
    MarkOldCopies(out, env_->NowMs());
    done(nullptr, std::move(out));
  });
}

void Engine::RemoveDevice(const std::string& device_id, std::function<void(const ApiError*)> done) {
  if (!signed_in() || !IsB64uId(device_id)) {
    ApiError e{400, "bad_request", "Unknown device.", 0};
    done(&e);
    return;
  }
  const bool self = device_id == account_.device_id;
  api_.Call("DELETE", "/v1/devices/" + device_id, nullptr, true,
            [this, done, self](const ApiError* err, const Bytes&) {
              if (!err && self) WipeLocal(false);
              done(err);
            });
}

void Engine::SignOut(std::function<void(const ApiError*)> done) {
  if (keys_locked_) {
    // The keys can't be read, so the server can't be told (requests are signed with them). Signed
    // out here; the old enrollment is removed from the account after the next sign-in.
    RememberPreviousDevice();
    WipeLocal(false);
    ApiError e{0, "keys_locked", "the sync keys could not be read; it is removed after the next sign-in", 0};
    done(&e);
    return;
  }
  if (!signed_in()) {
    done(nullptr);
    return;
  }
  leaving_ = true;  // The server ends our own stream with "revoked": not a removal.
  api_.Call("DELETE", "/v1/devices/self", nullptr, true, [this, done](const ApiError* err, const Bytes&) {
    leaving_ = false;
    // Local keys go regardless. A device that could not tell the server stays listed there until
    // another device removes it, or this one signs in to the account again (RemovePreviousDevice).
    if (signed_in()) {
      if (err && err->status != 404) RememberPreviousDevice();
      WipeLocal(false);
    }
    done(err);
  });
}

// ---------------------------------------------------------------- pairing (7.2)

bool Engine::StartPairing(std::string* why) {
  if (!signed_in() || !keys_ok_) {
    *why = signed_in() ? "Sync is not connected right now." : "Not signed in.";
    return false;
  }
  if (!BeginFlow("pair_show", why)) return false;
  const int gen = flow_generation_;
  auto p = std::make_shared<PairingSession>();
  p->initiator = true;
  p->server_id = account_.server_id;
  p->eph = GenerateBoxKeyPair();
  pairing_ = p;
  api::CreatePairingRequest req;
  req.initiator_pub = p->eph.pub;
  const Bytes body = req.Encode();
  api_.Call("POST", "/v1/pairing", &body, true, [this, gen, p](const ApiError* err, const Bytes& b) {
    if (gen != flow_generation_ || pairing_ != p) return;
    api::CreatePairingResponse resp;
    if (err) {
      FlowFailApi(*err, "");
      return;
    }
    if (!resp.Decode(b) || resp.pairing_id.empty() || resp.code.empty()) {
      FlowFail("The sync server sent an unreadable answer.");
      return;
    }
    p->pairing_id = resp.pairing_id;
    p->code = resp.code;
    flow_.code = FormatCode(resp.code);
    FlowStep("show_code");
    env_->PostDelayed(config_.pairing_poll_ms, Guard([this] { PairingPollInitiator(); }));
  });
  return true;
}

void Engine::PairingPollInitiator() {
  auto p = pairing_;
  if (!p || !p->initiator || p->compared || p->polling || p->pairing_id.empty()) return;
  p->polling = true;
  const int gen = flow_generation_;
  api_.Call("GET", "/v1/pairing/" + p->pairing_id, nullptr, true, [this, gen, p](const ApiError* err,
                                                                                 const Bytes& b) {
    p->polling = false;
    if (gen != flow_generation_ || pairing_ != p) return;
    auto again = [this, p] {
      env_->PostDelayed(config_.pairing_poll_ms, Guard([this, p] {
        if (pairing_ == p) PairingPollInitiator();
      }));
    };
    api::Pairing ps;
    if (err) {
      if (err->status == 0 || err->status == 429) {
        again();
        return;
      }
      FlowFailApi(*err, "The pairing ended.");
      return;
    }
    if (!ps.Decode(b)) {
      again();
      return;
    }
    if (ps.state == api::PairingState::kCancelled || ps.state == api::PairingState::kExpired) {
      FlowFail("The pairing was cancelled or expired.");
      return;
    }
    if (ps.state == api::PairingState::kJoined && !p->nonce_sent) {
      if (ps.commit.size() != 32 || !ps.has_joiner || ps.joiner.box_pub.size() != 32 ||
          ps.joiner.sign_pub.size() != 32) {
        FlowFail("The new device sent an incomplete pairing request.");
        return;
      }
      p->joiner = ps.joiner;
      p->commit = ps.commit;
      p->e_nonce = veyra::crypto::RandomBytes(32);
      p->nonce_sent = true;
      flow_.peer_name = ps.joiner.name;
      FlowStep("waiting");
      api::PairingNonce n;
      n.nonce = p->e_nonce;
      const Bytes nb = n.Encode();
      api_.Call("POST", "/v1/pairing/" + p->pairing_id + "/nonce", &nb, true,
                [this, gen, p, again](const ApiError* err2, const Bytes&) {
                  if (gen != flow_generation_ || pairing_ != p) return;
                  if (err2) {
                    FlowFailApi(*err2, "The pairing ended.");
                    return;
                  }
                  again();
                });
      return;
    }
    if (ps.state == api::PairingState::kJoinerNonce && p->nonce_sent) {
      if (PairingCommit(p->joiner.box_pub, p->joiner.sign_pub, ps.joiner_nonce) != p->commit ||
          ps.initiator_nonce != p->e_nonce) {
        CancelFlow();
        flow_.kind = "pair_show";
        FlowFail("The pairing didn't check out (possible interference), so it was cancelled.");
        return;
      }
      p->n_nonce = ps.joiner_nonce;
      p->compared = true;
      flow_.sas = FormatSas(PairingSas(p->server_id, p->pairing_id, p->eph.pub, p->joiner.box_pub,
                                       p->joiner.sign_pub, p->e_nonce, p->n_nonce));
      FlowStep("compare");
      return;
    }
    again();
  });
}

bool Engine::ConfirmPairing(std::string* why) {
  auto p = pairing_;
  if (!p || !p->initiator || !p->compared || flow_.step != "compare") {
    *why = "Nothing to confirm.";
    return false;
  }
  const int gen = flow_generation_;
  api::PairingPayload payload;
  payload.ark = ark_;
  payload.epoch = account_.epoch;
  payload.account_id = account_.account_id;
  payload.server_id = account_.server_id;
  payload.vault_key = vault_;
  Bytes plain = payload.Encode();
  api::ApprovePairingRequest req;
  req.sealed_payload = SealPairingPayload(plain, p->joiner.box_pub, p->eph.sk);
  veyra::crypto::Wipe(plain);
  req.cert = DeviceCert(ark_, p->joiner.sign_pub, p->joiner.box_pub);
  const Bytes body = req.Encode();
  FlowStep("working", 0.8);
  api_.Call("POST", "/v1/pairing/" + p->pairing_id + "/approve", &body, true,
            [this, gen, p](const ApiError* err, const Bytes&) {
              if (gen != flow_generation_) return;
              pairing_.reset();
              if (err) {
                FlowFailApi(*err, "The pairing ended.");
                return;
              }
              AddLog("info", "", "Added a device by pairing.");
              FlowStep("done", 1);
              auto copy = observers_;
              for (Observer* o : copy) {
                if (observers_.count(o)) o->OnDevicesChanged();
              }
            });
  return true;
}

bool Engine::JoinPairing(const std::string& server, const std::string& code, std::string* why) {
  if (signed_in() || keys_locked_) {
    *why = "Sign out first.";
    return false;
  }
  std::string c;
  for (char ch : code) {
    if (ch == '-' || ch == ' ') continue;
    c += ch;
  }
  if (c.size() != 8) {
    *why = "The code has 8 characters, like K7Q2-9XMD.";
    return false;
  }
  if (!SetServer(server, why)) return false;
  if (!BeginFlow("pair_join", why)) return false;
  api_.ClearDevice();
  const int gen = flow_generation_;
  FetchInfo(server, [this, gen, c, server](const api::ServerInfo& info) {
    auto p = std::make_shared<PairingSession>();
    p->server = server;
    p->server_id = info.server_id;
    auto e = std::make_shared<Enrollment>();
    e->server = server;
    e->server_id = info.server_id;
    e->device_name = config_.device_name;
    e->sign = GenerateSignKeyPair();
    e->box = GenerateBoxKeyPair();
    p->enroll = e;
    p->n_nonce = veyra::crypto::RandomBytes(32);
    pairing_ = p;
    api::JoinPairingRequest req;
    req.code = c;
    req.device = {e->device_name, env_->Platform(), e->sign.pub, e->box.pub};
    req.commit = PairingCommit(e->box.pub, e->sign.pub, p->n_nonce);
    const Bytes body = req.Encode();
    api_.Call("POST", "/v1/pairing/join", &body, false, [this, gen, p](const ApiError* err, const Bytes& b) {
      if (gen != flow_generation_ || pairing_ != p) return;
      api::JoinPairingResponse resp;
      if (err) {
        FlowFailApi(*err, err->status == 404 ? "No pairing with that code. Check it and try again." : "");
        return;
      }
      if (!resp.Decode(b) || resp.pairing_id.empty() || resp.join_token.empty() ||
          resp.initiator_pub.size() != 32) {
        FlowFail("The sync server sent an unreadable answer.");
        return;
      }
      if (!resp.server_id.empty() && resp.server_id != p->server_id) {
        FlowFail("The pairing belongs to another server.");
        return;
      }
      p->pairing_id = resp.pairing_id;
      p->join_token = resp.join_token;
      p->initiator_pub = resp.initiator_pub;
      FlowStep("waiting");
      env_->PostDelayed(config_.pairing_poll_ms, Guard([this] { PairingPollJoiner(); }));
    });
  });
  return true;
}

void Engine::PairingPollJoiner() {
  auto p = pairing_;
  if (!p || p->initiator || p->polling || p->pairing_id.empty()) return;
  p->polling = true;
  const int gen = flow_generation_;
  const std::vector<std::pair<std::string, std::string>> hdr = {{"Veyra-Join-Token", p->join_token}};
  api_.Call("POST", "/v1/pairing/" + p->pairing_id + "/poll", nullptr, false,
            [this, gen, p, hdr](const ApiError* err, const Bytes& b) {
              p->polling = false;
              if (gen != flow_generation_ || pairing_ != p) return;
              auto again = [this, p] {
                env_->PostDelayed(config_.pairing_poll_ms, Guard([this, p] {
                  if (pairing_ == p) PairingPollJoiner();
                }));
              };
              api::Pairing ps;
              if (err) {
                if (err->status == 0 || err->status == 429) {
                  again();
                  return;
                }
                FlowFailApi(*err, "The pairing ended.");
                return;
              }
              if (!ps.Decode(b)) {
                again();
                return;
              }
              if (ps.state == api::PairingState::kCancelled || ps.state == api::PairingState::kExpired) {
                FlowFail("The pairing was cancelled or expired.");
                return;
              }
              if (ps.state == api::PairingState::kInitiatorNonce && !p->revealed) {
                if (ps.initiator_nonce.size() != 32 || ps.initiator_pub != p->initiator_pub) {
                  FlowFail("The pairing didn't check out (inconsistent session).");
                  return;
                }
                p->e_nonce = ps.initiator_nonce;
                p->revealed = true;
                api::PairingNonce n;
                n.nonce = p->n_nonce;
                const Bytes nb = n.Encode();
                api_.Call("POST", "/v1/pairing/" + p->pairing_id + "/reveal", &nb, false,
                          [this, gen, p, again](const ApiError* err2, const Bytes&) {
                            if (gen != flow_generation_ || pairing_ != p) return;
                            if (err2) {
                              FlowFailApi(*err2, "The pairing ended.");
                              return;
                            }
                            const auto& e = p->enroll;
                            flow_.sas = FormatSas(PairingSas(p->server_id, p->pairing_id, p->initiator_pub,
                                                             e->box.pub, e->sign.pub, p->e_nonce,
                                                             p->n_nonce));
                            FlowStep("compare");
                            again();
                          },
                          hdr);
                return;
              }
              if (ps.state == api::PairingState::kApproved) {
                auto e = p->enroll;
                auto raw = OpenPairingPayload(ps.sealed_payload, p->initiator_pub, e->box.sk);
                api::PairingPayload pl;
                if (!raw || !pl.Decode(*raw) || pl.ark.size() != kKeySize) {
                  FlowFail("The pairing payload didn't open.");
                  return;
                }
                veyra::crypto::Wipe(*raw);
                if (pl.server_id != p->server_id || pl.account_id != ps.account_id) {
                  FlowFail("The pairing payload is for another server or account.");
                  return;
                }
                e->account_id = pl.account_id;
                e->device_id = ps.device_id;
                e->ark = pl.ark;
                e->epoch = pl.epoch;
                e->vault = pl.vault_key;
                pairing_.reset();
                FlowStep("working", 0.9);
                // Check the key against the bundle before adopting it.
                api_.SetDevice(e->server_id, e->device_id, e->sign.sk);
                api_.Call("GET", "/v1/keys", nullptr, true, [this, gen, e](const ApiError* err2,
                                                                           const Bytes& kb) {
                  if (gen != flow_generation_) return;
                  api::GetKeysResponse keys;
                  if (err2) {
                    FlowFailApi(*err2, "");
                    return;
                  }
                  if (!keys.Decode(kb) || keys.bundle.epoch != e->epoch ||
                      keys.bundle.key_check != KeyCheck(e->ark)) {
                    FlowFail("Key mismatch after pairing; try again.");
                    return;
                  }
                  e->username = "";
                  Adopt(*e);
                  // The username comes with the next token (TokenResponse.username).
                  FlowStep("done", 1);
                });
                return;
              }
              again();
            },
            hdr);
}

}  // namespace veyra::sync
