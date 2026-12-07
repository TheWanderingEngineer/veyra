#include "app/services/shields/shields_service.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <system_error>
#include <thread>

#include "app/services/util/utf8_path.h"

namespace veyra::shields {
namespace {

namespace fs = std::filesystem;

// Part of the engine cache key: bump when the list preprocessing or the
// engine (crate version, redirect resources) changes.
// v2: scriptlet rules split off into scriptlets-<kind>.dat (SHLD-006).
// v3: $popup rules split off into popups-<kind>.txt (pop-up guard).
constexpr char kEngineCacheVersion[] = "veyra-shields-3|adblock-0.13.6|abi-2";

fs::path U8(const std::string& p) {
  return veyra::PathFromUtf8(p);
}

bool ReadFile(const std::string& path, std::string* out) {
  std::ifstream in(U8(path), std::ios::binary);
  if (!in) return false;
  std::ostringstream ss;
  ss << in.rdbuf();
  *out = ss.str();
  return !in.bad();
}

bool WriteFileAtomic(const std::string& path, std::string_view data) {
  const std::string tmp = path + ".tmp";
  {
    std::ofstream out(U8(tmp), std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
    if (!out) return false;
  }
  std::error_code ec;
  fs::rename(U8(tmp), U8(path), ec);
  if (ec) {
    fs::remove(U8(tmp), ec);
    return false;
  }
  return true;
}

// "size:mtime" of a file, "" if missing.
std::string FileStamp(const std::string& path) {
  std::error_code ec;
  const auto size = fs::file_size(U8(path), ec);
  if (ec) return {};
  const auto time = fs::last_write_time(U8(path), ec);
  if (ec) return {};
  // The tick type is implementation-defined (libc++: __int128, which has no
  // to_string overload); a 64-bit tick count is enough for a stamp.
  return std::to_string(size) + ":" +
         std::to_string(static_cast<long long>(time.time_since_epoch().count()));
}

// FNV-1a, for the extra test rules in the cache key.
uint64_t Hash(std::string_view s) {
  uint64_t h = 1469598103934665603ull;
  for (unsigned char c : s) {
    h ^= c;
    h *= 1099511628211ull;
  }
  return h;
}

int64_t ParseSnapshotDate(std::string_view json) {
  const size_t key = json.find("\"date\"");
  if (key == std::string_view::npos) return 0;
  size_t pos = json.find(':', key);
  if (pos == std::string_view::npos) return 0;
  ++pos;
  while (pos < json.size() && json[pos] == ' ') ++pos;
  int64_t v = 0;
  while (pos < json.size() && json[pos] >= '0' && json[pos] <= '9') {
    v = v * 10 + (json[pos] - '0');
    ++pos;
  }
  return v;
}

int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

}  // namespace

// One background thread running tasks in posting order.
class ShieldsService::Worker {
 public:
  Worker() : thread_([this] { Run(); }) {}
  ~Worker() { Shutdown(); }
  void Post(std::function<void()> task) {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (stopping_) return;
      queue_.push_back(std::move(task));
    }
    cv_.notify_one();
  }
  void Flush() {
    std::mutex m;
    std::condition_variable done_cv;
    bool done = false;
    Post([&] {
      std::lock_guard<std::mutex> lock(m);
      done = true;
      done_cv.notify_one();
    });
    std::unique_lock<std::mutex> lock(m);
    done_cv.wait(lock, [&] { return done || stopped_; });
  }
  void Shutdown() {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (stopping_) return;
      stopping_ = true;
    }
    cv_.notify_one();
    if (thread_.joinable()) thread_.join();
  }

 private:
  void Run() {
    for (;;) {
      std::function<void()> task;
      {
        std::unique_lock<std::mutex> lock(mutex_);
        cv_.wait(lock, [&] { return stopping_ || !queue_.empty(); });
        if (queue_.empty()) break;  // Stopping and drained.
        task = std::move(queue_.front());
        queue_.pop_front();
      }
      task();
    }
    stopped_ = true;
  }

  std::mutex mutex_;
  std::condition_variable cv_;
  std::deque<std::function<void()>> queue_;
  bool stopping_ = false;
  std::atomic<bool> stopped_{false};
  std::thread thread_;
};

