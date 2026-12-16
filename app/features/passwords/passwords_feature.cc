#include "app/features/passwords/passwords_feature.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <thread>
#include <utility>

#include "app/features/clipshare/clip_exclusions.h"
#include "app/features/passwords/core/csv.h"
#include "app/features/passwords/core/generator.h"
#include "app/features/passwords/core/messages.h"
#include "app/features/passwords/core/origin_match.h"
#include "app/features/passwords/os_auth.h"
#include "app/services/crypto/crypto.h"
#include "app/services/prefs/prefs.h"
#include "app/services/util/utf8_path.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_command_line.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra {

using passwords::LoginRef;
using passwords::MatchKind;
using passwords::SyncedPassword;
using passwords::VaultEntry;
using passwords::VaultStore;

namespace {

constexpr char kOfferToSavePref[] = "passwords.offerToSave";
constexpr char kGeneratorLengthPref[] = "passwords.generatorLength";
constexpr char kGeneratorSymbolsPref[] = "passwords.generatorSymbols";
constexpr char kChangedEvent[] = "passwords.changed";
constexpr char kFieldEvent[] = "passwords.field";
constexpr char kOfferNoticeId[] = "passwords.offer";

constexpr char kReauthGracePref[] = "passwords.reauthGraceMinutes";  // 1, 5 or 15 (core/reauth_policy.h)
constexpr int64_t kClipboardClearMs = 30 * 1000;
constexpr int64_t kSubmitSettleMs = 1500;     // After submit / "gone", when no navigation followed.
constexpr int64_t kNavigationWaitMs = 4000;   // After a navigation, without the new page's report.
constexpr int64_t kPendingMaxAgeMs = 120 * 1000;
constexpr int64_t kHintMaxAgeMs = 5 * 60 * 1000;   // Identifier typed on a first step.
constexpr int64_t kPickMaxAgeMs = 3 * 60 * 1000;   // Login picked on an identifier step.
constexpr int64_t kOfferMaxAgeMs = 5 * 60 * 1000;
constexpr size_t kMaxImportBytes = 8 * 1024 * 1024;
constexpr size_t kMaxUsername = 1024;
constexpr size_t kMaxPassword = 1024;
constexpr size_t kMaxNotes = 4096;
constexpr size_t kMaxUrl = 2048;

int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

void PostDelayedToUi(std::function<void()> task, int64_t delay_ms) {
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::function<void()> t) { t(); }, std::move(task)),
                     delay_ms);
}

void Wipe(std::string& s) { crypto::Wipe(s); }

void WipeEntry(VaultEntry& e) {
  crypto::Wipe(e.data.password);
  crypto::Wipe(e.data.notes);
  for (passwords::PreviousPassword& p : e.data.history) crypto::Wipe(p.password);
}

// A keystore item name from a profile directory name ([A-Za-z0-9._-] only).
std::string KeystoreName(const std::string& profile_dir) {
  std::string out = "passwords.vault.";
  for (char c : profile_dir) {
    const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                    c == '.' || c == '_' || c == '-';
    out.push_back(ok ? c : '_');
  }
  return out.substr(0, 128);
}

// At most |max_bytes| of UTF-8, never cutting a sequence, with an ellipsis when cut.
std::string Shorten(const std::string& s, size_t max_bytes) {
  if (s.size() <= max_bytes) return s;
  std::string out = s.substr(0, max_bytes);
  while (!out.empty() && (static_cast<unsigned char>(out.back()) & 0xC0) == 0x80) out.pop_back();
  if (!out.empty() && static_cast<unsigned char>(out.back()) >= 0xC0) out.pop_back();
  return out + "\xE2\x80\xA6";
}

// ------------------------------------------------------------ argument checks

bool GetString(CefRefPtr<CefDictionaryValue> args, const char* key, size_t max, std::string* out,
               bool required, std::string* error) {
  if (!args->HasKey(key) || args->GetType(key) == VTYPE_NULL) {
    if (required) *error = std::string(key) + " is required";
    return !required;
  }
  if (args->GetType(key) != VTYPE_STRING) {
    *error = std::string(key) + " must be a string";
    return false;
  }
  *out = args->GetString(key).ToString();
  if (out->size() > max) {
    *error = std::string(key) + " is too long";
    return false;
  }
  return true;
}

std::optional<int64_t> GetInt(CefRefPtr<CefDictionaryValue> args, const char* key) {
  if (args->GetType(key) == VTYPE_INT) return args->GetInt(key);
  if (args->GetType(key) == VTYPE_DOUBLE) {
    const double d = args->GetDouble(key);
    if (std::isfinite(d) && std::floor(d) == d && std::fabs(d) < 9.0e15) return static_cast<int64_t>(d);
  }
  return std::nullopt;
}

bool GetEntryId(CefRefPtr<CefDictionaryValue> args, std::string* id, std::string* error) {
  if (!GetString(args, "id", 64, id, true, error)) return false;
  if (!passwords::IsEntryId(*id)) {
    *error = "id must be 32 lowercase hex characters";
    return false;
  }
  return true;
}

// ------------------------------------------------------------ list entries

struct EntryInfo {
  std::string id, origin, username;
  int64_t created_ms = 0, modified_ms = 0, used_ms = 0;
  int times_used = 0;
  bool has_notes = false, weak = false, reused = false;
};

// Database thread: summaries of every live entry (decrypts them for the health checks).
std::vector<EntryInfo> Summaries(VaultStore& store) {
  std::vector<VaultEntry> all = store.All(false);
  std::vector<std::string> pws;
  for (const VaultEntry& e : all) pws.push_back(e.data.password);
  std::map<std::string, int> counts = passwords::CountPasswords(pws);
  std::vector<EntryInfo> out;
  for (VaultEntry& e : all) {
    EntryInfo i;
    i.id = e.data.entry_id;
    i.origin = e.data.origin;
    i.username = e.data.username;
    i.created_ms = e.data.created_ms;
    i.modified_ms = e.data.modified_ms;
    i.used_ms = e.used_ms;
    i.times_used = e.times_used;
    i.has_notes = !e.data.notes.empty();
    i.weak = passwords::IsWeak(e.data.password);
    auto it = counts.find(e.data.password);
    i.reused = it != counts.end() && it->second > 1;
    out.push_back(std::move(i));
    WipeEntry(e);
  }
  for (std::string& p : pws) Wipe(p);
  std::sort(out.begin(), out.end(), [](const EntryInfo& a, const EntryInfo& b) {
    const std::string ha = passwords::OriginHost(a.origin), hb = passwords::OriginHost(b.origin);
    return ha != hb ? ha < hb : a.username < b.username;
  });
  return out;
}

std::optional<EntryInfo> SummaryOf(VaultStore& store, const std::string& id) {
  for (EntryInfo& i : Summaries(store)) {
    if (i.id == id) return i;
  }
  return std::nullopt;
}

CefRefPtr<CefDictionaryValue> EntryValue(const EntryInfo& i) {
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  d->SetString("id", i.id);
  d->SetString("origin", i.origin);
  d->SetString("host", passwords::OriginHost(i.origin));
  d->SetString("username", i.username);
  d->SetDouble("createdMs", static_cast<double>(i.created_ms));
  d->SetDouble("modifiedMs", static_cast<double>(i.modified_ms));
  d->SetDouble("usedMs", static_cast<double>(i.used_ms));
  d->SetInt("timesUsed", i.times_used);
  d->SetBool("hasNotes", i.has_notes);
  d->SetBool("weak", i.weak);
  d->SetBool("reused", i.reused);
  return d;
}

// Database thread: entry |id| under |username|. Origin and username are fixed per entry (the sync
// natural ID), so a new entry replaces it: same origin, password (or |password| when given, the old
// one then going into the history), notes (or |notes|), history, creation date and use counts; the
// old entry becomes a tombstone. Appends the tombstone and the new entry to |changes|, in that
// order, and sets |new_id|. Returns 0, 404 (no such live entry), 409 (|username| is taken for the
// origin) or 500.
int ReplaceUsername(VaultStore& store, const std::string& id, const std::string& username,
                    const std::string* password, const std::string* notes, int64_t now,
                    std::vector<VaultEntry>* changes, std::string* new_id) {
  std::optional<VaultEntry> e = store.Get(id);
  if (!e || e->data.deleted) {
    if (e) WipeEntry(*e);
    return 404;
  }
  int code = 0;
  if (std::optional<VaultEntry> other = store.FindLogin(e->data.origin, username)) {
    WipeEntry(*other);
    code = 409;
  } else {
    VaultEntry n;
    n.data.origin = e->data.origin;
    n.data.username = username;
    n.data.password = password ? *password : e->data.password;
    n.data.notes = notes ? *notes : e->data.notes;
    n.data.history = e->data.history;
    if (password && *password != e->data.password) {
      n.data.history.insert(n.data.history.begin(), {e->data.password, now});
      if (n.data.history.size() > passwords::kMaxHistory) n.data.history.resize(passwords::kMaxHistory);
    }
    n.data.created_ms = e->data.created_ms;
    n.data.modified_ms = now;
    n.used_ms = e->used_ms;
    n.times_used = e->times_used;
    if (store.Add(n) != VaultStore::AddResult::kOk) {
      code = 500;
      WipeEntry(n);
    } else {
      *new_id = n.data.entry_id;
      if (std::optional<VaultEntry> t = store.Delete(id, now)) changes->push_back(std::move(*t));
      changes->push_back(std::move(n));
    }
  }
  WipeEntry(*e);
  return code;
}

