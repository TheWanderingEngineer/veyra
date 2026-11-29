// Browser implementations of the sync engine's Env and Transport (app/features/sync/core/env.h):
// timers on the CEF UI thread, Argon2id on a background thread, the OS keystore of
// app/services/crypto/crypto.h, and HTTP through Chromium's network stack (CefURLRequest, ARC-007) on
// the global request context without cookies, stored credentials or the HTTP cache, redirects refused.
// UI thread only (except PostToMain).

#pragma once

#include <memory>
#include <string>

#include "app/features/sync/core/env.h"

namespace veyra::sync {

class CefEnv : public Env {
 public:
  int64_t NowMs() override;
  void PostDelayed(int64_t delay_ms, std::function<void()> task) override;
  void PostToMain(std::function<void()> task) override;
  void RunInBackground(std::function<void()> work, std::function<void()> reply) override;
  bool KeyPut(std::string_view name, const Bytes& secret) override;
  veyra::crypto::KeystoreItem KeyRead(std::string_view name) override;
  bool KeyDelete(std::string_view name) override;
  std::string Platform() override;
};

class CefTransport : public Transport {
 public:
  CefTransport();
  ~CefTransport() override;
  void Send(const std::string& base_url, const HttpRequest& request,
            std::function<void(HttpResponse)> done) override;
  std::unique_ptr<Stream> OpenEvents(const std::string& base_url, const std::string& bearer,
                                     std::function<void(int status)> on_open,
                                     std::function<void(std::string_view chunk)> on_data,
                                     std::function<void()> on_end) override;
  std::unique_ptr<Stream> OpenEventsAt(const std::string& base_url, const std::string& path,
                                       const std::string& bearer, std::function<void(int status)> on_open,
                                       std::function<void(std::string_view chunk)> on_data,
                                       std::function<void()> on_end) override;

 private:
  std::shared_ptr<bool> alive_;
};

// "Veyra on <computer name>" (shown in device lists; visible to the server).
std::string DefaultDeviceName();

}  // namespace veyra::sync