bool BlockAtLevel(Level level, const MatchResult& match) {
  if (level == Level::kOff || !match.block) return false;
  if (level == Level::kAggressive) return true;
  return match.third_party || match.important;
}

// static
ShieldsService& ShieldsService::Get() {
  static ShieldsService* service = new ShieldsService();  // Never destroyed.
  return *service;
}

ShieldsService::ShieldsService() = default;

ShieldsService::~ShieldsService() {
  Shutdown();
}

void ShieldsService::Init(const std::string& resource_dir,
                          const std::string& data_dir, int64_t now) {
  if (initialized_.exchange(true)) return;
  resource_dir_ = resource_dir;
  data_dir_ = data_dir;
  std::error_code ec;
  fs::create_directories(U8(data_dir_ + "/lists"), ec);
  std::string text;
  if (ReadFile(resource_dir_ + "/snapshot.json", &text)) {
    snapshot_date_ = ParseSnapshotDate(text);
  }
  {
    std::lock_guard<std::mutex> lock(state_mutex_);
    if (ReadFile(data_dir_ + "/state.tsv", &text)) state_ = ParseUpdateState(text);
    for (const ListSpec& spec : BuiltinLists()) {
      auto [it, inserted] = state_.lists.try_emplace(std::string(spec.id));
      if (inserted) it->second.enabled = spec.default_enabled;
      // A downloaded copy that disappeared falls back to the snapshot.
      if (it->second.downloaded &&
          !fs::exists(U8(data_dir_ + "/lists/" + std::string(spec.id) + ".txt"), ec)) {
        it->second = ListUpdateState{};
        it->second.enabled = spec.default_enabled;
      }
    }
    // User lists (SHLD-002): drop entries without an address; a copy that
    // disappeared is downloaded again on the next update.
    for (auto it = state_.lists.begin(); it != state_.lists.end();) {
      if (!IsUserListId(it->first)) {
        ++it;
        continue;
      }
      if (it->second.url.empty()) {
        it = state_.lists.erase(it);
        continue;
      }
      if (it->second.downloaded && !fs::exists(U8(data_dir_ + "/lists/" + it->first + ".txt"), ec)) {
        it->second.downloaded = false;
        it->second.etag.clear();
        it->second.last_modified.clear();
      }
      ++it;
    }
    (void)now;
  }
  worker_ = std::make_unique<Worker>();
  QueueLoad(Kind::kStandard, /*allow_cache=*/true);
}

void ShieldsService::Shutdown() {
  if (worker_) worker_->Shutdown();
}

void ShieldsService::SetExtraRulesForTesting(std::string rules) {
  extra_rules_ = std::move(rules);
}

void ShieldsService::FlushForTesting() {
  if (worker_) worker_->Flush();
}

void ShieldsService::Log(const std::string& message) const {
  if (logger_) logger_(message);
}

void ShieldsService::SetLogger(std::function<void(const std::string&)> logger) {
  logger_ = std::move(logger);
}

int ShieldsService::AddObserver(std::function<void()> observer) {
  std::lock_guard<std::mutex> lock(observer_mutex_);
  const int id = next_observer_++;
  observers_[id] = std::move(observer);
  return id;
}

void ShieldsService::RemoveObserver(int id) {
  std::lock_guard<std::mutex> lock(observer_mutex_);
  observers_.erase(id);
}

void ShieldsService::Notify() {
  std::vector<std::function<void()>> copy;
  {
    std::lock_guard<std::mutex> lock(observer_mutex_);
    for (const auto& [id, fn] : observers_) copy.push_back(fn);
  }
  for (const auto& fn : copy) fn();
}

// ------------------------------------------------------------- matching

