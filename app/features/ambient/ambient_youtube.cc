#include "app/features/ambient/ambient_youtube.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <utility>

#include "app/features/ambient/core/youtube_url.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra {

namespace {

using ambient::YtChannel;
using ambient::YtError;
using ambient::YtEvent;

// After the player answered: how long a late "this video cannot play here"
// may still arrive before the probe counts as good.
constexpr int kProbeSettleMs = 500;
// A title that is not there yet is waited for this long after "ready".
constexpr int kProbeTitleWaitMs = 2500;
// A host that died is replaced this many times in a row.
constexpr int kMaxHostRestarts = 3;

int64_t MonotonicMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

int64_t WallMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

}  // namespace

AmbientYoutube::AmbientYoutube(FeatureHost* host, bool verbose, std::function<void()> changed)
    : host_env_(host), verbose_(verbose), changed_(std::move(changed)) {}

AmbientYoutube::~AmbientYoutube() { Shutdown(); }

void AmbientYoutube::Shutdown() {
  alive_.reset();
  ++tick_generation_;
  changed_ = nullptr;
  // Probes still waiting get no answer: their callers are shutting down too.
  probes_.clear();
  channels_.clear();
  if (host_) {
    host_->Close();
    host_ = nullptr;
  }
  host_env_ = nullptr;
}

// ---------------------------------------------------------------------------
// Sources.

const ambient::YtSource* AmbientYoutube::Find(int64_t id) const {
  for (const ambient::YtSource& s : sources_) {
    if (s.id == id) return &s;
  }
  return nullptr;
}

void AmbientYoutube::SetSources(std::vector<ambient::YtSource> sources) {
  sources_ = std::move(sources);
  sources_loaded_ = true;
  const int64_t now = MonotonicMs();
  for (auto& [id, c] : channels_) {
    const ambient::YtSource* s = Find(id);
    if (!s || s->video_id != c.channel->video_id()) {
      // Deleted: it stops and goes (Tick unloads it).
      c.in_mix = false;
      c.channel->Stop(now, 0);
    } else if (!(s->options == c.channel->options())) {
      c.channel->SetOptions(s->options, now);
    }
  }
  Flush();
  ScheduleTick();
}

// ---------------------------------------------------------------------------
// Host.

bool AmbientYoutube::EnsureHost() {
  if (host_) return true;
  if (!alive_ || !host_env_) return false;
  host_ = YoutubeHost::Create(this, host_env_->RequestHandlers(), verbose_);
  if (!host_) return false;
  ++hosts_created_;
  idle_since_ = 0;
  if (verbose_) LOG(WARNING) << "AMBYT host created";
  return true;
}

void AmbientYoutube::CloseHost() {
  if (!host_) return;
  const int64_t now = MonotonicMs();
  // Positions are kept: a source played again continues where it was.
  for (auto& [id, c] : channels_) c.channel->PlayerLost(now);
  if (verbose_) {
    for (const std::string& h : host_->contacted_hosts()) test_hosts_.insert(h);
  }
  host_->Close();
  host_ = nullptr;
  idle_since_ = 0;
  if (verbose_) LOG(WARNING) << "AMBYT host closed";
}

void AmbientYoutube::OnYoutubeHostReady() {
  ScheduleTick();
}

void AmbientYoutube::OnYoutubeHostLost() {
  if (!host_) return;
  const int64_t now = MonotonicMs();
  host_->Close();
  host_ = nullptr;
  idle_since_ = 0;
  const bool retry = ++host_restarts_ <= kMaxHostRestarts;
  LOG(WARNING) << "ambient: the YouTube player was lost" << (retry ? ", starting it again" : "");
  for (auto& [id, c] : channels_) {
    const bool wanted = c.channel->wants_play();
    c.channel->PlayerLost(now);
    if (!wanted) continue;
    if (retry) {
      StartChannel(c, now, /*fade=*/true);
    } else {
      c.channel->Abort(YtError::kPlayback);
    }
  }
  // Probes: one answer each.
  std::vector<int> slots;
  for (const auto& [slot, p] : probes_) slots.push_back(slot);
  for (int slot : slots) FinishProbe(slot, YtError::kUnknown);
  // Not from inside the host's own callback: it may still be creating.
  std::weak_ptr<int> alive = alive_;
  CefPostTask(TID_UI, base::BindOnce(
                          [](std::weak_ptr<int> alive, AmbientYoutube* self) {
                            if (!alive.lock()) return;
                            self->Flush();
                            self->NotifyIfChanged();
                            self->ScheduleTick();
                          },
                          alive, this));
}