class FileDialogCallback : public CefRunFileDialogCallback {
 public:
  explicit FileDialogCallback(std::function<void(std::string)> done) : done_(std::move(done)) {}
  void OnFileDialogDismissed(const std::vector<CefString>& file_paths) override {
    if (done_) done_(file_paths.empty() ? std::string() : file_paths[0].ToString());
    done_ = nullptr;
  }

 private:
  std::function<void(std::string)> done_;
  IMPLEMENT_REFCOUNTING(FileDialogCallback);
};

}  // namespace

PasswordsFeature::PasswordsFeature() : shared_(std::make_shared<Shared>()) {}

PasswordsFeature::~PasswordsFeature() { Shutdown(); }

void PasswordsFeature::Start(FeatureHost& host) {
  CEF_REQUIRE_UI_THREAD();
  host_ = &host;
  shared_->alive = true;
  shared_->feature = this;
  prefs::Prefs& prefs = host.Prefs();
  prefs.Register(kOfferToSavePref, true);
  prefs.Register(kGeneratorLengthPref, int64_t{passwords::kDefaultGeneratedLength});
  prefs.Register(kGeneratorSymbolsPref, true);
  prefs.Register(kReauthGracePref, int64_t{passwords::kDefaultGraceMinutes});

  // DataDir = <root>/<profile dir>/Veyra.
  const std::string dir = host.DataDir();
  std::string root;
  if (!dir.empty()) {
    const std::filesystem::path veyra_dir = PathFromUtf8(dir);
    const std::u8string profile = veyra_dir.parent_path().filename().u8string();
    profile_dir_.assign(profile.begin(), profile.end());
    const std::u8string r = veyra_dir.parent_path().parent_path().u8string();
    root.assign(r.begin(), r.end());
  }
  if (!root.empty()) crypto::SetKeystoreRoot(root);  // Idempotent (also set by the profile hub).
  worker_ = std::make_unique<db::DbWorker>(
      dir.empty() ? ":memory:" : dir + "/passwords.db", VaultStore::Migrations(),
      [](const std::string& error) { LOG(ERROR) << "Password database unavailable: " << error; });
  const std::string key_name = profile_dir_.empty() ? std::string() : KeystoreName(profile_dir_);
  std::shared_ptr<Shared> shared = shared_;
  Post([shared, key_name](VaultStore& store) {
    passwords::KeystoreOps ops;
    if (!key_name.empty()) {
      ops.get = [key_name] { return crypto::KeystoreRead(key_name); };
      ops.put = [key_name](const passwords::Bytes& key) { return crypto::KeystorePut(key_name, key); };
    }
    const VaultStore::State state = store.Unlock(ops);
    if (state == VaultStore::State::kLocked) {
      LOG(ERROR) << "Password vault locked: its key is not in this computer's keystore";
    } else if (state == VaultStore::State::kKeystoreError) {
      LOG(ERROR) << "Password vault: the OS keystore refused its key (nothing changed; tried again at the next start)";
    } else if (state == VaultStore::State::kUnavailable) {
      LOG(ERROR) << "Password vault unavailable";
    }
    store.Maintain(NowMs());
    std::vector<LoginRef> logins = store.Logins();
    const int never = static_cast<int>(store.NeverList().size());
    PostToUi([shared, state, logins = std::move(logins), never]() mutable {
      if (!shared->alive) return;
      PasswordsFeature* f = shared->feature;
      f->state_ = state;
      f->unlocked_ = true;
      f->cache_ = std::move(logins);
      f->never_count_ = never;
      f->NotifyChanged();
    });
  });
  if (!profile_dir_.empty()) passwords::RegisterPasswordSyncSource(profile_dir_, this);
#if VEYRA_TEST_HOOKS  // passwords_selftest.cc: test builds only.
  reauth_test_ = CefCommandLine::GetGlobalCommandLine()->HasSwitch("veyra-reauth-test");
  if (CefCommandLine::GetGlobalCommandLine()->HasSwitch("veyra-passwords-test")) {
    skip_reauth_ = true;  // Never the owner's real OS prompt in an automated run.
    TestStart();
  }
#endif
}

void PasswordsFeature::Shutdown() {
  if (!worker_) return;
  if (!profile_dir_.empty() && passwords::FindPasswordSyncSource(profile_dir_) == this) {
    passwords::UnregisterPasswordSyncSource(profile_dir_);
  }
  DropOffer();
  for (auto& [id, st] : tabs_) {
    if (st.pending) Wipe(st.pending->password);
  }
  tabs_.clear();
  sync_observer_ = nullptr;
  shared_->alive = false;
  shared_->feature = nullptr;
  worker_->Shutdown();
  worker_.reset();
  store_.reset();
}

void PasswordsFeature::Post(std::function<void(VaultStore&)> task) {
  if (!worker_) return;
  worker_->Post([this, task = std::move(task)](db::Database& db) {
    // The worker is joined before |this| goes away.
    if (!store_) store_ = std::make_unique<VaultStore>(db, [](size_t n) { return crypto::RandomBytes(n); });
    task(*store_);
  });
}

bool PasswordsFeature::Ready() const { return unlocked_ && state_ == VaultStore::State::kOk; }

void PasswordsFeature::NotifyChanged() {
  if (host_) host_->Broadcast(kChangedEvent, CefDictionaryValue::Create());
}

void PasswordsFeature::NotifyLocal(const VaultEntry& entry) {
  if (sync_observer_) sync_observer_(entry.data);
}

// After a change on the database thread: the new cache, the event, the sync observer.
void PasswordsFeature::RefreshCache() {
  std::shared_ptr<Shared> shared = shared_;
  Post([shared](VaultStore& store) {
    std::vector<LoginRef> logins = store.Logins();
    const int never = static_cast<int>(store.NeverList().size());
    PostToUi([shared, logins = std::move(logins), never]() mutable {
      if (!shared->alive) return;
      shared->feature->cache_ = std::move(logins);
      shared->feature->never_count_ = never;
      shared->feature->NotifyChanged();
    });
  });
}

// ------------------------------------------------------------ tab events

void PasswordsFeature::OnTabClosed(const TabInfo& info, bool window_closing) {
  auto it = tabs_.find(info.tab_id);
  if (it == tabs_.end()) return;
  if (it->second.pending) Wipe(it->second.pending->password);
  tabs_.erase(it);
}

void PasswordsFeature::OnFrameLoadStart(const TabInfo& info, CefRefPtr<CefFrame> frame) {
  if (!frame || !frame->IsMain()) return;
  tabs_[info.tab_id].browser = frame->GetBrowser();
}

void PasswordsFeature::OnTabNavigated(const TabInfo& info, NavigationKind kind) {
  auto it = tabs_.find(info.tab_id);
  if (it == tabs_.end()) return;
  TabState& st = it->second;
  const bool had_field = st.field != "none";
  st.focus_frame.clear();
  st.focus_origin.clear();
  st.field = "none";
  st.step.clear();
  // (The identifier hint and the pick stay: the password step may be the next document.)
  if (had_field && host_) {
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetInt("tabId", info.tab_id);
    d->SetString("field", "none");
    d->SetInt("accounts", 0);
    host_->Broadcast(kFieldEvent, d);
  }
  if (st.pending && (kind == NavigationKind::kTyped || kind == NavigationKind::kBackForward)) {
    // The user left the page on their own (address bar, bookmark, back): not a sign-in.
    Wipe(st.pending->password);
    st.pending.reset();
    return;
  }
  if (st.pending && NowMs() - st.pending->at_ms < kPendingMaxAgeMs && !st.pending->navigated) {
    // The sign-in navigated: wait for the new document (a login form again = it failed).
    st.pending->navigated = true;
    st.pending->at_ms = NowMs();
    DecideLater(info.tab_id, st.pending->seq, kNavigationWaitMs);
  }
}

void PasswordsFeature::OnTabTitleChanged(const TabInfo& info) {
#if VEYRA_TEST_HOOKS
  if (test_) TestOnTitle(info);
#endif
}

bool PasswordsFeature::OnFrameMessage(const TabInfo& info, CefRefPtr<CefFrame> frame,
                                      CefRefPtr<CefProcessMessage> message) {
  const std::string name = message->GetName().ToString();
  if (name.rfind("veyra.pwd.", 0) != 0) return false;
  // The origin is the frame's committed URL as the browser knows it, never page data.
  const std::optional<std::string> origin = passwords::WebOriginOfUrl(frame->GetURL().ToString());
  if (!origin) return true;
  CefRefPtr<CefBrowser> browser = frame->GetBrowser();
  if (!browser) return true;
  CefRefPtr<CefFrame> main = browser->GetMainFrame();
  const std::optional<std::string> top =
      main ? passwords::WebOriginOfUrl(main->GetURL().ToString()) : std::nullopt;
  // Main frame or same-site subframes only (never a cross-site frame).
  if (!frame->IsMain() && (!top || !passwords::FrameAllowed(*origin, *top))) {
#if VEYRA_TEST_HOOKS
    ++test_refused_frame_messages_;
#endif
    return true;
  }
  tabs_[info.tab_id].browser = browser;
  CefRefPtr<CefListValue> args = message->GetArgumentList();
  if (name == passwords::kFocusMessage) {
    if (args->GetSize() >= 1 && args->GetType(0) == VTYPE_STRING) {
      const std::string role = args->GetString(0).ToString();
      std::string step =
          args->GetSize() >= 2 && args->GetType(1) == VTYPE_STRING ? args->GetString(1).ToString() : "";
      if (step != "identifier" && step != "password") step.clear();
      if (role == "login" || role == "new" || role == "none") OnFocus(info, frame, *origin, role, step);
    }
  } else if (name == passwords::kCaptureMessage) {
    OnCapture(info, frame, *origin, args);
  } else if (name == passwords::kFormsMessage) {
    if (frame->IsMain() && args->GetSize() >= 1 && args->GetType(0) == VTYPE_BOOL) {
      const bool deep = args->GetSize() >= 2 && args->GetType(1) == VTYPE_BOOL && args->GetBool(1);
      OnFormsReport(info, frame, args->GetBool(0), deep);
    }
  }
  return true;
}