Decision ShieldsService::Check(std::string_view url, std::string_view source_url,
                               std::string_view type, Level level) const {
  Decision d;
  if (level == Level::kOff) return d;
  std::shared_ptr<const Engine> standard;
  std::shared_ptr<const Engine> aggressive;
  {
    std::lock_guard<std::mutex> lock(engine_mutex_);
    standard = standard_;
    aggressive = aggressive_;
  }
  auto apply = [&](const MatchResult& m, std::string rewritten) {
    d.matched = d.matched || m.matched;
    d.exception = d.exception || m.exception;
    d.important = d.important || m.important;
    d.third_party = m.third_party;
    if (BlockAtLevel(level, m)) {
      d.block = true;
      d.redirect = m.redirect;
    }
    if (d.rewritten.empty()) d.rewritten = std::move(rewritten);
  };
  std::string rewritten;
  if (standard) {
    MatchResult m = standard->CheckWithRewrite(url, source_url, type, &rewritten);
    apply(m, std::move(rewritten));
  }
  if (level == Level::kAggressive && !d.block) {
    if (aggressive) {
      MatchResult m = aggressive->CheckWithRewrite(url, source_url, type, &rewritten);
      apply(m, std::move(rewritten));
    } else {
      RequestAggressive();
    }
  }
  if (d.block) d.rewritten.clear();
  return d;
}

bool ShieldsService::CheckPopup(std::string_view url, std::string_view source_url, Level level) const {
  if (level == Level::kOff) return false;
  std::shared_ptr<const Engine> engines[4];
  {
    std::lock_guard<std::mutex> lock(engine_mutex_);
    engines[0] = popup_standard_;
    engines[1] = standard_;
    if (level == Level::kAggressive) {
      engines[2] = popup_aggressive_;
      engines[3] = aggressive_;
    }
  }
  for (const auto& engine : engines) {
    if (engine && engine->Check(url, source_url, "document", false).block) return true;
  }
  return false;
}

std::vector<std::string> ShieldsService::CosmeticJson(std::string_view url, Level level) const {
  std::vector<std::string> out;
  if (level == Level::kOff) return out;
  std::shared_ptr<const Engine> standard;
  std::shared_ptr<const Engine> aggressive;
  {
    std::lock_guard<std::mutex> lock(engine_mutex_);
    standard = standard_;
    aggressive = aggressive_;
  }
  if (standard) out.push_back(standard->CosmeticJson(url));
  if (level == Level::kAggressive) {
    if (aggressive) {
      out.push_back(aggressive->CosmeticJson(url));
    } else {
      RequestAggressive();
    }
  }
  return out;
}

std::vector<std::string> ShieldsService::HiddenClassId(const std::vector<std::string>& classes,
                                                       const std::vector<std::string>& ids,
                                                       const std::vector<std::string>& exceptions,
                                                       Level level) const {
  std::vector<std::string> out;
  if (level == Level::kOff) return out;
  std::shared_ptr<const Engine> standard;
  std::shared_ptr<const Engine> aggressive;
  {
    std::lock_guard<std::mutex> lock(engine_mutex_);
    standard = standard_;
    aggressive = aggressive_;
  }
  if (standard) out = standard->HiddenClassIdSelectors(classes, ids, exceptions);
  if (level == Level::kAggressive && aggressive) {
    std::vector<std::string> more = aggressive->HiddenClassIdSelectors(classes, ids, exceptions);
    out.insert(out.end(), more.begin(), more.end());
  }
  return out;
}

std::string ShieldsService::Csp(std::string_view url, std::string_view source_url,
                                std::string_view type, Level level) const {
  if (level == Level::kOff) return {};
  std::shared_ptr<const Engine> standard;
  std::shared_ptr<const Engine> aggressive;
  {
    std::lock_guard<std::mutex> lock(engine_mutex_);
    standard = standard_;
    aggressive = aggressive_;
  }
  std::string csp = standard ? standard->Csp(url, source_url, type) : std::string();
  if (level == Level::kAggressive && aggressive) {
    const std::string more = aggressive->Csp(url, source_url, type);
    if (!more.empty()) csp = csp.empty() ? more : csp + "; " + more;
  }
  return csp;
}

ScriptletPayloadInfo ShieldsService::scriptlet_payload() const {
  std::lock_guard<std::mutex> lock(engine_mutex_);
  return payload_;
}

void ShieldsService::RebuildPayloadLocked() {
  std::vector<ScriptletSection> all = scriptlets_standard_;
  all.insert(all.end(), scriptlets_aggressive_.begin(), scriptlets_aggressive_.end());
  std::string data = EncodeScriptletPayload(all);
  // Same rules (a list update without +js changes): renderers keep theirs.
  if (payload_.data && *payload_.data == data) return;
  payload_.data = std::make_shared<const std::string>(std::move(data));
  ++payload_.generation;
  scriptlet_hosts_.clear();
  for (const ScriptletSection& section : all) CollectScriptletHosts(section.text, &scriptlet_hosts_);
}

