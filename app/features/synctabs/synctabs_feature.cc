// "synctabs" feature (SYNC-011, SYNC-012; docs/bridge/synctabs.md): one profile's view of the
// open tabs of the account's other devices (the "tabs" collection, app/features/sync/collections/
// core/tabs_sync.h) and of "Send tab to device" (the account-wide "send_tab" collection,
// send_tab_sync.h). It answers the synctabs.* bridge commands of the sidebar (the "Tabs from other
// devices" panel, the tab menu's "Send to device", the received-tab notice), the command palette and
// the page context menu, and tells the windows when something changed. The account's device list
// (names, platforms, removed devices) is fetched from the sync server and cached here.
//
// Privacy: private windows get nothing (403) and can send nothing; only http(s) URLs are opened or
// sent; nothing about tabs (URLs, titles) or devices is logged.

#include <algorithm>
#include <chrono>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "app/core/profile_hub.h"
#include "app/features/feature.h"
#include "app/features/sync/collection_adapter.h"
#include "app/features/sync/collections/core/send_tab_sync.h"
#include "app/features/sync/collections/core/tabs_sync.h"
#include "app/features/sync/sync_service.h"
#include "app/features/synctabs/core/sidebar_state.h"
#include "app/services/prefs/prefs.h"
#include "app/services/profiles/profile_store.h"
#include "app/services/util/utf8_path.h"
#include "include/base/cef_callback.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"

namespace veyra {
namespace {

using sync::Engine;
using sync::SyncService;

// Devices whose tabs were not updated for this long are shown as inactive (folded, dimmed).
constexpr int64_t kStaleMs = 30LL * 24 * 3600 * 1000;
// The cached device list is fetched again after this long (and on every devices-changed event).
constexpr int64_t kDevicesMaxAgeMs = 10LL * 60 * 1000;
constexpr int64_t kChangedDelayMs = 200;
constexpr size_t kMaxOpen = 100;

int64_t NowMs() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

void PostDelayedToUi(std::function<void()> task, int64_t delay_ms) {
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::function<void()> t) { t(); }, std::move(task)), delay_ms);
}

bool IsWebUrl(const std::string& url) { return sync::IsSendableTabUrl(url); }

class SyncTabsFeature : public Feature, public Engine::Observer {
 public:
  std::string_view name() const override { return "synctabs"; }

  void Start(FeatureHost& host) override {
    host_ = &host;
    // DataDir() is <profile>/Veyra: the profile's directory name is its parent's name.
    profile_dir_ = PathToUtf8(PathFromUtf8(host.DataDir()).parent_path().filename());
    // The "sync" feature starts first (features start in name order) and creates the engine.
    if (Engine* e = SyncService::Get().engine()) {
      engine_ = e;
      e->AddObserver(this);
      signed_in_ = e->signed_in();
      device_id_ = e->device_id();
    }
    auto alive = alive_;
    sync::SetOtherTabsObserver(profile_dir_, [this, alive] {
      if (*alive) ScheduleChanged();
    });
    // The sidebar section (shown or not, folded devices): every window of the profile follows it.
    prefs::Prefs& prefs = host.Prefs();
    prefs.Register(synctabs::kSidebarPref, true);
    prefs.Register(synctabs::kSidebarFoldedPref, std::string());
    prefs_observer_ = prefs.AddObserver([this, alive](const std::string& key) {
      if (*alive && (key == synctabs::kSidebarPref || key == synctabs::kSidebarFoldedPref)) ScheduleChanged();
    });
    WatchSendTab();
    RefreshDevices();
  }

  void Shutdown() override {
    *alive_ = false;
    sync::SetOtherTabsObserver(profile_dir_, nullptr);
    if (host_ && prefs_observer_) host_->Prefs().RemoveObserver(prefs_observer_);
    prefs_observer_ = 0;
    if (sync::SendTabAdapter* st = sync::FindSendTabAdapter(); st && st == watched_) st->RemoveObserver(token_);
    watched_ = nullptr;
    if (engine_ && SyncService::Get().engine() == engine_) engine_->RemoveObserver(this);
    engine_ = nullptr;
    host_ = nullptr;
  }

