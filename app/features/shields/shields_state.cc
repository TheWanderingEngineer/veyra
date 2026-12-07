#include "app/features/shields/shields_state.h"

namespace veyra {

namespace {
constexpr size_t kMaxPendingRedirects = 256;
}

ShieldsState::ShieldsState() {
  auto policy = std::make_shared<ShieldsPolicy>();
  policy->normal = std::make_shared<shields::SiteSettings>();
  policy_ = policy;
}

std::shared_ptr<const ShieldsPolicy> ShieldsState::policy() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return policy_;
}

void ShieldsState::SetPolicy(std::shared_ptr<const ShieldsPolicy> policy) {
  std::lock_guard<std::mutex> lock(mutex_);
  policy_ = std::move(policy);
}

void ShieldsState::TrackTab(int browser_id, int tab_id, bool is_private) {
  if (browser_id == 0) return;
  std::lock_guard<std::mutex> lock(mutex_);
  Tab& tab = tabs_[browser_id];
  tab.tab_id = tab_id;
  tab.is_private = is_private ? 1 : 0;
}

void ShieldsState::ForgetBrowser(int browser_id) {
  std::lock_guard<std::mutex> lock(mutex_);
  tabs_.erase(browser_id);
  dirty_.erase(browser_id);
}

bool ShieldsState::NoteCommittedNavigation(int browser_id, const std::string& url) {
  if (browser_id == 0) return false;
  std::function<void()> call;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    Tab& tab = tabs_[browser_id];
    if (tab.nav_url == url) return false;
    tab.nav_url = url;
    tab.count = 0;
    tab.popups = 0;
    MarkDirtyLocked(browser_id, &call);
  }
  if (call) call();
  return true;
}

std::optional<bool> ShieldsState::KnownPrivate(int browser_id) const {
  std::lock_guard<std::mutex> lock(mutex_);
  auto it = tabs_.find(browser_id);
  if (it == tabs_.end() || it->second.is_private < 0) return std::nullopt;
  return it->second.is_private == 1;
}

void ShieldsState::SetPrivate(int browser_id, bool is_private) {
  std::lock_guard<std::mutex> lock(mutex_);
  tabs_[browser_id].is_private = is_private ? 1 : 0;
}

void ShieldsState::ResetCount(int browser_id, const std::string& nav_url) {
  std::function<void()> call;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    Tab& tab = tabs_[browser_id];
    tab.nav_url = nav_url;
    if (tab.count == 0) return;
    tab.count = 0;
    tab.popups = 0;
    MarkDirtyLocked(browser_id, &call);
  }
  if (call) call();
}

void ShieldsState::SetNavigationUrl(int browser_id, const std::string& nav_url) {
  std::lock_guard<std::mutex> lock(mutex_);
  tabs_[browser_id].nav_url = nav_url;
}

void ShieldsState::Increment(int browser_id) {
  std::function<void()> call;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    ++tabs_[browser_id].count;
    MarkDirtyLocked(browser_id, &call);
  }
  if (call) call();
}

int ShieldsState::Count(int browser_id) const {
  std::lock_guard<std::mutex> lock(mutex_);
  auto it = tabs_.find(browser_id);
  return it == tabs_.end() ? 0 : it->second.count;
}

void ShieldsState::IncrementPopups(int browser_id) {
  std::function<void()> call;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    Tab& tab = tabs_[browser_id];
    ++tab.count;
    ++tab.popups;
    MarkDirtyLocked(browser_id, &call);
  }
  if (call) call();
}

int ShieldsState::Popups(int browser_id) const {
  std::lock_guard<std::mutex> lock(mutex_);
  auto it = tabs_.find(browser_id);
  return it == tabs_.end() ? 0 : it->second.popups;
}

void ShieldsState::ArmTabUnderGuard(int browser_id, int64_t until) {
  std::lock_guard<std::mutex> lock(mutex_);
  tabs_[browser_id].tabunder_until = until;
}

void ShieldsState::SetClickedHref(int browser_id, std::string href) {
  std::lock_guard<std::mutex> lock(mutex_);
  tabs_[browser_id].clicked_href = std::move(href);
}

void ShieldsState::TabUnderGuard(int browser_id, int64_t* until, std::string* clicked_href) const {
  std::lock_guard<std::mutex> lock(mutex_);
  auto it = tabs_.find(browser_id);
  *until = it == tabs_.end() ? 0 : it->second.tabunder_until;
  *clicked_href = it == tabs_.end() ? std::string() : it->second.clicked_href;
}

std::vector<int> ShieldsState::TakeDirty() {
  std::lock_guard<std::mutex> lock(mutex_);
  std::vector<int> out(dirty_.begin(), dirty_.end());
  dirty_.clear();
  flush_pending_ = false;
  return out;
}

void ShieldsState::SetDirtyCallback(std::function<void()> callback) {
  std::lock_guard<std::mutex> lock(mutex_);
  dirty_callback_ = std::move(callback);
}

void ShieldsState::MarkDirtyLocked(int browser_id, std::function<void()>* to_call) {
  dirty_.insert(browser_id);
  if (!flush_pending_ && dirty_callback_) {
    flush_pending_ = true;
    *to_call = dirty_callback_;
  }
}

void ShieldsState::PutRedirect(uint64_t request_id, std::string data_url) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (redirects_.size() >= kMaxPendingRedirects) redirects_.pop_front();
  redirects_.emplace_back(request_id, std::move(data_url));
}

std::optional<std::string> ShieldsState::TakeRedirect(uint64_t request_id) {
  std::lock_guard<std::mutex> lock(mutex_);
  for (auto it = redirects_.begin(); it != redirects_.end(); ++it) {
    if (it->first == request_id) {
      std::string data = std::move(it->second);
      redirects_.erase(it);
      return data;
    }
  }
  return std::nullopt;
}

}  // namespace veyra