bool ShieldsService::HasScriptletsFor(std::string_view host) const {
  std::lock_guard<std::mutex> lock(engine_mutex_);
  return ScriptletHostMatch(scriptlet_hosts_, host);
}

CosmeticResult ShieldsService::Cosmetic(std::string_view url, Level level) const {
  CosmeticResult r;
  if (level == Level::kOff) return r;
  std::shared_ptr<const Engine> standard;
  std::shared_ptr<const Engine> aggressive;
  {
    std::lock_guard<std::mutex> lock(engine_mutex_);
    standard = standard_;
    aggressive = aggressive_;
  }
  if (standard) r = standard->Cosmetic(url);
  if (level == Level::kAggressive) {
    if (aggressive) {
      CosmeticResult more = aggressive->Cosmetic(url);
      r.selectors.insert(r.selectors.end(), more.selectors.begin(), more.selectors.end());
      r.generichide = r.generichide || more.generichide;
    } else {
      RequestAggressive();
    }
  }
  return r;
}

bool ShieldsService::standard_ready() const {
  return standard_ready_;
}

void ShieldsService::RequestAggressive() const {
  if (aggressive_requested_.exchange(true) || !worker_) return;
  const_cast<ShieldsService*>(this)->QueueLoad(Kind::kAggressive, true);
}

// ---------------------------------------------------------------- lists

std::string ShieldsService::ActiveListPath(const std::string& id) const {
  auto it = state_.lists.find(id);
  if (it != state_.lists.end() && it->second.downloaded) {
    return data_dir_ + "/lists/" + id + ".txt";
  }
  return resource_dir_ + "/lists/" + id + ".txt";
}

std::vector<ListInfo> ShieldsService::Lists() const {
  std::lock_guard<std::mutex> lock(state_mutex_);
  std::vector<ListInfo> out;
  for (const ListSpec& spec : BuiltinLists()) {
    ListInfo info;
    info.id = std::string(spec.id);
    info.name = std::string(spec.name);
    info.homepage = std::string(spec.homepage);
    info.license = std::string(spec.license);
    info.level = spec.level;
    auto it = state_.lists.find(info.id);
    if (it != state_.lists.end()) {
      info.enabled = it->second.enabled;
      info.downloaded = it->second.downloaded;
      info.updated = it->second.downloaded ? it->second.updated : snapshot_date_;
      info.error = it->second.error;
    } else {
      info.enabled = spec.default_enabled;
      info.updated = snapshot_date_;
    }
    info.updating = updating_ && info.enabled &&
                    fetched_changed_.find(info.id) == fetched_changed_.end();
    out.push_back(std::move(info));
  }
  return out;
}

bool ShieldsService::SetListEnabled(std::string_view id, bool enabled) {
  if (IsUserListId(id)) {
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      auto it = state_.lists.find(id);
      if (it == state_.lists.end()) return false;
      if (it->second.enabled == enabled) return true;
      it->second.enabled = enabled;
      SaveStateLocked();
    }
    QueueLoad(Kind::kStandard, true);
    Notify();
    return true;
  }
  const ListSpec* spec = FindList(id);
  if (!spec) return false;
  {
    std::lock_guard<std::mutex> lock(state_mutex_);
    ListUpdateState& list = state_.lists[std::string(id)];
    if (list.enabled == enabled) return true;
    list.enabled = enabled;
    SaveStateLocked();
  }
  if (spec->level == Level::kStandard) {
    QueueLoad(Kind::kStandard, true);
  } else if (aggressive_requested_) {
    QueueLoad(Kind::kAggressive, true);
  }
  Notify();
  return true;
}