AmbientYoutube::Channel* AmbientYoutube::ChannelForSlot(int slot) {
  for (auto& [id, c] : channels_) {
    if (c.slot == slot) return &c;
  }
  return nullptr;
}

void AmbientYoutube::OnYoutubePlayerEvent(int slot, const YtEvent& event) {
  const int64_t now = MonotonicMs();
  if (auto it = probes_.find(slot); it != probes_.end()) {
    it->second.retry_at = 0;  // It answers.
    OnProbeEvent(it->second, event, now);
    ScheduleTick();
    return;
  }
  Channel* c = ChannelForSlot(slot);
  if (!c) return;
  c->last_event = now;
  c->retry_at = 0;  // It answers.
  c->channel->OnEvent(event, now);
  // What the event changed is sent at once, with the shared gain as it is
  // now (a player that starts playing gets its volume again).
  c->channel->Tick(now, Global(now));
  if (event.type == YtEvent::Type::kState && event.code == ambient::kYtPlaying) host_restarts_ = 0;
  Flush();
  UpdateHost(now);
  NotifyIfChanged();
  ScheduleTick();
}

// ---------------------------------------------------------------------------
// Playback.

void AmbientYoutube::StartChannel(Channel& c, int64_t now, bool fade) {
  c.channel->Start(now, fade);
  c.start_deadline = now + kStartTimeoutMs;
  c.retry_at = c.channel->loaded() && c.channel->starting() ? now + kRetryMs : 0;
  c.last_event = now;
}

void AmbientYoutube::ApplyMix(const ambient::Mix& mix, bool playing, bool restart) {
  const int64_t now = MonotonicMs();
  mix_ = mix;
  playing_ = playing;
  const float master = std::clamp(mix.master, 0.0f, 1.0f);
  for (auto& [id, c] : channels_) {
    const bool in_mix = std::any_of(mix.yt.begin(), mix.yt.end(),
                                    [id = id](const ambient::YtLayer& l) { return l.source == id; });
    if (in_mix || !c.in_mix) continue;
    // Removed from the mix: its own fade-out, then Tick unloads it.
    c.in_mix = false;
    c.channel->Stop(now, playing ? c.channel->options().fade_out_ms : 0);
  }
  for (const ambient::YtLayer& layer : mix.yt) {
    const ambient::YtSource* source = Find(layer.source);
    if (!source) continue;  // Deleted, or the library is not loaded yet.
    auto it = channels_.find(layer.source);
    bool fresh = false;
    if (it == channels_.end()) {
      Channel c;
      c.slot = next_slot_++;
      c.channel = std::make_unique<YtChannel>(source->video_id, source->options, source->duration_s);
      it = channels_.emplace(layer.source, std::move(c)).first;
      fresh = true;
    }
    Channel& c = it->second;
    const bool back = !c.in_mix;  // Removed a moment ago, added again.
    c.in_mix = true;
    c.channel->SetLevel(mix.YtGain(layer) * master * master * kTrim, now);
    if (!playing || pausing_) continue;
    if (fresh || back || (restart && !c.channel->wants_play())) {
      // A source that played to its end starts over when the user plays.
      if (c.channel->phase() == YtChannel::Phase::kEnded) c.channel->Rewind();
      // Everything fading in together needs no fade of its own.
      StartChannel(c, now, /*fade=*/!restart || fresh);
    }
  }
  // At once, not with the next fade step: a change that needs no fade
  // (fades set to 0, a level jump) must not wait for one to be sent.
  Tick();
}

// While AmbientFeature calls in, |changed_| is not called back: the feature
// is in the middle of changing its state (SetMix comes before Play, and a
// source that is not started yet in between would look like "nothing left
// to hear"). It hears about the change right after, from a task.
AmbientYoutube::CallScope::CallScope(AmbientYoutube* self) : self_(self) { ++self_->call_depth_; }