// ------------------------------------------------------------ fill side

std::vector<PasswordsFeature::Account> PasswordsFeature::AccountsFor(const std::string& frame_origin) const {
  std::vector<Account> out;
  std::vector<std::pair<int64_t, Account>> exact, same_site;
  for (const LoginRef& ref : cache_) {
    const MatchKind kind = passwords::MatchOrigin(ref.origin, frame_origin);
    if (kind == MatchKind::kNone) continue;
    Account a{ref.id, ref.username, passwords::OriginHost(ref.origin), kind == MatchKind::kExact};
    (a.exact ? exact : same_site).push_back({ref.used_ms, std::move(a)});
  }
  auto by_use = [](const auto& a, const auto& b) {
    return a.first != b.first ? a.first > b.first : a.second.username < b.second.username;
  };
  std::sort(exact.begin(), exact.end(), by_use);
  std::sort(same_site.begin(), same_site.end(), by_use);
  for (auto& [t, a] : exact) out.push_back(std::move(a));
  for (auto& [t, a] : same_site) out.push_back(std::move(a));
  return out;
}

CefRefPtr<CefFrame> PasswordsFeature::FocusedFrame(int tab_id, std::string* origin) const {
  auto it = tabs_.find(tab_id);
  if (it == tabs_.end() || !it->second.browser || it->second.focus_frame.empty()) return nullptr;
  CefRefPtr<CefFrame> frame = it->second.browser->GetFrameByIdentifier(it->second.focus_frame);
  if (!frame || !frame->IsValid()) return nullptr;
  // Still the document the field was focused in (same origin), and still allowed in its page.
  const std::optional<std::string> now = passwords::WebOriginOfUrl(frame->GetURL().ToString());
  if (!now || *now != it->second.focus_origin) return nullptr;
  if (!frame->IsMain()) {
    CefRefPtr<CefFrame> main = it->second.browser->GetMainFrame();
    const std::optional<std::string> top =
        main ? passwords::WebOriginOfUrl(main->GetURL().ToString()) : std::nullopt;
    if (!top || !passwords::FrameAllowed(*now, *top)) return nullptr;
  }
  if (origin) *origin = *now;
  return frame;
}

std::string PasswordsFeature::FrameOriginForTab(int tab_id, const TabInfo* info) const {
  std::string origin;
  if (FocusedFrame(tab_id, &origin)) return origin;
  if (info) return passwords::WebOriginOfUrl(info->url).value_or(std::string());
  return {};
}

std::string PasswordsFeature::PreselectFor(const TabState& st, const std::string& origin) const {
  const int64_t now = NowMs();
  const std::vector<Account> accounts = AccountsFor(origin);
  if (!st.pick_id.empty() && now - st.pick_ms < kPickMaxAgeMs &&
      passwords::FrameAllowed(origin, st.pick_origin)) {
    for (const Account& a : accounts) {
      if (a.id == st.pick_id) return a.id;
    }
  }
  if (!st.hint_username.empty() && now - st.hint_ms < kHintMaxAgeMs &&
      passwords::FrameAllowed(origin, st.hint_origin)) {
    for (const Account& a : accounts) {
      if (a.username == st.hint_username) return a.id;
    }
  }
  return {};
}

void PasswordsFeature::OnFocus(const TabInfo& info, CefRefPtr<CefFrame> frame,
                               const std::string& origin, const std::string& role,
                               const std::string& step) {
  TabState& st = tabs_[info.tab_id];
  if (role != "none") {
    // Kept after the field loses focus: the user moves to the sidebar to pick a login.
    st.focus_frame = frame->GetIdentifier().ToString();
    st.focus_origin = origin;
    st.field = role;
    st.step = role == "login" ? step : std::string();
  }
  if (!host_) return;
  const std::vector<Account> accounts =
      role == "none" || !Ready() ? std::vector<Account>() : AccountsFor(origin);
  bool filled = false;
  // The password step after the user picked a login on the identifier step of this tab: the same
  // origin (exact), within a few minutes, that login still one this frame may receive. Once.
  if (role == "login" && step == "password" && !st.pick_id.empty() &&
      NowMs() - st.pick_ms < kPickMaxAgeMs && st.pick_origin == origin &&
      std::any_of(accounts.begin(), accounts.end(), [&](const Account& a) { return a.id == st.pick_id; })) {
    const std::string id = st.pick_id;
    st.pick_id.clear();
    filled = true;
    SendLogin(info.tab_id, id, origin, [](int, bool) {});
  }
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  d->SetInt("tabId", info.tab_id);
  d->SetString("field", role);
  d->SetInt("accounts", static_cast<int>(accounts.size()));
  if (role == "login") {
    if (filled) {
      d->SetBool("filled", true);  // The chooser does not open for a login filled already.
    } else if (const std::string pre = PreselectFor(st, origin); !pre.empty()) {
      d->SetString("preselect", pre);
    }
  }
  host_->Broadcast(kFieldEvent, d);
}

// ------------------------------------------------------------ capture side

void PasswordsFeature::OnCapture(const TabInfo& info, CefRefPtr<CefFrame> frame,
                                 const std::string& origin, CefRefPtr<CefListValue> args) {
  if (args->GetSize() < 4) return;
  for (size_t i = 0; i < 4; ++i) {
    if (args->GetType(i) != VTYPE_STRING) return;
  }
  const std::string kind = args->GetString(0).ToString();
  std::string username = args->GetString(1).ToString();
  std::string password = args->GetString(2).ToString();
  std::string new_password = args->GetString(3).ToString();
  auto wipe_all = [&] {
    Wipe(password);
    Wipe(new_password);
  };
  // INC-001: nothing is captured from private tabs. The user can turn saving off.
  if (info.is_private || !Ready() || !host_ || !host_->Prefs().GetBool(kOfferToSavePref) ||
      username.size() > passwords::kMaxFieldBytes || password.size() > passwords::kMaxFieldBytes ||
      new_password.size() > passwords::kMaxFieldBytes) {
    wipe_all();
    return;
  }
  TabState& st = tabs_[info.tab_id];
  const int64_t now = NowMs();
  if (kind == "gone") {
    wipe_all();
    if (st.pending && !st.pending->ready && !st.pending->navigated && st.pending->origin == origin) {
      st.pending->ready = true;
      DecideLater(info.tab_id, st.pending->seq, kSubmitSettleMs);
    }
    return;
  }
  if (kind != "submit" && kind != "pending") {
    wipe_all();
    return;
  }
  if (password.empty() && new_password.empty()) {
    // Identifier-first sign-in: remember the username for the password step (this tab, this site).
    if (!username.empty()) {
      st.hint_username = username;
      st.hint_origin = origin;
      st.hint_ms = now;
      // Another account than the one picked on this step: the pick no longer applies.
      if (!st.pick_id.empty()) {
        auto ref = std::find_if(cache_.begin(), cache_.end(),
                                [&](const LoginRef& r) { return r.id == st.pick_id; });
        if (ref == cache_.end() || (!ref->username.empty() && ref->username != username)) {
          st.pick_id.clear();
        }
      }
    }
    return;
  }
  Pending p;
  p.origin = origin;
  p.username = username;
  p.password = new_password.empty() ? password : new_password;
  wipe_all();
  if (p.username.empty() && !st.hint_username.empty() && now - st.hint_ms < kHintMaxAgeMs &&
      passwords::FrameAllowed(origin, st.hint_origin)) {
    p.username = st.hint_username;
  }
  p.at_ms = now;
  p.ready = kind == "submit";
  p.shadow =
      args->GetSize() >= 5 && args->GetType(4) == VTYPE_STRING && args->GetString(4) == "shadow";
  p.seq = ++pending_seq_;
  if (st.pending) {
    // A newer submit of the same tab replaces the older one (a click, then the form's submit).
    if (st.pending->navigated) {
      Wipe(p.password);
      return;  // Already navigating away with the first one.
    }
    Wipe(st.pending->password);
  }
  st.pending = std::move(p);
  const int seq = st.pending->seq;
  if (st.pending->ready) DecideLater(info.tab_id, seq, kSubmitSettleMs);
  DecideLater(info.tab_id, seq, kPendingMaxAgeMs);
}

void PasswordsFeature::OnFormsReport(const TabInfo& info,
                                     CefRefPtr<CefFrame> frame,
                                     bool has_password,
                                     bool deep) {
  auto it = tabs_.find(info.tab_id);
  if (it == tabs_.end() || !it->second.pending || !it->second.pending->navigated) return;
  const std::optional<std::string> origin = passwords::WebOriginOfUrl(frame->GetURL().ToString());
  Pending& pending = *it->second.pending;
  if (!has_password && !deep && pending.shadow && !pending.scan_asked && origin &&
      *origin == pending.origin) {
    // The sign-in was in a shadow root: the new page's login form (if it came back) may be in one
    // too, rendered after the document loaded. Ask the page to look; without an answer the
    // navigation timeout (Decide) offers anyway.
    pending.scan_asked = true;
    frame->SendProcessMessage(PID_RENDERER, CefProcessMessage::Create(passwords::kScanMessage));
    return;
  }
  Pending p = std::move(pending);
  it->second.pending.reset();
  if (has_password && origin && *origin == p.origin) {
    // Back at a login form of the same site: the sign-in failed.
    Wipe(p.password);
    return;
  }
  OfferToSave(std::move(p));
}