std::vector<UserListInfo> ShieldsService::UserLists() const {
  std::lock_guard<std::mutex> lock(state_mutex_);
  std::vector<UserListInfo> out;
  for (const auto& [id, list] : state_.lists) {
    if (!IsUserListId(id)) continue;
    UserListInfo info;
    info.id = id;
    info.url = list.url;
    info.title = list.title;
    info.enabled = list.enabled;
    info.downloaded = list.downloaded;
    info.updated = list.downloaded ? list.updated : 0;
    info.rules = list.rules;
    info.error = list.error;
    info.updating = single_fetches_.count(id) > 0 ||
                    (updating_ && list.enabled && fetched_changed_.find(id) == fetched_changed_.end());
    out.push_back(std::move(info));
  }
  // In the order they were added would need a timestamp; by address is stable.
  std::sort(out.begin(), out.end(), [](const UserListInfo& a, const UserListInfo& b) { return a.url < b.url; });
  return out;
}

AddListResult ShieldsService::AddUserList(std::string_view url, bool allow_http, std::string* id) {
  const std::optional<std::string> normalized = NormalizeListUrl(url, allow_http);
  if (!normalized) return AddListResult::kInvalidUrl;
  const std::string list_id = UserListId(*normalized);
  if (id) *id = list_id;
  {
    std::lock_guard<std::mutex> lock(state_mutex_);
    if (state_.lists.count(list_id)) return AddListResult::kDuplicate;
    size_t count = 0;
    for (const auto& [k, v] : state_.lists) count += IsUserListId(k) ? 1 : 0;
    if (count >= kMaxUserLists) return AddListResult::kTooMany;
    ListUpdateState& list = state_.lists[list_id];
    list.enabled = true;
    list.url = *normalized;
    SaveStateLocked();
  }
  Notify();
  return AddListResult::kAdded;
}

bool ShieldsService::RemoveUserList(std::string_view id) {
  if (!IsUserListId(id)) return false;
  bool was_downloaded = false;
  {
    std::lock_guard<std::mutex> lock(state_mutex_);
    auto it = state_.lists.find(id);
    if (it == state_.lists.end()) return false;
    was_downloaded = it->second.downloaded;
    state_.lists.erase(it);
    single_fetches_.erase(std::string(id));
    SaveStateLocked();
  }
  const std::string path = data_dir_ + "/lists/" + std::string(id) + ".txt";
  if (worker_) {
    worker_->Post([path] {
      std::error_code ec;
      fs::remove(U8(path), ec);
    });
  }
  if (was_downloaded) QueueLoad(Kind::kStandard, true);
  Notify();
  return true;
}

std::string ShieldsService::ListUrl(std::string_view id) const {
  if (const ListSpec* spec = FindList(id)) return std::string(spec->url);
  std::lock_guard<std::mutex> lock(state_mutex_);
  auto it = state_.lists.find(id);
  return it != state_.lists.end() && IsUserListId(id) ? it->second.url : std::string();
}

std::vector<std::string> ShieldsService::EnabledListIds() const {
  std::lock_guard<std::mutex> lock(state_mutex_);
  std::vector<std::string> out;
  for (const ListSpec& spec : BuiltinLists()) {
    auto it = state_.lists.find(spec.id);
    if (it != state_.lists.end() && !it->second.enabled) continue;
    out.emplace_back(spec.id);
  }
  for (const auto& [id, list] : state_.lists) {
    if (IsUserListId(id) && list.enabled) out.push_back(id);
  }
  return out;
}

void ShieldsService::BeginListFetch(const std::string& id) {
  {
    std::lock_guard<std::mutex> lock(state_mutex_);
    single_fetches_.insert(id);
    fetched_changed_.erase(id);
  }
  Notify();
}

void ShieldsService::EndListFetch(const std::string& id) {
  {
    std::lock_guard<std::mutex> lock(state_mutex_);
    single_fetches_.erase(id);
    SaveStateLocked();
  }
  bool changed = false;
  {
    std::lock_guard<std::mutex> lock(state_mutex_);
    auto it = fetched_changed_.find(id);
    changed = it != fetched_changed_.end() && it->second;
  }
  // After the file write the worker already has queued (posting order).
  if (worker_) {
    worker_->Post([this] {
      std::lock_guard<std::mutex> lock(state_mutex_);
      WriteFileAtomic(data_dir_ + "/state.tsv", SerializeUpdateState(state_));
    });
  }
  const ListSpec* spec = FindList(id);
  if (changed) {
    if (!spec || spec->level == Level::kStandard) {
      QueueLoad(Kind::kStandard, true);
    } else if (aggressive_requested_) {
      QueueLoad(Kind::kAggressive, true);
    }
  }
  if (worker_) {
    worker_->Post([this] { Notify(); });
  } else {
    Notify();
  }
}

