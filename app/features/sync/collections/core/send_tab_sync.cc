#include "app/features/sync/collections/core/send_tab_sync.h"

#include <algorithm>
#include <charconv>
#include <utility>

#include "app/features/sync/collections/core/merge.h"
#include "app/features/sync/collections/core/sync_meta_store.h"
#include "app/features/sync/collections/core/sync_util.h"

namespace veyra::sync {
namespace {

constexpr char kReceived[] = "received";
constexpr char kDone[] = "done";

SendTabAdapter*& Current() {
  static SendTabAdapter* current = nullptr;
  return current;
}

std::string TruncateUtf8(const std::string& s, size_t max) {
  if (s.size() <= max) return s;
  size_t end = max;
  while (end > 0 && (static_cast<uint8_t>(s[end]) & 0xC0) == 0x80) --end;
  return s.substr(0, end);
}

bool IsMessageId(const std::string& id) {
  if (id.size() != 32) return false;
  return std::all_of(id.begin(), id.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

bool Expired(int64_t sent_ms, int64_t now_ms) { return sent_ms <= 0 || sent_ms + kSendTabTtlMs <= now_ms; }

}  // namespace

bool IsSendableTabUrl(const std::string& url) {
  if (url.size() > kMaxSendTabUrlBytes) return false;
  const bool http = url.rfind("http://", 0) == 0;
  if (!http && url.rfind("https://", 0) != 0) return false;
  if (url.size() <= (http ? 7u : 8u)) return false;
  return std::none_of(url.begin(), url.end(), [](char c) { return static_cast<unsigned char>(c) <= 0x20 || c == 0x7f; });
}

std::string DeliveryProfileDir(const ReceivedTab& tab, const std::function<std::string(const std::string&)>& dir_for_sync_id,
                               const std::string& default_dir) {
  if (!tab.sender_profile.empty() && IsValidSyncId(tab.sender_profile) && dir_for_sync_id) {
    std::string dir = dir_for_sync_id(tab.sender_profile);
    if (!dir.empty()) return dir;
  }
  return default_dir;
}

SendTabAdapter::SendTabAdapter(std::shared_ptr<SyncMetaStore> meta, AdapterEnv env)
    : meta_(std::move(meta)), env_(std::move(env)) {
  Current() = this;
}

SendTabAdapter::~SendTabAdapter() {
  *alive_ = false;
  Stop();
  if (Current() == this) Current() = nullptr;
}

void SendTabAdapter::Start(SyncClock* clock, std::function<void(OutgoingRecord)> sink) {
  clock_ = clock;
  sink_ = std::move(sink);
  started_ = true;
  Load();
  Notify();
}

void SendTabAdapter::Stop() {
  const bool was = started_;
  started_ = false;
  sink_ = nullptr;
  if (was && *alive_) Notify();  // The received list is hidden while not syncing.
}

void SendTabAdapter::Load() {
  if (loaded_ || loading_) return;
  if (!meta_) {
    loaded_ = true;
    return;
  }
  loading_ = true;
  auto alive = alive_;
  meta_->Load(kDone, [this, alive](std::map<std::string, std::string> done) {
    if (!*alive) return;
    for (const auto& [id, value] : done) {
      int64_t expiry = 0;
      std::from_chars(value.data(), value.data() + value.size(), expiry);
      if (IsMessageId(id) && !done_.count(id)) done_[id] = expiry;
    }
    meta_->Load(kReceived, [this, alive](std::map<std::string, std::string> values) {
      if (!*alive) return;
      for (const auto& [id, hex] : values) {
        std::string bytes;
        pb::PlainRecord r;
        if (received_.count(id) || done_.count(id) || !HexDecode(hex, &bytes) || !pb::Decode(bytes, &r) ||
            !r.send_tab || r.send_tab->message_id != id) {
          continue;
        }
        received_[id] = std::move(r);
      }
      loading_ = false;
      loaded_ = true;
      Prune(NowMs());
      // Downloads that came while loading (they need the "done" list).
      auto waiting = std::move(waiting_);
      waiting_.clear();
      for (auto& [records, done] : waiting) ApplyRemote(std::move(records), std::move(done));
      Notify();
    });
  });
}

void SendTabAdapter::Prune(int64_t now_ms) {
  for (auto it = received_.begin(); it != received_.end();) {
    if (Expired(it->second.send_tab->sent_ms, now_ms)) {
      if (meta_) meta_->Erase(kReceived, it->first);
      it = received_.erase(it);
    } else {
      ++it;
    }
  }
  for (auto it = done_.begin(); it != done_.end();) {
    if (it->second <= now_ms) {
      if (meta_) meta_->Erase(kDone, it->first);
      it = done_.erase(it);
    } else {
      ++it;
    }
  }
  // Too many: drop the oldest locally.
  while (received_.size() > kMaxReceivedTabs) {
    auto oldest = std::min_element(received_.begin(), received_.end(), [](const auto& a, const auto& b) {
      return a.second.send_tab->sent_ms < b.second.send_tab->sent_ms;
    });
    if (meta_) meta_->Erase(kReceived, oldest->first);
    received_.erase(oldest);
  }
}

void SendTabAdapter::Notify() {
  auto copy = observers_;
  for (auto& [token, fn] : copy) {
    if (observers_.count(token) && fn) fn();
  }
}

int SendTabAdapter::AddObserver(std::function<void()> observer) {
  const int token = next_token_++;
  observers_[token] = std::move(observer);
  return token;
}

void SendTabAdapter::RemoveObserver(int token) { observers_.erase(token); }

OutgoingRecord SendTabAdapter::Tombstone(const std::string& id, int64_t sent_ms) {
  const SyncStamp st = MakeStamp(clock_, env_);
  pb::PlainRecord t;
  t.schema = kRecordSchema;
  t.deleted = true;
  t.hlc = st.hlc;
  t.device_id = st.device_id;
  t.send_tab.emplace().message_id = id;  // Only the ID: no URL, title or devices.
  // The rest of the message's TTL (at least a day, so other devices still see the delete).
  int64_t left_ms = sent_ms > 0 ? sent_ms + kSendTabTtlMs - st.now_ms : kSendTabTtlMs;
  left_ms = std::clamp<int64_t>(left_ms, 24LL * 3600 * 1000, kSendTabTtlMs);
  return MakeOutgoing(id, t, static_cast<uint32_t>(left_ms / 1000));
}

void SendTabAdapter::ApplyRemote(std::vector<IncomingRecord> records,
                                 std::function<void(std::vector<OutgoingRecord>)> done) {
  if (!loaded_) {
    Load();
    if (!loaded_) {
      waiting_.emplace_back(std::move(records), std::move(done));
      return;
    }
  }
  std::vector<pb::PlainRecord> decoded = DecodeIncoming(records, clock_);
  const std::string own = clock_ ? clock_->device_id() : std::string();
  const int64_t now = NowMs();
  std::vector<OutgoingRecord> out;
  bool changed = false;
  for (pb::PlainRecord& r : decoded) {
    if (!r.send_tab || !IsMessageId(r.send_tab->message_id)) continue;
    const std::string id = r.send_tab->message_id;
    if (r.deleted) {
      // Opened or dismissed (by us, or by our own earlier install), or withdrawn.
      if (received_.erase(id)) {
        if (meta_) meta_->Erase(kReceived, id);
        changed = true;
      }
      continue;
    }
    const pb::SendTab& m = *r.send_tab;
    if (own.empty() || m.target_device_id != own) continue;  // For another device (or one we sent).
    if (done_.count(id)) {
      // Our delete has not reached the server (or the server lost it): delete again.
      out.push_back(Tombstone(id, m.sent_ms));
      continue;
    }
    if (Expired(m.sent_ms, now) || !IsSendableTabUrl(m.url)) continue;
    if (received_.count(id)) continue;  // Written once: nothing to update.
    pb::PlainRecord keep = r;
    keep.send_tab->title = TruncateUtf8(keep.send_tab->title, kMaxSendTabTitleBytes);
    if (meta_) meta_->Put(kReceived, id, HexEncode(pb::EncodeToString(keep)));
    received_[id] = std::move(keep);
    changed = true;
  }
  if (changed) {
    Prune(now);
    Notify();
  }
  done(std::move(out));
}

OutgoingRecord SendTabAdapter::MergeConflict(const OutgoingRecord& local, const IncomingRecord& server) {
  // Messages are written once; the only later write is the target's delete, and a delete wins.
  pb::PlainRecord l, s;
  if (!pb::Decode(local.plain_record, &l)) return local;
  const bool server_ok = pb::Decode(server.plain_record, &s);
  if (server_ok && server.server_deleted) s.deleted = true;
  if (l.deleted || !server_ok || !s.deleted) {
    if (server_ok && s.hlc >= l.hlc) l.hlc = s.hlc + 1;
    return MakeOutgoing(local.natural_id, l, local.ttl_seconds);
  }
  // The server already has the delete: keep it as it is.
  return MakeOutgoing(local.natural_id, s, local.ttl_seconds);
}

void SendTabAdapter::CollectAll(std::function<void(std::vector<OutgoingRecord>)> done) {
  // Nothing to re-upload: sent messages are fire-and-forget, pending deletes are in the outbox.
  done({});
}

bool SendTabAdapter::Send(const std::string& target_device_id, const std::string& url, const std::string& title,
                          const std::string& sender_profile, std::string* why) {
  std::string unused;
  if (!why) why = &unused;
  if (!running() || !sink_) {
    *why = "Sign in to Veyra Sync to send tabs to your other devices.";
    return false;
  }
  if (!IsSendableTabUrl(url)) {
    *why = "Only web pages (http and https addresses) can be sent to another device.";
    return false;
  }
  if (target_device_id.empty() || target_device_id.size() > 64 || target_device_id == clock_->device_id()) {
    *why = "Pick another device of your sync account.";
    return false;
  }
  const SyncStamp st = MakeStamp(clock_, env_);
  const std::string id = NewHexId();
  pb::PlainRecord r;
  r.schema = kRecordSchema;
  r.hlc = st.hlc;
  r.device_id = st.device_id;
  pb::SendTab& m = r.send_tab.emplace();
  m.target_device_id = target_device_id;
  m.url = url;
  m.title = TruncateUtf8(title, kMaxSendTabTitleBytes);
  m.sent_ms = st.now_ms;
  m.sender_device_id = st.device_id;
  m.message_id = id;
  m.sender_profile = IsValidSyncId(sender_profile) ? sender_profile : std::string();
  sink_(MakeOutgoing(id, r, kSendTabTtlSeconds));
  return true;
}

std::vector<ReceivedTab> SendTabAdapter::Received() {
  std::vector<ReceivedTab> out;
  if (!running()) return out;
  Prune(NowMs());
  for (const auto& [id, r] : received_) {
    const pb::SendTab& m = *r.send_tab;
    if (m.target_device_id != clock_->device_id()) continue;  // A different account or enrollment.
    out.push_back({id, m.url, m.title, m.sent_ms, m.sender_device_id, m.sender_profile});
  }
  std::sort(out.begin(), out.end(), [](const ReceivedTab& a, const ReceivedTab& b) {
    if (a.sent_ms != b.sent_ms) return a.sent_ms < b.sent_ms;
    return a.id < b.id;
  });
  return out;
}

bool SendTabAdapter::Remove(const std::string& id, ReceivedTab* removed) {
  if (!running() || !sink_) return false;
  auto it = received_.find(id);
  if (it == received_.end()) return false;
  const pb::SendTab m = *it->second.send_tab;
  if (removed) *removed = {id, m.url, m.title, m.sent_ms, m.sender_device_id, m.sender_profile};
  received_.erase(it);
  const int64_t expiry = (m.sent_ms > 0 ? m.sent_ms : NowMs()) + kSendTabTtlMs;
  done_[id] = expiry;
  if (meta_) {
    meta_->Erase(kReceived, id);
    meta_->Put(kDone, id, std::to_string(expiry));
  }
  sink_(Tombstone(id, m.sent_ms));
  Notify();
  return true;
}

SendTabAdapter* FindSendTabAdapter() { return Current(); }

}  // namespace veyra::sync