void PasswordsFeature::DecideLater(int tab_id, int seq, int64_t delay_ms) {
  std::shared_ptr<Shared> shared = shared_;
  PostDelayedToUi(
      [shared, tab_id, seq] {
        if (shared->alive) shared->feature->Decide(tab_id, seq);
      },
      delay_ms);
}

void PasswordsFeature::Decide(int tab_id, int seq) {
  auto it = tabs_.find(tab_id);
  if (it == tabs_.end() || !it->second.pending || it->second.pending->seq != seq) return;
  Pending& p = *it->second.pending;
  const int64_t age = NowMs() - p.at_ms;
  // Navigated: the new page never reported, offer anyway. Submitted (or the field went away)
  // without a navigation: offer once things settled. Otherwise forget it after a while.
  const bool offer = p.navigated ? age >= kNavigationWaitMs - 100
                                 : p.ready && age >= kSubmitSettleMs - 100;
  const bool expired = age >= kPendingMaxAgeMs - 100;
  if (!offer && !expired) return;
  Pending taken = std::move(p);
  it->second.pending.reset();
  if (offer) {
    OfferToSave(std::move(taken));
  } else {
    Wipe(taken.password);
  }
}

void PasswordsFeature::OfferToSave(Pending pending) {
  std::shared_ptr<Shared> shared = shared_;
  Post([shared, pending = std::move(pending)](VaultStore& store) mutable {
    if (store.IsNever(pending.origin)) {
      Wipe(pending.password);
      return;
    }
    Offer offer;
    std::optional<VaultEntry> existing = store.FindLogin(pending.origin, pending.username);
    if (existing) {
      const bool same = existing->data.password == pending.password;
      if (same) store.MarkUsed(existing->data.entry_id, NowMs());
      const std::string id = existing->data.entry_id;
      WipeEntry(*existing);
      if (same) {
        Wipe(pending.password);
        return;
      }
      offer.update_id = id;
    } else if (!pending.username.empty()) {
      // An entry of this origin saved without a username (the password step of an identifier-first
      // sign-in, before Veyra knew the identifier): with the same password it is this login.
      if (std::optional<VaultEntry> blank = store.FindLogin(pending.origin, "")) {
        if (blank->data.password == pending.password) offer.rename_id = blank->data.entry_id;
        WipeEntry(*blank);
      }
    } else {
      // No username known: a login of this origin with this password is already saved.
      bool known = false;
      for (VaultEntry& e : store.All(false)) {
        if (!known && e.data.origin == pending.origin && e.data.password == pending.password) {
          known = true;
          store.MarkUsed(e.data.entry_id, NowMs());
        }
        WipeEntry(e);
      }
      if (known) {
        Wipe(pending.password);
        return;
      }
    }
    offer.origin = pending.origin;
    offer.username = pending.username;
    offer.password = std::move(pending.password);
    PostToUi([shared, offer = std::move(offer)]() mutable {
      if (shared->alive) {
        shared->feature->ShowOffer(std::move(offer));
      } else {
        Wipe(offer.password);
      }
    });
  });
}

void PasswordsFeature::ShowOffer(Offer offer) {
  DropOffer();
  if (!host_) {
    Wipe(offer.password);
    return;
  }
  const std::string host = passwords::OriginHost(offer.origin);
  const std::string user = Shorten(offer.username, 60);  // Typed into the page: shown, not trusted.
  const bool update = !offer.update_id.empty() || !offer.rename_id.empty();
  Notice notice;
  notice.id = kOfferNoticeId;
  if (!offer.rename_id.empty()) {
    notice.text = "Update the saved password for " + host + " with username " + user + "?";
  } else if (update) {
    notice.text = "Update the saved password for " + (user.empty() ? std::string("this login") : user) +
                  " on " + host + "?";
  } else {
    notice.text = user.empty() ? "Save password for " + host + "?"
                               : "Save password for " + user + " on " + host + "?";
  }
  const int seq = ++offer_seq_;
  std::shared_ptr<Shared> shared = shared_;
  notice.actions.push_back({update ? "Update" : "Save", [shared, seq] {
                              if (shared->alive && shared->feature->offer_seq_ == seq) {
                                shared->feature->AcceptOffer();
                              }
                            }});
  if (!update) {
    notice.actions.push_back({"Never for this site", [shared, seq] {
                                if (shared->alive && shared->feature->offer_seq_ == seq) {
                                  shared->feature->NeverForOffer();
                                }
                              }});
  }
  offer_ = std::move(offer);
  host_->ShowNotice(notice);
  // Closing the notice (Not now) or ignoring it: the credentials are forgotten after a while.
  PostDelayedToUi(
      [shared, seq] {
        if (shared->alive && shared->feature->offer_seq_ == seq) shared->feature->DropOffer();
      },
      kOfferMaxAgeMs);
#if VEYRA_TEST_HOOKS
  if (test_) TestOnOffer();
#endif
}

void PasswordsFeature::DropOffer() {
  if (!offer_) return;
  Wipe(offer_->password);
  offer_.reset();
  ++offer_seq_;
  if (host_) host_->HideNotice(kOfferNoticeId);
}

void PasswordsFeature::AcceptOffer() {
  if (!offer_) return;
  Offer o = std::move(*offer_);
  offer_.reset();
  ++offer_seq_;
  if (host_) host_->HideNotice(kOfferNoticeId);
  std::shared_ptr<Shared> shared = shared_;
  Post([shared, o = std::move(o)](VaultStore& store) mutable {
    const int64_t now = NowMs();
    std::optional<VaultEntry> changed;
    std::vector<VaultEntry> changes;  // A username given to an entry: its tombstone and the new one.
    if (!o.rename_id.empty()) {
      std::string new_id;
      ReplaceUsername(store, o.rename_id, o.username, &o.password, nullptr, now, &changes, &new_id);
      if (!changes.empty()) store.MarkUsed(new_id, now);
    } else if (!o.update_id.empty()) {
      changed = store.SetPassword(o.update_id, o.password, now);
    } else {
      VaultEntry e;
      e.data.origin = o.origin;
      e.data.username = o.username;
      e.data.password = o.password;
      e.data.created_ms = now;
      e.data.modified_ms = now;
      e.used_ms = now;
      e.times_used = 1;
      const VaultStore::AddResult r = store.Add(e);
      if (r == VaultStore::AddResult::kOk) {
        changed = std::move(e);
      } else if (r == VaultStore::AddResult::kConflict) {
        if (std::optional<VaultEntry> ex = store.FindLogin(o.origin, o.username)) {
          changed = store.SetPassword(ex->data.entry_id, o.password, now);
          WipeEntry(*ex);
        }
      } else {
        WipeEntry(e);
      }
    }
    Wipe(o.password);
    if (changed) changes.push_back(std::move(*changed));
    std::vector<LoginRef> logins = store.Logins();
    PostToUi([shared, changes = std::move(changes), logins = std::move(logins)]() mutable {
      if (shared->alive) {
        PasswordsFeature* f = shared->feature;
        f->cache_ = std::move(logins);
        f->NotifyChanged();
        for (const VaultEntry& c : changes) f->NotifyLocal(c);
        if (changes.empty()) LOG(ERROR) << "Could not save the password";
      }
      for (VaultEntry& c : changes) WipeEntry(c);
    });
  });
}

void PasswordsFeature::NeverForOffer() {
  if (!offer_) return;
  const std::string origin = offer_->origin;
  DropOffer();
  Post([origin](VaultStore& store) { store.AddNever(origin, NowMs()); });
  RefreshCache();
}

// ------------------------------------------------------------ sync source

void PasswordsFeature::GetAll(std::function<void(std::vector<SyncedPassword>)> done) {
  if (!worker_) {
    PostToUi([done] { done({}); });
    return;
  }
  std::shared_ptr<Shared> shared = shared_;
  Post([shared, done = std::move(done)](VaultStore& store) mutable {
    std::vector<SyncedPassword> out;
    for (VaultEntry& e : store.All(true)) out.push_back(std::move(e.data));
    PostToUi([out = std::move(out), done = std::move(done)]() mutable {
      done(std::move(out));
      for (SyncedPassword& p : out) {
        crypto::Wipe(p.password);
        crypto::Wipe(p.notes);
      }
    });
  });
}

void PasswordsFeature::ApplyFromSync(const SyncedPassword& entry, std::function<void(bool)> done) {
  if (!worker_ || !passwords::IsEntryId(entry.entry_id) ||
      (!entry.deleted && (entry.origin.empty() || entry.origin.size() > kMaxUrl))) {
    PostToUi([done] { done(false); });
    return;
  }
  std::shared_ptr<Shared> shared = shared_;
  Post([shared, entry, done = std::move(done)](VaultStore& store) mutable {
    VaultEntry e;
    e.data = entry;
    if (e.data.history.size() > passwords::kMaxHistory) e.data.history.resize(passwords::kMaxHistory);
    // Local-only fields survive.
    if (std::optional<VaultEntry> old = store.Get(entry.entry_id)) {
      e.used_ms = old->used_ms;
      e.times_used = old->times_used;
      WipeEntry(*old);
    }
    if (e.data.deleted) e.deleted_ms = e.data.modified_ms ? e.data.modified_ms : NowMs();
    const bool ok = store.Put(e);
    WipeEntry(e);
    std::vector<LoginRef> logins = store.Logins();
    PostToUi([shared, ok, done = std::move(done), logins = std::move(logins)]() mutable {
      if (shared->alive) {
        // Not the local-change observer: sync's own write must not echo.
        shared->feature->cache_ = std::move(logins);
        shared->feature->NotifyChanged();
      }
      done(ok);
    });
  });
}