  // Engine::Observer
  void OnSyncChanged() override {
    Engine* e = SyncService::Get().engine();
    const bool in = e && e->signed_in();
    const std::string id = e ? e->device_id() : std::string();
    if (in == signed_in_ && id == device_id_) return;
    signed_in_ = in;
    device_id_ = id;
    devices_.clear();
    devices_ms_ = 0;
    WatchSendTab();
    RefreshDevices();
    ScheduleChanged();
    BroadcastReceived();
  }
  void OnDevicesChanged() override { RefreshDevices(); }

  void OnWindowClosed(int window_id, bool last_window) override {
    // The received-tab notice moves to the window that is active now.
    if (!last_window && pending_received_ > 0) BroadcastReceived();
  }

  std::vector<commands::CommandSpec> Commands() const override {
    return {{.id = "synctabs.show",
             .title = "Tabs from other devices",
             .category = "Sync",
             .keywords = "synced devices remote phone laptop computer open tabs"}};
  }

  bool RunCommand(std::string_view id, const TabInfo& active) override {
    if (id != "synctabs.show") return false;
    if (!host_ || active.is_private) return true;
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetInt("windowId", active.window_id);
    host_->Broadcast("synctabs.show", d);
    return true;
  }

  bool AllowCommandFromPage(std::string_view page_host, std::string_view cmd) const override {
    // Command palette: "Send tab to <device>" rows.
    if (page_host == "palette") return cmd == "synctabs.devices" || cmd == "synctabs.send";
    // Settings -> Sync: "Show in the sidebar" (the value itself comes with settings.getAll).
    if (page_host == "settings") return cmd == "synctabs.setSidebar";
    return false;
  }

  void HandleCommand(const BridgeRequest& request, BridgeCallback callback) override;

 private:
  Engine* Running() const {
    Engine* e = SyncService::Get().engine();
    return e && e->signed_in() ? e : nullptr;
  }

  // "signed_out" | "not_synced" (the profile is not linked or paused) | "tabs_off" | "ok"
  std::string State() const {
    Engine* e = Running();
    if (!e) return "signed_out";
    const sync::ProfileSyncSettings s = e->ProfileSettings(profile_dir_);
    if (!s.enabled || sync::SyncIdForProfileDir(profile_dir_).empty()) return "not_synced";
    if (std::find(s.types.begin(), s.types.end(), "tabs") == s.types.end()) return "tabs_off";
    return "ok";
  }

  void WatchSendTab() {
    sync::SendTabAdapter* st = sync::FindSendTabAdapter();
    if (st == watched_) return;
    if (watched_ && watched_ == sync::FindSendTabAdapter()) watched_->RemoveObserver(token_);
    watched_ = st;
    if (!st) return;
    auto alive = alive_;
    token_ = st->AddObserver([this, alive] {
      if (*alive) BroadcastReceived();
    });
  }

  // Fetches the account's devices (names, platforms, revoked) once the cache is old or empty.
  void RefreshDevices(bool force = true) {
    Engine* e = Running();
    if (!e || fetching_) return;
    if (!force && devices_ms_ && NowMs() - devices_ms_ < kDevicesMaxAgeMs) return;
    fetching_ = true;
    auto alive = alive_;
    e->ListDevices([this, alive](const sync::ApiError* err, std::vector<sync::DeviceView> devices) {
      if (!*alive) return;
      fetching_ = false;
      if (err) return;  // Offline: keep what we have.
      devices_ = std::move(devices);
      devices_ms_ = NowMs();
      ScheduleChanged();
      BroadcastReceived();  // Sender names.
    });
  }

  const sync::DeviceView* FindDevice(const std::string& id) const {
    for (const sync::DeviceView& d : devices_) {
      if (d.device_id == id) return &d;
    }
    return nullptr;
  }

  void ScheduleChanged() {
    if (changed_scheduled_ || !host_) return;
    changed_scheduled_ = true;
    auto alive = alive_;
    PostDelayedToUi(
        [this, alive] {
          if (!*alive) return;
          changed_scheduled_ = false;
          if (host_) host_->Broadcast("synctabs.changed", CefDictionaryValue::Create());
        },
        kChangedDelayMs);
  }

  std::vector<sync::ReceivedTab> ReceivedHere() {
    std::vector<sync::ReceivedTab> out;
    sync::SendTabAdapter* st = sync::FindSendTabAdapter();
    if (!st || !Running()) return out;
    for (sync::ReceivedTab& t : st->Received()) {
      const std::string dir = sync::DeliveryProfileDir(
          t, [](const std::string& sid) { return sync::ProfileDirForSyncId(sid); }, profiles::kDefaultDirName);
      if (dir == profile_dir_) out.push_back(std::move(t));
    }
    return out;
  }

