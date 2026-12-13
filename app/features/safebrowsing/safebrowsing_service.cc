#include "app/features/safebrowsing/safebrowsing_service.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <system_error>
#include <utility>

#include "app/features/feature.h"
#include "app/features/shields/list_download.h"
#include "app/services/util/utf8_path.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra::safebrowsing {
namespace {

namespace fs = std::filesystem;

constexpr char kStateFile[] = "lists.state";
// The timer wakes up at least this often to look again (settings change, the machine sleeps).
constexpr int64_t kMaxTimerDelay = 10 * kMinute;

int64_t WallNow() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
      .count();
}

void PostToFile(std::function<void()> task) {
  CefPostTask(TID_FILE_USER_VISIBLE, base::BindOnce([](std::function<void()> t) { t(); }, std::move(task)));
}

std::string ReadFile(const std::string& path) {
  std::ifstream in(PathFromUtf8(path), std::ios::binary);
  if (!in) return {};
  return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// Writes |data| next to |path| and renames it over |path|, so a crash never leaves half a list.
bool WriteFileAtomic(const std::string& path, std::string_view data) {
  const std::string tmp = path + ".tmp";
  {
    std::ofstream out(PathFromUtf8(tmp), std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
    if (!out) return false;
  }
  std::error_code ec;
  fs::rename(PathFromUtf8(tmp), PathFromUtf8(path), ec);
  if (ec) {
    fs::remove(PathFromUtf8(tmp), ec);
    return false;
  }
  return true;
}

std::string ListPath(const std::string& dir, std::string_view id) { return dir + "/" + std::string(id) + ".txt"; }

int64_t NewJitter() {
  std::random_device rd;
  return std::uniform_int_distribution<int64_t>(0, kMaxJitter)(rd);
}

}  // namespace

// static
Service& Service::Get() {
  static Service* service = new Service();  // Never destroyed (pending tasks may still name it).
  return *service;
}

void Service::Start(void* instance, const std::string& data_dir, std::string test_base_url) {
  CEF_REQUIRE_UI_THREAD();
  const bool first = instances_.empty();
  instances_.insert(instance);
  if (!first) return;
  ++generation_;
  dir_ = data_dir;
  test_base_url_ = std::move(test_base_url);
  startup_ = WallNow();
  jitter_ = NewJitter();
  loaded_ = false;
  updating_ = false;
  indexes_.clear();
  matcher_.reset();
  state_ = shields::UpdateState();
  if (dir_.empty()) {
    loaded_ = true;
    return;
  }
  const int generation = generation_;
  const std::string dir = dir_;
  PostToFile([generation, dir] {
    std::error_code ec;
    fs::create_directories(PathFromUtf8(dir), ec);
    auto state = std::make_shared<shields::UpdateState>(shields::ParseUpdateState(ReadFile(dir + "/" + kStateFile)));
    auto indexes = std::make_shared<std::map<std::string, std::shared_ptr<const ListIndex>, std::less<>>>();
    for (const ListSpec& spec : BuiltinLists()) {
      const std::string text = ReadFile(ListPath(dir, spec.id));
      if (text.empty()) continue;
      ParseStats st;
      (*indexes)[std::string(spec.id)] = std::make_shared<const ListIndex>(ParseList(text, &st));
      LOG(WARNING) << "safebrowsing: loaded " << spec.id << " (" << st.hosts << " sites, " << st.urls
                   << " addresses, " << st.shared << " shared hosts skipped)";
    }
    PostToUi([generation, state, indexes] {
      Service& s = Get();
      if (generation != s.generation_) return;
      s.state_ = std::move(*state);
      s.indexes_ = std::move(*indexes);
      s.loaded_ = true;
      s.Rebuild();
      s.Notify();
      s.Tick(generation);
    });
  });
}

void Service::Stop(void* instance) {
  CEF_REQUIRE_UI_THREAD();
  instances_.erase(instance);
  wanted_.erase(instance);
  if (!instances_.empty()) return;
  ++generation_;  // Pending loads, fetches and timer ticks become no-ops.
  updating_ = false;
  matcher_.reset();
  indexes_.clear();
  loaded_ = false;
}

void Service::SetWanted(void* instance, bool wanted) {
  if (wanted) {
    wanted_.insert(instance);
  } else {
    wanted_.erase(instance);
  }
}

bool Service::AutoAllowed() const { return test_base_url_.empty() && !wanted_.empty() && !dir_.empty(); }

Match Service::Check(std::string_view url) const {
  if (!matcher_) return {};
  return matcher_->Check(url);
}

std::string Service::ListUrl(const ListSpec& spec) const {
  if (!test_base_url_.empty()) return test_base_url_ + std::string(spec.id) + ".txt";
  return std::string(spec.url);
}

void Service::Tick(int generation) {
  if (generation != generation_ || instances_.empty()) return;
  int64_t delay = kMaxTimerDelay;
  if (AutoAllowed() && !updating_ && loaded_) {
    const int64_t next = NextCheckDelay(state_, WallNow(), startup_, jitter_);
    if (next == 0) {
      UpdateNow();
    } else if (next > 0) {
      delay = std::min(delay, next);
    }
  }
  CefPostDelayedTask(TID_UI, base::BindOnce([](int gen) { Get().Tick(gen); }, generation), delay);
}

void Service::UpdateNow() {
  CEF_REQUIRE_UI_THREAD();
  if (updating_ || instances_.empty() || dir_.empty() || !loaded_) return;
  updating_ = true;
  all_ok_ = true;
  next_index_ = 0;
  LOG(WARNING) << "safebrowsing: updating the lists";
  Notify();
  FetchNext(generation_);
}

void Service::FetchNext(int generation) {
  if (generation != generation_) return;
  if (next_index_ >= BuiltinLists().size()) {
    FinishUpdate();
    return;
  }
  const ListSpec& spec = BuiltinLists()[next_index_++];
  ListDownloadRequest request;
  request.url = ListUrl(spec);
  auto it = state_.lists.find(spec.id);
  // Conditional headers only for a copy that is still on disk.
  if (it != state_.lists.end() && indexes_.count(spec.id)) request.headers = shields::ConditionalHeaders(it->second);
  request.max_bytes = spec.max_bytes;
  request.stop_on_redirect = true;  // Only the list's own address, never where it might send us.
  const std::string id(spec.id);
  DownloadList(std::move(request), [generation, id](ListDownloadResult r) {
    Get().OnFetched(generation, id, r.status, std::move(r.body), std::move(r.error), std::move(r.etag),
                    std::move(r.last_modified));
  });
}

void Service::OnFetched(int generation, const std::string& id, int status, std::string body, std::string error,
                        std::string etag, std::string last_modified) {
  if (generation != generation_) return;
  const ListSpec* spec = FindList(id);
  if (!spec) return FetchNext(generation);
  const shields::FetchDecision d =
      EvaluateFetch(*spec, status, body, error, test_base_url_.empty() ? spec->min_entries : 1);
  shields::ListUpdateState& list = state_.lists[id];
  if (d.outcome == shields::FetchOutcome::kFailed) {
    all_ok_ = false;
    list.error = d.error;
    LOG(WARNING) << "safebrowsing: " << id << " not updated: " << d.error;
    Notify();
    return FetchNext(generation);
  }
  if (d.outcome == shields::FetchOutcome::kNotModified) {
    list.error.clear();
    return FetchNext(generation);
  }
  // A new copy: write and parse it on the file thread, then swap it in.
  const std::string path = ListPath(dir_, id);
  auto text = std::make_shared<std::string>(std::move(body));
  PostToFile([generation, id, path, text, etag, last_modified] {
    const bool written = WriteFileAtomic(path, *text);
    ParseStats st;
    auto index = std::make_shared<const ListIndex>(ParseList(*text, &st));
    text->clear();
    text->shrink_to_fit();
    LOG(WARNING) << "safebrowsing: " << id << " updated (" << st.hosts << " sites, " << st.urls << " addresses, "
                 << st.shared << " shared hosts skipped)" << (written ? "" : "; could not save it");
    PostToUi([generation, id, index, written, etag, last_modified] {
      Service& s = Get();
      if (generation != s.generation_) return;
      shields::ListUpdateState& l = s.state_.lists[id];
      l.downloaded = true;
      l.etag = written ? etag : std::string();
      l.last_modified = written ? last_modified : std::string();
      l.updated = WallNow();
      l.error.clear();
      l.rules = static_cast<int64_t>(index->entries());
      s.indexes_[id] = index;
      s.Rebuild();
      s.Notify();
      s.FetchNext(generation);
    });
  });
}

void Service::FinishUpdate() {
  const int64_t now = WallNow();
  state_.last_attempt = now;
  if (all_ok_) state_.last_check = now;
  updating_ = false;
  jitter_ = NewJitter();
  SaveState();
  LOG(WARNING) << "safebrowsing: update finished" << (all_ok_ ? "" : " (with errors)");
  Notify();
}

void Service::SaveState() {
  if (dir_.empty()) return;
  const std::string path = dir_ + "/" + kStateFile;
  const std::string text = shields::SerializeUpdateState(state_);
  PostToFile([path, text] { WriteFileAtomic(path, text); });
}

void Service::Rebuild() {
  auto m = std::make_shared<Matcher>();
  for (const ListSpec& spec : BuiltinLists()) {
    auto it = indexes_.find(spec.id);
    if (it != indexes_.end()) m->Add(spec.threat, it->second);
  }
  matcher_ = std::move(m);
}

std::vector<ListStatus> Service::Lists() const {
  std::vector<ListStatus> out;
  for (const ListSpec& spec : BuiltinLists()) {
    ListStatus s;
    s.spec = &spec;
    auto idx = indexes_.find(spec.id);
    s.present = idx != indexes_.end();
    s.entries = s.present ? idx->second->entries() : 0;
    auto st = state_.lists.find(spec.id);
    if (st != state_.lists.end()) {
      s.updated = s.present ? st->second.updated : 0;
      s.error = st->second.error;
    }
    out.push_back(std::move(s));
  }
  return out;
}

int Service::AddObserver(std::function<void()> observer) {
  const int id = next_observer_++;
  observers_[id] = std::move(observer);
  return id;
}

void Service::RemoveObserver(int id) { observers_.erase(id); }

void Service::Notify() {
  // Copy: an observer may remove itself.
  std::vector<std::function<void()>> list;
  for (const auto& [id, fn] : observers_) list.push_back(fn);
  for (const auto& fn : list) fn();
}

}  // namespace veyra::safebrowsing