void PasswordsFeature::SetLocalChangeObserver(std::function<void(const SyncedPassword&)> observer) {
  sync_observer_ = std::move(observer);
}

// ------------------------------------------------------------ re-auth, clipboard

void PasswordsFeature::WithReauth(BridgeCallback callback, passwords::ReauthAction action,
                                  std::function<void()> then) {
#if VEYRA_TEST_HOOKS
  if (skip_reauth_ && !reauth_test_) {
    then();
    return;
  }
  const uint64_t epoch = reauth_test_ ? reauth_test_epoch_ : passwords::ReauthLockEpoch();
#else
  const uint64_t epoch = passwords::ReauthLockEpoch();
#endif
  if (passwords::GraceCovers(NowMs(), reauth_until_ms_, reauth_epoch_, epoch)) {
    then();
    return;
  }
  reauth_until_ms_ = 0;  // Expired, or the screen was locked since: ask again.
  const bool test_prompt =
#if VEYRA_TEST_HOOKS
      reauth_test_;
#else
      false;
#endif
  if (!test_prompt && std::string(passwords::ReauthPlatform()) == "none") {
    ReplyError(callback, 401, "re-authentication failed");
    return;
  }
  if (reauth_running_) {
    ReplyError(callback, 409, "re-authentication in progress");
    return;
  }
  reauth_running_ = true;
  const std::string reason =
      passwords::ReauthReason(action, std::string(passwords::ReauthPlatform()) == "mac");
  std::shared_ptr<Shared> shared = shared_;
  auto finish = [shared, callback, then = std::move(then)](passwords::AuthResult r) mutable {
    if (!shared->alive) {
      ReplyError(callback, 503, "closed");
      return;
    }
    PasswordsFeature* f = shared->feature;
    f->reauth_running_ = false;
    if (r != passwords::AuthResult::kOk) {
      ReplyError(callback, 401, "re-authentication failed");
      return;
    }
#if VEYRA_TEST_HOOKS
    f->reauth_epoch_ = f->reauth_test_ ? f->reauth_test_epoch_ : passwords::ReauthLockEpoch();
#else
    f->reauth_epoch_ = passwords::ReauthLockEpoch();
#endif
    const int64_t minutes = f->host_ ? f->host_->Prefs().GetInt(kReauthGracePref) : passwords::kDefaultGraceMinutes;
    f->reauth_until_ms_ = passwords::GraceEnds(NowMs(), passwords::NormalizeGraceMinutes(minutes));
    then();
  };
#if VEYRA_TEST_HOOKS
  if (reauth_test_) {
    // The policy end to end, never the OS prompt: the answer passwords.testReauth set, a moment later.
    ++reauth_test_prompts_;
    reauth_test_last_reason_ = reason;
    const passwords::AuthResult r = reauth_test_answer_ == "ok"       ? passwords::AuthResult::kOk
                                    : reauth_test_answer_ == "cancel" ? passwords::AuthResult::kCancelled
                                                                      : passwords::AuthResult::kFailed;
    PostToUi([finish = std::move(finish), r]() mutable { finish(r); });
    return;
  }
#endif
  void* parent = passwords::ForegroundWindowOfThisProcess();
  // The prompt blocks until answered: its own thread, never the UI thread.
  std::thread([parent, reason, finish = std::move(finish)]() mutable {
    const passwords::AuthResult r = passwords::AuthenticateUser(parent, reason);
    PostToUi([finish = std::move(finish), r]() mutable { finish(r); });
  }).detach();
}

void PasswordsFeature::CopyText(const std::string& text, bool sensitive) {
  std::function<void(uint64_t)> clear = passwords::ClearClipboardIfUnchanged;
  int64_t clear_ms = kClipboardClearMs;
  uint64_t token = 0;
#if VEYRA_TEST_HOOKS
  if (test_copy_ && test_clear_) {
    token = test_copy_(text, sensitive);
    clear = test_clear_;
    clear_ms = test_clear_ms_;
  } else
#endif
  {
    token = passwords::CopyToClipboard(text, sensitive);
    // Never shared by the universal clipboard (SYNC-019), sensitive or not.
    clipshare::ExcludeClipboardSequence(token);
  }
  if (token && sensitive) {
    PostDelayedToUi([token, clear] { clear(token); }, clear_ms);
  }
}

// ------------------------------------------------------------ bridge

bool PasswordsFeature::AllowCommandFromPage(std::string_view page_host, std::string_view cmd) const {
  if (page_host != "settings") return false;
  return cmd != "passwords.forTab" && cmd != "passwords.fill" && cmd != "passwords.fillGenerated";
}

CefRefPtr<CefDictionaryValue> PasswordsFeature::StatusValue() const {
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  const char* state = !unlocked_ ? "unavailable"
                      : state_ == VaultStore::State::kOk     ? "ok"
                      : state_ == VaultStore::State::kLocked ? "locked"
                      : state_ == VaultStore::State::kKeystoreError ? "keystore"
                                                             : "unavailable";
  d->SetString("state", state);
  d->SetInt("count", static_cast<int>(cache_.size()));
  d->SetInt("neverCount", never_count_);
  if (host_) {
    d->SetBool("offerToSave", host_->Prefs().GetBool(kOfferToSavePref));
    d->SetInt("generatorLength", static_cast<int>(host_->Prefs().GetInt(kGeneratorLengthPref)));
    d->SetBool("generatorSymbols", host_->Prefs().GetBool(kGeneratorSymbolsPref));
    d->SetInt("reauthGraceMinutes", passwords::NormalizeGraceMinutes(host_->Prefs().GetInt(kReauthGracePref)));
  }
  d->SetString("reauth", passwords::ReauthPlatform());
  d->SetDouble("reauthUntilMs", static_cast<double>(reauth_until_ms_));
  return d;
}

