#include "app/features/vault/vault_bridge.h"

#include <ctime>

#include "app/features/downloads/download_platform.h"
#include "app/features/vault/clipboard.h"
#include "app/features/vault/core/name_rules.h"
#include "include/cef_image.h"
#include "app/features/sync/core/protocol_crypto.h"
#include "app/features/vault/core/vault_crypto.h"
#include "app/features/vault/vault_service.h"
#include "app/services/prefs/prefs.h"
#include "include/cef_browser.h"
#include "include/cef_command_line.h"
#include "veyra_build_config.h"

namespace veyra::vault {

namespace {

const char* KindName(NodeKind k) {
  switch (k) {
    case NodeKind::kFolder: return "folder";
    case NodeKind::kNote: return "note";
    case NodeKind::kLink: return "link";
    default: return "file";
  }
}

const char* StateName(ItemState s) {
  switch (s) {
    case ItemState::kPending: return "pending";
    case ItemState::kUploading: return "uploading";
    case ItemState::kFailed: return "failed";
    case ItemState::kConflict: return "conflict";
    case ItemState::kDamaged: return "damaged";
    default: return "synced";
  }
}

const char* StashKindName(StashKind k) {
  switch (k) {
    case StashKind::kLink: return "link";
    case StashKind::kImage: return "image";
    case StashKind::kFile: return "file";
    default: return "text";
  }
}

const char* TransferStateName(TransferState s) {
  switch (s) {
    case TransferState::kRunning: return "running";
    case TransferState::kPaused: return "paused";
    case TransferState::kWaitingNetwork: return "waiting_network";
    case TransferState::kWaitingMetered: return "waiting_metered";
    case TransferState::kVerifying: return "verifying";
    case TransferState::kDone: return "done";
    case TransferState::kFailed: return "failed";
    case TransferState::kCancelled: return "cancelled";
    default: return "queued";
  }
}

CefRefPtr<CefListValue> StringList(const std::vector<std::string>& v) {
  CefRefPtr<CefListValue> l = CefListValue::Create();
  for (size_t i = 0; i < v.size(); ++i) l->SetString(i, v[i]);
  return l;
}

void SetUrl(CefRefPtr<CefDictionaryValue> d, const char* key, const std::string& url) {
  if (url.empty()) {
    d->SetNull(key);
  } else {
    d->SetString(key, url);
  }
}

}  // namespace

std::string CategoryName(const Category& c) { return c.empty() ? "other" : c; }

CefRefPtr<CefDictionaryValue> DeviceJson(const DeviceRef& dev, const std::string& this_device) {
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  d->SetString("id", dev.device_id);
  d->SetString("name", dev.device_name);
  d->SetBool("thisDevice", !dev.device_id.empty() && dev.device_id == this_device);
  return d;
}

CefRefPtr<CefDictionaryValue> ItemJson(const ItemView& v, const std::string& me) {
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  d->SetString("id", v.id);
  d->SetString("parentId", v.parent_id);
  d->SetString("kind", KindName(v.kind));
  d->SetString("name", v.name);
  d->SetString("ext", v.ext);
  d->SetString("mime", v.mime);
  d->SetString("category", CategoryName(v.category));
  d->SetDouble("size", static_cast<double>(v.size));
  d->SetInt("childCount", static_cast<int>(v.child_count));
  d->SetDouble("createdMs", static_cast<double>(v.created_ms));
  d->SetDouble("modifiedMs", static_cast<double>(v.modified_ms));
  d->SetList("tags", StringList(v.tags));
  d->SetBool("pinned", v.pinned);
  SetUrl(d, "thumb", v.thumb_url);
  SetUrl(d, "fileUrl", v.file_url);
  d->SetBool("viewable", v.viewable);
  if (v.kind == NodeKind::kLink) d->SetString("url", v.link_url);
  if (v.kind == NodeKind::kNote) d->SetString("notePreview", v.note_preview);
  d->SetString("state", StateName(v.state));
  if (v.state == ItemState::kUploading) d->SetDouble("progress", v.progress);
  if (v.trashed_ms) {
    d->SetDouble("trashedMs", static_cast<double>(v.trashed_ms));
    d->SetDouble("purgeMs", static_cast<double>(v.purge_ms));
  }
  d->SetDictionary("addedBy", DeviceJson(v.added_by, me));
  d->SetDictionary("changedBy", DeviceJson(v.changed_by, me));
  d->SetDouble("version", static_cast<double>(v.version));
  d->SetInt("versions", static_cast<int>(v.versions));
  return d;
}

CefRefPtr<CefListValue> ItemsJson(const std::vector<ItemView>& v, const std::string& me) {
  CefRefPtr<CefListValue> l = CefListValue::Create();
  for (size_t i = 0; i < v.size(); ++i) l->SetDictionary(i, ItemJson(v[i], me));
  return l;
}

CefRefPtr<CefListValue> CrumbsJson(const std::vector<ItemView>& path) {
  CefRefPtr<CefListValue> l = CefListValue::Create();
  CefRefPtr<CefDictionaryValue> root = CefDictionaryValue::Create();
  root->SetString("id", "");
  root->SetString("name", "Vault");
  l->SetDictionary(0, root);
  for (size_t i = 0; i < path.size(); ++i) {
    CefRefPtr<CefDictionaryValue> c = CefDictionaryValue::Create();
    c->SetString("id", path[i].id);
    c->SetString("name", path[i].name);
    l->SetDictionary(i + 1, c);
  }
  return l;
}

CefRefPtr<CefDictionaryValue> StashJson(const StashView& v, const std::string& me) {
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  d->SetString("id", v.id);
  d->SetString("kind", StashKindName(v.kind));
  d->SetString("title", v.title);
  if (v.kind == StashKind::kText) d->SetString("text", v.text);
  if (v.kind == StashKind::kLink) d->SetString("url", v.url);
  if (!v.name.empty()) d->SetString("name", v.name);
  if (!v.mime.empty()) d->SetString("mime", v.mime);
  d->SetDouble("size", static_cast<double>(v.size));
  d->SetDouble("createdMs", static_cast<double>(v.created_ms));
  d->SetDouble("expiresMs", static_cast<double>(v.expires_ms));
  d->SetDictionary("device", DeviceJson(v.device, me));
  SetUrl(d, "thumb", v.thumb_url);
  SetUrl(d, "fileUrl", v.file_url);
  d->SetBool("viewable", v.viewable);
  const char* state = v.state == StashView::State::kUploading ? "uploading"
                      : v.state == StashView::State::kFailed  ? "failed"
                      : v.state == StashView::State::kPending ? "pending"
                                                              : "ready";
  d->SetString("state", state);
  if (v.state == StashView::State::kUploading) d->SetDouble("progress", v.progress);
  if (!v.transfer_id.empty()) d->SetString("transferId", v.transfer_id);
  return d;
}

CefRefPtr<CefListValue> StashListJson(const std::vector<StashView>& v, const std::string& me) {
  CefRefPtr<CefListValue> l = CefListValue::Create();
  for (size_t i = 0; i < v.size(); ++i) l->SetDictionary(i, StashJson(v[i], me));
  return l;
}

CefRefPtr<CefDictionaryValue> TransferJson(const TransferView& v) {
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  d->SetString("id", v.id);
  d->SetString("direction", v.direction == TransferDirection::kUp ? "up" : "down");
  d->SetString("area", v.area == Area::kStash ? "stash" : "vault");
  d->SetString("name", v.name);
  d->SetDouble("size", static_cast<double>(v.size));
  d->SetDouble("done", static_cast<double>(v.done));
  d->SetDouble("speed", static_cast<double>(v.speed));
  d->SetString("state", TransferStateName(v.state));
  d->SetString("error", v.error);
  d->SetString("target", v.target_name);
  if (!v.item_id.empty()) d->SetString("itemId", v.item_id);
  if (!v.saved_path.empty()) d->SetString("savedPath", v.saved_path);
  d->SetDouble("startedMs", static_cast<double>(v.started_ms));
  d->SetDouble("endedMs", static_cast<double>(v.ended_ms));
  return d;
}

CefRefPtr<CefDictionaryValue> StatusJson(const VaultStatus& s) {
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  d->SetString("state", s.state);
  d->SetString("message", s.message);
  d->SetString("serverHost", s.server_host);
  d->SetBool("connected", s.connected);
  d->SetDouble("lastSyncMs", static_cast<double>(s.last_sync_ms));
  d->SetInt("pendingOps", s.pending_ops);
  CefRefPtr<CefDictionaryValue> t = CefDictionaryValue::Create();
  t->SetInt("running", s.transfers_running);
  t->SetInt("queued", s.transfers_queued);
  t->SetInt("failed", s.transfers_failed);
  d->SetDictionary("transfers", t);
  if (s.usage) {
    const Usage& u = *s.usage;
    CefRefPtr<CefDictionaryValue> ud = CefDictionaryValue::Create();
    ud->SetDouble("usedBytes", static_cast<double>(u.used_bytes));
    ud->SetDouble("vaultBytes", static_cast<double>(u.vault_bytes));
    ud->SetDouble("trashBytes", static_cast<double>(u.trash_bytes));
    ud->SetDouble("versionsBytes", static_cast<double>(u.versions_bytes));
    ud->SetDouble("stashBytes", static_cast<double>(u.stash_bytes));
    ud->SetDouble("capacityBytes", static_cast<double>(u.capacity_bytes));
    ud->SetDouble("availableBytes", static_cast<double>(u.available_bytes));
    ud->SetDouble("quotaBytes", static_cast<double>(u.quota_bytes));
    ud->SetDouble("diskTotalBytes", static_cast<double>(u.disk_total_bytes));
    ud->SetDouble("diskFreeBytes", static_cast<double>(u.disk_free_bytes));
    ud->SetDouble("reserveBytes", static_cast<double>(u.reserve_bytes));
    d->SetDictionary("usage", ud);
  } else {
    d->SetNull("usage");
  }
  d->SetInt("trashCount", s.trash_count);
  d->SetInt("stashCount", s.stash_count);
  d->SetInt("ttlSeconds", static_cast<int>(s.stash_ttl_seconds));
  d->SetBool("storageFull", s.storage_full);
  d->SetBool("rollbackWarning", s.rollback_warning);
  d->SetInt("integrityErrors", s.integrity_errors);
  return d;
}

CefRefPtr<CefDictionaryValue> PrivateStatusJson() {
  VaultStatus s;
  s.state = "private";
  s.message = "Vault isn't available in private windows.";
  return StatusJson(s);
}

CefRefPtr<CefDictionaryValue> BulkJson(const BulkResult& r) {
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  d->SetInt("done", r.done);
  d->SetList("renamed", StringList(r.renamed));
  d->SetList("movedToRoot", StringList(r.moved_to_root));
  CefRefPtr<CefListValue> failed = CefListValue::Create();
  for (size_t i = 0; i < r.failed.size(); ++i) {
    CefRefPtr<CefDictionaryValue> f = CefDictionaryValue::Create();
    f->SetString("id", r.failed[i].first);
    f->SetString("reason", r.failed[i].second);
    failed->SetDictionary(i, f);
  }
  d->SetList("failed", failed);
  return d;
}

CefRefPtr<CefDictionaryValue> CollectionJson(const Collection& c) {
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  if (c.pin.kind == Pin::Kind::kFolder) {
    d->SetString("kind", "folder");
    d->SetString("id", c.pin.node_id);
  } else {
    d->SetString("kind", "tag");
    d->SetString("tag", c.pin.tag);
  }
  d->SetString("title", c.title);
  d->SetInt("count", static_cast<int>(c.count));
  d->SetDouble("size", static_cast<double>(c.size));
  d->SetList("covers", StringList(c.cover_thumbs));
  d->SetBool("missing", c.missing);
  return d;
}

CefRefPtr<CefListValue> TagsJson(const std::vector<TagCount>& tags) {
  CefRefPtr<CefListValue> l = CefListValue::Create();
  for (size_t i = 0; i < tags.size(); ++i) {
    CefRefPtr<CefDictionaryValue> t = CefDictionaryValue::Create();
    t->SetString("tag", tags[i].tag);
    t->SetInt("count", static_cast<int>(tags[i].count));
    l->SetDictionary(i, t);
  }
  return l;
}

CefRefPtr<CefDictionaryValue> NoticeJson(const Notice& n) {
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  d->SetString("kind", n.kind);
  d->SetString("message", n.message);
  if (!n.ids.empty()) d->SetList("ids", StringList(n.ids));
  return d;
}

// ---------------------------------------------------------------- arguments

bool ArgId(CefRefPtr<CefDictionaryValue> args, const char* key, std::string* out, bool allow_root) {
  if (!args->HasKey(key)) {
    if (!allow_root) return false;
    out->clear();
    return true;
  }
  if (args->GetType(key) != VTYPE_STRING) return false;
  *out = args->GetString(key).ToString();
  if (out->empty()) return allow_root;
  return IsValidId(*out);
}

bool ArgIds(CefRefPtr<CefDictionaryValue> args, const char* key, std::vector<std::string>* out, size_t max) {
  if (args->GetType(key) != VTYPE_LIST) return false;
  CefRefPtr<CefListValue> l = args->GetList(key);
  if (l->GetSize() == 0 || l->GetSize() > max) return false;
  for (size_t i = 0; i < l->GetSize(); ++i) {
    if (l->GetType(i) != VTYPE_STRING) return false;
    const std::string id = l->GetString(i).ToString();
    if (!IsValidId(id)) return false;
    out->push_back(id);
  }
  return true;
}

bool ArgString(CefRefPtr<CefDictionaryValue> args, const char* key, size_t max_bytes, std::string* out,
               bool required) {
  if (!args->HasKey(key)) {
    out->clear();
    return !required;
  }
  if (args->GetType(key) != VTYPE_STRING) return false;
  *out = args->GetString(key).ToString();
  return out->size() <= max_bytes;
}

bool ArgStrings(CefRefPtr<CefDictionaryValue> args, const char* key, size_t max_items, size_t max_bytes,
                std::vector<std::string>* out) {
  if (!args->HasKey(key)) return true;
  if (args->GetType(key) != VTYPE_LIST) return false;
  CefRefPtr<CefListValue> l = args->GetList(key);
  if (l->GetSize() > max_items) return false;
  for (size_t i = 0; i < l->GetSize(); ++i) {
    if (l->GetType(i) != VTYPE_STRING) return false;
    const std::string s = l->GetString(i).ToString();
    if (s.size() > max_bytes) return false;
    out->push_back(s);
  }
  return true;
}

std::optional<double> ArgNumber(CefRefPtr<CefDictionaryValue> args, const char* key) {
  const cef_value_type_t t = args->GetType(key);
  if (t == VTYPE_INT) return static_cast<double>(args->GetInt(key));
  if (t == VTYPE_DOUBLE) return args->GetDouble(key);
  return std::nullopt;
}

bool ArgBool(CefRefPtr<CefDictionaryValue> args, const char* key, bool fallback) {
  return args->GetType(key) == VTYPE_BOOL ? args->GetBool(key) : fallback;
}

void ReplyFailure(BridgeCallback callback, const Failure& f) {
  ReplyError(callback, f.code ? f.code : 500, f.reason + ": " + f.message);
}

void ReplyBadArgs(BridgeCallback callback, const std::string& message) {
  ReplyError(callback, 400, "bad_args: " + message);
}

std::string Base64Decode(const std::string& b64, bool* ok) {
  auto b = sync::FromB64(b64);
  *ok = b.has_value();
  return b ? std::string(b->begin(), b->end()) : std::string();
}

VaultEngine::NativeInput ClipboardInput(std::string* kind) {
  const clipboard::Contents c = clipboard::Read();
  VaultEngine::NativeInput in;
  *kind = "none";
  if (!c.files.empty()) {
    in.paths = c.files;
    *kind = "files";
  } else if (!c.png.empty()) {
    char when[32];
    const std::time_t t = std::time(nullptr);
    std::tm local{};
#if defined(_WIN32)
    localtime_s(&local, &t);
#else
    localtime_r(&t, &local);
#endif
    std::strftime(when, sizeof when, "%Y-%m-%d %H-%M-%S", &local);
    in.blobs.push_back({std::string("Pasted image ") + when + ".png", "image/png", Bytes(c.png.begin(), c.png.end())});
    *kind = "image";
  } else if (!c.text.empty()) {
    const bool single_url = (c.text.rfind("http://", 0) == 0 || c.text.rfind("https://", 0) == 0) &&
                            c.text.find_first_of(" \n\r\t") == std::string::npos;
    if (single_url) {
      in.link_url = c.text;
      *kind = "link";
    } else {
      in.text = c.text;
      *kind = "text";
    }
  }
  return in;
}

int AddDrop(VaultEngine* e, const VaultEngine::NativeInput& in, const VaultEngine::Target& target,
            const DropExpectation& want, CefRefPtr<CefDictionaryValue> reply) {
  std::vector<std::string> names;
  for (const std::string& p : in.paths) {
    const size_t slash = p.find_last_of("/\\");
    names.push_back(slash == std::string::npos ? p : p.substr(slash + 1));
  }
  for (const VaultEngine::NativeInput::Blob& b : in.blobs) names.push_back(b.name);
  std::vector<std::string> ids;
  const int queued = e->AddNative(in, target, "drop", &ids);
  CefRefPtr<CefListValue> l = CefListValue::Create();
  std::vector<bool> used(names.size(), false);
  for (size_t i = 0; i < want.files.size(); ++i) {
    std::string id;
    const std::string w = Fold(want.files[i].name).value_or(want.files[i].name);
    for (size_t k = 0; k < names.size() && k < ids.size(); ++k) {
      if (!used[k] && Fold(names[k]).value_or(names[k]) == w) {
        used[k] = true;
        id = ids[k];
        break;
      }
    }
    if (id.empty() && i < ids.size() && !used[i]) {
      used[i] = true;
      id = ids[i];
    }
    l->SetString(i, id);
  }
  reply->SetList("transferIds", l);
  return queued;
}

std::vector<uint8_t> ImageToPng(const Bytes& data, const std::string& mime) {
  if (mime == "image/png") return data;
  CefRefPtr<CefImage> image = CefImage::CreateImage();
  if (mime == "image/jpeg") {
    if (!image->AddJPEG(1.0f, data.data(), data.size())) return {};
  } else if (!image->AddPNG(1.0f, data.data(), data.size())) {
    return {};
  }
  int w = 0, h = 0;
  CefRefPtr<CefBinaryValue> png = image->GetAsPNG(1.0f, true, w, h);
  if (!png) return {};
  std::vector<uint8_t> out(png->GetSize());
  png->GetData(out.data(), out.size(), 0);
  return out;
}

// ---------------------------------------------------------------- feature base

void VaultFeatureBase::Start(FeatureHost& host) {
  host_ = &host;
  VaultService::Get().AddListener(this);
  listening_ = true;
}

void VaultFeatureBase::Shutdown() {
  *alive_ = false;
  if (listening_) VaultService::Get().RemoveListener(this);
  listening_ = false;
  browsers_.clear();
  host_ = nullptr;
}

void VaultFeatureBase::OnFrameLoadStart(const TabInfo& info, CefRefPtr<CefFrame> frame) {
  if (frame && frame->IsMain()) browsers_[info.tab_id] = frame->GetBrowser();
}

void VaultFeatureBase::OnTabClosed(const TabInfo& info, bool) { browsers_.erase(info.tab_id); }

void VaultFeatureBase::OnDragEnter(int window_id, int browser_id, bool sidebar, CefRefPtr<CefDragData> drag_data) {
  // One recording per drag: the "vault" feature keeps it for both features (vault.drop and stash.drop).
  if (name() == "vault") VaultService::Get().RecordDrag(window_id, browser_id, sidebar, drag_data);
}

VaultEngine* VaultFeatureBase::EngineOr(BridgeCallback callback, bool need_signed_in) {
  VaultEngine* e = VaultService::Get().engine();
  if (!e) {
    ReplyError(callback, 409, "signed_out: Sign in to Veyra Sync to use the Vault.");
    return nullptr;
  }
  if (need_signed_in && e->Status().state == "signed_out") {
    ReplyError(callback, 409, "signed_out: Sign in to Veyra Sync to use the Vault.");
    return nullptr;
  }
  if (need_signed_in && e->Status().state == "unavailable") {
    ReplyError(callback, 409, "unavailable: Your server doesn't have the Vault yet.");
    return nullptr;
  }
  return e;
}

CefRefPtr<CefBrowser> VaultFeatureBase::BrowserFor(const BridgeRequest& request) const {
  int tab_id = request.tab_id;
  if (!tab_id && host_) {
    for (const TabInfo& t : host_->AllTabs()) {
      if (t.window_id == request.window_id && t.active) tab_id = t.tab_id;
    }
  }
  auto it = browsers_.find(tab_id);
  return it == browsers_.end() ? nullptr : it->second;
}

int VaultFeatureBase::BrowserIdOf(const BridgeRequest& request) const {
  if (!request.tab_id || !host_) return 0;
  for (const TabInfo& t : host_->AllTabs()) {
    if (t.tab_id == request.tab_id) return t.browser_id;
  }
  return 0;
}

std::string VaultFeatureBase::DownloadsDir() const {
#if VEYRA_TEST_HOOKS
  CefRefPtr<CefCommandLine> cl = CefCommandLine::GetGlobalCommandLine();
  if (cl && cl->HasSwitch("veyra-download-dir")) return cl->GetSwitchValue("veyra-download-dir").ToString();
#endif
  if (host_ && host_->Prefs().IsRegistered("downloads.directory")) {
    const std::string dir = host_->Prefs().GetString("downloads.directory");
    if (!dir.empty()) return dir;
  }
  return downloads::platform::DefaultDownloadsDir();
}

namespace {

class PathsDialogCallback : public CefRunFileDialogCallback {
 public:
  explicit PathsDialogCallback(std::function<void(std::vector<std::string>)> done) : done_(std::move(done)) {}
  void OnFileDialogDismissed(const std::vector<CefString>& file_paths) override {
    std::vector<std::string> out;
    for (const CefString& p : file_paths) out.push_back(p.ToString());
    if (done_) done_(std::move(out));
    done_ = nullptr;
  }

 private:
  std::function<void(std::vector<std::string>)> done_;
  IMPLEMENT_REFCOUNTING(PathsDialogCallback);
};

}  // namespace

void VaultFeatureBase::PickPaths(const BridgeRequest& request, bool folders,
                                 std::function<void(std::vector<std::string>)> done) {
  CefRefPtr<CefBrowser> browser = BrowserFor(request);
  if (!browser) return done({});
  browser->GetHost()->RunFileDialog(folders ? FILE_DIALOG_OPEN_FOLDER : FILE_DIALOG_OPEN_MULTIPLE,
                                    folders ? "Upload a folder" : "Upload files", CefString(), {},
                                    new PathsDialogCallback(std::move(done)));
}

bool VaultFeatureBase::TestHooks() const {
#if VEYRA_TEST_HOOKS
  CefRefPtr<CefCommandLine> cl = CefCommandLine::GetGlobalCommandLine();
  return cl && cl->HasSwitch("veyra-vault-test");
#else
  return false;
#endif
}

}  // namespace veyra::vault
