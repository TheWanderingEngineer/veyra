// "sync" feature (SYNC-*, docs/bridge/sync.md): one profile's view of the process-wide SyncService. It
// attaches the profile's collection adapters to the engine, answers the sync.* bridge commands of
// Settings -> Sync and forwards sync.changed / sync.devicesChanged to the profile's windows.
// Passwords and recovery keys pass through these commands but are never logged.

#include <filesystem>

#include "app/core/profile_hub.h"
#include "app/features/feature.h"
#include "app/features/sync/collections/core/profiles_sync.h"
#include "app/features/sync/sync_service.h"
#include "app/services/crypto/crypto.h"
#include "app/services/util/utf8_path.h"
#include "include/cef_parser.h"

namespace veyra {
namespace {

using sync::Engine;
using sync::SyncService;

constexpr size_t kMaxText = 1024;

CefRefPtr<CefListValue> StringList(const std::vector<std::string>& items) {
  CefRefPtr<CefListValue> l = CefListValue::Create();
  for (size_t i = 0; i < items.size(); ++i) l->SetString(i, items[i]);
  return l;
}

bool Str(const CefRefPtr<CefDictionaryValue>& args, const char* key, std::string* out,
         size_t max = kMaxText) {
  if (args->GetType(key) != VTYPE_STRING) return false;
  *out = args->GetString(key).ToString();
  return out->size() <= max;
}

// The secrets of a running sign-up, recovery or pairing (recovery key, recovery kit, pairing code and its
// comparison digits) are for Settings and the sidebar of a normal window only. Other callers (veyra://sync-internals,
// private windows, the agent connector) get the same replies without them (2026-12-12 security audit S2).
bool MayReadFlowSecrets(const BridgeRequest& request) {
  return !request.is_private && (request.page_host == "settings" || request.page_host == "ui");
}

class FlowSecretsFilter : public CefMessageRouterBrowserSide::Callback {
 public:
  explicit FlowSecretsFilter(BridgeCallback inner) : inner_(std::move(inner)) {}
  void Success(const CefString& response) override { inner_->Success(Strip(response)); }
  void Success(const void* data, size_t size) override {
    inner_->Success(Strip(std::string(static_cast<const char*>(data), size)));
  }
  void Failure(int error_code, const CefString& error_message) override {
    inner_->Failure(error_code, error_message);
  }

 private:
  static CefString Strip(const CefString& response) {
    CefRefPtr<CefValue> v = CefParseJSON(response, JSON_PARSER_RFC);
    if (!v || v->GetType() != VTYPE_DICTIONARY) return response;
    CefRefPtr<CefDictionaryValue> d = v->GetDictionary();
    if (d->GetType("flow") != VTYPE_DICTIONARY) return response;
    CefRefPtr<CefDictionaryValue> flow = d->GetDictionary("flow");
    for (const char* key : {"recoveryKey", "kitText", "code", "sas"}) {
      if (flow->HasKey(key)) flow->SetString(key, "");
    }
    return CefWriteJSON(v, JSON_WRITER_DEFAULT);
  }

  BridgeCallback inner_;
  IMPLEMENT_REFCOUNTING(FlowSecretsFilter);
};

class SyncFeature : public Feature, public SyncService::Listener {
 public:
  std::string_view name() const override { return "sync"; }

  void Start(FeatureHost& host) override {
    host_ = &host;
    // DataDir() is <profile>/Veyra: the profile's directory name is its parent's name.
    profile_dir_ = PathToUtf8(PathFromUtf8(host.DataDir()).parent_path().filename());
    SyncService::Get().AddListener(this, host, profile_dir_);
  }

  void Shutdown() override {
    SyncService::Get().RemoveListener(this, profile_dir_);
    host_ = nullptr;
  }

  void OnSyncChanged() override {
    if (host_) host_->Broadcast("sync.changed", Status());
  }
  void OnSyncDevicesChanged() override {
    if (host_) host_->Broadcast("sync.devicesChanged", CefDictionaryValue::Create());
  }