void PasswordsFeature::HandleCommand(const BridgeRequest& request, BridgeCallback callback) {
  CEF_REQUIRE_UI_THREAD();
  const std::string& cmd = request.cmd;
  CefRefPtr<CefDictionaryValue> args = request.args;
  std::string error;
  // INC-001: a private window may fill a saved login, nothing else.
  const bool private_ok = cmd == "passwords.forTab" || cmd == "passwords.fill" ||
                          cmd == "passwords.generate" || cmd == "passwords.fillGenerated" ||
                          cmd == "passwords.copyGenerated";
  if (request.is_private && !private_ok) {
    ReplyError(callback, 403, "not available in private windows");
    return;
  }
  if (cmd == "passwords.status") return CmdStatus(callback);
#if VEYRA_TEST_HOOKS
  // --veyra-reauth-test (OSM-004): set the stand-in prompt's answer, end the grace as a screen lock would, and read
  // how often it was asked and with which text. {answer?: "ok" | "cancel" | "fail", lock?: true, expire?: true}.
  if (cmd == "passwords.testReauth") {
    if (!reauth_test_) return ReplyError(callback, 404, "unknown command");
    if (args->GetType("answer") == VTYPE_STRING) reauth_test_answer_ = args->GetString("answer").ToString();
    if (args->GetType("lock") == VTYPE_BOOL && args->GetBool("lock")) ++reauth_test_epoch_;
    if (args->GetType("expire") == VTYPE_BOOL && args->GetBool("expire")) reauth_until_ms_ = std::min<int64_t>(reauth_until_ms_, NowMs());
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetInt("prompts", reauth_test_prompts_);
    d->SetString("lastReason", reauth_test_last_reason_);
    d->SetString("answer", reauth_test_answer_);
    d->SetDouble("untilMs", static_cast<double>(reauth_until_ms_));
    d->SetDouble("nowMs", static_cast<double>(NowMs()));
    return ReplyDictionary(callback, d);
  }
#endif
  if (cmd == "passwords.setSettings") {
    prefs::Prefs& prefs = host_->Prefs();
    bool any = false;
    if (args->HasKey("offerToSave")) {
      if (args->GetType("offerToSave") != VTYPE_BOOL) return ReplyError(callback, 400, "offerToSave must be a boolean");
      prefs.Set(kOfferToSavePref, args->GetBool("offerToSave"));
      any = true;
    }
    if (args->HasKey("generatorLength")) {
      const std::optional<int64_t> n = GetInt(args, "generatorLength");
      if (!n || *n < passwords::kMinGeneratedLength || *n > passwords::kMaxGeneratedLength) {
        return ReplyError(callback, 400, "generatorLength must be 8..64");
      }
      prefs.Set(kGeneratorLengthPref, *n);
      any = true;
    }
    if (args->HasKey("generatorSymbols")) {
      if (args->GetType("generatorSymbols") != VTYPE_BOOL) {
        return ReplyError(callback, 400, "generatorSymbols must be a boolean");
      }
      prefs.Set(kGeneratorSymbolsPref, args->GetBool("generatorSymbols"));
      any = true;
    }
    if (args->HasKey("reauthGraceMinutes")) {
      const std::optional<int64_t> n = GetInt(args, "reauthGraceMinutes");
      if (!n || !passwords::IsGraceChoice(*n)) return ReplyError(callback, 400, "reauthGraceMinutes must be 1, 5 or 15");
      prefs.Set(kReauthGracePref, *n);
      // A shorter time applies to the grace running now as well.
      if (reauth_until_ms_ > 0) reauth_until_ms_ = std::min(reauth_until_ms_, passwords::GraceEnds(NowMs(), static_cast<int>(*n)));
      any = true;
    }
    if (!any) return ReplyError(callback, 400, "nothing to change");
    return CmdStatus(callback);
  }
  if (cmd == "passwords.generate") {
    int64_t length = host_->Prefs().GetInt(kGeneratorLengthPref);
    bool symbols = host_->Prefs().GetBool(kGeneratorSymbolsPref);
    if (args->HasKey("length")) {
      const std::optional<int64_t> n = GetInt(args, "length");
      if (!n || *n < passwords::kMinGeneratedLength || *n > passwords::kMaxGeneratedLength) {
        return ReplyError(callback, 400, "length must be 8..64");
      }
      length = *n;
    }
    if (args->HasKey("symbols")) {
      if (args->GetType("symbols") != VTYPE_BOOL) return ReplyError(callback, 400, "symbols must be a boolean");
      symbols = args->GetBool("symbols");
    }
    std::string pw = passwords::GeneratePassword(static_cast<int>(length), symbols,
                                                 [](size_t n) { return crypto::RandomBytes(n); });
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetString("password", pw);
    Wipe(pw);
    return ReplyDictionary(callback, d);
  }
  if (cmd == "passwords.copyGenerated") {
    std::string pw;
    if (!GetString(args, "password", 128, &pw, true, &error)) return ReplyError(callback, 400, error);
    if (pw.size() < 8 || !passwords::IsPrintableAscii(pw)) {
      return ReplyError(callback, 400, "password must be 8..128 printable ASCII characters");
    }
    CopyText(pw, true);
    Wipe(pw);
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetBool("ok", true);
    d->SetInt("clearMs", static_cast<int>(kClipboardClearMs));
    return ReplyDictionary(callback, d);
  }
  if (cmd == "passwords.forTab") return CmdForTab(request, callback);
  if (cmd == "passwords.fill") return CmdFill(request, callback);
  if (cmd == "passwords.fillGenerated") return CmdFillGenerated(request, callback);

  // Everything below reads or changes the vault.
  if (!unlocked_) return ReplyError(callback, 503, "the password vault is still opening");
  if (state_ != VaultStore::State::kOk) {
    if (cmd == "passwords.listNever" || cmd == "passwords.removeNever") {
      // The never-save list is not secret: it works on a locked vault.
    } else {
      return ReplyError(callback, 503, state_ == VaultStore::State::kLocked ? "the password vault is locked"
                                       : state_ == VaultStore::State::kKeystoreError ? "the OS keystore refused the password vault key"
                                                                           : "the password vault is unavailable");
    }
  }
  std::string id;
  if (cmd == "passwords.list") return CmdList(callback);
  if (cmd == "passwords.reveal") {
    if (!GetEntryId(args, &id, &error)) return ReplyError(callback, 400, error);
    return CmdReveal(id, callback);
  }
  if (cmd == "passwords.copy") {
    std::string field;
    if (!GetEntryId(args, &id, &error) || !GetString(args, "field", 16, &field, true, &error)) {
      return ReplyError(callback, 400, error);
    }
    if (field != "username" && field != "password") {
      return ReplyError(callback, 400, "field must be 'username' or 'password'");
    }
    return CmdCopy(id, field == "password", callback);
  }
  if (cmd == "passwords.add") return CmdAdd(request, callback);
  if (cmd == "passwords.update") return CmdUpdate(request, callback);
  if (cmd == "passwords.delete") {
    if (!GetEntryId(args, &id, &error)) return ReplyError(callback, 400, error);
    return CmdDelete(id, callback);
  }
  if (cmd == "passwords.undoDelete") {
    if (!GetEntryId(args, &id, &error)) return ReplyError(callback, 400, error);
    return CmdUndoDelete(id, callback);
  }
  if (cmd == "passwords.listNever" || cmd == "passwords.removeNever") {
    std::string origin;
    if (cmd == "passwords.removeNever") {
      if (!GetString(args, "origin", kMaxUrl, &origin, true, &error)) return ReplyError(callback, 400, error);
    }
    std::shared_ptr<Shared> shared = shared_;
    Post([shared, origin, callback](VaultStore& store) {
      if (!origin.empty()) store.RemoveNever(origin);
      std::vector<std::string> list = store.NeverList();
      PostToUi([shared, list, callback, changed = !origin.empty()] {
        CefRefPtr<CefListValue> l = CefListValue::Create();
        for (size_t i = 0; i < list.size(); ++i) l->SetString(i, list[i]);
        CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
        d->SetList("origins", l);
        if (shared->alive) {
          shared->feature->never_count_ = static_cast<int>(list.size());
          if (changed) shared->feature->NotifyChanged();
        }
        ReplyDictionary(callback, d);
      });
    });
    return;
  }
  if (cmd == "passwords.import") return CmdImport(request, callback);
  if (cmd == "passwords.export") return CmdExport(request, callback);
  if (cmd == "passwords.clearAll") return CmdClearAll(callback);
  ReplyError(callback, 404, "unknown command");
}

void PasswordsFeature::CmdStatus(BridgeCallback callback) { ReplyDictionary(callback, StatusValue()); }

void PasswordsFeature::CmdList(BridgeCallback callback) {
  Post([callback](VaultStore& store) {
    std::vector<EntryInfo> list = Summaries(store);
    PostToUi([list = std::move(list), callback] {
      CefRefPtr<CefListValue> l = CefListValue::Create();
      for (size_t i = 0; i < list.size(); ++i) l->SetDictionary(i, EntryValue(list[i]));
      CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
      d->SetList("entries", l);
      ReplyDictionary(callback, d);
    });
  });
}

void PasswordsFeature::CmdReveal(const std::string& id, BridgeCallback callback) {
  std::shared_ptr<Shared> shared = shared_;
  WithReauth(callback, passwords::ReauthAction::kShow, [shared, id, callback] {
    if (!shared->alive) return ReplyError(callback, 503, "closed");
    shared->feature->Post([id, callback](VaultStore& store) {
      std::optional<VaultEntry> e = store.Get(id);
      if (!e || e->data.deleted) {
        PostToUi([callback] { ReplyError(callback, 404, "unknown entry"); });
        return;
      }
      // Built here and handed over; the plaintext copies are wiped right after.
      CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
      d->SetString("id", id);
      d->SetString("password", e->data.password);
      d->SetString("notes", e->data.notes);
      CefRefPtr<CefListValue> h = CefListValue::Create();
      for (size_t i = 0; i < e->data.history.size(); ++i) {
        CefRefPtr<CefDictionaryValue> item = CefDictionaryValue::Create();
        item->SetString("password", e->data.history[i].password);
        item->SetDouble("replacedMs", static_cast<double>(e->data.history[i].replaced_ms));
        h->SetDictionary(i, item);
      }
      d->SetList("history", h);
      WipeEntry(*e);
      PostToUi([d, callback] { ReplyDictionary(callback, d); });
    });
  });
}

void PasswordsFeature::CmdCopy(const std::string& id, bool password, BridgeCallback callback) {
  std::shared_ptr<Shared> shared = shared_;
  auto copy = [shared, id, password, callback] {
    if (!shared->alive) return ReplyError(callback, 503, "closed");
    shared->feature->Post([shared, id, password, callback](VaultStore& store) {
      std::optional<VaultEntry> e = store.Get(id);
      if (!e || e->data.deleted) {
        PostToUi([callback] { ReplyError(callback, 404, "unknown entry"); });
        return;
      }
      std::string text = password ? e->data.password : e->data.username;
      WipeEntry(*e);
      PostToUi([shared, text = std::move(text), password, callback]() mutable {
        if (shared->alive) shared->feature->CopyText(text, password);
        Wipe(text);
        CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
        d->SetBool("ok", true);
        d->SetInt("clearMs", password ? static_cast<int>(kClipboardClearMs) : 0);
        ReplyDictionary(callback, d);
      });
    });
  };
  if (password) {
    WithReauth(callback, passwords::ReauthAction::kCopy, copy);
  } else {
    copy();
  }
}

void PasswordsFeature::CmdAdd(const BridgeRequest& request, BridgeCallback callback) {
  std::string url, username, password, notes, error;
  CefRefPtr<CefDictionaryValue> args = request.args;
  if (!GetString(args, "url", kMaxUrl, &url, true, &error) ||
      !GetString(args, "username", kMaxUsername, &username, true, &error) ||
      !GetString(args, "password", kMaxPassword, &password, true, &error) ||
      !GetString(args, "notes", kMaxNotes, &notes, false, &error)) {
    return ReplyError(callback, 400, error);
  }
  if (password.empty()) return ReplyError(callback, 400, "password is required");
  const std::optional<std::string> origin = passwords::OriginFromUserInput(url);
  if (!origin) return ReplyError(callback, 400, "not a web address (http or https)");
  std::shared_ptr<Shared> shared = shared_;
  Post([shared, origin = *origin, username, password, notes, callback](VaultStore& store) mutable {
    const int64_t now = NowMs();
    VaultEntry e;
    e.data.origin = origin;
    e.data.username = username;
    e.data.password = password;
    e.data.notes = notes;
    e.data.created_ms = now;
    e.data.modified_ms = now;
    Wipe(password);
    Wipe(notes);
    const VaultStore::AddResult r = store.Add(e);
    std::optional<EntryInfo> info = r == VaultStore::AddResult::kOk ? SummaryOf(store, e.data.entry_id)
                                                                     : std::nullopt;
    std::vector<LoginRef> logins = store.Logins();
    PostToUi([shared, r, e = std::move(e), info, logins = std::move(logins), callback]() mutable {
      if (r == VaultStore::AddResult::kConflict) {
        ReplyError(callback, 409, "a login for this site and username exists");
      } else if (r != VaultStore::AddResult::kOk || !info) {
        ReplyError(callback, 500, "storage error");
      } else {
        if (shared->alive) {
          shared->feature->cache_ = std::move(logins);
          shared->feature->NotifyChanged();
          shared->feature->NotifyLocal(e);
        }
        ReplyDictionary(callback, EntryValue(*info));
      }
      WipeEntry(e);
    });
  });
}