AmbientYoutube::CallScope::~CallScope() {
  if (--self_->call_depth_ > 0 || !self_->notify_later_) return;
  self_->notify_later_ = false;
  std::weak_ptr<int> alive = self_->alive_;
  CefPostTask(TID_UI, base::BindOnce(
                          [](std::weak_ptr<int> alive, AmbientYoutube* self) {
                            if (alive.lock()) self->NotifyIfChanged();
                          },
                          alive, self_));
}

void AmbientYoutube::Play(const ambient::Mix& mix, int fade_ms) {
  CallScope scope(this);
  const int64_t now = MonotonicMs();
  pausing_ = false;
  fade_.To(1, now, fade_ms);
  ApplyMix(mix, /*playing=*/true, /*restart=*/true);
}

void AmbientYoutube::SetMix(const ambient::Mix& mix, bool playing) {
  CallScope scope(this);
  ApplyMix(mix, playing, /*restart=*/false);
}

void AmbientYoutube::Pause(int fade_ms) {
  CallScope scope(this);
  const int64_t now = MonotonicMs();
  playing_ = false;
  pausing_ = true;
  fade_.To(0, now, std::max(0, fade_ms));
  Tick();
}

void AmbientYoutube::SetDuck(float gain, int ms) {
  CallScope scope(this);
  duck_.To(std::clamp(gain, 0.0f, 1.0f), MonotonicMs(), ms);
  Tick();
}

float AmbientYoutube::Global(int64_t now) const { return fade_.At(now) * duck_.At(now); }

std::optional<double> AmbientYoutube::Seek(int64_t source, double seconds) {
  auto it = channels_.find(source);
  if (it == channels_.end() || !it->second.in_mix) return std::nullopt;
  CallScope scope(this);
  const double to = it->second.channel->Seek(seconds, MonotonicMs());
  Tick();
  return to;
}

bool AmbientYoutube::AnyWanted() const {
  for (const auto& [id, c] : channels_) {
    if (c.in_mix && c.channel->wants_play()) return true;
  }
  // Sources whose channel does not exist yet (the library is still loading)
  // count as wanted.
  if (!sources_loaded_ && !mix_.yt.empty()) return true;
  return false;
}

std::string AmbientYoutube::FirstErrorMessage() const {
  for (const auto& [id, c] : channels_) {
    if (c.in_mix && c.channel->error() != YtError::kNone) return ambient::YtErrorMessage(c.channel->error());
  }
  return {};
}

void AmbientYoutube::Flush() {
  for (auto& [id, c] : channels_) {
    for (const ambient::YtCommand& command : c.channel->TakeCommands()) {
      if (!host_) {
        if (command.type != ambient::YtCommand::Type::kLoad) continue;  // Nothing to tell.
        if (!EnsureHost()) {
          c.channel->Abort(YtError::kPlayback);
          break;
        }
      }
      host_->Send(c.slot, command);
    }
  }
}

void AmbientYoutube::UpdateHost(int64_t now) {
  if (!host_) return;
  // A probe loads a player too.
  bool starting = !probes_.empty();
  bool audible = false;
  bool busy = !probes_.empty();
  for (const auto& [id, c] : channels_) {
    starting = starting || c.channel->starting();
    audible = audible || !c.channel->stopped();
    busy = busy || c.channel->wants_play() || !c.channel->stopped();
  }
  // Awake while a player loads or starts, asleep as soon as it plays
  // (YoutubeHost::SetAwake).
  host_->SetAwake(starting || (keep_awake_for_tests_ && audible));
  host_->SetMuted(!audible);
  host_->SetBusy(starting || audible);
  if (busy) {
    idle_since_ = 0;
  } else if (!idle_since_) {
    idle_since_ = now;
  }
  if (idle_since_ && now - idle_since_ >= idle_close_ms_) CloseHost();
}

