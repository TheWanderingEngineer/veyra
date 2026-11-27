// Shared bridge code of the "vault" and "stash" features (docs/bridge/vault.md, ui/src/lib/vault-types.ts): JSON of
// the engine's views, argument checks, the failure replies, and a feature base that tracks the profile's tab browsers
// (file dialogs), listens to the process-wide VaultService and forwards its events to this profile's windows.
// UI thread. Covers: VLT-001..VLT-025, STH-001..STH-011 (bridge)

#pragma once

#include <map>
#include <optional>
#include <string>
#include <vector>

#include "app/features/feature.h"
#include "app/features/vault/core/vault_engine.h"
#include "include/cef_browser.h"
#include "include/cef_values.h"

namespace veyra::vault {

// ---- JSON (field names: ui/src/lib/vault-types.ts) ----
CefRefPtr<CefDictionaryValue> DeviceJson(const DeviceRef& d, const std::string& this_device);
CefRefPtr<CefDictionaryValue> ItemJson(const ItemView& v, const std::string& this_device);
CefRefPtr<CefListValue> ItemsJson(const std::vector<ItemView>& v, const std::string& this_device);
CefRefPtr<CefListValue> CrumbsJson(const std::vector<ItemView>& path);
CefRefPtr<CefDictionaryValue> StashJson(const StashView& v, const std::string& this_device);
CefRefPtr<CefListValue> StashListJson(const std::vector<StashView>& v, const std::string& this_device);
CefRefPtr<CefDictionaryValue> TransferJson(const TransferView& v);
CefRefPtr<CefDictionaryValue> StatusJson(const VaultStatus& s);
CefRefPtr<CefDictionaryValue> PrivateStatusJson();
CefRefPtr<CefDictionaryValue> BulkJson(const BulkResult& r);
CefRefPtr<CefDictionaryValue> CollectionJson(const Collection& c);
CefRefPtr<CefListValue> TagsJson(const std::vector<TagCount>& tags);
CefRefPtr<CefDictionaryValue> NoticeJson(const Notice& n);
std::string CategoryName(const Category& c);

// ---- arguments ----
// "" or a 22-character ID.
bool ArgId(CefRefPtr<CefDictionaryValue> args, const char* key, std::string* out, bool allow_root = true);
bool ArgIds(CefRefPtr<CefDictionaryValue> args, const char* key, std::vector<std::string>* out, size_t max = 1000);
bool ArgString(CefRefPtr<CefDictionaryValue> args, const char* key, size_t max_bytes, std::string* out,
               bool required = true);
bool ArgStrings(CefRefPtr<CefDictionaryValue> args, const char* key, size_t max_items, size_t max_bytes,
                std::vector<std::string>* out);
std::optional<double> ArgNumber(CefRefPtr<CefDictionaryValue> args, const char* key);
bool ArgBool(CefRefPtr<CefDictionaryValue> args, const char* key, bool fallback = false);

void ReplyFailure(BridgeCallback callback, const Failure& f);
void ReplyBadArgs(BridgeCallback callback, const std::string& message = "Invalid arguments.");
std::string Base64Decode(const std::string& b64, bool* ok);
// What the OS clipboard holds as Vault input (§11.6): a file list, else an image ("Pasted image <date time>.png"),
// else a single http(s) URL (a link) or text. |kind| "files" | "image" | "link" | "text" | "none".
VaultEngine::NativeInput ClipboardInput(std::string* kind);
// Adds the matched drop's uploads to |reply| as "transferIds", in the order of the page's |files| (docs/bridge/vault.md).
int AddDrop(VaultEngine* e, const VaultEngine::NativeInput& in, const VaultEngine::Target& target,
            const DropExpectation& want, CefRefPtr<CefDictionaryValue> reply);
// Clipboard bytes of an image (PNG or JPEG) as PNG ({} if unreadable).
std::vector<uint8_t> ImageToPng(const Bytes& data, const std::string& mime);

// ---- the per-profile feature base ----
class VaultFeatureBase : public Feature, public VaultEngine::Observer {
 public:
  void Start(FeatureHost& host) override;
  void Shutdown() override;
  void OnFrameLoadStart(const TabInfo& info, CefRefPtr<CefFrame> frame) override;
  void OnTabClosed(const TabInfo& info, bool window_closing) override;
  void OnDragEnter(int window_id, int browser_id, bool sidebar, CefRefPtr<CefDragData> drag_data) override;

 protected:
  // The engine if Sync runs; else replies 409 signed_out and returns null.
  VaultEngine* EngineOr(BridgeCallback callback, bool need_signed_in = true);
  // A browser of the caller's window for native dialogs (the calling tab, else the window's active tab).
  CefRefPtr<CefBrowser> BrowserFor(const BridgeRequest& request) const;
  // CefBrowser::GetIdentifier of the calling tab (0 for the sidebar).
  int BrowserIdOf(const BridgeRequest& request) const;
  // Where downloads go: the profile's downloads.directory, else the OS Downloads folder.
  std::string DownloadsDir() const;
  // Native "Open files" / "Choose folder" (multiple), then |done| with the chosen paths on the UI thread.
  void PickPaths(const BridgeRequest& request, bool folders, std::function<void(std::vector<std::string>)> done);
  bool TestHooks() const;  // --veyra-vault-test (test builds only)

  FeatureHost* host_ = nullptr;
  std::map<int, CefRefPtr<CefBrowser>> browsers_;  // tab id -> browser
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
  bool listening_ = false;
};

}  // namespace veyra::vault