void PasswordsFeature::CmdUpdate(const BridgeRequest& request, BridgeCallback callback) {
  std::string id, username, password, notes, error;
  CefRefPtr<CefDictionaryValue> args = request.args;
  if (!GetEntryId(args, &id, &error) ||
      !GetString(args, "username", kMaxUsername, &username, false, &error) ||
      !GetString(args, "password", kMaxPassword, &password, false, &error) ||
      !GetString(args, "notes", kMaxNotes, &notes, false, &error)) {
    return ReplyError(callback, 400, error);
  }
  const bool has_username = args->GetType("username") == VTYPE_STRING;
  const bool has_password = args->GetType("password") == VTYPE_STRING;
  const bool has_notes = args->GetType("notes") == VTYPE_STRING;
  if (has_password && password.empty()) return ReplyError(callback, 400, "password must not be empty");
  if (!has_username && !has_password && !has_notes) return ReplyError(callback, 400, "nothing to change");
  std::shared_ptr<Shared> shared = shared_;
  auto run = [shared, id, username, password, notes, has_username, has_password, has_notes,
              callback]() mutable {
    if (!shared->alive) return ReplyError(callback, 503, "closed");
    shared->feature->Post([shared, id, username, password, notes, has_username, has_password,
                           has_notes, callback](VaultStore& store) mutable {
      const int64_t now = NowMs();
      std::vector<VaultEntry> changes;  // For the sync observer, in order.
      int code = 0;
      std::string result_id = id;
      std::optional<VaultEntry> e = store.Get(id);
      if (!e || e->data.deleted) {
        code = 404;
      } else if (has_username && username != e->data.username) {
        // Origin and username are fixed per entry: a new entry replaces this one.
        code = ReplaceUsername(store, id, username, has_password ? &password : nullptr,
                               has_notes ? &notes : nullptr, now, &changes, &result_id);
      } else {
        std::optional<VaultEntry> r;
        if (has_password) r = store.SetPassword(id, password, now);
        if (has_notes && (!has_password || r)) r = store.SetNotes(id, notes, now);
        if (r) changes.push_back(std::move(*r));
        else code = 500;
      }
      if (e) WipeEntry(*e);
      Wipe(password);
      Wipe(notes);
      std::optional<EntryInfo> info = code ? std::nullopt : SummaryOf(store, result_id);
      std::vector<LoginRef> logins = store.Logins();
      PostToUi([shared, code, info, changes = std::move(changes), logins = std::move(logins),
                callback]() mutable {
        if (code == 404) {
          ReplyError(callback, 404, "unknown entry");
        } else if (code == 409) {
          ReplyError(callback, 409, "a login for this site and username exists");
        } else if (code || !info) {
          ReplyError(callback, 500, "storage error");
        } else {
          if (shared->alive) {
            shared->feature->cache_ = std::move(logins);
            shared->feature->NotifyChanged();
            for (const VaultEntry& c : changes) shared->feature->NotifyLocal(c);
          }
          ReplyDictionary(callback, EntryValue(*info));
        }
        for (VaultEntry& c : changes) WipeEntry(c);
      });
    });
  };
  // Changing the username only shows nothing secret; the password or the notes need the OS.
  if (has_password || has_notes) {
    WithReauth(callback, passwords::ReauthAction::kEdit, std::move(run));
  } else {
    run();
  }
}

void PasswordsFeature::CmdDelete(const std::string& id, BridgeCallback callback) {
  std::shared_ptr<Shared> shared = shared_;
  Post([shared, id, callback](VaultStore& store) {
    std::optional<VaultEntry> t = store.Delete(id, NowMs());
    std::vector<LoginRef> logins = store.Logins();
    PostToUi([shared, t, logins = std::move(logins), callback]() mutable {
      if (!t) return ReplyError(callback, 404, "unknown entry");
      if (shared->alive) {
        shared->feature->cache_ = std::move(logins);
        shared->feature->NotifyChanged();
        shared->feature->NotifyLocal(*t);
      }
      ReplyOk(callback);
    });
  });
  // The sealed fields are wiped once the Undo window is over.
  PostDelayedToUi(
      [shared] {
        if (shared->alive) shared->feature->Post([](VaultStore& store) { store.Maintain(NowMs()); });
      },
      passwords::kUndoWindowMs + 1000);
}

void PasswordsFeature::CmdUndoDelete(const std::string& id, BridgeCallback callback) {
  std::shared_ptr<Shared> shared = shared_;
  Post([shared, id, callback](VaultStore& store) {
    std::optional<VaultEntry> e = store.Undelete(id, NowMs());
    std::optional<EntryInfo> info = e ? SummaryOf(store, id) : std::nullopt;
    std::vector<LoginRef> logins = store.Logins();
    PostToUi([shared, e = std::move(e), info, logins = std::move(logins), callback]() mutable {
      if (!e || !info) return ReplyError(callback, 410, "too late to undo");
      if (shared->alive) {
        shared->feature->cache_ = std::move(logins);
        shared->feature->NotifyChanged();
        shared->feature->NotifyLocal(*e);
      }
      WipeEntry(*e);
      ReplyDictionary(callback, EntryValue(*info));
    });
  });
}

void PasswordsFeature::CmdClearAll(BridgeCallback callback) {
  std::shared_ptr<Shared> shared = shared_;
  Post([shared, callback](VaultStore& store) {
    std::vector<VaultEntry> gone = store.DeleteAll(NowMs());
    PostToUi([shared, gone = std::move(gone), callback] {
      if (shared->alive) {
        shared->feature->cache_.clear();
        shared->feature->NotifyChanged();
        for (const VaultEntry& t : gone) shared->feature->NotifyLocal(t);
      }
      CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
      d->SetInt("deleted", static_cast<int>(gone.size()));
      ReplyDictionary(callback, d);
    });
  });
  PostDelayedToUi(
      [shared] {
        if (shared->alive) shared->feature->Post([](VaultStore& store) { store.Maintain(NowMs()); });
      },
      passwords::kUndoWindowMs + 1000);
}

CefRefPtr<CefBrowser> PasswordsFeature::BrowserForRequest(const BridgeRequest& request) const {
  int tab_id = request.tab_id;
  if (!tab_id && host_) {
    for (const TabInfo& t : host_->AllTabs()) {
      if (t.window_id == request.window_id && t.active) tab_id = t.tab_id;
    }
  }
  auto it = tabs_.find(tab_id);
  return it == tabs_.end() ? nullptr : it->second.browser;
}

void PasswordsFeature::CmdImport(const BridgeRequest& request, BridgeCallback callback) {
  CefRefPtr<CefBrowser> browser = BrowserForRequest(request);
  if (!browser) return ReplyError(callback, 409, "no window for the file dialog");
  std::shared_ptr<Shared> shared = shared_;
  std::function<void(std::string)> on_path =
      [shared, callback](std::string path) {
        if (path.empty() || !shared->alive) {
          CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
          d->SetBool("cancelled", true);
          return ReplyDictionary(callback, d);
        }
        shared->feature->Post([shared, path, callback](VaultStore& store) {
          std::error_code ec;
          const std::filesystem::path p = PathFromUtf8(path);
          const uintmax_t size = std::filesystem::file_size(p, ec);
          if (ec || size > kMaxImportBytes) {
            const bool big = !ec;
            PostToUi([callback, big] {
              ReplyError(callback, big ? 413 : 400, big ? "the file is larger than 8 MB" : "cannot read the file");
            });
            return;
          }
          std::string text;
          {
            std::ifstream in(p, std::ios::binary);
            text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
          }
          passwords::CsvImport imported = passwords::ImportCsv(text);
          Wipe(text);
          int added = 0, updated = 0, skipped = 0;
          std::vector<VaultEntry> changes;
          const int64_t now = NowMs();
          for (passwords::CsvLogin& l : imported.logins) {
            std::optional<VaultEntry> ex = store.FindLogin(l.origin, l.username);
            if (ex) {
              if (ex->data.password == l.password) {
                ++skipped;
              } else if (std::optional<VaultEntry> r = store.SetPassword(ex->data.entry_id, l.password, now)) {
                ++updated;
                changes.push_back(std::move(*r));
              }
              WipeEntry(*ex);
            } else {
              VaultEntry e;
              e.data.origin = l.origin;
              e.data.username = l.username;
              e.data.password = l.password;
              e.data.notes = l.notes;
              e.data.created_ms = now;
              e.data.modified_ms = now;
              if (store.Add(e) == VaultStore::AddResult::kOk) {
                ++added;
                changes.push_back(std::move(e));
              } else {
                ++imported.failed;
                WipeEntry(e);
              }
            }
            Wipe(l.password);
            Wipe(l.notes);
          }
          const passwords::CsvFormat format = imported.format;
          const int failed = imported.failed;
          std::vector<LoginRef> logins = store.Logins();
          PostToUi([shared, added, updated, skipped, failed, format, changes = std::move(changes),
                    logins = std::move(logins), callback]() mutable {
            if (format == passwords::CsvFormat::kUnknown) {
              ReplyError(callback, 400, "not a password CSV file (no url and password columns)");
            } else {
              if (shared->alive) {
                shared->feature->cache_ = std::move(logins);
                shared->feature->NotifyChanged();
                for (const VaultEntry& c : changes) shared->feature->NotifyLocal(c);
              }
              CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
              d->SetInt("added", added);
              d->SetInt("updated", updated);
              d->SetInt("skipped", skipped);
              d->SetInt("failed", failed);
              d->SetString("format", passwords::CsvFormatName(format));
              ReplyDictionary(callback, d);
            }
            for (VaultEntry& c : changes) WipeEntry(c);
          });
        });
      };
#if VEYRA_TEST_HOOKS
  if (!test_dialog_path_.empty()) return on_path(test_dialog_path_);  // Instead of the OS dialog.
#endif
  browser->GetHost()->RunFileDialog(FILE_DIALOG_OPEN, "Import passwords", CefString(), {".csv"},
                                    new FileDialogCallback(std::move(on_path)));
}