  bool AllowCommandFromPage(std::string_view page_host, std::string_view cmd) const override {
    // veyra://sync-internals (SYNC-010): read-only diagnostics plus "Sync now" and "Reset".
    if (page_host == "sync-internals") {
      return cmd == "sync.status" || cmd == "sync.internals" || cmd == "sync.syncNow" ||
             cmd == "sync.resetCollection" || cmd == "sync.exportDiagnostics" || cmd == "sync.devices";
    }
    return page_host == "settings" && cmd.substr(0, 5) == "sync." && cmd != "sync.internals" &&
           cmd != "sync.resetCollection" && cmd != "sync.exportDiagnostics";
  }

  void HandleCommand(const BridgeRequest& request, BridgeCallback callback) override;

 private:
  CefRefPtr<CefDictionaryValue> Status();
  CefRefPtr<CefDictionaryValue> Diagnostics();
  // veyra://sync-internals: everything the engine knows about its state, no record contents.
  // |redacted| (the export): no server URL, IDs shortened, no username or device names.
  CefRefPtr<CefDictionaryValue> Internals(bool redacted);
  // Replies the status, or 400/409 with |why| when |ok| is false.
  void Answer(BridgeCallback callback, bool ok, const std::string& why, int code = 409) {
    if (ok) {
      ReplyDictionary(callback, Status());
    } else {
      ReplyError(callback, code, why);
    }
  }