bool ShieldsService::auto_update() const {
  std::lock_guard<std::mutex> lock(state_mutex_);
  return state_.auto_update;
}

void ShieldsService::SetAutoUpdate(bool enabled) {
  {
    std::lock_guard<std::mutex> lock(state_mutex_);
    if (state_.auto_update == enabled) return;
    state_.auto_update = enabled;
    SaveStateLocked();
  }
  Notify();
}

int64_t ShieldsService::last_check() const {
  std::lock_guard<std::mutex> lock(state_mutex_);
  return state_.last_check;
}

UpdateState ShieldsService::update_state() const {
  std::lock_guard<std::mutex> lock(state_mutex_);
  return state_;
}

void ShieldsService::SaveStateLocked() {
  if (data_dir_.empty()) return;
  const std::string text = SerializeUpdateState(state_);
  const std::string path = data_dir_ + "/state.tsv";
  if (worker_) {
    worker_->Post([path, text] { WriteFileAtomic(path, text); });
  } else {
    WriteFileAtomic(path, text);
  }
}

std::vector<EngineLoadStats> ShieldsService::load_stats() const {
  std::lock_guard<std::mutex> lock(state_mutex_);
  return stats_;
}

// -------------------------------------------------------------- updates

bool ShieldsService::BeginUpdate() {
  if (!initialized_ || updating_.exchange(true)) return false;
  {
    std::lock_guard<std::mutex> lock(state_mutex_);
    fetched_changed_.clear();
  }
  Notify();
  return true;
}

void ShieldsService::OnListFetched(const std::string& id, int status, std::string body,
                                   const std::string& network_error,
                                   const std::string& etag,
                                   const std::string& last_modified, int64_t now) {
  const bool user = IsUserListId(id);
  const FetchDecision decision = user ? EvaluateUserListFetch(status, body, network_error)
                                      : EvaluateFetch(status, body, network_error);
  std::lock_guard<std::mutex> lock(state_mutex_);
  if (user && state_.lists.find(id) == state_.lists.end()) return;  // Removed meanwhile.
  ListUpdateState& list = state_.lists[id];
  switch (decision.outcome) {
    case FetchOutcome::kNotModified:
      list.error.clear();
      fetched_changed_[id] = false;
      break;
    case FetchOutcome::kFailed:
      list.error = decision.error;
      fetched_changed_[id] = false;
      Log("shields: update of " + id + " failed: " + decision.error);
      break;
    case FetchOutcome::kUpdated: {
      list.error.clear();
      fetched_changed_[id] = true;
      const std::string path = data_dir_ + "/lists/" + id + ".txt";
      // Written on the worker; the state flips to "downloaded" only after the
      // file is in place, so a failed write keeps the last good copy.
      std::string title = user ? ListTitle(body) : std::string();
      const int64_t rules = user ? static_cast<int64_t>(CountRules(body)) : 0;
      worker_->Post([this, id, path, body = std::move(body), etag, last_modified, now,
                     title = std::move(title), rules] {
        const bool ok = WriteFileAtomic(path, body);
        std::lock_guard<std::mutex> inner(state_mutex_);
        auto found = state_.lists.find(id);
        if (found == state_.lists.end()) return;  // A user list removed meanwhile.
        ListUpdateState& l = found->second;
        if (ok) {
          l.downloaded = true;
          l.etag = etag;
          l.last_modified = last_modified;
          l.updated = now;
          if (IsUserListId(id)) {
            l.title = title;
            l.rules = rules;
          }
        } else {
          l.error = "cannot save the list";
        }
      });
      break;
    }
  }
}

