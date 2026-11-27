// "vault" feature: the vault.* bridge commands and events (docs/bridge/vault.md) of one profile's windows, on the
// process-wide VaultService (one Vault per sync account). Registers veyra://vault-file/ on the profile's request
// context (never the private one), the "Open Vault" command, and keeps drag data for drops by path.
// Privacy: private windows get 403 for everything but vault.status; nothing about items is logged.
// Covers: VLT-001..VLT-025

#include <cctype>
#include <ctime>
#include <set>

#include "app/features/feature.h"
#include "app/features/downloads/download_platform.h"
#include "app/features/vault/clipboard.h"
#include "app/features/vault/core/name_rules.h"
#include "app/features/vault/core/vault_crypto.h"
#include "app/features/vault/vault_bridge.h"
#include "app/features/vault/vault_scheme.h"
#include "app/features/vault/vault_service.h"
#include "app/services/prefs/prefs.h"
#include "include/cef_parser.h"
#include "veyra_build_config.h"

namespace veyra::vault {
namespace {

constexpr char kViewPref[] = "vault.view";
constexpr size_t kMaxSlice = 1u << 20;

const std::set<std::string>& SidebarCommands() {
  static const std::set<std::string> s = {"vault.status",        "vault.openPage",       "vault.uploadBegin",    "vault.uploadChunk",
                                          "vault.uploadEnd",     "vault.uploadCancel",   "vault.cancelTransfer",
                                          "vault.retryTransfer", "vault.transfers",      "vault.openSettings"};
  return s;
}

const std::set<std::string>& SettingsCommands() {
  static const std::set<std::string> s = {"vault.status",     "vault.openPage",   "vault.settings",   "vault.setSettings",
                                          "vault.clearCache", "vault.emptyTrash", "vault.syncNow"};
  return s;
}

bool ParseSort(const std::string& s, SortKey* out) {
  if (s.empty() || s == "name") *out = SortKey::kName;
  else if (s == "modified") *out = SortKey::kModified;
  else if (s == "added") *out = SortKey::kAdded;
  else if (s == "size") *out = SortKey::kSize;
  else if (s == "kind") *out = SortKey::kKind;
  else return false;
  return true;
}

bool ParseCategories(CefRefPtr<CefDictionaryValue> args, std::vector<Category>* out) {
  std::vector<std::string> cats;
  if (!ArgStrings(args, "categories", 10, 16, &cats)) return false;
  static const std::set<std::string> kKnown = {"folder", "image", "video", "audio", "document",
                                               "archive", "code", "note", "link", "other"};
  for (const std::string& c : cats) {
    if (!kKnown.count(c)) return false;
    out->push_back(c);
  }
  return true;
}

CefRefPtr<CefDictionaryValue> Props(const Properties& p, const std::string& me) {
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  d->SetDouble("addedMs", static_cast<double>(p.added_ms));
  d->SetDouble("modifiedMs", static_cast<double>(p.modified_ms));
  d->SetDouble("fileModifiedMs", static_cast<double>(p.file_mtime_ms));
  d->SetDouble("serverModifiedMs", static_cast<double>(p.server_modified_ms));
  d->SetDictionary("addedBy", DeviceJson(p.added_by, me));
  d->SetDictionary("changedBy", DeviceJson(p.changed_by, me));
  d->SetDouble("storedBytes", static_cast<double>(p.stored_bytes));
  d->SetString("contentHash", p.content_hash_hex);
  d->SetBool("verified", p.verified);
  d->SetList("location", CrumbsJson(p.path));
  return d;
}

}  // namespace

class VaultFeature : public VaultFeatureBase {
 public:
  std::string_view name() const override { return "vault"; }

  void Start(FeatureHost& host) override {
    VaultFeatureBase::Start(host);
    host.Prefs().Register(kViewPref, std::string());
    // The viewer origin on this profile's context (the private context never gets it: no Vault there).
    RegisterVaultFileScheme(host.RequestContext());
  }

  std::vector<commands::CommandSpec> Commands() const override {
    return {{.id = "vault.open", .title = "Open Vault", .category = "Vault",
             .keywords = "files storage drive notes links server cloud"}};
  }

  bool RunCommand(std::string_view id, const TabInfo& active) override {
    if (id != "vault.open") return false;
    if (!host_ || active.is_private) return true;
    for (const TabInfo& t : host_->AllTabs()) {
      if (!t.is_private && t.url.rfind("veyra://vault/", 0) == 0) {
        host_->ActivateTab(t.tab_id);
        return true;
      }
    }
    host_->OpenUrl("veyra://vault/", OpenDisposition::kForegroundTab, active.tab_id);
    return true;
  }

  bool AllowCommandFromPage(std::string_view page_host, std::string_view cmd) const override {
    if (page_host == "vault") return true;
    if (page_host == "settings") return SettingsCommands().count(std::string(cmd)) > 0 || TestHooks();
    return false;
  }

