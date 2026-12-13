#include "app/core/profile_hub.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <optional>
#include <system_error>

#include "app/core/perf_markers.h"
#include "app/core/profile_files.h"
#include "app/core/profile_picker.h"
#include "app/core/settings.h"
#include "app/core/ui_scheme.h"
#include "app/core/veyra_window.h"
#include "app/services/crypto/crypto.h"
#include "app/services/util/utf8_path.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_request_context_handler.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra {
namespace {

#if defined(OS_WIN)
constexpr char kSep = '\\';
#else
constexpr char kSep = '/';
#endif

// Retries for removing a deleted profile's directory while Chromium still
// holds files (the profile is destroyed asynchronously after its context).
constexpr int kMaxRemoveAttempts = 8;
constexpr int64_t kRemoveRetryMs = 3000;

int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

std::string LowerPath(std::string s) {
  for (char& c : s) {
    if (c == '\\') c = '/';
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  while (!s.empty() && s.back() == '/') s.pop_back();
  return s;
}

// A profile context initialized: switch Chromium's own history off for it
// (ARC-021), like the global context at startup.
class ProfileContextHandler : public CefRequestContextHandler {
 public:
  void OnRequestContextInitialized(CefRefPtr<CefRequestContext> context) override {
    DisableChromiumHistory(context);
    VeyraWindow::ApplyPageDefaults(context);  // CTX-002
  }

 private:
  IMPLEMENT_REFCOUNTING(ProfileContextHandler);
};

// Integer argument (JSON numbers may arrive as int or integral double).
std::optional<int64_t> IntArg(const CefRefPtr<CefDictionaryValue>& args, const char* key) {
  switch (args->GetType(key)) {
    case VTYPE_INT:
      return args->GetInt(key);
    case VTYPE_DOUBLE: {
      const double d = args->GetDouble(key);
      if (std::isfinite(d) && std::floor(d) == d && std::fabs(d) < 9.0e15) {
        return static_cast<int64_t>(d);
      }
      return std::nullopt;
    }
    default:
      return std::nullopt;
  }
}

void ReplyStoreError(BridgeCallback callback, profiles::Error error) {
  using profiles::Error;
  switch (error) {
    case Error::kInvalidName:
      ReplyError(callback, 400, "name: 1-40 characters, no control characters");
      return;
    case Error::kDuplicateName:
      ReplyError(callback, 409, "a profile with this name exists");
      return;
    case Error::kInvalidColor:
      ReplyError(callback, 400, "color: not a palette color");
      return;
    case Error::kInvalidAvatar:
      ReplyError(callback, 400, "avatar: expected \"\" or one emoji");
      return;
    case Error::kInvalidPicture:
      ReplyError(callback, 400, "picture: expected \"\" or a WebP, PNG or JPEG data URL of at most 40 KiB");
      return;
    case Error::kNotFound:
      ReplyError(callback, 404, "unknown profile");
      return;
    case Error::kIsDefault:
      ReplyError(callback, 409, "the Default profile cannot be deleted");
      return;
    case Error::kInvalidOrder:
      ReplyError(callback, 400, "ids: every profile id exactly once");
      return;
    default:
      ReplyError(callback, 500, "storage error");
      return;
  }
}

}  // namespace

void DisableChromiumHistory(CefRefPtr<CefRequestContext> context) {
  if (!context) return;
  auto set = [&](const char* name, CefRefPtr<CefValue> value) {
    CefString error;
    if (!context->CanSetPreference(name) ||
        !context->SetPreference(name, value, error)) {
      LOG(ERROR) << "Cannot set preference " << name << ": "
                 << error.ToString();
    }
  };
  CefRefPtr<CefValue> yes = CefValue::Create();
  yes->SetBool(true);
  set("history.saving_disabled", yes);
  CefRefPtr<CefValue> never = CefValue::Create();
  never->SetInt(2);  // NETWORK_PREDICTION_NEVER
  set("net.network_prediction_options", never);
  // Chromium's built-in Google Translate stays off (docs/NETWORK_ENDPOINTS.md,
  // "Explicitly not contacted"): with it on, the first page load in a new
  // profile fetched the translate ranker model from www.gstatic.com (found by
  // tests/privacy/selftest_offline.ps1 on the profile test).
  CefRefPtr<CefValue> no = CefValue::Create();
  no->SetBool(false);
  set("translate.enabled", no);
  // PWD-002: Veyra's own password manager (app/features/passwords) is the
  // only one that offers to save or fill passwords. Chromium's (ChromePassword
  // ManagerClient, "Login Data") is switched off, with its auto sign-in and
  // its leak check (which would send hashed credentials to Google). WebAuthn
  // and passkeys do not depend on these prefs (security keys and Windows Hello
  // go through the OS WebAuthn API, PWD-007/PWD-010); cookie encryption is
  // untouched.
  set("credentials_enable_service", no);
  set("credentials_enable_autosignin", no);
  set("profile.password_manager_leak_detection", no);
  // Chromium's form autocomplete (typed values from "Web Data") showed its own
  // small dropdown under login fields next to Veyra's account chooser; the
  // owner chose one clean chooser (2026-11-26). The same pref also turns off
  // Chromium's address autofill (PWD-008: Veyra's own address autofill later).
  set("autofill.profile_enabled", no);
}

// ---------------------------------------------------------------------------
// BrowserProfile

const profiles::Profile* BrowserProfile::entry() const {
  return ProfileHub::Get().store().Find(id_);
}

std::string BrowserProfile::data_dir() const {
  return cache_path_.empty() ? std::string() : cache_path_ + "/Veyra";
}

void BrowserProfile::set_search_keywords(const std::string& source,
                                         std::vector<SearchKeyword> keywords) {
  keyword_sources_[source] = std::move(keywords);
  // Engine keywords first (they win a shared word, OMN-006), then the other
  // sources in name order.
  search_.keywords.clear();
  if (auto it = keyword_sources_.find("engines"); it != keyword_sources_.end()) {
    search_.keywords = it->second;
  }
  for (const auto& [name, list] : keyword_sources_) {
    if (name == "engines") continue;
    search_.keywords.insert(search_.keywords.end(), list.begin(), list.end());
  }
}

// ---------------------------------------------------------------------------
// ProfileHub

// static
ProfileHub& ProfileHub::Get() {
  static ProfileHub* hub = new ProfileHub();  // Lives until process exit.
  return *hub;
}

void ProfileHub::Init(const std::string& root) {
  CEF_REQUIRE_UI_THREAD();
  if (initialized_) return;
  initialized_ = true;
  root_ = root;
  if (root_.empty()) {
    LOG(ERROR) << "profiles: no user data root; the profile list is in memory only";
    store_.Load(":memory:", NowMs());
  } else {
    // OS keystore files (Windows) live under the user data root (ARC-022).
    crypto::SetKeystoreRoot(root_);
    const std::string dir = root_ + kSep + "Veyra";
    std::error_code ec;
    std::filesystem::create_directories(veyra::PathFromUtf8(dir), ec);
    store_.Load(dir + kSep + "profiles.db", NowMs());
    if (store_.recovered_from_corruption()) {
      LOG(ERROR) << "profiles: profiles.db was unreadable; started a new list "
                    "(the old file was kept as profiles.db.corrupt-*)";
    } else if (store_.unavailable()) {
      LOG(ERROR) << "profiles: profiles.db cannot be used (newer or locked); "
                    "the profile list is in memory only this time";
    }
  }
  // Deleted profiles whose directory could not be removed last time.
  const std::vector<std::string> pending = store_.pending_deletions();
  for (const std::string& dir : pending) RemoveDirectoryLater(dir, 0);
}

void ProfileHub::Shutdown() {
  CEF_REQUIRE_UI_THREAD();
  for (auto& [id, profile] : profiles_) Unload(profile.get());
  store_.Shutdown();
}

BrowserProfile* ProfileHub::Find(int64_t id) {
  if (!store_.Find(id)) return nullptr;
  auto it = profiles_.find(id);
  if (it == profiles_.end()) {
    it = profiles_.emplace(id, std::make_unique<BrowserProfile>(id)).first;
  }
  return it->second.get();
}

BrowserProfile* ProfileHub::EnsureLoaded(int64_t id) {
  CEF_REQUIRE_UI_THREAD();
  BrowserProfile* p = Find(id);
  if (!p) return nullptr;
  if (p->loaded_) return p;
  const profiles::Profile* entry = store_.Find(id);
  p->dir_ = entry->dir;
  if (p->is_default()) {
    p->context_ = CefRequestContext::GetGlobalContext();
    p->cache_path_ = p->context_ ? p->context_->GetCachePath().ToString() : std::string();
  } else {
    if (root_.empty()) return nullptr;
    p->cache_path_ = root_ + kSep + entry->dir;
    std::error_code ec;
    std::filesystem::create_directories(veyra::PathFromUtf8(p->cache_path_), ec);
    const bool first_open =
        std::find(contexts_created_.begin(), contexts_created_.end(), entry->dir) == contexts_created_.end();
    if (CleanChromiumProfile(p->cache_path_, first_open).host_lists_cleared) {
      VLOG(1) << "profiles: cleared the host lists of " << entry->dir;
    }
    if (first_open) contexts_created_.push_back(entry->dir);
    CefRequestContextSettings settings;
    CefString(&settings.cache_path) = p->cache_path_;
    settings.persist_session_cookies = true;
    p->context_ = CefRequestContext::CreateContext(settings, new ProfileContextHandler());
    if (!p->context_) {
      LOG(ERROR) << "profiles: cannot create the request context of profile " << id;
      return nullptr;
    }
    // Scheme handlers are per context; queued until the context is ready.
    RegisterUiSchemeHandler(p->context_);
  }
  // Prefs first: features register and read their keys in Start().
  p->prefs_ = std::make_unique<prefs::Prefs>();
  if (const std::string data = p->data_dir(); !data.empty()) {
    std::error_code ec;
    std::filesystem::create_directories(veyra::PathFromUtf8(data), ec);
    p->prefs_->Load(data + "/prefs.db");
  }
  perf::Mark("prefs_loaded");
  if (!p->host_) p->host_ = VeyraWindow::CreateFeatureHost(p);
  p->search_ = {};
  p->keyword_sources_.clear();
  p->features_ = std::make_unique<FeatureRegistry>();
  p->loaded_ = true;
  VLOG(1) << "profiles: loading profile " << id << " (" << entry->dir << ")";
  p->features_->StartAll(*p->host_);
  store_.Touch(id, NowMs());
  return p;
}

BrowserProfile* ProfileHub::ForContext(CefRefPtr<CefRequestContext> context) {
  if (!context) return nullptr;
  if (context->IsGlobal()) return Default();
  const std::string path = LowerPath(context->GetCachePath().ToString());
  if (path.empty()) return nullptr;  // Off-the-record (private windows).
  for (auto& [id, p] : profiles_) {
    if (!p->loaded_ || !p->context_) continue;
    if (p->context_->IsSharingWith(context) || LowerPath(p->cache_path_) == path) {
      return p.get();
    }
  }
  return nullptr;
}

void ProfileHub::ForEachLoaded(const std::function<void(BrowserProfile&)>& fn) {
  for (auto& [id, p] : profiles_) {
    if (p->loaded_) fn(*p);
  }
}

void ProfileHub::OnWindowOpened(BrowserProfile* profile, bool is_private) {
  if (!profile) return;
  ++profile->window_count_;
  if (!is_private && ++profile->normal_window_count_ == 1) UpdateOpenSet();
  if (profile->window_count_ == 1) NotifyChanged();
}

bool ProfileHub::OnWindowClosed(BrowserProfile* profile, bool is_private,
                                bool app_last) {
  if (!profile) return false;
  if (profile->window_count_ > 0) --profile->window_count_;
  if (!is_private && profile->normal_window_count_ > 0 &&
      --profile->normal_window_count_ == 0 && !app_last) {
    UpdateOpenSet();
  }
  return profile->window_count_ == 0;
}

int ProfileHub::TotalWindowCount() const {
  int n = 0;
  for (const auto& [id, p] : profiles_) n += p->window_count_;
  return n;
}

void ProfileHub::UpdateOpenSet() {
  // While quitting, the set recorded by OnQuitRequested() is kept.
  if (quitting_) return;
  std::vector<int64_t> open;
  for (const profiles::Profile& entry : store_.profiles()) {
    auto it = profiles_.find(entry.id);
    if (it != profiles_.end() && it->second->normal_window_count_ > 0) {
      open.push_back(entry.id);
    }
  }
  store_.SetOpenProfiles(std::move(open));
}

void ProfileHub::OnQuitRequested() {
  if (quitting_) return;
  UpdateOpenSet();
  quitting_ = true;
  ForEachLoaded([](BrowserProfile& p) {
    p.features().ForEach([](Feature& f) { f.OnQuitRequested(); });
  });
}

void ProfileHub::OnSessionEnding() {
  CEF_REQUIRE_UI_THREAD();
  OnQuitRequested();
  LOG(WARNING) << "The OS session is ending: saving";
  ForEachLoaded([](BrowserProfile& p) {
    p.features().ForEach([](Feature& f) { f.OnSessionEnding(); });
  });
}

void ProfileHub::Unload(BrowserProfile* profile) {
  CEF_REQUIRE_UI_THREAD();
  if (!profile || !profile->loaded_) return;
  VLOG(1) << "profiles: unloading profile " << profile->id_;
  // Features finish their writes (DbWorker::Shutdown) before anything else.
  profile->features_->ShutdownAll();
  profile->prefs_->Shutdown();
  profile->loaded_ = false;
  if (!profile->is_default() && profile->context_) {
    profile->context_->ClearSchemeHandlerFactories();
    // Releasing the last reference lets CEF destroy the Chromium profile.
    profile->context_ = nullptr;
  }
  if (profile->pending_delete_) {
    // Give Chromium a moment to close the profile's files.
    const std::string dir = profile->dir_;
    CefPostDelayedTask(TID_UI, base::BindOnce([](std::string d) {
                         ProfileHub::Get().RemoveDirectoryLater(d, 0);
                       }, dir),
                       2000);
  }
  if (!quitting_) NotifyChanged();
}

void ProfileHub::RemoveDirectoryLater(const std::string& dir, int attempt) {
  if (root_.empty() || dir.empty() || dir == profiles::kDefaultDirName) return;
  // The store only ever hands out "Profile-<slug>" names (checked on load),
  // so the path can never leave the root.
  const std::string path = root_ + kSep + dir;
  CefPostTask(TID_FILE_USER_VISIBLE,
              base::BindOnce(
                  [](std::string path, std::string dir, int attempt) {
                    std::error_code ec;
                    const std::filesystem::path p = veyra::PathFromUtf8(path);
                    if (std::filesystem::exists(p, ec)) std::filesystem::remove_all(p, ec);
                    const std::string why = ec ? ec.message() : std::string();
                    const bool gone = !std::filesystem::exists(p, ec);
                    // PRF-007: the profile's OS keystore items go with it (the
                    // password vault key, app/features/passwords).
                    if (gone && !crypto::KeystoreDelete("passwords.vault." + dir)) {
                      LOG(WARNING) << "profiles: cannot remove the keystore item of " << dir;
                    }
                    if (!gone) VLOG(1) << "profiles: cannot remove " << dir << " yet: " << why;
                    if (!gone && attempt == 0) {
                      LOG(WARNING) << "profiles: cannot remove " << dir << " yet: " << why;
                    }
                    PostToUi([dir, attempt, gone]() {
                      ProfileHub& hub = ProfileHub::Get();
                      if (gone) {
                        LOG(WARNING) << "profiles: removed deleted profile directory " << dir;
                        hub.store().ClearPendingDeletion(dir);
                      } else if (attempt + 1 < kMaxRemoveAttempts) {
                        CefPostDelayedTask(TID_UI, base::BindOnce([](std::string d, int a) {
                                             ProfileHub::Get().RemoveDirectoryLater(d, a);
                                           }, dir, attempt + 1),
                                           kRemoveRetryMs);
                      } else {
                        LOG(WARNING) << "profiles: " << dir
                                     << " is still in use; it is removed at the next start";
                      }
                    });
                  },
                  path, dir, attempt));
}

void ProfileHub::OpenProfile(int64_t id) {
  CEF_REQUIRE_UI_THREAD();
  BrowserProfile* p = Find(id);
  if (!p) return;
  if (VeyraWindow::FocusProfileWindow(p)) return;
  OpenStartupWindows(id, /*explicit_start=*/false, /*is_private=*/false);
}

void ProfileHub::OpenStartupWindows(int64_t id, bool explicit_start, bool is_private) {
  BrowserProfile* p = EnsureLoaded(id);
  if (!p) p = EnsureLoaded(profiles::kDefaultProfileId);
  if (!p) return;
  if (is_private || explicit_start || !p->features().OpenStartupWindows(p->host())) {
    VeyraWindow::Create({}, 0, is_private, p->id());
  }
}

bool ProfileHub::DeleteProfile(int64_t id, std::string* error) {
  const profiles::Profile* entry = store_.Find(id);
  if (!entry) {
    if (error) *error = "unknown profile";
    return false;
  }
  if (entry->is_default()) {
    if (error) *error = "the Default profile cannot be deleted";
    return false;
  }
  BrowserProfile* p = Find(id);
  const std::string dir = entry->dir;
  const int others = TotalWindowCount() - p->window_count_;
  if (store_.Remove(id) != profiles::Error::kNone) {
    if (error) *error = "storage error";
    return false;
  }
  LOG(WARNING) << "profiles: deleting profile " << id << " (" << dir << ")";
  p->dir_ = dir;
  if (p->window_count_ > 0 || p->loaded_) {
    // Removed once its last window is gone and its context released.
    p->pending_delete_ = true;
    if (p->window_count_ > 0) {
      // Keep the app running: a Default window opens before the last ones close.
      if (others == 0 && !ProfilePicker::IsOpen()) {
        VeyraWindow::Create({}, 0, false, profiles::kDefaultProfileId);
      }
      VeyraWindow::CloseProfileWindows(p);
    } else {
      Unload(p);
    }
  } else {
    RemoveDirectoryLater(dir, 0);
  }
  UpdateOpenSet();
  NotifyChanged();
  return true;
}

CefRefPtr<CefDictionaryValue> ProfileHub::ToValue(const profiles::Profile& entry) {
  CefRefPtr<CefDictionaryValue> v = CefDictionaryValue::Create();
  v->SetInt("id", static_cast<int>(entry.id));
  v->SetString("name", entry.name);
  v->SetString("color", entry.color);
  v->SetString("avatar", entry.avatar);
  v->SetString("picture", entry.picture);
  v->SetBool("isDefault", entry.is_default());
  auto it = profiles_.find(entry.id);
  v->SetBool("open", it != profiles_.end() && it->second->window_count_ > 0);
  v->SetDouble("createdAt", static_cast<double>(entry.created_at_ms));
  v->SetDouble("lastUsed", static_cast<double>(entry.last_used_ms));
  return v;
}

CefRefPtr<CefDictionaryValue> ProfileHub::StateFor(const BrowserProfile* profile) {
  const profiles::Profile* entry = profile ? profile->entry() : nullptr;
  if (!entry) return nullptr;
  CefRefPtr<CefDictionaryValue> v = CefDictionaryValue::Create();
  v->SetInt("id", static_cast<int>(entry->id));
  v->SetString("name", entry->name);
  v->SetString("color", entry->color);
  v->SetString("avatar", entry->avatar);
  // The picture (a data URL of a few KB) rides along so the footer paints it with the first state, without a
  // second round trip or a letter-to-picture flash. The sidebar shows it only in normal windows.
  v->SetString("picture", entry->picture);
  return v;
}

void ProfileHub::NotifyChanged() {
  VeyraWindow::OnProfilesChanged();
  ProfilePicker::OnProfilesChanged();
}

// static
bool ProfileHub::AllowCommandFromPage(const std::string& page_host,
                                      const std::string& cmd) {
  if (page_host == "settings") return true;  // Every profiles.* command.
  if (page_host == "profiles") {
    return cmd == "profiles.list" || cmd == "profiles.create" ||
           cmd == "profiles.open" || cmd == "profiles.setPickerAtStartup";
  }
  // Command palette (KEY-003): switch to a profile or add one.
  if (page_host == "palette") {
    return cmd == "profiles.list" || cmd == "profiles.create" || cmd == "profiles.open";
  }
  return false;
}

void ProfileHub::HandleCommand(const std::string& cmd,
                               CefRefPtr<CefDictionaryValue> args,
                               BrowserProfile* caller,
                               BridgeCallback callback,
                               std::function<void()> after_open) {
  CEF_REQUIRE_UI_THREAD();
  // Optional string argument: absent -> nullopt; present with another type
  // -> |bad| is set.
  bool bad = false;
  auto opt_string = [&](const char* key) -> std::optional<std::string> {
    const cef_value_type_t type = args->GetType(key);
    if (type == VTYPE_INVALID || type == VTYPE_NULL) return std::nullopt;
    if (type != VTYPE_STRING) {
      bad = true;
      return std::nullopt;
    }
    std::string s = args->GetString(key).ToString();
    if (s.size() > 256) bad = true;
    return s;
  };

  if (cmd == "profiles.list") {
    CefRefPtr<CefListValue> list = CefListValue::Create();
    for (const profiles::Profile& entry : store_.profiles()) {
      list->SetDictionary(list->GetSize(), ToValue(entry));
    }
    CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
    out->SetList("profiles", list);
    out->SetInt("currentId", caller ? static_cast<int>(caller->id()) : 0);
    out->SetBool("pickerAtStartup", store_.picker_at_startup());
    ReplyDictionary(callback, out);
  } else if (cmd == "profiles.create") {
    const std::optional<std::string> name = opt_string("name");
    const std::optional<std::string> color = opt_string("color");
    const std::optional<std::string> avatar = opt_string("avatar");
    const cef_value_type_t open_type = args->GetType("open");
    if (bad || (open_type != VTYPE_INVALID && open_type != VTYPE_NULL &&
                open_type != VTYPE_BOOL)) {
      ReplyError(callback, 400, "expected {name?, color?, avatar?: string, open?: boolean}");
      return;
    }
    if (name && !profiles::NormalizeName(*name)) {
      ReplyStoreError(callback, profiles::Error::kInvalidName);
      return;
    }
    const bool open = open_type == VTYPE_BOOL && args->GetBool("open");
    profiles::Profile created;
    const std::string root = root_;
    const profiles::Error error = store_.Create(
        name.value_or(""), color.value_or(""), avatar.value_or(""), NowMs(),
        [root](const std::string& dir) {
          std::error_code ec;
          return !root.empty() &&
                 std::filesystem::exists(veyra::PathFromUtf8(root + kSep + dir), ec);
        },
        &created);
    if (error != profiles::Error::kNone) {
      ReplyStoreError(callback, error);
      return;
    }
    LOG(WARNING) << "profiles: created profile " << created.id << " (" << created.dir << ")";
    CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
    out->SetDictionary("profile", ToValue(created));
    ReplyDictionary(callback, out);
    NotifyChanged();
    if (open) {
      const int64_t id = created.id;
      PostToUi([id]() { ProfileHub::Get().OpenProfile(id); });
    }
  } else if (cmd == "profiles.update") {
    const std::optional<int64_t> id = IntArg(args, "id");
    const std::optional<std::string> name = opt_string("name");
    const std::optional<std::string> color = opt_string("color");
    const std::optional<std::string> avatar = opt_string("avatar");
    if (!id || bad) {
      ReplyError(callback, 400, "expected {id: number, name?, color?, avatar?: string}");
      return;
    }
    if (!name && !color && !avatar) {
      ReplyError(callback, 400, "nothing to change");
      return;
    }
    std::optional<std::string_view> n, c, a;
    if (name) n = *name;
    if (color) c = *color;
    if (avatar) a = *avatar;
    const profiles::Error error = store_.Update(*id, n, c, a);
    if (error != profiles::Error::kNone) {
      ReplyStoreError(callback, error);
      return;
    }
    CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
    out->SetDictionary("profile", ToValue(*store_.Find(*id)));
    ReplyDictionary(callback, out);
    NotifyChanged();
  } else if (cmd == "profiles.setPicture") {
    // PRF-003: a picture the page cropped and re-encoded ("" removes it). Checked by signature and size
    // (profiles::IsValidPicture); the original file never reaches the browser process.
    const std::optional<int64_t> id = IntArg(args, "id");
    if (!id || args->GetType("picture") != VTYPE_STRING) {
      ReplyError(callback, 400, "expected {id: number, picture: string}");
      return;
    }
    const std::string picture = args->GetString("picture").ToString();
    const profiles::Error error = store_.SetPicture(*id, picture);
    if (error != profiles::Error::kNone) {
      ReplyStoreError(callback, error);
      return;
    }
    CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
    out->SetDictionary("profile", ToValue(*store_.Find(*id)));
    ReplyDictionary(callback, out);
    NotifyChanged();
  } else if (cmd == "profiles.delete") {
    const std::optional<int64_t> id = IntArg(args, "id");
    if (!id) {
      ReplyError(callback, 400, "expected {id: number}");
      return;
    }
    if (*id == profiles::kDefaultProfileId) {
      ReplyStoreError(callback, profiles::Error::kIsDefault);
      return;
    }
    if (!store_.Find(*id)) {
      ReplyStoreError(callback, profiles::Error::kNotFound);
      return;
    }
    // Reply first: the calling window may be one of those that close.
    ReplyOk(callback);
    const int64_t target = *id;
    PostToUi([target]() {
      std::string error;
      if (!ProfileHub::Get().DeleteProfile(target, &error)) {
        LOG(ERROR) << "profiles: delete failed: " << error;
      }
    });
  } else if (cmd == "profiles.open") {
    const std::optional<int64_t> id = IntArg(args, "id");
    if (!id) {
      ReplyError(callback, 400, "expected {id: number}");
      return;
    }
    if (!store_.Find(*id)) {
      ReplyStoreError(callback, profiles::Error::kNotFound);
      return;
    }
    ReplyOk(callback);
    const int64_t target = *id;
    PostToUi([target, after_open]() {
      ProfileHub::Get().OpenProfile(target);
      if (after_open) after_open();
    });
  } else if (cmd == "profiles.reorder") {
    if (args->GetType("ids") != VTYPE_LIST) {
      ReplyError(callback, 400, "expected {ids: number[]}");
      return;
    }
    CefRefPtr<CefListValue> list = args->GetList("ids");
    std::vector<int64_t> ids;
    for (size_t i = 0; i < list->GetSize() && i < 1000; ++i) {
      if (list->GetType(i) == VTYPE_INT) {
        ids.push_back(list->GetInt(i));
      } else if (list->GetType(i) == VTYPE_DOUBLE &&
                 std::floor(list->GetDouble(i)) == list->GetDouble(i)) {
        ids.push_back(static_cast<int64_t>(list->GetDouble(i)));
      } else {
        ReplyStoreError(callback, profiles::Error::kInvalidOrder);
        return;
      }
    }
    const profiles::Error error = store_.Reorder(ids);
    if (error != profiles::Error::kNone) {
      ReplyStoreError(callback, error);
      return;
    }
    ReplyOk(callback);
    NotifyChanged();
  } else if (cmd == "profiles.setPickerAtStartup") {
    if (args->GetType("enabled") != VTYPE_BOOL) {
      ReplyError(callback, 400, "expected {enabled: boolean}");
      return;
    }
    store_.SetPickerAtStartup(args->GetBool("enabled"));
    ReplyOk(callback);
    NotifyChanged();
  } else if (cmd == "profiles.getKeepRunning") {
    // macOS only: keep running in the Dock after the last window closes.
    CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
    out->SetBool("supported", kKeepRunningSupported);
    out->SetBool("enabled", KeepRunningWithoutWindows());
    ReplyDictionary(callback, out);
  } else if (cmd == "profiles.setKeepRunning") {
    if (args->GetType("enabled") != VTYPE_BOOL) {
      ReplyError(callback, 400, "expected {enabled: boolean}");
      return;
    }
    if (!kKeepRunningSupported) {
      ReplyError(callback, 409, "only on macOS");
      return;
    }
    store_.SetKeepRunningWithoutWindows(args->GetBool("enabled"));
    ReplyOk(callback);
  } else {
    ReplyError(callback, 404, "unknown command");
  }
}

}  // namespace veyra