void ShieldsService::EndUpdate(int64_t now) {
  bool standard_changed = false;
  bool aggressive_changed = false;
  {
    std::lock_guard<std::mutex> lock(state_mutex_);
    bool all_ok = true;
    for (const ListSpec& spec : BuiltinLists()) {
      auto st = state_.lists.find(std::string(spec.id));
      if (st == state_.lists.end() || !st->second.enabled) continue;
      if (!st->second.error.empty()) all_ok = false;
      auto it = fetched_changed_.find(spec.id);
      if (it == fetched_changed_.end() || !it->second) continue;
      (spec.level == Level::kStandard ? standard_changed : aggressive_changed) = true;
    }
    for (const auto& [id, list] : state_.lists) {
      // A broken user list does not make every list retry hourly.
      if (!IsUserListId(id) || !list.enabled) continue;
      auto it = fetched_changed_.find(id);
      if (it != fetched_changed_.end() && it->second) standard_changed = true;
    }
    state_.last_attempt = now;
    if (all_ok) state_.last_check = now;
  }
  // The state is saved after the list files (same worker, posting order).
  worker_->Post([this] {
    std::lock_guard<std::mutex> lock(state_mutex_);
    WriteFileAtomic(data_dir_ + "/state.tsv", SerializeUpdateState(state_));
  });
  if (standard_changed) QueueLoad(Kind::kStandard, true);
  if (aggressive_changed && aggressive_requested_) QueueLoad(Kind::kAggressive, true);
  worker_->Post([this] {
    updating_ = false;
    Notify();
  });
}

// --------------------------------------------------------------- engines

void ShieldsService::QueueLoad(Kind kind, bool allow_cache) {
  if (!worker_) return;
  worker_->Post([this, kind, allow_cache] { LoadEngine(kind, allow_cache); });
}