void AmbientYoutube::Tick() {
  if (!alive_) return;
  const int64_t now = MonotonicMs();
  if (pausing_ && !fade_.Active(now)) {
    pausing_ = false;
    for (auto& [id, c] : channels_) c.channel->Stop(now, 0);
  }
  const float global = Global(now);
  for (auto it = channels_.begin(); it != channels_.end();) {
    Channel& c = it->second;
    YtChannel& ch = *c.channel;
    ch.Tick(now, global);
    if (ch.starting() && now >= c.start_deadline) {
      ch.Abort(YtError::kTimeout);
    } else if (ch.starting() && c.retry_at && now >= c.retry_at) {
      c.retry_at = 0;
      LOG(WARNING) << "ambient: the YouTube player did not answer, loading it again";
      ch.Unload(now);
      ch.Start(now, /*fade=*/true);
    } else if (ch.wants_play() && ch.phase() == YtChannel::Phase::kPlaying &&
               now - c.last_event >= kStallMs) {
      // The player's process may have died without a word: a new player.
      if (++host_restarts_ <= kMaxHostRestarts) {
        ch.Unload(now);
        StartChannel(c, now, /*fade=*/true);
      } else {
        ch.Abort(YtError::kPlayback);
      }
    }
    if (!c.in_mix && ch.stopped()) {
      ch.Unload(now);
      for (const ambient::YtCommand& command : ch.TakeCommands()) {
        if (host_) host_->Send(c.slot, command);
      }
      it = channels_.erase(it);
      continue;
    }
    ++it;
  }
  Flush();
  // Probes: the answer after "ready" settled, or the deadline.
  std::vector<std::pair<int, YtError>> done;
  for (auto& [slot, p] : probes_) {
    if (p.fetching) continue;
    if (!p.ready && p.retry_at && now >= p.retry_at && host_) {
      p.retry_at = 0;
      LOG(WARNING) << "ambient: the YouTube player did not answer, loading it again";
      ambient::YtCommand load;
      load.type = ambient::YtCommand::Type::kLoad;
      load.video_id = p.video_id;
      host_->Send(slot, load);  // Replaces the player of this slot.
    }
    if (p.ready && now >= p.settle_at) {
      done.emplace_back(slot, YtError::kNone);
    } else if (now >= p.deadline) {
      done.emplace_back(slot, YtError::kTimeout);
    }
  }
  for (const auto& [slot, error] : done) FinishProbe(slot, error);
  UpdateHost(now);
  NotifyIfChanged();
  ScheduleTick();
}

void AmbientYoutube::ScheduleTick() {
  if (!alive_) return;
  const int64_t now = MonotonicMs();
  int64_t wait = -1;
  auto want = [&wait](int64_t ms) {
    if (ms < 0) return;
    if (wait < 0 || ms < wait) wait = ms;
  };
  if (fade_.Active(now) || duck_.Active(now)) want(YtChannel::kRampTickMs);
  if (pausing_ && !fade_.Active(now)) want(0);
  for (const auto& [id, c] : channels_) {
    want(c.channel->NextWakeMs(now));
    if (c.channel->starting()) want(std::max<int64_t>(0, c.start_deadline - now));
    if (c.channel->starting() && c.retry_at) want(std::max<int64_t>(0, c.retry_at - now));
    if (c.channel->wants_play() && c.channel->phase() == YtChannel::Phase::kPlaying) {
      want(std::max<int64_t>(0, c.last_event + kStallMs - now));
    }
    if (!c.in_mix && c.channel->stopped()) want(0);
  }
  for (const auto& [slot, p] : probes_) {
    if (p.fetching) continue;
    want(std::max<int64_t>(0, (p.ready ? std::min(p.settle_at, p.deadline) : p.deadline) - now));
    if (!p.ready && p.retry_at) want(std::max<int64_t>(0, p.retry_at - now));
  }
  if (host_ && idle_since_) want(std::max<int64_t>(0, idle_since_ + idle_close_ms_ - now));
  const int generation = ++tick_generation_;
  if (wait < 0) return;
  std::weak_ptr<int> alive = alive_;
  CefPostDelayedTask(TID_UI,
                     base::BindOnce(
                         [](std::weak_ptr<int> alive, AmbientYoutube* self, int generation) {
                           if (!alive.lock() || generation != self->tick_generation_) return;
                           self->Tick();
                         },
                         alive, this, generation),
                     std::max<int64_t>(wait, 5));
}

