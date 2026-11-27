// "stash" feature: the stash.* bridge commands and events (docs/bridge/vault.md) of one profile's windows, on the
// process-wide VaultService (one Stash per sync account). The "Open Stash" command (Ctrl/Cmd+Shift+S) asks the
// window's sidebar to open the popover; stash.changed goes to every sidebar once it is ready (footer badge, no
// startup call). Private windows: 403 for everything but stash.status. Covers: STH-001..STH-011

#include <set>

#include "app/features/feature.h"
#include "app/features/vault/clipboard.h"
#include "app/features/vault/vault_bridge.h"
#include "app/features/vault/vault_service.h"

namespace veyra::vault {
namespace {

const std::set<std::string>& SettingsCommands() {
  static const std::set<std::string> s = {"stash.status", "stash.previewTtl", "stash.setTtl", "stash.clear"};
  return s;
}

}  // namespace

class StashFeature : public VaultFeatureBase {
 public:
  std::string_view name() const override { return "stash"; }

  std::vector<commands::CommandSpec> Commands() const override {
    return {{.id = "stash.open", .title = "Open Stash", .category = "Vault",
             .keywords = "clipboard share send devices inbox", .keys = {"Mod+Shift+S"}}};
  }

  bool RunCommand(std::string_view id, const TabInfo& active) override {
    if (id != "stash.open") return false;
    if (!host_ || active.is_private) return true;
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetInt("windowId", active.window_id);
    host_->SendToWindow(active.window_id, "stash.show", d);  // that window's sidebar only
    return true;
  }

  bool AllowCommandFromPage(std::string_view page_host, std::string_view cmd) const override {
    if (page_host == "vault") return true;
    if (page_host == "settings") return SettingsCommands().count(std::string(cmd)) > 0 || TestHooks();
    return false;
  }

  void OnSidebarReady(int) override { SendChanged(); }

  void OnStashChanged(int count, int64_t next_expiry_ms, uint32_t ttl_seconds) override {
    if (!host_) return;
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetInt("count", count);
    d->SetDouble("nextExpiryMs", static_cast<double>(next_expiry_ms));
    d->SetInt("ttlSeconds", static_cast<int>(ttl_seconds));
    host_->Broadcast("stash.changed", d);
  }

  void HandleCommand(const BridgeRequest& request, BridgeCallback callback) override;

