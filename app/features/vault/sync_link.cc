#include "app/features/vault/sync_link.h"

namespace veyra::vault {

SyncLink::SyncLink(sync::Engine* engine) : engine_(engine) {
  engine_->AddObserver(this);
  const AccountInfo i = Info();
  last_key_ = i.ready ? (i.signed_in ? "in" : i.keys_locked ? "locked" : "out") + i.account_id + "|" + i.device_id + "|" + i.server + "|" +
                            std::to_string(i.epoch)
                      : "loading";
  last_metered_ = Metered();
  RefreshDevices();
}

SyncLink::~SyncLink() { Detach(); }

void SyncLink::Detach() {
  *alive_ = false;
  if (!engine_) return;
  engine_->SetRotationHook(nullptr);
  engine_->RemoveObserver(this);
  engine_ = nullptr;
}

void SyncLink::SetRotationHook(RotationHook* hook) {
  if (!engine_) return;
  if (!hook) {
    engine_->SetRotationHook(nullptr);
    return;
  }
  engine_->SetRotationHook([hook](const sync::Bytes& prev_ark, uint32_t prev_epoch, const sync::Bytes& new_ark,
                                  uint32_t new_epoch, std::function<void(bool)> done) {
    hook->OnArkRotated(prev_ark, prev_epoch, new_ark, new_epoch, std::move(done));
  });
}

AccountInfo SyncLink::Info() const {
  AccountInfo i;
  if (!engine_) {
    i.ready = true;  // the app is quitting: nothing is signed in any more, but nothing is wiped either
    return i;
  }
  i.ready = engine_->loaded();
  i.signed_in = engine_->signed_in();
  i.keys_locked = engine_->keys_locked();
  const sync::Engine::AccountView a = engine_->account_view();
  i.server = a.server;
  while (!i.server.empty() && i.server.back() == '/') i.server.pop_back();
  i.server_id = a.server_id;
  i.account_id = a.account_id;
  i.device_id = a.device_id;
  i.device_name = a.device_name;
  i.epoch = a.epoch;
  i.server_has_vault = true;  // decided by GET /v1/vault/info (404 = no Vault)
  return i;
}

std::optional<Bytes> SyncLink::Ark(uint32_t epoch) const {
  if (!engine_) return std::nullopt;
  return engine_->ArkForEpoch(epoch);
}

void SyncLink::Token(std::function<void(const std::string&, const std::string&)> done) {
  if (!engine_) return done("signed_out", "");
  std::weak_ptr<bool> alive = alive_;
  engine_->Token([alive, done = std::move(done)](const sync::ApiError* err, const std::string& token) {
    auto a = alive.lock();
    if (!a || !*a) return;
    if (err) return done(err->status == 0 ? std::string("network") : (err->code.empty() ? "unauthorized" : err->code), "");
    done("", token);
  });
}

void SyncLink::ForgetToken() {
  if (engine_) engine_->ForgetToken();
}

bool SyncLink::Metered() const {
  if (!engine_ || !engine_->on_metered()) return false;
  return engine_->metered_mode() != "all";
}

bool SyncLink::MeteredPauseAll() const {
  return engine_ && engine_->on_metered() && engine_->metered_mode() == "none";
}

void SyncLink::OnSyncChanged() {
  const AccountInfo i = Info();
  const std::string key = i.ready ? (i.signed_in ? "in" : i.keys_locked ? "locked" : "out") + i.account_id + "|" + i.device_id + "|" +
                                        i.server + "|" + std::to_string(i.epoch)
                                  : "loading";
  const bool metered = Metered();
  if (key != last_key_) {
    last_key_ = key;
    RefreshDevices();
    auto copy = observers_;
    for (AccountLink::Observer* o : copy) {
      if (observers_.count(o)) o->OnAccountChanged();
    }
  }
  if (metered != last_metered_) {
    last_metered_ = metered;
    auto copy = observers_;
    for (AccountLink::Observer* o : copy) {
      if (observers_.count(o)) o->OnMeteredChanged();
    }
  }
}

void SyncLink::OnDevicesChanged() { RefreshDevices(); }

void SyncLink::RefreshDevices() {
  if (!engine_ || !engine_->signed_in()) return;
  std::weak_ptr<bool> alive = alive_;
  engine_->ListDevices([this, alive](const sync::ApiError* err, std::vector<sync::DeviceView> devices) {
    auto a = alive.lock();
    if (!a || !*a || err) return;
    std::map<std::string, std::string> names;
    for (const sync::DeviceView& d : devices) names[d.device_id] = d.name;
    if (names == names_) return;
    names_ = std::move(names);
    auto copy = observers_;
    for (AccountLink::Observer* o : copy) {
      if (observers_.count(o)) o->OnDevicesChanged();
    }
  });
}

}  // namespace veyra::vault