void AmbientYoutube::NotifyIfChanged() {
  if (call_depth_ > 0) {
    notify_later_ = true;  // See CallScope.
    return;
  }
  std::string signature;
  for (const auto& [id, c] : channels_) {
    signature += std::to_string(id) + ":" + YtChannel::PhaseName(c.channel->phase()) + ":" +
                 ambient::YtErrorName(c.channel->error()) + ":" +
                 (c.channel->wants_play() ? "w" : "") + (c.in_mix ? "" : "x") + ";";
  }
  if (signature == last_signature_) return;
  last_signature_ = signature;
  if (verbose_) LOG(WARNING) << "AMBYT channels " << signature;
  if (changed_) changed_();
}

// ---------------------------------------------------------------------------
// Probes.

void AmbientYoutube::Probe(const std::string& video_id, ProbeDone done) {
  CEF_REQUIRE_UI_THREAD();
  ProbeResult failed;
  if (!ambient::IsValidYoutubeId(video_id)) {
    failed.error = YtError::kInvalid;
    return done(failed);
  }
  if (!EnsureHost()) {
    failed.error = YtError::kPlayback;
    return done(failed);
  }
  const int64_t now = MonotonicMs();
  ProbeState p;
  p.slot = next_slot_++;
  p.video_id = video_id;
  p.deadline = now + kProbeTimeoutMs;
  p.retry_at = now + kRetryMs;
  p.done = std::move(done);
  const int slot = p.slot;
  probes_.emplace(slot, std::move(p));
  ambient::YtCommand load;
  load.type = ambient::YtCommand::Type::kLoad;
  load.video_id = video_id;
  host_->Send(slot, load);
  UpdateHost(now);
  ScheduleTick();
}

void AmbientYoutube::OnProbeEvent(ProbeState& p, const YtEvent& event, int64_t now) {
  switch (event.type) {
    case YtEvent::Type::kInfo:
      if (!event.title.empty()) {
        p.result.title = event.title;
        // The title was what the answer waited for.
        if (p.ready) p.settle_at = std::min(p.settle_at, now + kProbeSettleMs);
      }
      if (event.duration > 0) p.result.duration_s = event.duration;
      return;
    case YtEvent::Type::kTime:
      if (event.duration > 0) p.result.duration_s = event.duration;
      return;
    case YtEvent::Type::kReady:
      if (p.ready) return;
      p.ready = true;
      p.settle_at = now + (p.result.title.empty() ? kProbeTitleWaitMs : kProbeSettleMs);
      return;
    case YtEvent::Type::kError:
      FinishProbe(p.slot, ambient::YtErrorFromPlayerCode(event.code));
      return;
    case YtEvent::Type::kLoadFailed:
      FinishProbe(p.slot, YtError::kOffline);
      return;
    case YtEvent::Type::kState:
    case YtEvent::Type::kVolume:
      return;
  }
}

void AmbientYoutube::FinishProbe(int slot, YtError error) {
  auto it = probes_.find(slot);
  if (it == probes_.end()) return;
  ProbeState& p = it->second;
  if (error == YtError::kNone && host_ && !p.fetching) {
    // The poster image last: the probe's player is no longer needed.
    p.fetching = true;
    ambient::YtCommand unload;
    unload.type = ambient::YtCommand::Type::kUnload;
    host_->Send(slot, unload);
    std::weak_ptr<int> alive = alive_;
    host_->FetchThumbnail(p.video_id, [alive, this, slot](std::string thumb) {
      if (!alive.lock()) return;
      auto found = probes_.find(slot);
      if (found == probes_.end()) return;
      ProbeState probe = std::move(found->second);
      probes_.erase(found);
      probe.result.thumb = std::move(thumb);
      probe.result.error = YtError::kNone;
      UpdateHost(MonotonicMs());
      ScheduleTick();
      if (probe.done) probe.done(probe.result);
    });
    return;
  }
  ProbeState probe = std::move(p);
  probes_.erase(it);
  if (host_ && !probe.fetching) {
    ambient::YtCommand unload;
    unload.type = ambient::YtCommand::Type::kUnload;
    host_->Send(slot, unload);
  }
  probe.result.error = error == YtError::kNone ? YtError::kUnknown : error;
  if (probe.done) probe.done(probe.result);
}