 private:
  void SendChanged() {
    VaultEngine* e = VaultService::Get().engine();
    if (!e) return OnStashChanged(0, 0, 86400);
    int64_t now = 0;
    const std::vector<StashView> items = e->StashList(&now);
    int64_t next = 0;
    for (const StashView& v : items) {
      if (v.expires_ms && (!next || v.expires_ms < next)) next = v.expires_ms;
    }
    OnStashChanged(static_cast<int>(items.size()), next, e->StashTtl());
  }
  void Handle(const BridgeRequest& r, BridgeCallback cb, VaultEngine* e);
};

void StashFeature::HandleCommand(const BridgeRequest& request, BridgeCallback callback) {
  const std::string& cmd = request.cmd;
  if (request.is_private) {
    if (cmd == "stash.status") {
      CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
      d->SetString("state", "private");
      d->SetInt("count", 0);
      d->SetInt("ttlSeconds", 86400);
      d->SetDouble("nextExpiryMs", 0);
      d->SetDouble("nowMs", 0);
      return ReplyDictionary(callback, d);
    }
    return ReplyError(callback, 403, "forbidden: The Stash isn't available in private windows.");
  }
  if (cmd == "stash.status") {
    VaultEngine* e = VaultService::Get().engine();
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    int64_t now = 0;
    std::vector<StashView> items;
    if (e) items = e->StashList(&now);
    int64_t next = 0;
    for (const StashView& v : items) {
      if (v.expires_ms && (!next || v.expires_ms < next)) next = v.expires_ms;
    }
    d->SetString("state", e ? e->Status().state : "signed_out");
    d->SetInt("count", static_cast<int>(items.size()));
    d->SetInt("ttlSeconds", static_cast<int>(e ? e->StashTtl() : 86400));
    d->SetDouble("nextExpiryMs", static_cast<double>(next));
    d->SetDouble("nowMs", static_cast<double>(now));
    return ReplyDictionary(callback, d);
  }
  VaultEngine* e = EngineOr(callback);
  if (!e) return;
  Handle(request, callback, e);
}

void StashFeature::Handle(const BridgeRequest& r, BridgeCallback cb, VaultEngine* e) {
  const std::string& cmd = r.cmd;
  CefRefPtr<CefDictionaryValue> a = r.args;
  const std::string me = e->DeviceId();
  VaultEngine::Target stash;
  stash.stash = true;
  auto ok_reply = [cb](const Failure* f) {
    if (f) return ReplyFailure(cb, *f);
    ReplyOk(cb);
  };

  if (cmd == "stash.list") {
    int64_t now = 0;
    const std::vector<StashView> items = e->StashList(&now);
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetList("items", StashListJson(items, me));
    d->SetInt("ttlSeconds", static_cast<int>(e->StashTtl()));
    d->SetDouble("nowMs", static_cast<double>(now));
    return ReplyDictionary(cb, d);
  }
  if (cmd == "stash.addText") {
    std::string text;
    if (!ArgString(a, "text", 4u << 20, &text)) return ReplyBadArgs(cb);
    return e->StashAddText(text, [cb, me](const Failure* f, StashView v) {
      if (f) return ReplyFailure(cb, *f);
      CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
      d->SetDictionary("item", StashJson(v, me));
      ReplyDictionary(cb, d);
    });
  }
  if (cmd == "stash.pick") {
    std::weak_ptr<bool> alive = alive_;
    return PickPaths(r, false, [alive, cb, stash](std::vector<std::string> paths) {
      auto l = alive.lock();
      VaultEngine* eng = VaultService::Get().engine();
      int queued = 0;
      if (l && *l && eng && !paths.empty()) {
        VaultEngine::NativeInput in;
        in.paths = std::move(paths);
        queued = eng->AddNative(in, stash, "pick");
      }
      CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
      d->SetInt("queued", queued);
      ReplyDictionary(cb, d);
    });
  }
  if (cmd == "stash.drop") {
    if (a->GetType("files") != VTYPE_LIST || a->GetList("files")->GetSize() > 100) return ReplyBadArgs(cb);
    CefRefPtr<CefListValue> files = a->GetList("files");
    DropExpectation want;
    for (size_t i = 0; i < files->GetSize(); ++i) {
      if (files->GetType(i) != VTYPE_DICTIONARY) return ReplyBadArgs(cb);
      DropExpectation::File file;
      if (!ArgString(files->GetDictionary(i), "name", 1024, &file.name)) return ReplyBadArgs(cb);
      want.files.push_back(file);
    }
    want.has_link = ArgBool(a, "hasLink");
    want.has_text = ArgBool(a, "hasText");
    VaultEngine::NativeInput in;
    const bool matched =
        VaultService::Get().TakeDrop(r.window_id, BrowserIdOf(r), r.page_host == "ui", want, &in);
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetBool("accepted", matched);
    d->SetInt("queued", matched ? AddDrop(e, in, stash, want, d) : 0);
    return ReplyDictionary(cb, d);
  }
  if (cmd == "stash.paste") {
    std::string kind;
    const VaultEngine::NativeInput in = ClipboardInput(&kind);
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetInt("queued", kind == "none" ? 0 : e->AddNative(in, stash, "paste"));
    d->SetString("kind", kind);
    return ReplyDictionary(cb, d);
  }
  if (cmd == "stash.copy") {
    std::string id;
    if (!ArgId(a, "id", &id, false)) return ReplyBadArgs(cb);
    return e->ClipboardPayload(id, true, [cb](const Failure* f, std::string kind, std::string text, Bytes image,
                                               std::string mime) {
      if (f) return ReplyFailure(cb, *f);
      const bool ok = kind == "image" ? clipboard::WriteImage(ImageToPng(image, mime)) : clipboard::WriteText(text);
      if (!ok) return ReplyError(cb, 500, "internal: Couldn't copy to the clipboard.");
      CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
      d->SetString("kind", kind);
      ReplyDictionary(cb, d);
    });
  }
  if (cmd == "stash.open") {
    std::string id;
    if (!ArgId(a, "id", &id, false)) return ReplyBadArgs(cb);
    int64_t now = 0;
    for (const StashView& v : e->StashList(&now)) {
      if (v.id != id) continue;
      std::string url;
      if (v.kind == StashKind::kLink && (v.url.rfind("http://", 0) == 0 || v.url.rfind("https://", 0) == 0)) {
        url = v.url;
      } else {
        url = v.file_url;
      }
      if (url.empty()) return ReplyError(cb, 409, "not_viewable: This item can't be shown in a tab.");
      host_->OpenUrl(url, ArgBool(a, "background") ? OpenDisposition::kBackgroundTab : OpenDisposition::kForegroundTab,
                     r.tab_id);
      return ReplyOk(cb);
    }
    return ReplyError(cb, 404, "not_found: That item is gone.");
  }
  if (cmd == "stash.download") {
    std::string id;
    if (!ArgId(a, "id", &id, false)) return ReplyBadArgs(cb);
    auto start = [cb, id](const std::string& dir) {
      VaultEngine* eng = VaultService::Get().engine();
      if (!eng) return ReplyError(cb, 409, "signed_out: Sign in to Veyra Sync to use the Stash.");
      eng->Download({id}, dir, true, [cb](const Failure* f, int n) {
        if (f) return ReplyFailure(cb, *f);
        CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
        d->SetInt("started", n);
        ReplyDictionary(cb, d);
      });
    };
    if (ArgBool(a, "saveAs")) {
      return PickPaths(r, true, [start, cb](std::vector<std::string> paths) {
        if (paths.empty()) {
          CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
          d->SetInt("started", 0);
          return ReplyDictionary(cb, d);
        }
        start(paths.front());
      });
    }
    return start(DownloadsDir());
  }
  if (cmd == "stash.toVault") {
    std::string id, folder;
    if (!ArgId(a, "id", &id, false) || !ArgId(a, "folderId", &folder)) return ReplyBadArgs(cb);
    return e->StashToVault(id, folder, [cb, me](const Failure* f, ItemView v) {
      if (f) return ReplyFailure(cb, *f);
      CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
      d->SetDictionary("item", ItemJson(v, me));
      ReplyDictionary(cb, d);
    });
  }
  if (cmd == "stash.delete") {
    std::string id;
    if (!ArgString(a, "id", 64, &id)) return ReplyBadArgs(cb);
    return e->StashDelete(id, ok_reply);
  }
  if (cmd == "stash.clear") {
    return e->StashClear([cb](const Failure* f, int n) {
      if (f) return ReplyFailure(cb, *f);
      CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
      d->SetInt("deleted", n);
      ReplyDictionary(cb, d);
    });
  }
  if (cmd == "stash.previewTtl") {
    auto s = ArgNumber(a, "seconds");
    if (!s || *s < 1 || *s > 2592000) return ReplyBadArgs(cb);  // the engine checks the server's range
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetInt("wouldDelete", e->StashWouldDelete(static_cast<uint32_t>(*s)));
    return ReplyDictionary(cb, d);
  }
  if (cmd == "stash.setTtl") {
    auto s = ArgNumber(a, "seconds");
    if (!s || *s < 1 || *s > 2592000) return ReplyBadArgs(cb);  // the engine checks the server's range
    return e->SetStashTtl(static_cast<uint32_t>(*s), [cb](const Failure* f, uint32_t ttl) {
      if (f) return ReplyFailure(cb, *f);
      CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
      d->SetInt("ttlSeconds", static_cast<int>(ttl));
      ReplyDictionary(cb, d);
    });
  }
  if (cmd == "stash.setThumbnail") {
    std::string id, data;
    auto w = ArgNumber(a, "width");
    auto h = ArgNumber(a, "height");
    if (!ArgId(a, "id", &id, false) || !w || !h || !ArgString(a, "data", 90000, &data)) return ReplyBadArgs(cb);
    bool ok = false;
    const std::string raw = Base64Decode(data, &ok);
    if (!ok) return ReplyBadArgs(cb);
    return e->SetThumbnail(id, 0, Bytes(raw.begin(), raw.end()), static_cast<uint32_t>(*w), static_cast<uint32_t>(*h),
                           true, ok_reply);
  }
  ReplyError(cb, 404, "unknown command");
}

VEYRA_REGISTER_FEATURE(StashFeature);

}  // namespace veyra::vault
