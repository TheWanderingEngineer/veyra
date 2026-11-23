#include "app/core/tabs/tab_audio.h"

namespace veyra::tabs {
namespace {

bool StartsWith(std::string_view s, std::string_view prefix) {
  return s.substr(0, prefix.size()) == prefix;
}

}  // namespace

bool WatchesAudio(std::string_view url) {
  for (std::string_view scheme : {"https:", "http:", "file:", "data:", "blob:"}) {
    if (StartsWith(url, scheme)) return true;
  }
  return url == "about:blank" || url == "about:srcdoc";
}

std::string AudioWatchOriginalsScript() {
  // The order is AudioOriginal's.
  return R"JS((() => {
  const g = (o, k) => Object.getOwnPropertyDescriptor(o, k).get;
  const M = HTMLMediaElement.prototype;
  return [EventTarget.prototype.addEventListener, g(Event.prototype, 'target'),
          Object.prototype.isPrototypeOf, M, g(M, 'paused'), g(M, 'ended'), g(M, 'muted'),
          g(M, 'volume'), g(M, 'readyState')];
})())JS";
}

bool TabAudioReports::Set(std::string_view frame_id, bool audible) {
  if (frame_id.empty() || frame_id.size() > kMaxFrameIdLength) return false;
  if (!audible) {
    Remove(frame_id);
    return true;
  }
  if (audible_frames_.size() >= kMaxFrames && !audible_frames_.count(frame_id)) return false;
  audible_frames_.emplace(frame_id);
  return true;
}

void TabAudioReports::Remove(std::string_view frame_id) {
  const auto it = audible_frames_.find(frame_id);
  if (it != audible_frames_.end()) audible_frames_.erase(it);
}

AudibleIndicator::Action AudibleIndicator::SetPlaying(bool playing) {
  if (playing == playing_) return Action::kNone;
  playing_ = playing;
  if (playing) {
    if (off_pending_) {
      off_pending_ = false;
      ++seq_;  // The pending timer is stale now.
    }
    if (shown_) return Action::kNone;
    shown_ = true;
    return Action::kChanged;
  }
  if (!shown_ || off_pending_) return Action::kNone;
  off_pending_ = true;
  ++seq_;
  return Action::kScheduleOff;
}

bool AudibleIndicator::OffTimerFired(int seq) {
  if (seq != seq_ || !off_pending_) return false;
  off_pending_ = false;
  if (playing_ || !shown_) return false;
  shown_ = false;
  return true;
}

bool AudibleIndicator::Reset() {
  const bool was_shown = shown_;
  shown_ = false;
  playing_ = false;
  if (off_pending_) {
    off_pending_ = false;
    ++seq_;
  }
  return was_shown;
}

}  // namespace veyra::tabs