  // VaultEngine::Observer -> this profile's windows.
  void OnVaultStatus(const VaultStatus& s) override {
    if (host_) host_->Broadcast("vault.status", StatusJson(s));
  }
  void OnVaultChanged(uint64_t seq, const std::vector<std::string>& ids, bool remote) override {
    if (!host_) return;
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetDouble("seq", static_cast<double>(seq));
    if (!ids.empty()) {
      CefRefPtr<CefListValue> l = CefListValue::Create();
      for (size_t i = 0; i < ids.size(); ++i) l->SetString(i, ids[i]);
      d->SetList("ids", l);
    }
    d->SetBool("remote", remote);
    host_->Broadcast("vault.changed", d);
  }
  void OnTransfers(const std::vector<TransferView>& changed, const std::vector<std::string>& removed) override {
    if (!host_) return;
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    CefRefPtr<CefListValue> l = CefListValue::Create();
    for (size_t i = 0; i < changed.size(); ++i) l->SetDictionary(i, TransferJson(changed[i]));
    d->SetList("items", l);
    if (!removed.empty()) {
      CefRefPtr<CefListValue> r = CefListValue::Create();
      for (size_t i = 0; i < removed.size(); ++i) r->SetString(i, removed[i]);
      d->SetList("removed", r);
    }
    host_->Broadcast("vault.transfers", d);
  }
  void OnNotice(const Notice& n) override {
    if (host_) host_->Broadcast("vault.notice", NoticeJson(n));
  }

  void HandleCommand(const BridgeRequest& request, BridgeCallback callback) override;