  FeatureHost* host_ = nullptr;
  std::string profile_dir_;
};

CefRefPtr<CefDictionaryValue> SyncFeature::Status() {
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  Engine* e = SyncService::Get().engine();
  if (!e) {
    d->SetString("state", "loading");
    return d;
  }
  const sync::EngineStatus s = e->Status();
  d->SetString("state", s.state);
  d->SetString("message", s.message);
  d->SetString("server", s.server);
  d->SetString("username", s.username);
  d->SetString("accountId", s.account_id);
  d->SetString("deviceId", s.device_id);
  d->SetString("deviceName", s.device_name);
  d->SetDouble("lastSync", static_cast<double>(s.last_sync_ms));
  d->SetDouble("lastError", static_cast<double>(s.last_error_ms));
  d->SetBool("connected", s.stream_connected);
  d->SetBool("rollbackWarning", s.rollback_warning);
  d->SetBool("recoveryKitPending", s.recovery_kit_pending);
  d->SetInt("pendingChanges", s.pending_changes);
  d->SetList("collections", StringList(s.collections));
  d->SetDouble("epoch", static_cast<double>(s.epoch));
  d->SetBool("rotationPending", s.rotation_pending);
  d->SetString("meteredMode", s.metered_mode);
  d->SetBool("onMetered", s.on_metered);
  d->SetList("deferred", StringList(s.deferred));
  d->SetBool("keysLocked", s.keys_locked);

  const sync::FlowState& f = e->flow();
  CefRefPtr<CefDictionaryValue> flow = CefDictionaryValue::Create();
  flow->SetString("kind", f.kind);
  flow->SetString("step", f.step);
  flow->SetDouble("progress", f.progress);
  flow->SetString("error", f.error);
  flow->SetString("recoveryKey", f.recovery_key);
  flow->SetString("kitText", f.kit_text);
  flow->SetString("code", f.code);
  flow->SetString("sas", f.sas);
  flow->SetString("peerName", f.peer_name);
  d->SetDictionary("flow", flow);

  // Every profile of this install with its sync switches ("Sync this profile", data types).
  CefRefPtr<CefListValue> profiles = CefListValue::Create();
  size_t i = 0;
  for (const profiles::Profile& p : ProfileHub::Get().store().profiles()) {
    const sync::ProfileSyncSettings ps = e->ProfileSettings(p.dir);
    CefRefPtr<CefDictionaryValue> pd = CefDictionaryValue::Create();
    pd->SetString("dir", p.dir);
    pd->SetString("name", p.name);
    pd->SetString("color", p.color);
    pd->SetString("avatar", p.avatar);
    pd->SetBool("current", p.dir == profile_dir_);
    pd->SetBool("enabled", ps.enabled);
    pd->SetList("types", StringList(ps.types));
    pd->SetString("syncId", sync::SyncIdForProfileDir(p.dir));
    profiles->SetDictionary(i++, pd);
  }
  d->SetList("profiles", profiles);
  return d;
}

CefRefPtr<CefDictionaryValue> SyncFeature::Diagnostics() {
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  Engine* e = SyncService::Get().engine();
  CefRefPtr<CefListValue> colls = CefListValue::Create();
  CefRefPtr<CefListValue> log = CefListValue::Create();
  if (e) {
    size_t i = 0;
    for (const std::string& wire : e->Status().collections) {
      const sync::CollectionState* c = e->collection_for_testing(wire);
      if (!c) continue;
      CefRefPtr<CefDictionaryValue> cd = CefDictionaryValue::Create();
      cd->SetString("name", wire);
      cd->SetDouble("lastSeq", static_cast<double>(c->last_seq));
      cd->SetDouble("maxSeenSeq", static_cast<double>(c->max_seen_seq));
      cd->SetInt("records", static_cast<int>(c->records.size()));
      cd->SetInt("pending", static_cast<int>(c->outbox.size()));
      cd->SetBool("fullResync", c->resync);
      cd->SetDouble("lastSync", static_cast<double>(c->last_sync_ms));
      colls->SetDictionary(i++, cd);
    }
    i = 0;
    for (const sync::LogEntry& l : e->log()) {
      if (i >= 100) break;
      CefRefPtr<CefDictionaryValue> ld = CefDictionaryValue::Create();
      ld->SetDouble("time", static_cast<double>(l.time_ms));
      ld->SetString("kind", l.kind);
      ld->SetString("collection", l.collection);
      ld->SetString("message", l.message);
      log->SetDictionary(i++, ld);
    }
  }
  d->SetList("collections", colls);
  d->SetList("log", log);
  return d;
}

CefRefPtr<CefDictionaryValue> SyncFeature::Internals(bool redacted) {
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  Engine* e = SyncService::Get().engine();
  if (!e) return d;
  const sync::EngineInternals in = e->Internals();
  const sync::EngineStatus& s = in.status;
  // The export keeps 4 characters of an ID: enough to tell devices apart in one report.
  auto id = [redacted](const std::string& v) { return redacted && v.size() > 4 ? v.substr(0, 4) + "..." : v; };
  CefRefPtr<CefDictionaryValue> acc = CefDictionaryValue::Create();
  acc->SetString("state", s.state);
  acc->SetString("message", s.message);
  if (redacted) {
    acc->SetString("server", s.server.rfind("https://", 0) == 0 ? "https://(redacted)" : s.server.empty() ? "" : "http://(redacted)");
    acc->SetString("username", s.username.empty() ? "" : "(set)");
    acc->SetString("deviceName", "");
  } else {
    acc->SetString("server", s.server);
    acc->SetString("username", s.username);
    acc->SetString("deviceName", s.device_name);
  }
  acc->SetString("serverId", id(in.server_id));
  acc->SetString("accountId", id(s.account_id));
  acc->SetString("deviceId", id(s.device_id));
  acc->SetDouble("epoch", static_cast<double>(s.epoch));
  acc->SetBool("rotationPending", s.rotation_pending);
  acc->SetBool("recoveryKitPending", s.recovery_kit_pending);
  acc->SetBool("rollbackWarning", s.rollback_warning);
  acc->SetBool("keysLocked", s.keys_locked);
  acc->SetDouble("lastSync", static_cast<double>(s.last_sync_ms));
  acc->SetDouble("lastError", static_cast<double>(s.last_error_ms));
  d->SetDictionary("account", acc);

  CefRefPtr<CefDictionaryValue> stream = CefDictionaryValue::Create();
  stream->SetBool("connected", in.stream_connected);
  stream->SetDouble("lastEventMs", static_cast<double>(in.last_event_ms));
  stream->SetInt("reconnectDelayMs", in.reconnect_delay_ms);
  stream->SetInt("pollDelayMs", in.poll_delay_ms);
  d->SetDictionary("stream", stream);

  CefRefPtr<CefDictionaryValue> net = CefDictionaryValue::Create();
  net->SetBool("metered", s.on_metered);
  net->SetString("mode", s.metered_mode);
  d->SetDictionary("network", net);

  CefRefPtr<CefListValue> colls = CefListValue::Create();
  size_t i = 0;
  for (const sync::CollectionDiagnostics& c : in.collections) {
    CefRefPtr<CefDictionaryValue> cd = CefDictionaryValue::Create();
    cd->SetString("name", c.name);
    cd->SetString("type", c.type);
    cd->SetDouble("lastSeq", static_cast<double>(c.last_seq));
    cd->SetDouble("maxSeenSeq", static_cast<double>(c.max_seen_seq));
    cd->SetInt("records", c.records);
    cd->SetInt("pending", c.pending);
    cd->SetInt("stuck", c.stuck);
    cd->SetDouble("oldestPendingMs", static_cast<double>(c.oldest_pending_ms));
    cd->SetBool("fullResync", c.full_resync);
    cd->SetDouble("lastSync", static_cast<double>(c.last_sync_ms));
    cd->SetBool("deferred", c.deferred);
    cd->SetString("lastError", c.last_error);
    cd->SetDouble("lastErrorMs", static_cast<double>(c.last_error_ms));
    colls->SetDictionary(i++, cd);
  }
  d->SetList("collections", colls);

  // Engine-written messages only (no record contents, URLs or titles; device names are not logged).
  CefRefPtr<CefListValue> log = CefListValue::Create();
  i = 0;
  for (const sync::LogEntry& l : e->log()) {
    if (i >= 300) break;
    CefRefPtr<CefDictionaryValue> ld = CefDictionaryValue::Create();
    ld->SetDouble("time", static_cast<double>(l.time_ms));
    ld->SetString("kind", l.kind);
    ld->SetString("collection", l.collection);
    ld->SetString("message", l.message);
    log->SetDictionary(i++, ld);
  }
  d->SetList("log", log);
  return d;
}

void SyncFeature::HandleCommand(const BridgeRequest& request, BridgeCallback callback) {
  if (!MayReadFlowSecrets(request)) callback = new FlowSecretsFilter(callback);
  Engine* e = SyncService::Get().engine();
  const std::string& cmd = request.cmd;
  const CefRefPtr<CefDictionaryValue>& a = request.args;
  if (!e) {
    ReplyError(callback, 503, "sync is not running");
    return;
  }
  if (request.is_private && cmd != "sync.status") {
    ReplyError(callback, 403, "not available in private windows");
    return;
  }
  std::string why;
  std::string s1, s2, s3, s4;
  if (cmd == "sync.status") {
    ReplyDictionary(callback, Status());
  } else if (cmd == "sync.diagnostics") {
    ReplyDictionary(callback, Diagnostics());
  } else if (cmd == "sync.internals") {
    ReplyDictionary(callback, Internals(false));
  } else if (cmd == "sync.exportDiagnostics") {
    // A redacted JSON report (veyra://sync-internals "Export diagnostics"), devices without names.
    CefRefPtr<CefDictionaryValue> report = Internals(true);
    e->ListDevices([callback, report](const sync::ApiError* err, std::vector<sync::DeviceView> devices) {
      CefRefPtr<CefListValue> l = CefListValue::Create();
      size_t i = 0;
      for (const sync::DeviceView& v : devices) {
        CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
        d->SetString("id", v.device_id.size() > 4 ? v.device_id.substr(0, 4) + "..." : v.device_id);
        d->SetString("platform", v.platform);
        d->SetDouble("created", static_cast<double>(v.created_at_ms));
        d->SetDouble("lastSeen", static_cast<double>(v.last_seen_ms));
        d->SetBool("current", v.current);
        d->SetBool("revoked", v.revoked);
        d->SetBool("verified", v.verified);
        d->SetString("enrolledVia", v.enrolled_via);
        l->SetDictionary(i++, d);
      }
      report->SetList("devices", l);
      if (err) report->SetString("devicesError", err->message);
      report->SetString("format", "veyra-sync-diagnostics/1");
      CefRefPtr<CefValue> v = CefValue::Create();
      v->SetDictionary(report);
      CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
      out->SetString("json", CefWriteJSON(v, JSON_WRITER_PRETTY_PRINT).ToString());
      out->SetString("filename", "veyra-sync-diagnostics.json");
      ReplyDictionary(callback, out);
    });
  } else if (cmd == "sync.resetCollection") {
    if (!Str(a, "name", &s1, 64)) return ReplyError(callback, 400, "expected {name}");
    Answer(callback, e->ResetCollection(s1, &why), why);
  } else if (cmd == "sync.openInternals") {
    if (host_) host_->OpenUrl("veyra://sync-internals/", OpenDisposition::kForegroundTab);
    ReplyOk(callback);
  } else if (cmd == "sync.rotateKeys") {
    if (!Str(a, "password", &s1)) return ReplyError(callback, 400, "expected {password, removeDeviceId?}");
    if (a->GetType("removeDeviceId") == VTYPE_STRING) s2 = a->GetString("removeDeviceId").ToString();
    if (s2.size() > 64) return ReplyError(callback, 400, "bad removeDeviceId");
    const bool ok = e->RotateKeys(s1, s2, &why);
    crypto::Wipe(s1);
    Answer(callback, ok, why);
  } else if (cmd == "sync.setMeteredMode") {
    if (!Str(a, "mode", &s1, 32)) return ReplyError(callback, 400, "expected {mode}");
    Answer(callback, e->SetMeteredMode(s1, &why), why, 400);
  } else if (cmd == "sync.syncNow") {
    e->SyncNow();
    ReplyDictionary(callback, Status());
  } else if (cmd == "sync.setServer") {
    if (!Str(a, "url", &s1, 512)) return ReplyError(callback, 400, "expected {url: string}");
    Answer(callback, e->SetServer(s1, &why), why, 400);
  } else if (cmd == "sync.register") {
    if (!Str(a, "server", &s1, 512) || !Str(a, "username", &s2, 64) || !Str(a, "password", &s3) ||
        !Str(a, "password2", &s4)) {
      return ReplyError(callback, 400, "expected {server, username, password, password2}");
    }
    const bool ok = e->Register(s1, s2, s3, s4, &why);
    crypto::Wipe(s3);
    crypto::Wipe(s4);
    Answer(callback, ok, why);
  } else if (cmd == "sync.signIn") {
    if (!Str(a, "server", &s1, 512) || !Str(a, "username", &s2, 64) || !Str(a, "password", &s3)) {
      return ReplyError(callback, 400, "expected {server, username, password}");
    }
    // Which account profile the local Default profile joins at the first sync (sign-in dialog).
    std::string mapping;
    if (a->GetType("defaultProfile") == VTYPE_STRING) mapping = a->GetString("defaultProfile").ToString();
    if (mapping != sync::kLinkAsNew && mapping != sync::kDoNotSync) mapping = sync::kLinkToFirst;
    sync::ProfileMapping pm;
    pm.default_profile = mapping;
    sync::SetFirstSyncProfileMapping(pm);
    const bool ok = e->SignIn(s1, s2, s3, &why);
    crypto::Wipe(s3);
    Answer(callback, ok, why);
  } else if (cmd == "sync.recover") {
    if (!Str(a, "server", &s1, 512) || !Str(a, "who", &s2, 64) || !Str(a, "recoveryKey", &s3, 128)) {
      return ReplyError(callback, 400, "expected {server, who, recoveryKey}");
    }
    const bool ok = e->Recover(s1, s2, s3, &why);
    crypto::Wipe(s3);
    Answer(callback, ok, why);
  } else if (cmd == "sync.setNewPassword") {
    if (!Str(a, "password", &s1) || !Str(a, "password2", &s2)) {
      return ReplyError(callback, 400, "expected {password, password2}");
    }
    const bool ok = e->SetNewPassword(s1, s2, &why);
    crypto::Wipe(s1);
    crypto::Wipe(s2);
    Answer(callback, ok, why);
  } else if (cmd == "sync.changePassword") {
    if (!Str(a, "current", &s1) || !Str(a, "password", &s2) || !Str(a, "password2", &s3)) {
      return ReplyError(callback, 400, "expected {current, password, password2}");
    }
    const bool ok = e->ChangePassword(s1, s2, s3, &why);
    crypto::Wipe(s1);
    crypto::Wipe(s2);
    crypto::Wipe(s3);
    Answer(callback, ok, why);
  } else if (cmd == "sync.confirmKit") {
    Answer(callback, e->ConfirmRecoveryKitSaved(), "no recovery kit to confirm");
  } else if (cmd == "sync.recoveryKit") {
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetString("text", e->PendingKitText());
    ReplyDictionary(callback, d);
  } else if (cmd == "sync.startPairing") {
    Answer(callback, e->StartPairing(&why), why);
  } else if (cmd == "sync.confirmPairing") {
    Answer(callback, e->ConfirmPairing(&why), why);
  } else if (cmd == "sync.joinPairing") {
    if (!Str(a, "server", &s1, 512) || !Str(a, "code", &s2, 32)) {
      return ReplyError(callback, 400, "expected {server, code}");
    }
    Answer(callback, e->JoinPairing(s1, s2, &why), why);
  } else if (cmd == "sync.cancelFlow") {
    e->CancelFlow();
    ReplyDictionary(callback, Status());
  } else if (cmd == "sync.dismissFlow") {
    e->DismissFlow();
    ReplyDictionary(callback, Status());
  } else if (cmd == "sync.deleteAccount") {
    if (!Str(a, "password", &s1)) return ReplyError(callback, 400, "expected {password}");
    const bool ok = e->DeleteAccount(s1, &why);
    crypto::Wipe(s1);
    Answer(callback, ok, why);
  } else if (cmd == "sync.signOut") {
    e->SignOut([callback](const sync::ApiError* err) {
      CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
      d->SetBool("ok", true);
      // The device is signed out locally either way; |serverError| says the server was not told.
      d->SetString("serverError", err ? err->message : "");
      ReplyDictionary(callback, d);
    });
  } else if (cmd == "sync.devices") {
    e->ListDevices([callback](const sync::ApiError* err, std::vector<sync::DeviceView> devices) {
      if (err) {
        ReplyError(callback, err->status == 0 ? 503 : 502, err->message);
        return;
      }
      CefRefPtr<CefListValue> l = CefListValue::Create();
      size_t i = 0;
      for (const sync::DeviceView& v : devices) {
        CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
        d->SetString("id", v.device_id);
        d->SetString("name", v.name);
        d->SetString("platform", v.platform);
        d->SetDouble("created", static_cast<double>(v.created_at_ms));
        d->SetDouble("lastSeen", static_cast<double>(v.last_seen_ms));
        d->SetBool("current", v.current);
        d->SetBool("revoked", v.revoked);
        d->SetBool("verified", v.verified);
        d->SetString("enrolledVia", v.enrolled_via);
        // An old copy of a newer enrollment of the same device (sync::MarkOldCopies): "Old copy of ...".
        d->SetString("replacedBy", v.replaced_by);
        l->SetDictionary(i++, d);
      }
      CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
      d->SetList("devices", l);
      ReplyDictionary(callback, d);
    });
  } else if (cmd == "sync.removeDevice") {
    if (!Str(a, "id", &s1, 64)) return ReplyError(callback, 400, "expected {id}");
    e->RemoveDevice(s1, [callback](const sync::ApiError* err) {
      if (err) {
        ReplyError(callback, err->status == 0 ? 503 : 409, err->message);
      } else {
        ReplyOk(callback);
      }
    });
  } else if (cmd == "sync.setProfileSync") {
    if (!Str(a, "dir", &s1, 128) || a->GetType("enabled") != VTYPE_BOOL ||
        a->GetType("types") != VTYPE_LIST) {
      return ReplyError(callback, 400, "expected {dir, enabled, types: string[]}");
    }
    const profiles::Profile* prof = ProfileHub::Get().store().FindByNameOrDir(s1);
    if (!prof || prof->dir != s1) return ReplyError(callback, 404, "unknown profile");
    const int64_t profile_id = prof->id;
    std::vector<std::string> types;
    CefRefPtr<CefListValue> l = a->GetList("types");
    for (size_t i = 0; i < l->GetSize() && i < 16; ++i) {
      if (l->GetType(i) == VTYPE_STRING) types.push_back(l->GetString(i).ToString());
    }
    const bool enabled = a->GetBool("enabled");
    // "Sync this profile" links the profile to an account profile (a new one) or unlinks it: nothing
    // is deleted anywhere (app/features/sync/collections/core/profiles_sync.h).
    const bool linked = !sync::SyncIdForProfileDir(s1).empty();
    if (e->signed_in() && enabled && !linked && !sync::LinkProfile(profile_id, "")) {
      return ReplyError(callback, 409, "this profile can't be linked to the sync account right now");
    }
    if (e->signed_in() && !enabled && linked) sync::UnlinkProfile(profile_id);
    e->SetProfileSync(s1, enabled, types);
    ReplyDictionary(callback, Status());
  } else {
    ReplyError(callback, 404, "unknown command");
  }
}

}  // namespace

VEYRA_REGISTER_FEATURE(SyncFeature);

}  // namespace veyra