// ---------------------------------------------------------------------------
// Bridge.

CefRefPtr<CefListValue> AmbientYoutube::StateList(const ambient::Mix& mix) const {
  const int64_t now = MonotonicMs();
  const double wall = static_cast<double>(WallMs());
  CefRefPtr<CefListValue> list = CefListValue::Create();
  for (const ambient::YtLayer& layer : mix.yt) {
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetDouble("source", static_cast<double>(layer.source));
    auto it = channels_.find(layer.source);
    const YtChannel* ch = it != channels_.end() && it->second.in_mix ? it->second.channel.get() : nullptr;
    const ambient::YtSource* source = Find(layer.source);
    d->SetString("status", ch ? YtChannel::PhaseName(ch->phase()) : "idle");
    const YtError error = ch ? ch->error() : YtError::kNone;
    d->SetString("error", ambient::YtErrorName(error));
    d->SetString("message", ambient::YtErrorMessage(error));
    // Where it is now; the UI moves on from |at| (wall-clock ms) by itself.
    d->SetDouble("position", std::round((ch ? ch->Position(now) : 0.0) * 10.0) / 10.0);
    d->SetDouble("duration", ch && ch->duration() > 0 ? ch->duration() : source ? source->duration_s : 0.0);
    d->SetDouble("speed", ch ? ch->options().speed : 1.0);
    d->SetDouble("at", wall);
    list->SetDictionary(list->GetSize(), d);
  }
  return list;
}

void AmbientYoutube::SetKeepAwakeForTests(bool keep) {
  keep_awake_for_tests_ = keep;
  UpdateHost(MonotonicMs());
}

void AmbientYoutube::SetIdleCloseMs(int ms) {
  idle_close_ms_ = ms;
  ScheduleTick();
}

CefRefPtr<CefDictionaryValue> AmbientYoutube::TestDict() const {
  const int64_t now = MonotonicMs();
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  d->SetBool("host", host_ != nullptr);
  d->SetBool("pageReady", host_ && host_->page_ready());
  d->SetBool("awake", host_ && host_->awake());
  d->SetBool("windowHidden", host_ && host_->window_hidden());
  d->SetBool("muted", !host_ || host_->muted());
  d->SetInt("browserId", host_ ? host_->browser_id() : 0);
  d->SetInt("hostsCreated", hosts_created_);
  d->SetDouble("fade", fade_.At(now));
  d->SetDouble("duck", duck_.At(now));
  d->SetInt("probes", static_cast<int>(probes_.size()));
  CefRefPtr<CefListValue> list = CefListValue::Create();
  for (const auto& [id, c] : channels_) {
    CefRefPtr<CefDictionaryValue> ch = CefDictionaryValue::Create();
    ch->SetDouble("source", static_cast<double>(id));
    ch->SetInt("slot", c.slot);
    ch->SetString("phase", YtChannel::PhaseName(c.channel->phase()));
    ch->SetBool("wantsPlay", c.channel->wants_play());
    ch->SetBool("loaded", c.channel->loaded());
    ch->SetBool("inMix", c.in_mix);
    ch->SetDouble("volume", c.channel->sent_volume());
    ch->SetDouble("gain", c.channel->gain());
    ch->SetDouble("playerVolume", c.channel->player_volume());
    ch->SetBool("playerMuted", c.channel->player_muted());
    ch->SetDouble("position", c.channel->Position(now));
    ch->SetDouble("duration", c.channel->duration());
    ch->SetString("error", ambient::YtErrorName(c.channel->error()));
    ch->SetString("title", c.channel->title());
    list->SetDictionary(list->GetSize(), ch);
  }
  d->SetList("channels", list);
  CefRefPtr<CefListValue> hosts = CefListValue::Create();
  std::set<std::string> all = test_hosts_;
  if (host_) {
    for (const std::string& h : host_->contacted_hosts()) all.insert(h);
  }
  for (const std::string& h : all) hosts->SetString(hosts->GetSize(), h);
  d->SetList("hosts", hosts);
  return d;
}

}  // namespace veyra