 private:
  void Handle(const BridgeRequest& r, BridgeCallback cb, VaultEngine* e);
  ItemView ItemOf(VaultEngine* e, const std::string& id) {
    Properties p;
    return e->Get(id, &p) ? p.item : ItemView{};
  }
  CefRefPtr<CefDictionaryValue> ViewPrefs() const;
  void Paste(BridgeCallback cb, VaultEngine* e, const VaultEngine::Target& target);
};

void VaultFeature::HandleCommand(const BridgeRequest& request, BridgeCallback callback) {
  const std::string& cmd = request.cmd;
  if (request.is_private) {
    if (cmd == "vault.status") return ReplyDictionary(callback, PrivateStatusJson());
    return ReplyError(callback, 403, "forbidden: Vault isn't available in private windows.");
  }
  if (request.page_host == "ui" && !SidebarCommands().count(cmd) && !TestHooks()) {
    return ReplyError(callback, 403, "forbidden: The sidebar may not call " + cmd + ".");
  }
  if (cmd == "vault.status") {
    VaultEngine* e = VaultService::Get().engine();
    if (!e) {
      VaultStatus s;
      s.state = "signed_out";
      return ReplyDictionary(callback, StatusJson(s));
    }
    return ReplyDictionary(callback, StatusJson(e->Status()));
  }
  if (cmd == "vault.openSettings") {
    if (host_) host_->OpenUrl("veyra://settings/#vault", OpenDisposition::kForegroundTab, request.tab_id);
    return ReplyOk(callback);
  }
  if (cmd == "vault.openPage") {
    // Opens or focuses veyra://vault/ in the caller's window.
    int anchor = request.tab_id;
    if (host_) {
      for (const TabInfo& t : host_->AllTabs()) {
        if (t.window_id != request.window_id) continue;
        if (t.url.rfind("veyra://vault/", 0) == 0) {
          host_->ActivateTab(t.tab_id);
          return ReplyOk(callback);
        }
        if (!anchor && t.active) anchor = t.tab_id;
      }
      host_->OpenUrl("veyra://vault/", OpenDisposition::kForegroundTab, anchor);
    }
    return ReplyOk(callback);
  }
  if (cmd == "vault.viewPrefs") return ReplyDictionary(callback, ViewPrefs());
  if (cmd == "vault.setViewPrefs") {
    CefRefPtr<CefDictionaryValue> cur = ViewPrefs();
    CefRefPtr<CefDictionaryValue> a = request.args;
    if (a->GetType("view") == VTYPE_STRING) {
      const std::string v = a->GetString("view").ToString();
      if (v != "grid" && v != "list") return ReplyBadArgs(callback);
      cur->SetString("view", v);
    }
    if (a->GetType("sort") == VTYPE_STRING) {
      SortKey k;
      if (!ParseSort(a->GetString("sort").ToString(), &k)) return ReplyBadArgs(callback);
      cur->SetString("sort", a->GetString("sort"));
    }
    if (a->GetType("desc") == VTYPE_BOOL) cur->SetBool("desc", a->GetBool("desc"));
    if (a->GetType("details") == VTYPE_BOOL) cur->SetBool("details", a->GetBool("details"));
    CefRefPtr<CefValue> v = CefValue::Create();
    v->SetDictionary(cur);
    host_->Prefs().Set(kViewPref, CefWriteJSON(v, JSON_WRITER_DEFAULT).ToString());
    return ReplyOk(callback);
  }
  VaultEngine* e = EngineOr(callback, cmd != "vault.settings" && cmd != "vault.setSettings" &&
                                          cmd != "vault.clearCache" && cmd != "vault.transfers" &&
                                          cmd != "vault.diagnostics");
  if (!e) return;
  Handle(request, callback, e);
}

CefRefPtr<CefDictionaryValue> VaultFeature::ViewPrefs() const {
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  d->SetString("view", "grid");
  d->SetString("sort", "name");
  d->SetBool("desc", false);
  d->SetBool("details", false);
  if (!host_) return d;
  const std::string saved = host_->Prefs().GetString(kViewPref);
  if (saved.empty()) return d;
  CefRefPtr<CefValue> v = CefParseJSON(saved, JSON_PARSER_RFC);
  if (!v || v->GetType() != VTYPE_DICTIONARY) return d;
  CefRefPtr<CefDictionaryValue> s = v->GetDictionary();
  if (s->GetType("view") == VTYPE_STRING) d->SetString("view", s->GetString("view"));
  if (s->GetType("sort") == VTYPE_STRING) d->SetString("sort", s->GetString("sort"));
  if (s->GetType("desc") == VTYPE_BOOL) d->SetBool("desc", s->GetBool("desc"));
  if (s->GetType("details") == VTYPE_BOOL) d->SetBool("details", s->GetBool("details"));
  return d;
}

void VaultFeature::Paste(BridgeCallback cb, VaultEngine* e, const VaultEngine::Target& target) {
  std::string kind;
  const VaultEngine::NativeInput in = ClipboardInput(&kind);
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  d->SetInt("queued", kind == "none" ? 0 : e->AddNative(in, target, "paste"));
  d->SetString("kind", kind);
  ReplyDictionary(cb, d);
}

void VaultFeature::Handle(const BridgeRequest& r, BridgeCallback cb, VaultEngine* e) {
  const std::string& cmd = r.cmd;
  CefRefPtr<CefDictionaryValue> a = r.args;
  const std::string me = e->DeviceId();
  auto item_reply = [cb, me](const Failure* f, ItemView v) {
    if (f) return ReplyFailure(cb, *f);
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetDictionary("item", ItemJson(v, me));
    ReplyDictionary(cb, d);
  };
  auto bulk_reply = [cb](const Failure* f, BulkResult res) {
    if (f) return ReplyFailure(cb, *f);
    ReplyDictionary(cb, BulkJson(res));
  };
  auto ok_reply = [cb](const Failure* f) {
    if (f) return ReplyFailure(cb, *f);
    ReplyOk(cb);
  };

  if (cmd == "vault.home") {
    const VaultEngine::HomeView h = e->Home();
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    CefRefPtr<CefListValue> pinned = CefListValue::Create();
    for (size_t i = 0; i < h.pinned.size(); ++i) pinned->SetDictionary(i, CollectionJson(h.pinned[i]));
    d->SetList("pinned", pinned);
    d->SetList("recent", ItemsJson(h.recent, me));
    d->SetList("tags", TagsJson(h.tags));
    d->SetList("stash", StashListJson(h.stash, me));
    d->SetDictionary("status", StatusJson(e->Status()));
    d->SetDouble("nowMs", static_cast<double>(e->ServerNowMs()));
    return ReplyDictionary(cb, d);
  }
  if (cmd == "vault.list") {
    ListQuery q;
    std::string sort;
    if (!ArgId(a, "folderId", &q.folder_id) || !ArgString(a, "sort", 16, &sort, false) || !ParseSort(sort, &q.sort)) {
      return ReplyBadArgs(cb);
    }
    q.trash = ArgBool(a, "trash");
    q.descending = ArgBool(a, "desc");
    if (auto o = ArgNumber(a, "offset")) {
      if (*o < 0) return ReplyBadArgs(cb);
      q.offset = static_cast<uint32_t>(*o);
    }
    if (auto l = ArgNumber(a, "limit")) {
      if (*l < 1 || *l > 1000) return ReplyBadArgs(cb);
      q.limit = static_cast<uint32_t>(*l);
    }
    uint32_t total = 0;
    std::vector<ItemView> path;
    const std::vector<ItemView> items = e->List(q, &total, &path);
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetList("items", ItemsJson(items, me));
    d->SetInt("total", static_cast<int>(total));
    if (!q.folder_id.empty()) {
      const ItemView folder = ItemOf(e, q.folder_id);
      if (folder.id.empty()) return ReplyError(cb, 404, "not_found: That folder is gone.");
      d->SetDictionary("folder", ItemJson(folder, me));
    } else {
      d->SetNull("folder");
    }
    d->SetList("path", CrumbsJson(path));
    return ReplyDictionary(cb, d);
  }
  if (cmd == "vault.search") {
    std::string query, folder;
    SearchQuery q;
    if (!ArgString(a, "query", 512, &query) || !ParseCategories(a, &q.categories) ||
        !ArgStrings(a, "tags", 10, 256, &q.tags) || !ArgId(a, "folderId", &folder)) {
      return ReplyBadArgs(cb);
    }
    ParseSearchQuery(query, &q);
    q.within_folder = folder;
    q.include_trash = ArgBool(a, "includeTrash");
    if (auto l = ArgNumber(a, "limit")) {
      if (*l < 1 || *l > 500) return ReplyBadArgs(cb);
      q.limit = static_cast<uint32_t>(*l);
    }
    uint32_t total = 0;
    const std::vector<ItemView> items = e->Search(q, &total);
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetList("items", ItemsJson(items, me));
    d->SetInt("total", static_cast<int>(total));
    std::vector<StashView> stash;
    if (ArgBool(a, "includeStash")) {
      int64_t now = 0;
      for (const StashView& s : e->StashList(&now)) {
        std::string hay = s.title + " " + s.text + " " + s.url + " " + s.name;
        for (char& c : hay) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        std::string needle = q.text;
        for (char& c : needle) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (needle.empty() || hay.find(needle) != std::string::npos) stash.push_back(s);
      }
    }
    d->SetList("stash", StashListJson(stash, me));
    return ReplyDictionary(cb, d);
  }
  if (cmd == "vault.recent") {
    uint32_t limit = 50;
    if (auto l = ArgNumber(a, "limit")) {
      if (*l < 1 || *l > 200) return ReplyBadArgs(cb);
      limit = static_cast<uint32_t>(*l);
    }
    std::vector<Category> cats;
    if (!ParseCategories(a, &cats)) return ReplyBadArgs(cb);
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetList("items", ItemsJson(e->Recent(limit, cats), me));
    return ReplyDictionary(cb, d);
  }
  if (cmd == "vault.collections") {
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    CefRefPtr<CefListValue> pinned = CefListValue::Create();
    const std::vector<Collection> cs = e->Collections();
    for (size_t i = 0; i < cs.size(); ++i) pinned->SetDictionary(i, CollectionJson(cs[i]));
    d->SetList("pinned", pinned);
    d->SetList("tags", TagsJson(e->Tags(100000)));
    return ReplyDictionary(cb, d);
  }
  if (cmd == "vault.folders") {
    std::string parent;
    if (!ArgId(a, "parentId", &parent)) return ReplyBadArgs(cb);
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetList("folders", ItemsJson(e->Folders(parent), me));
    return ReplyDictionary(cb, d);
  }
  if (cmd == "vault.get") {
    std::string id;
    if (!ArgId(a, "id", &id, false)) return ReplyBadArgs(cb);
    Properties p;
    if (!e->Get(id, &p)) return ReplyError(cb, 404, "not_found: That item is gone.");
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetDictionary("item", ItemJson(p.item, me));
    d->SetList("path", CrumbsJson(p.path));
    d->SetDictionary("properties", Props(p, me));
    return ReplyDictionary(cb, d);
  }
  if (cmd == "vault.versions") {
    std::string id;
    if (!ArgId(a, "id", &id, false)) return ReplyBadArgs(cb);
    return e->Versions(id, [cb, me](const Failure* f, std::vector<VersionView> vs) {
      if (f) return ReplyFailure(cb, *f);
      CefRefPtr<CefListValue> l = CefListValue::Create();
      for (size_t i = 0; i < vs.size(); ++i) {
        CefRefPtr<CefDictionaryValue> v = CefDictionaryValue::Create();
        v->SetDouble("version", static_cast<double>(vs[i].version));
        v->SetDouble("replacedMs", static_cast<double>(vs[i].replaced_ms));
        v->SetDouble("expiresMs", static_cast<double>(vs[i].expires_ms));
        v->SetDictionary("by", DeviceJson(vs[i].by, me));
        v->SetDouble("size", static_cast<double>(vs[i].size));
        if (vs[i].file_url.empty()) {
          v->SetNull("fileUrl");
        } else {
          v->SetString("fileUrl", vs[i].file_url);
        }
        l->SetDictionary(i, v);
      }
      CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
      d->SetList("versions", l);
      ReplyDictionary(cb, d);
    });
  }
  if (cmd == "vault.note") {
    std::string id;
    if (!ArgId(a, "id", &id, false)) return ReplyBadArgs(cb);
    const ItemView v = ItemOf(e, id);
    return e->NoteText(id, [cb, v](const Failure* f, std::pair<std::string, uint64_t> t) {
      if (f) return ReplyFailure(cb, *f);
      CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
      d->SetString("title", v.name);
      d->SetString("text", t.first);
      d->SetDouble("version", static_cast<double>(t.second));
      d->SetBool("monospace", false);
      ReplyDictionary(cb, d);
    });
  }
  if (cmd == "vault.createFolder") {
    std::string parent, nm;
    if (!ArgId(a, "parentId", &parent) || !ArgString(a, "name", 1024, &nm)) return ReplyBadArgs(cb);
    return e->CreateFolder(parent, nm, item_reply);
  }
  if (cmd == "vault.createNote") {
    std::string parent, title, text;
    if (!ArgId(a, "parentId", &parent) || !ArgString(a, "title", 1024, &title, false) ||
        !ArgString(a, "text", 4u << 20, &text)) {
      return ReplyBadArgs(cb);
    }
    return e->CreateNote(parent, title, text, item_reply);
  }
  if (cmd == "vault.updateNote") {
    std::string id, title, text;
    auto base = ArgNumber(a, "baseVersion");
    if (!ArgId(a, "id", &id, false) || !base || !ArgString(a, "title", 1024, &title, false) ||
        !ArgString(a, "text", 4u << 20, &text)) {
      return ReplyBadArgs(cb);
    }
    return e->UpdateNote(id, static_cast<uint64_t>(*base), title, text, item_reply);
  }
  if (cmd == "vault.createLink") {
    std::string parent, url, title;
    if (!ArgId(a, "parentId", &parent) || !ArgString(a, "url", 8192, &url) ||
        !ArgString(a, "title", 1024, &title, false)) {
      return ReplyBadArgs(cb);
    }
    return e->CreateLink(parent, url, title, item_reply);
  }
  if (cmd == "vault.rename") {
    std::string id, nm;
    if (!ArgId(a, "id", &id, false) || !ArgString(a, "name", 1024, &nm)) return ReplyBadArgs(cb);
    return e->Rename(id, nm, item_reply);
  }
  if (cmd == "vault.move" || cmd == "vault.copy") {
    std::vector<std::string> ids;
    std::string folder;
    if (!ArgIds(a, "ids", &ids) || !ArgId(a, "folderId", &folder)) return ReplyBadArgs(cb);
    return cmd == "vault.move" ? e->Move(ids, folder, bulk_reply) : e->Copy(ids, folder, bulk_reply);
  }
  if (cmd == "vault.trash" || cmd == "vault.restore" || cmd == "vault.purge") {
    std::vector<std::string> ids;
    if (!ArgIds(a, "ids", &ids)) return ReplyBadArgs(cb);
    if (cmd == "vault.trash") return e->Trash(ids, bulk_reply);
    if (cmd == "vault.restore") return e->Restore(ids, bulk_reply);
    return e->Purge(ids, bulk_reply);
  }
  if (cmd == "vault.emptyTrash") return e->EmptyTrash(bulk_reply);
  if (cmd == "vault.setTags") {
    std::vector<std::string> ids, add, remove;
    if (!ArgIds(a, "ids", &ids) || !ArgStrings(a, "add", 32, 256, &add) || !ArgStrings(a, "remove", 32, 256, &remove) ||
        (add.empty() && remove.empty())) {
      return ReplyBadArgs(cb);
    }
    return e->SetTags(ids, add, remove, bulk_reply);
  }
  if (cmd == "vault.pin") {
    std::string kind;
    if (!ArgString(a, "kind", 8, &kind) || a->GetType("pinned") != VTYPE_BOOL) return ReplyBadArgs(cb);
    Pin p;
    if (kind == "folder") {
      p.kind = Pin::Kind::kFolder;
      if (!ArgId(a, "id", &p.node_id, false)) return ReplyBadArgs(cb);
    } else if (kind == "tag") {
      p.kind = Pin::Kind::kTag;
      if (!ArgString(a, "tag", 256, &p.tag) || p.tag.empty()) return ReplyBadArgs(cb);
    } else {
      return ReplyBadArgs(cb);
    }
    return e->SetPin(p, a->GetBool("pinned"), ok_reply);
  }
  if (cmd == "vault.reorderPins") {
    if (a->GetType("pins") != VTYPE_LIST || a->GetList("pins")->GetSize() > 64) return ReplyBadArgs(cb);
    CefRefPtr<CefListValue> l = a->GetList("pins");
    std::vector<Pin> order;
    for (size_t i = 0; i < l->GetSize(); ++i) {
      if (l->GetType(i) != VTYPE_DICTIONARY) return ReplyBadArgs(cb);
      CefRefPtr<CefDictionaryValue> p = l->GetDictionary(i);
      Pin pin;
      std::string kind;
      if (!ArgString(p, "kind", 8, &kind)) return ReplyBadArgs(cb);
      if (kind == "folder") {
        pin.kind = Pin::Kind::kFolder;
        if (!ArgId(p, "id", &pin.node_id, false)) return ReplyBadArgs(cb);
      } else if (kind == "tag") {
        pin.kind = Pin::Kind::kTag;
        if (!ArgString(p, "tag", 256, &pin.tag)) return ReplyBadArgs(cb);
      } else {
        return ReplyBadArgs(cb);
      }
      order.push_back(pin);
    }
    return e->ReorderPins(order, ok_reply);
  }
  if (cmd == "vault.pick") {
    std::string folder;
    if (!ArgId(a, "folderId", &folder)) return ReplyBadArgs(cb);
    const bool folders = ArgBool(a, "folders");
    std::weak_ptr<bool> alive = alive_;
    return PickPaths(r, folders, [alive, cb, folder](std::vector<std::string> paths) {
      auto l = alive.lock();
      VaultEngine* eng = VaultService::Get().engine();
      CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
      int queued = 0;
      if (l && *l && eng && !paths.empty()) {
        VaultEngine::NativeInput in;
        in.paths = std::move(paths);
        VaultEngine::Target t;
        t.folder_id = folder;
        queued = eng->AddNative(in, t, "upload");
      }
      d->SetInt("queued", queued);
      ReplyDictionary(cb, d);
    });
  }
  if (cmd == "vault.drop") {
    std::string folder;
    if (!ArgId(a, "folderId", &folder) || a->GetType("files") != VTYPE_LIST) return ReplyBadArgs(cb);
    CefRefPtr<CefListValue> files = a->GetList("files");
    if (files->GetSize() > 1000) return ReplyBadArgs(cb);
    DropExpectation want;
    for (size_t i = 0; i < files->GetSize(); ++i) {
      if (files->GetType(i) != VTYPE_DICTIONARY) return ReplyBadArgs(cb);
      CefRefPtr<CefDictionaryValue> f = files->GetDictionary(i);
      DropExpectation::File file;
      if (!ArgString(f, "name", 1024, &file.name)) return ReplyBadArgs(cb);
      if (auto s = ArgNumber(f, "size")) file.size = static_cast<uint64_t>(*s);
      want.files.push_back(file);
    }
    want.has_link = ArgBool(a, "hasLink");
    want.has_text = ArgBool(a, "hasText");
    VaultEngine::NativeInput in;
    const bool sidebar = r.page_host == "ui";
    const bool matched = VaultService::Get().TakeDrop(r.window_id, BrowserIdOf(r), sidebar, want, &in);
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetBool("accepted", matched);
    VaultEngine::Target t;
    t.folder_id = folder;
    d->SetInt("queued", matched ? AddDrop(e, in, t, want, d) : 0);
    return ReplyDictionary(cb, d);
  }
  if (cmd == "vault.paste") {
    std::string folder;
    if (!ArgId(a, "folderId", &folder)) return ReplyBadArgs(cb);
    VaultEngine::Target t;
    t.folder_id = folder;
    return Paste(cb, e, t);
  }
  if (cmd == "vault.uploadBegin") {
    if (a->GetType("target") != VTYPE_DICTIONARY) return ReplyBadArgs(cb);
    CefRefPtr<CefDictionaryValue> target = a->GetDictionary("target");
    std::string area, folder, nm, mime;
    if (!ArgString(target, "area", 8, &area) || (area != "vault" && area != "stash")) return ReplyBadArgs(cb);
    if (area == "vault" && !ArgId(target, "folderId", &folder)) return ReplyBadArgs(cb);
    if (r.page_host == "ui" && area != "stash" && !TestHooks()) {
      return ReplyError(cb, 403, "forbidden: The sidebar uploads to the Stash only.");
    }
    auto size = ArgNumber(a, "size");
    if (!ArgString(a, "name", 1024, &nm) || !size || *size < 0 || *size > 2147483648.0 ||
        !ArgString(a, "mime", 256, &mime, false)) {
      return ReplyBadArgs(cb);
    }
    VaultEngine::Target t;
    t.stash = area == "stash";
    t.folder_id = folder;
    std::string tid;
    Failure f;
    const int64_t mtime = static_cast<int64_t>(ArgNumber(a, "lastModified").value_or(0));
    if (!e->UploadBegin(t, nm, static_cast<uint64_t>(*size), mime, mtime, &tid, &f)) return ReplyFailure(cb, f);
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetString("transferId", tid);
    return ReplyDictionary(cb, d);
  }
  if (cmd == "vault.uploadChunk") {
    std::string tid, data;
    auto offset = ArgNumber(a, "offset");
    if (!ArgString(a, "transferId", 64, &tid) || !offset || *offset < 0 ||
        !ArgString(a, "data", kMaxSlice * 4 / 3 + 8, &data)) {
      return ReplyBadArgs(cb);
    }
    bool ok = false;
    const std::string raw = Base64Decode(data, &ok);
    if (!ok || raw.size() > kMaxSlice) return ReplyBadArgs(cb, "data must be base64 of at most 1 MiB.");
    Failure f;
    if (!e->UploadChunk(tid, static_cast<uint64_t>(*offset), Bytes(raw.begin(), raw.end()), &f)) {
      return ReplyFailure(cb, f);
    }
    return ReplyOk(cb);
  }
  if (cmd == "vault.uploadEnd") {
    std::string tid;
    if (!ArgString(a, "transferId", 64, &tid)) return ReplyBadArgs(cb);
    Failure f;
    if (!e->UploadEnd(tid, &f)) return ReplyFailure(cb, f);
    return ReplyOk(cb);
  }
  if (cmd == "vault.uploadCancel") {
    std::string tid;
    if (!ArgString(a, "transferId", 64, &tid)) return ReplyBadArgs(cb);
    e->UploadCancel(tid);
    return ReplyOk(cb);
  }
  if (cmd == "vault.replace") {
    std::string id;
    auto base = ArgNumber(a, "baseVersion");
    if (!ArgId(a, "id", &id, false) || !base) return ReplyBadArgs(cb);
    const ItemView v = ItemOf(e, id);
    if (v.id.empty() || v.kind != NodeKind::kFile) return ReplyError(cb, 404, "not_found: That file is gone.");
    std::weak_ptr<bool> alive = alive_;
    const uint64_t version = static_cast<uint64_t>(*base);
    const std::string folder = v.parent_id;
    return PickPaths(r, false, [alive, cb, id, version, folder](std::vector<std::string> paths) {
      auto l = alive.lock();
      VaultEngine* eng = VaultService::Get().engine();
      int queued = 0;
      if (l && *l && eng && !paths.empty()) {
        VaultEngine::NativeInput in;
        in.paths = {paths.front()};
        VaultEngine::Target t;
        t.folder_id = folder;
        t.replace_node_id = id;
        t.replace_base_version = version;
        queued = eng->AddNative(in, t, "upload");
      }
      CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
      d->SetInt("queued", queued);
      ReplyDictionary(cb, d);
    });
  }
  if (cmd == "vault.open") {
    std::string id;
    if (!ArgId(a, "id", &id, false)) return ReplyBadArgs(cb);
    const ItemView v = ItemOf(e, id);
    if (v.id.empty()) return ReplyError(cb, 404, "not_found: That item is gone.");
    const auto disposition = ArgBool(a, "background") ? OpenDisposition::kBackgroundTab : OpenDisposition::kForegroundTab;
    std::string url;
    if (v.kind == NodeKind::kLink) {
      if (v.link_url.rfind("http://", 0) == 0 || v.link_url.rfind("https://", 0) == 0) url = v.link_url;
    } else {
      const uint64_t version = static_cast<uint64_t>(ArgNumber(a, "version").value_or(0));
      url = e->ViewerUrl(id, version == v.version ? 0 : version, false);
    }
    if (url.empty()) return ReplyError(cb, 409, "not_viewable: This file can't be shown in a tab; download it instead.");
    host_->OpenUrl(url, disposition, r.tab_id);
    return ReplyOk(cb);
  }
  if (cmd == "vault.download") {
    std::vector<std::string> ids;
    if (!ArgIds(a, "ids", &ids, 100)) return ReplyBadArgs(cb);
    auto start = [cb, ids](const std::string& dir) {
      VaultEngine* eng = VaultService::Get().engine();
      if (!eng) return ReplyError(cb, 409, "signed_out: Sign in to Veyra Sync to use the Vault.");
      eng->Download(ids, dir, false, [cb](const Failure* f, int n) {
        if (f) return ReplyFailure(cb, *f);
        CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
        d->SetInt("started", n);
        ReplyDictionary(cb, d);
      });
    };
    if (ArgBool(a, "saveAs")) {
      // "Save as…" picks the folder; the file keeps its Vault name (a free name if it exists there).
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
  if (cmd == "vault.downloadVersion") {
    std::string id;
    auto version = ArgNumber(a, "version");
    if (!ArgId(a, "id", &id, false) || !version) return ReplyBadArgs(cb);
    return e->DownloadVersion(id, static_cast<uint64_t>(*version), DownloadsDir(), [cb](const Failure* f, int n) {
      if (f) return ReplyFailure(cb, *f);
      CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
      d->SetInt("started", n);
      ReplyDictionary(cb, d);
    });
  }
  if (cmd == "vault.restoreVersion") {
    std::string id;
    auto version = ArgNumber(a, "version");
    if (!ArgId(a, "id", &id, false) || !version) return ReplyBadArgs(cb);
    return e->RestoreVersion(id, static_cast<uint64_t>(*version), item_reply);
  }
  if (cmd == "vault.copyToClipboard") {
    std::string id;
    if (!ArgId(a, "id", &id, false)) return ReplyBadArgs(cb);
    return e->ClipboardPayload(id, false, [cb](const Failure* f, std::string kind, std::string text, Bytes image,
                                                std::string mime) {
      if (f) return ReplyFailure(cb, *f);
      bool ok = false;
      if (kind == "image") {
        ok = clipboard::WriteImage(ImageToPng(image, mime));
      } else {
        ok = clipboard::WriteText(text);
      }
      if (!ok) return ReplyError(cb, 500, "internal: Couldn't copy to the clipboard.");
      CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
      d->SetString("kind", kind);
      ReplyDictionary(cb, d);
    });
  }
  if (cmd == "vault.setThumbnail") {
    std::string id, data;
    auto version = ArgNumber(a, "version");
    auto w = ArgNumber(a, "width");
    auto h = ArgNumber(a, "height");
    if (!ArgId(a, "id", &id, false) || !version || !w || !h || !ArgString(a, "data", 90000, &data)) {
      return ReplyBadArgs(cb);
    }
    bool ok = false;
    const std::string raw = Base64Decode(data, &ok);
    if (!ok) return ReplyBadArgs(cb);
    return e->SetThumbnail(id, static_cast<uint64_t>(*version), Bytes(raw.begin(), raw.end()),
                           static_cast<uint32_t>(*w), static_cast<uint32_t>(*h), false, ok_reply);
  }
  if (cmd == "vault.transfers") {
    CefRefPtr<CefListValue> l = CefListValue::Create();
    const std::vector<TransferView> ts = e->Transfers();
    for (size_t i = 0; i < ts.size(); ++i) l->SetDictionary(i, TransferJson(ts[i]));
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetList("items", l);
    return ReplyDictionary(cb, d);
  }
  if (cmd == "vault.cancelTransfer" || cmd == "vault.retryTransfer") {
    std::string id;
    if (!ArgString(a, "id", 64, &id)) return ReplyBadArgs(cb);
    if (cmd == "vault.cancelTransfer") {
      e->CancelTransfer(id);
    } else {
      e->RetryTransfer(id);
    }
    return ReplyOk(cb);
  }
  if (cmd == "vault.showInFolder") {
    std::string id;
    if (!ArgString(a, "id", 64, &id)) return ReplyBadArgs(cb);
    const std::string path = e->SavedPath(id);
    if (path.empty()) return ReplyError(cb, 410, "gone: That download is no longer there.");
    return downloads::platform::ShowInFolder(path) ? ReplyOk(cb) : ReplyError(cb, 410, "gone: That download is no longer there.");
  }
  if (cmd == "vault.settings") {
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetDouble("cacheLimit", static_cast<double>(e->CacheLimit()));
    d->SetDouble("cacheBytes", static_cast<double>(e->CacheBytes()));
    d->SetString("meteredLarge", e->MeteredLargeWait() ? "wait" : "allow");
    d->SetString("downloadsDir", DownloadsDir());
    return ReplyDictionary(cb, d);
  }
  if (cmd == "vault.setSettings") {
    if (auto c = ArgNumber(a, "cacheLimit")) {
      const uint64_t v = static_cast<uint64_t>(*c);
      if (v != 268435456ull && v != 536870912ull && v != 2147483648ull && v != 8589934592ull) return ReplyBadArgs(cb);
      e->SetCacheLimit(v);
    }
    if (a->HasKey("meteredLarge")) {
      std::string m;
      if (!ArgString(a, "meteredLarge", 8, &m) || (m != "wait" && m != "allow")) return ReplyBadArgs(cb);
      e->SetMeteredLargeWait(m == "wait");
    }
    return ReplyOk(cb);
  }
  if (cmd == "vault.clearCache") {
    e->ClearCache();
    return ReplyOk(cb);
  }
  if (cmd == "vault.syncNow") {
    e->SyncNow();
    return ReplyOk(cb);
  }
  if (cmd == "vault.diagnostics") {
    const VaultEngine::Diagnostics g = e->Diag();
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetInt("nodes", g.nodes);
    d->SetInt("folders", g.folders);
    d->SetInt("files", g.files);
    d->SetInt("notes", g.notes);
    d->SetInt("links", g.links);
    d->SetInt("trash", g.trash);
    d->SetInt("stash", g.stash);
    d->SetInt("pendingOps", g.pending_ops);
    d->SetInt("transfers", g.transfers);
    d->SetInt("integrityErrors", g.integrity_errors);
    d->SetDouble("cacheBytes", static_cast<double>(g.cache_bytes));
    d->SetDouble("vaultSeq", static_cast<double>(g.vault_seq));
    d->SetDouble("stashSeq", static_cast<double>(g.stash_seq));
    d->SetInt("keyringGen", static_cast<int>(g.keyring_gen));
    d->SetBool("rollbackWarning", g.rollback_warning);
    return ReplyDictionary(cb, d);
  }
#if VEYRA_TEST_HOOKS
  // Test hooks (--veyra-vault-test, tests/vault/vault_e2e.ps1): uploads from given paths and downloads to a given
  // folder without dialogs.
  if (TestHooks() && cmd == "vault.testUpload") {
    std::vector<std::string> paths;
    std::string folder;
    if (!ArgStrings(a, "paths", 1000, 4096, &paths) || !ArgId(a, "folderId", &folder)) return ReplyBadArgs(cb);
    VaultEngine::NativeInput in;
    in.paths = paths;
    VaultEngine::Target t;
    t.folder_id = folder;
    t.stash = ArgBool(a, "stash");
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetInt("queued", e->AddNative(in, t, "upload"));
    return ReplyDictionary(cb, d);
  }
  if (TestHooks() && cmd == "vault.testDownload") {
    std::vector<std::string> ids;
    std::string dir;
    if (!ArgIds(a, "ids", &ids, 100) || !ArgString(a, "dir", 4096, &dir)) return ReplyBadArgs(cb);
    return e->Download(ids, dir, ArgBool(a, "stash"), [cb](const Failure* f, int n) {
      if (f) return ReplyFailure(cb, *f);
      CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
      d->SetInt("started", n);
      ReplyDictionary(cb, d);
    });
  }
#endif
  ReplyError(cb, 404, "unknown command");
}

VEYRA_REGISTER_FEATURE(VaultFeature);

}  // namespace veyra::vault