void PasswordsFeature::CmdExport(const BridgeRequest& request, BridgeCallback callback) {
  CefRefPtr<CefBrowser> browser = BrowserForRequest(request);
  if (!browser) return ReplyError(callback, 409, "no window for the file dialog");
  std::shared_ptr<Shared> shared = shared_;
  WithReauth(callback, passwords::ReauthAction::kExport, [shared, browser, callback] {
    if (!shared->alive) return ReplyError(callback, 503, "closed");
    std::function<void(std::string)> on_path =
        [shared, callback](std::string path) {
          if (path.empty() || !shared->alive) {
            CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
            d->SetBool("cancelled", true);
            return ReplyDictionary(callback, d);
          }
          // Decrypted only now, after the dialog, and written straight to the chosen file.
          shared->feature->Post([path, callback](VaultStore& store) {
            std::vector<passwords::CsvLogin> logins;
            for (VaultEntry& e : store.All(false)) {
              logins.push_back({e.data.origin, e.data.username, e.data.password, e.data.notes});
              WipeEntry(e);
            }
            std::string csv = passwords::ExportCsv(logins);
            for (passwords::CsvLogin& l : logins) {
              Wipe(l.password);
              Wipe(l.notes);
            }
            bool ok = false;
            {
              std::ofstream out(PathFromUtf8(path), std::ios::binary | std::ios::trunc);
              out.write(csv.data(), static_cast<std::streamsize>(csv.size()));
              ok = static_cast<bool>(out);
            }
            Wipe(csv);
            const int count = static_cast<int>(logins.size());
            PostToUi([ok, count, callback] {
              if (!ok) return ReplyError(callback, 500, "cannot write the file");
              CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
              d->SetBool("ok", true);
              d->SetInt("count", count);
              ReplyDictionary(callback, d);
            });
          });
        };
#if VEYRA_TEST_HOOKS
    if (!shared->feature->test_dialog_path_.empty())
      return on_path(shared->feature->test_dialog_path_);
#endif
    browser->GetHost()->RunFileDialog(FILE_DIALOG_SAVE, "Export passwords", "Veyra Passwords.csv",
                                      {".csv"}, new FileDialogCallback(std::move(on_path)));
  });
}

void PasswordsFeature::CmdForTab(const BridgeRequest& request, BridgeCallback callback) {
  const std::optional<int64_t> tab_id = GetInt(request.args, "tabId");
  if (!tab_id) return ReplyError(callback, 400, "tabId must be an integer");
  TabInfo info;
  bool found = false;
  for (const TabInfo& t : host_->AllTabs()) {
    if (t.tab_id == *tab_id) {
      info = t;
      found = true;
    }
  }
  if (!found) return ReplyError(callback, 404, "unknown tab");
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  d->SetInt("tabId", info.tab_id);
  d->SetBool("private", info.is_private);
  const std::string origin = FrameOriginForTab(info.tab_id, &info);
  d->SetBool("applicable", !origin.empty());
  d->SetString("origin", origin);
  auto it = tabs_.find(info.tab_id);
  std::string field = "none";
  std::string step;
  if (it != tabs_.end() && FocusedFrame(info.tab_id, nullptr)) {
    field = it->second.field;
    step = it->second.step;
  }
  d->SetString("field", field);
  d->SetString("step", step);
  if (it != tabs_.end() && field == "login" && !origin.empty() && Ready()) {
    if (const std::string pre = PreselectFor(it->second, origin); !pre.empty()) d->SetString("preselect", pre);
  }
  CefRefPtr<CefListValue> list = CefListValue::Create();
  if (!origin.empty() && Ready()) {
    size_t i = 0;
    for (const Account& a : AccountsFor(origin)) {
      CefRefPtr<CefDictionaryValue> item = CefDictionaryValue::Create();
      item->SetString("id", a.id);
      item->SetString("username", a.username);
      item->SetString("host", a.host);
      item->SetBool("exact", a.exact);
      list->SetDictionary(i++, item);
    }
  }
  d->SetList("accounts", list);
  ReplyDictionary(callback, d);
}

void PasswordsFeature::CmdFill(const BridgeRequest& request, BridgeCallback callback) {
  const std::optional<int64_t> tab_id = GetInt(request.args, "tabId");
  std::string id, error;
  if (!tab_id) return ReplyError(callback, 400, "tabId must be an integer");
  if (!GetEntryId(request.args, &id, &error)) return ReplyError(callback, 400, error);
  if (!Ready()) return ReplyError(callback, 503, "the password vault is not available");
  std::string origin;
  CefRefPtr<CefFrame> frame = FocusedFrame(static_cast<int>(*tab_id), &origin);
  if (!frame) return ReplyError(callback, 409, "no sign-in field");
  // The login must be one this frame may be offered.
  bool allowed = false;
  for (const Account& a : AccountsFor(origin)) allowed = allowed || a.id == id;
  if (!allowed) return ReplyError(callback, 409, "this login does not belong to the page");
  std::shared_ptr<Shared> shared = shared_;
  const int tab = static_cast<int>(*tab_id);
  SendLogin(tab, id, origin, [shared, tab, id, origin, callback](int code, bool identifier) {
    if (code == 404) return ReplyError(callback, 404, "unknown entry");
    if (code) return ReplyError(callback, 409, "the page changed");
    if (shared->alive) {
      TabState& st = shared->feature->tabs_[tab];
      if (identifier) {
        // Only the username went to the page: the password follows on the password step.
        st.pick_id = id;
        st.pick_origin = origin;
        st.pick_ms = NowMs();
      } else {
        st.pick_id.clear();
      }
    }
    ReplyOk(callback);
  });
}

void PasswordsFeature::SendLogin(int tab, const std::string& id, const std::string& origin,
                                 std::function<void(int, bool)> done) {
  std::shared_ptr<Shared> shared = shared_;
  Post([shared, id, tab, origin, done = std::move(done)](VaultStore& store) mutable {
    std::optional<VaultEntry> e = store.Get(id);
    if (e && !e->data.deleted) store.MarkUsed(id, NowMs());
    PostToUi([shared, e = std::move(e), tab, origin, done = std::move(done)]() mutable {
      if (!e || e->data.deleted) {
        if (e) WipeEntry(*e);
        return done(404, false);
      }
      PasswordsFeature* feature = shared->alive ? shared->feature : nullptr;
      std::string now_origin;
      CefRefPtr<CefFrame> f = feature ? feature->FocusedFrame(tab, &now_origin) : nullptr;
      // Checked again: the frame may have navigated while the vault was read.
      if (!f || now_origin != origin || passwords::MatchOrigin(e->data.origin, now_origin) == MatchKind::kNone) {
        WipeEntry(*e);
        return done(409, false);
      }
      // An identifier step (its form has no password field the user can see) never receives the
      // password: the username alone.
      auto st = feature->tabs_.find(tab);
      const bool identifier = st != feature->tabs_.end() && st->second.step == "identifier";
      CefRefPtr<CefProcessMessage> m = CefProcessMessage::Create(passwords::kFillMessage);
      m->GetArgumentList()->SetString(0, e->data.username);
      m->GetArgumentList()->SetString(1, identifier ? std::string() : e->data.password);
      f->SendProcessMessage(PID_RENDERER, m);
      if (identifier && st != feature->tabs_.end() && !e->data.username.empty()) {
        // The identifier is known now: the password step's capture gets it as well.
        st->second.hint_username = e->data.username;
        st->second.hint_origin = now_origin;
        st->second.hint_ms = NowMs();
      }
      WipeEntry(*e);
      feature->RefreshCache();  // used_ms changed (account order).
      done(0, identifier);
    });
  });
}

void PasswordsFeature::CmdFillGenerated(const BridgeRequest& request, BridgeCallback callback) {
  const std::optional<int64_t> tab_id = GetInt(request.args, "tabId");
  std::string pw, error;
  if (!tab_id) return ReplyError(callback, 400, "tabId must be an integer");
  if (!GetString(request.args, "password", 128, &pw, true, &error)) return ReplyError(callback, 400, error);
  if (pw.size() < 8 || !passwords::IsPrintableAscii(pw)) {
    return ReplyError(callback, 400, "password must be 8..128 printable ASCII characters");
  }
  CefRefPtr<CefFrame> frame = FocusedFrame(static_cast<int>(*tab_id), nullptr);
  auto it = tabs_.find(static_cast<int>(*tab_id));
  if (!frame || it == tabs_.end() || it->second.field != "new") {
    Wipe(pw);
    return ReplyError(callback, 409, "no new-password field");
  }
  CefRefPtr<CefProcessMessage> m = CefProcessMessage::Create(passwords::kGeneratedMessage);
  m->GetArgumentList()->SetString(0, pw);
  frame->SendProcessMessage(PID_RENDERER, m);
  Wipe(pw);
  ReplyOk(callback);
}

VEYRA_REGISTER_FEATURE(PasswordsFeature);

}  // namespace veyra