void ShieldsService::LoadEngine(Kind kind, bool allow_cache) {
  const Level want = kind == Kind::kStandard ? Level::kStandard : Level::kAggressive;
  const std::string name = kind == Kind::kStandard ? "standard" : "aggressive";
  std::vector<std::pair<std::string, std::string>> inputs;  // id -> path
  {
    std::lock_guard<std::mutex> lock(state_mutex_);
    for (const ListSpec& spec : BuiltinLists()) {
      if (spec.level != want) continue;
      auto it = state_.lists.find(std::string(spec.id));
      if (it != state_.lists.end() && !it->second.enabled) continue;
      inputs.emplace_back(std::string(spec.id), ActiveListPath(std::string(spec.id)));
    }
    // User-added lists (SHLD-002) join the standard engine once downloaded.
    if (kind == Kind::kStandard) {
      for (const auto& [id, list] : state_.lists) {
        if (IsUserListId(id) && list.enabled && list.downloaded) {
          inputs.emplace_back(id, data_dir_ + "/lists/" + id + ".txt");
        }
      }
    }
  }
  std::string key = std::string(kEngineCacheVersion) + "|" + name;
  for (const auto& [id, path] : inputs) key += "|" + id + "=" + FileStamp(path);
  if (kind == Kind::kStandard && !extra_rules_.empty()) {
    key += "|extra=" + std::to_string(Hash(extra_rules_));
  }

  auto publish = [&](std::shared_ptr<const Engine> engine,
                     std::vector<ScriptletSection> scriptlets, const std::string& popups) {
    // The $popup rules (a few thousand lines) compile in a few ms.
    std::shared_ptr<const Engine> popup;
    if (CountRules(popups) > 0) popup = Engine::FromLists(std::vector<std::string_view>{popups});
    {
      std::lock_guard<std::mutex> lock(engine_mutex_);
      (kind == Kind::kStandard ? popup_standard_ : popup_aggressive_) = std::move(popup);
      (kind == Kind::kStandard ? standard_ : aggressive_) = std::move(engine);
      (kind == Kind::kStandard ? scriptlets_standard_ : scriptlets_aggressive_) =
          std::move(scriptlets);
      RebuildPayloadLocked();
    }
    if (kind == Kind::kStandard) standard_ready_ = true;
  };

  if (inputs.empty() && (kind != Kind::kStandard || extra_rules_.empty())) {
    publish(nullptr, {}, {});
    Notify();
    return;
  }

  const std::string dat = data_dir_ + "/engine-" + name + ".dat";
  const std::string key_path = data_dir_ + "/engine-" + name + ".key";
  // The scriptlet rules split off the lists (scriptlet_payload.h format).
  const std::string scriptlets_path = data_dir_ + "/scriptlets-" + name + ".dat";
  // The $popup rules split off the lists, as document rules (plain text).
  const std::string popups_path = data_dir_ + "/popups-" + name + ".txt";
  std::string popups;
  EngineLoadStats stats;
  stats.kind = name;
  stats.lists = inputs.size();
  const int64_t start = NowMs();
  std::string stored_key;
  std::string bytes;
  std::string scriptlet_bytes;
  std::optional<std::vector<ScriptletSection>> cached_scriptlets;
  if (allow_cache && ReadFile(key_path, &stored_key) && stored_key == key &&
      ReadFile(scriptlets_path, &scriptlet_bytes) &&
      (cached_scriptlets = DecodeScriptletPayload(scriptlet_bytes)) && ReadFile(popups_path, &popups) &&
      ReadFile(dat, &bytes)) {
    if (std::unique_ptr<Engine> engine = Engine::Deserialize(bytes)) {
      stats.from_cache = true;
      stats.serialized_bytes = bytes.size();
      stats.millis = NowMs() - start;
      publish(std::move(engine), std::move(*cached_scriptlets), popups);
      Log("shields: " + name + " engine loaded from cache in " +
          std::to_string(stats.millis) + " ms (" + std::to_string(bytes.size()) +
          " bytes)");
      {
        std::lock_guard<std::mutex> lock(state_mutex_);
        stats_.push_back(stats);
      }
      Notify();
      return;
    }
    Log("shields: cached " + name + " engine rejected; recompiling");
  }

  // Compile from the list texts. Scriptlet rules go to the renderer instead
  // (SHLD-006), grouped by trust.
  const uint8_t level_byte = kind == Kind::kStandard ? 1 : 2;
  ScriptletSection trusted{level_byte, true, {}};
  ScriptletSection untrusted{level_byte, false, {}};
  std::vector<std::string> texts;
  texts.reserve(inputs.size() + 1);
  for (const auto& [id, path] : inputs) {
    std::string text;
    if (!ReadFile(path, &text)) {
      // REL-007: no path (it names the Windows user).
      Log("shields: cannot read list " + id);
      continue;
    }
    stats.list_bytes += text.size();
    std::string with_popups;
    SplitScriptletRules(PreprocessFilterList(text), &with_popups,
                        IsTrustedList(id) ? &trusted.text : &untrusted.text);
    std::string rest;
    SplitPopupRules(with_popups, &rest, &popups);
    texts.push_back(std::move(rest));
  }
  if (kind == Kind::kStandard && !extra_rules_.empty()) {
    std::string with_popups;
    SplitScriptletRules(extra_rules_, &with_popups, &untrusted.text);
    std::string rest;
    SplitPopupRules(with_popups, &rest, &popups);
    texts.push_back(std::move(rest));
  }
  std::vector<std::string_view> views(texts.begin(), texts.end());
  std::unique_ptr<Engine> engine = Engine::FromLists(views);
  texts.clear();
  texts.shrink_to_fit();
  if (!engine) {
    Log("shields: compiling the " + name + " engine failed");
    return;  // Keep whatever engine was loaded before.
  }
  std::vector<ScriptletSection> scriptlets;
  if (!trusted.text.empty()) scriptlets.push_back(std::move(trusted));
  if (!untrusted.text.empty()) scriptlets.push_back(std::move(untrusted));
  scriptlet_bytes = EncodeScriptletPayload(scriptlets);
  bytes = engine->Serialize();
  stats.serialized_bytes = bytes.size();
  stats.millis = NowMs() - start;
  publish(std::move(engine), std::move(scriptlets), popups);
  if (!bytes.empty() && WriteFileAtomic(dat, bytes) &&
      WriteFileAtomic(scriptlets_path, scriptlet_bytes) && WriteFileAtomic(popups_path, popups)) {
    WriteFileAtomic(key_path, key);
  }
  Log("shields: " + name + " engine compiled from " + std::to_string(inputs.size()) +
      " lists (" + std::to_string(stats.list_bytes) + " bytes) in " +
      std::to_string(stats.millis) + " ms");
  {
    std::lock_guard<std::mutex> lock(state_mutex_);
    stats_.push_back(stats);
  }
  Notify();
}

}  // namespace veyra::shields