  // The data is fetched by the window named here (synctabs.received); the event carries no tab data.
  void BroadcastReceived() {
    if (!host_) return;
    pending_received_ = static_cast<int>(ReceivedHere().size());
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetInt("windowId", host_->ActiveWindowId());
    d->SetInt("count", pending_received_);
    host_->Broadcast("synctabs.received", d);
  }

  // A tab of |window_id| to open URLs relative to (0: the profile's most recent window).
  int AnchorTab(int window_id) const {
    for (const TabInfo& t : host_->AllTabs()) {
      if (t.window_id == window_id && !t.is_private) return t.tab_id;
    }
    return 0;
  }

  // |device_name| empty: it failed with |error|.
  void Sent(int window_id, const std::string& device_name, const std::string& error);
  // The account's other devices a tab can be sent to, most recently seen first.
  std::vector<const sync::DeviceView*> Targets() const;
  bool SendTo(const std::string& device, const std::string& url, const std::string& title, std::string* name,
              std::string* why);
  bool PageContextMenu(const TabInfo& tab, const std::string& link_url, PageMenu* menu) override;

  CefRefPtr<CefDictionaryValue> ListReply();
  CefRefPtr<CefListValue> DevicesForSending();

  FeatureHost* host_ = nullptr;
  std::string profile_dir_;
  Engine* engine_ = nullptr;
  bool signed_in_ = false;
  std::string device_id_;
  std::vector<sync::DeviceView> devices_;
  int64_t devices_ms_ = 0;
  bool fetching_ = false;
  bool changed_scheduled_ = false;
  int pending_received_ = 0;
  sync::SendTabAdapter* watched_ = nullptr;
  int token_ = 0;
  int prefs_observer_ = 0;
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

CefRefPtr<CefDictionaryValue> SyncTabsFeature::ListReply() {
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  const std::string state = State();
  d->SetString("state", state);
  d->SetBool("devicesKnown", devices_ms_ != 0);
  // The sidebar section: shown or not, and the devices folded / unfolded there by the user.
  d->SetBool("sidebar", host_->Prefs().GetBool(synctabs::kSidebarPref));
  CefRefPtr<CefDictionaryValue> folded = CefDictionaryValue::Create();
  for (const synctabs::FoldedEntry& e : synctabs::ParseFolded(host_->Prefs().GetString(synctabs::kSidebarFoldedPref))) {
    folded->SetBool(e.device_id, e.folded);
  }
  d->SetDictionary("folded", folded);
  // SetList takes the list over (and detaches it): set it once it is complete.
  CefRefPtr<CefListValue> list = CefListValue::Create();
  if (state != "ok") {
    d->SetList("devices", list);
    return d;
  }
  const int64_t now = NowMs();
  const std::string own = Running()->device_id();
  size_t i = 0;
  for (const sync::RemoteDeviceTabs& r : sync::TabsFromOtherDevices(profile_dir_)) {
    if (r.device_id == own) continue;
    const sync::DeviceView* dev = FindDevice(r.device_id);
    // An old copy of a device that signed in again (sync::MarkOldCopies; often this very machine after
    // its keys were lost): its tabs record is stale, the newer copy has the real tabs.
    if (dev && !dev->replaced_by.empty()) continue;
    CefRefPtr<CefDictionaryValue> dd = CefDictionaryValue::Create();
    dd->SetString("id", r.device_id);
    // Removed from the account (or revoked), once the device list is known: the UI hides it.
    dd->SetBool("removed", devices_ms_ && (!dev || dev->revoked));
    dd->SetString("name", dev && !dev->name.empty() ? dev->name : r.tabs.device_name);
    dd->SetString("platform", dev ? dev->platform : "");
    dd->SetDouble("updated", static_cast<double>(r.tabs.updated_ms));
    dd->SetDouble("lastSeen", static_cast<double>(dev ? dev->last_seen_ms : 0));
    dd->SetBool("stale", r.tabs.updated_ms <= 0 || now - r.tabs.updated_ms > kStaleMs);
    CefRefPtr<CefListValue> windows = CefListValue::Create();
    size_t wi = 0;
    for (const sync::pb::TabWindow& w : r.tabs.windows) {
      CefRefPtr<CefDictionaryValue> wd = CefDictionaryValue::Create();
      CefRefPtr<CefListValue> groups = CefListValue::Create();
      size_t gi = 0;
      for (const sync::pb::TabGroup& g : w.groups) {
        CefRefPtr<CefDictionaryValue> gd = CefDictionaryValue::Create();
        gd->SetString("id", g.group_id);
        gd->SetString("title", g.title);
        gd->SetString("color", g.color);
        gd->SetBool("collapsed", g.collapsed);
        groups->SetDictionary(gi++, gd);
      }
      CefRefPtr<CefListValue> tabs = CefListValue::Create();
      size_t ti = 0;
      for (const sync::pb::Tab& t : w.tabs) {
        if (!IsWebUrl(t.url)) continue;
        CefRefPtr<CefDictionaryValue> td = CefDictionaryValue::Create();
        td->SetString("url", t.url);
        td->SetString("title", t.custom_title.empty() ? t.title : t.custom_title);
        td->SetBool("pinned", t.pinned);
        td->SetString("group", t.group_id);
        td->SetBool("active", t.last_active_ms != 0);
        tabs->SetDictionary(ti++, td);
      }
      if (ti == 0) continue;
      wd->SetList("tabs", tabs);
      wd->SetList("groups", groups);
      windows->SetDictionary(wi++, wd);
    }
    dd->SetList("windows", windows);
    list->SetDictionary(i++, dd);
  }
  d->SetList("devices", list);
  return d;
}

std::vector<const sync::DeviceView*> SyncTabsFeature::Targets() const {
  std::vector<const sync::DeviceView*> sorted;
  Engine* e = Running();
  if (!e) return sorted;
  for (const sync::DeviceView& d : devices_) {
    // Old copies (sync::MarkOldCopies) never receive anything: not offered.
    if (!d.current && !d.revoked && d.replaced_by.empty() && d.device_id != e->device_id()) sorted.push_back(&d);
  }
  // Most recently seen first.
  std::sort(sorted.begin(), sorted.end(), [](const auto* a, const auto* b) {
    if (a->last_seen_ms != b->last_seen_ms) return a->last_seen_ms > b->last_seen_ms;
    return a->device_id < b->device_id;
  });
  return sorted;
}

bool SyncTabsFeature::SendTo(const std::string& device, const std::string& url, const std::string& title,
                             std::string* name, std::string* why) {
  sync::SendTabAdapter* st = sync::FindSendTabAdapter();
  const sync::DeviceView* dev = FindDevice(device);
  if (devices_ms_ && (!dev || dev->revoked || dev->current)) {
    *why = "That device is no longer in your sync account.";
    return false;
  }
  *why = "Sync is not running.";
  if (!st || !st->Send(device, url, title, sync::SyncIdForProfileDir(profile_dir_), why)) return false;
  *name = dev && !dev->name.empty() ? dev->name : "your other device";
  return true;
}

bool SyncTabsFeature::PageContextMenu(const TabInfo& tab, const std::string& link_url, PageMenu* menu) {
  // A link: its URL (no title known); the page: the tab's URL and title.
  const bool link = !link_url.empty();
  const std::string url = link ? link_url : tab.url;
  if (tab.is_private || tab.ghost || !IsWebUrl(url) || !Running()) return false;  // TAB-017: ghosts stay here.
  RefreshDevices(/*force=*/false);
  std::vector<std::string> ids;
  for (const sync::DeviceView* d : Targets()) {
    ids.push_back(d->device_id);
    menu->items.push_back(d->name.empty() ? "Unnamed device" : d->name);
  }
  if (ids.empty()) return false;
  menu->label = link ? "Send link to &device" : "Send page to &device";
  auto alive = alive_;
  menu->run = [this, alive, ids, url, title = link ? std::string() : tab.display_title(),
               window_id = tab.window_id](size_t k) {
    if (!*alive || k >= ids.size()) return;
    std::string name, why;
    const bool ok = SendTo(ids[k], url, title, &name, &why);
    Sent(window_id, ok ? name : std::string(), ok ? std::string() : why);
  };
  return true;
}

CefRefPtr<CefListValue> SyncTabsFeature::DevicesForSending() {
  CefRefPtr<CefListValue> l = CefListValue::Create();
  size_t i = 0;
  for (const sync::DeviceView* d : Targets()) {
    CefRefPtr<CefDictionaryValue> dd = CefDictionaryValue::Create();
    dd->SetString("id", d->device_id);
    dd->SetString("name", d->name.empty() ? "Unnamed device" : d->name);
    dd->SetString("platform", d->platform);
    dd->SetDouble("lastSeen", static_cast<double>(d->last_seen_ms));
    l->SetDictionary(i++, dd);
  }
  return l;
}

void SyncTabsFeature::Sent(int window_id, const std::string& device_name, const std::string& error) {
  // The sidebar of the sending window confirms it (palette and page menu sends have no reply UI).
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  d->SetInt("windowId", window_id);
  d->SetString("device", device_name);
  d->SetString("error", error);
  if (host_) host_->Broadcast("synctabs.sent", d);
}

void SyncTabsFeature::HandleCommand(const BridgeRequest& request, BridgeCallback callback) {
  const std::string& cmd = request.cmd;
  const CefRefPtr<CefDictionaryValue>& a = request.args;
  if (request.is_private) {
    ReplyError(callback, 403, "not available in private windows");
    return;
  }
  if (cmd == "synctabs.list") {
    RefreshDevices(/*force=*/false);
    ReplyDictionary(callback, ListReply());
  } else if (cmd == "synctabs.setSidebar") {
    // {show?: bool} and / or {deviceId, folded: bool}: prefs of this profile (every window follows
    // through synctabs.changed).
    const bool has_show = a->GetType("show") == VTYPE_BOOL;
    const bool has_fold = a->GetType("deviceId") == VTYPE_STRING || a->HasKey("folded");
    std::string device;
    if (has_fold && (a->GetType("deviceId") != VTYPE_STRING || a->GetType("folded") != VTYPE_BOOL ||
                     !synctabs::IsDeviceId(device = a->GetString("deviceId").ToString()))) {
      return ReplyError(callback, 400, "expected {deviceId, folded: bool}");
    }
    if (!has_show && !has_fold) return ReplyError(callback, 400, "expected {show?: bool, deviceId?, folded?}");
    prefs::Prefs& prefs = host_->Prefs();
    if (has_show) prefs.Set(synctabs::kSidebarPref, a->GetBool("show"));
    if (has_fold) {
      prefs.Set(synctabs::kSidebarFoldedPref,
                synctabs::WithFolded(prefs.GetString(synctabs::kSidebarFoldedPref), device, a->GetBool("folded")));
    }
    ReplyOk(callback);
  } else if (cmd == "synctabs.devices") {
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetBool("signedIn", Running() != nullptr);
    if (!Running()) {
      d->SetList("devices", CefListValue::Create());
      ReplyDictionary(callback, d);
      return;
    }
    if (devices_ms_ && NowMs() - devices_ms_ < kDevicesMaxAgeMs) {
      d->SetList("devices", DevicesForSending());
      ReplyDictionary(callback, d);
      return;
    }
    // Fetch first (menus open with the current list); fall back to the cache when offline.
    auto alive = alive_;
    Running()->ListDevices([this, alive, callback](const sync::ApiError* err, std::vector<sync::DeviceView> devices) {
      if (!*alive) return ReplyError(callback, 503, "shutting down");
      if (!err) {
        devices_ = std::move(devices);
        devices_ms_ = NowMs();
      }
      CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
      d->SetBool("signedIn", Running() != nullptr);
      d->SetList("devices", DevicesForSending());
      d->SetBool("offline", err != nullptr && devices_.empty());
      ReplyDictionary(callback, d);
    });
  } else if (cmd == "synctabs.open") {
    if (a->GetType("urls") != VTYPE_LIST) return ReplyError(callback, 400, "expected {urls: string[]}");
    CefRefPtr<CefListValue> l = a->GetList("urls");
    if (l->GetSize() == 0 || l->GetSize() > kMaxOpen) return ReplyError(callback, 400, "1 to 100 urls");
    std::vector<std::string> urls;
    for (size_t i = 0; i < l->GetSize(); ++i) {
      if (l->GetType(i) != VTYPE_STRING) return ReplyError(callback, 400, "urls must be strings");
      const std::string u = l->GetString(i).ToString();
      if (!IsWebUrl(u)) return ReplyError(callback, 400, "only http(s) urls");
      urls.push_back(u);
    }
    const bool background = a->GetType("background") == VTYPE_BOOL && a->GetBool("background");
    const bool window = a->GetType("newWindow") == VTYPE_BOOL && a->GetBool("newWindow");
    if (window) {
      host_->OpenWindow(urls, 0);
    } else {
      const int anchor = AnchorTab(request.window_id);
      for (size_t i = 0; i < urls.size(); ++i) {
        const bool front = !background && i == 0;
        host_->OpenUrl(urls[i], front ? OpenDisposition::kForegroundTab : OpenDisposition::kBackgroundTab, anchor);
      }
    }
    ReplyOk(callback);
  } else if (cmd == "synctabs.send") {
    std::string device;
    if (a->GetType("deviceId") != VTYPE_STRING || (device = a->GetString("deviceId").ToString()).empty() ||
        device.size() > 64) {
      return ReplyError(callback, 400, "expected {deviceId, tabId? | url?, title?}");
    }
    std::string url, title;
    if (a->GetType("tabId") == VTYPE_INT) {
      const int tab_id = a->GetInt("tabId");
      bool found = false;
      for (const TabInfo& t : host_->AllTabs()) {
        if (t.tab_id != tab_id) continue;
        if (t.is_private) return ReplyError(callback, 403, "tabs of private windows can't be sent");
        if (t.ghost) return ReplyError(callback, 403, "ghost tabs stay on this device");  // TAB-017
        url = t.url;
        title = t.display_title();
        found = true;
      }
      if (!found) return ReplyError(callback, 404, "unknown tab");
    } else if (a->GetType("url") == VTYPE_STRING) {
      url = a->GetString("url").ToString();
      if (a->GetType("title") == VTYPE_STRING) title = a->GetString("title").ToString();
    } else {
      // The active tab of the calling window (command palette).
      for (const TabInfo& t : host_->AllTabs()) {
        if (t.window_id == request.window_id && t.active && !t.is_private && !t.ghost) {
          url = t.url;
          title = t.display_title();
        }
      }
      if (url.empty()) return ReplyError(callback, 409, "no tab to send");
    }
    if (title.size() > 4096 || url.size() > 8192) return ReplyError(callback, 400, "too long");
    std::string name, why;
    if (!SendTo(device, url, title, &name, &why)) return ReplyError(callback, 409, why);
    if (request.page_host != "ui") Sent(request.window_id, name, "");
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetBool("ok", true);
    d->SetString("device", name);
    ReplyDictionary(callback, d);
  } else if (cmd == "synctabs.received") {
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetInt("windowId", request.window_id);
    d->SetInt("activeWindowId", host_->ActiveWindowId());
    CefRefPtr<CefListValue> l = CefListValue::Create();
    size_t i = 0;
    for (const sync::ReceivedTab& t : ReceivedHere()) {
      const sync::DeviceView* dev = FindDevice(t.sender_device_id);
      CefRefPtr<CefDictionaryValue> td = CefDictionaryValue::Create();
      td->SetString("id", t.id);
      td->SetString("url", t.url);
      td->SetString("title", t.title);
      td->SetDouble("sent", static_cast<double>(t.sent_ms));
      td->SetString("from", dev && !dev->name.empty() ? dev->name : "");
      td->SetString("platform", dev ? dev->platform : "");
      l->SetDictionary(i++, td);
    }
    d->SetList("items", l);
    ReplyDictionary(callback, d);
  } else if (cmd == "synctabs.openReceived" || cmd == "synctabs.dismissReceived") {
    if (a->GetType("id") != VTYPE_STRING) return ReplyError(callback, 400, "expected {id}");
    const std::string id = a->GetString("id").ToString();
    bool mine = false;
    for (const sync::ReceivedTab& t : ReceivedHere()) mine = mine || t.id == id;
    sync::SendTabAdapter* st = sync::FindSendTabAdapter();
    sync::ReceivedTab tab;
    if (!mine || !st || !st->Remove(id, &tab)) return ReplyError(callback, 404, "unknown tab");
    if (cmd == "synctabs.openReceived") {
      const bool background = a->GetType("background") == VTYPE_BOOL && a->GetBool("background");
      host_->OpenUrl(tab.url, background ? OpenDisposition::kBackgroundTab : OpenDisposition::kForegroundTab,
                     AnchorTab(request.window_id));
    }
    ReplyOk(callback);
  } else {
    ReplyError(callback, 404, "unknown command");
  }
}

}  // namespace

VEYRA_REGISTER_FEATURE(SyncTabsFeature);

}  // namespace veyra
