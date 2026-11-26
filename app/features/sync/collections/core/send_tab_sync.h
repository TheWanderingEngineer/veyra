// The account-wide "send_tab" collection (docs/SYNC_PROTOCOL.md 13; SYNC-012): "Send tab to
// device". A message is one record (natural ID = message ID, 16 random bytes as 32 lowercase hex
// characters, also in SendTab.message_id) written once by the sender with a 30-day TTL; only the
// target shows it, and the target deletes it when the user opens or dismisses it (a tombstone that
// keeps only the message ID, with the rest of the TTL so the server purges it on time).
//
// Received messages are kept in a SyncMetaStore (namespace "received"; in the app
// <user data root>/Veyra/send_tab.db, account-wide like the collection) because the engine downloads
// each record once: a tab that arrived while no window was open is shown at the next start. Opened or
// dismissed IDs stay in namespace "done" until their TTL ends, so a copy downloaded again (a full
// resync before our delete reached the server) is deleted again instead of shown again.
//
// Only http(s) URLs up to 2048 bytes are sent or shown; titles are cut to 256 bytes. Nothing about
// a message (URL, title, IDs) is logged.
//
// Delivery with several profiles: a message names the sync ID of the sender's profile; the target
// shows it in its local profile linked to the same account profile, else in its Default profile
// (DeliveryProfileDir).

#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "app/features/sync/collection_adapter.h"
#include "app/features/sync/collections/core/adapter_env.h"
#include "app/features/sync/collections/core/plain_record.h"

namespace veyra::sync {

class SyncMetaStore;

inline constexpr uint32_t kSendTabTtlSeconds = 30u * 24 * 60 * 60;
inline constexpr int64_t kSendTabTtlMs = int64_t{kSendTabTtlSeconds} * 1000;
inline constexpr size_t kMaxSendTabUrlBytes = 2048;
inline constexpr size_t kMaxSendTabTitleBytes = 256;
// At most this many received tabs are kept (the oldest are dropped locally; the TTL removes them on
// the server).
inline constexpr size_t kMaxReceivedTabs = 200;

struct ReceivedTab {
  std::string id;  // message ID
  std::string url;
  std::string title;
  int64_t sent_ms = 0;
  std::string sender_device_id;
  std::string sender_profile;  // sync ID of the sender's profile, "" if none
};

// http(s) only, at most kMaxSendTabUrlBytes, no spaces or control characters.
bool IsSendableTabUrl(const std::string& url);

// The local profile directory a received tab belongs to: the profile linked to the sender's
// profile (|dir_for_sync_id| answers "" when there is none on this device), else |default_dir|.
std::string DeliveryProfileDir(const ReceivedTab& tab, const std::function<std::string(const std::string&)>& dir_for_sync_id,
                               const std::string& default_dir);

class SendTabAdapter : public CollectionAdapter {
 public:
  SendTabAdapter(std::shared_ptr<SyncMetaStore> meta, AdapterEnv env);
  ~SendTabAdapter() override;

  // CollectionAdapter
  std::string type() const override { return "send_tab"; }
  bool per_profile() const override { return false; }
  void Start(SyncClock* clock, std::function<void(OutgoingRecord)> sink) override;
  void Stop() override;
  void ApplyRemote(std::vector<IncomingRecord> records,
                   std::function<void(std::vector<OutgoingRecord>)> done) override;
  OutgoingRecord MergeConflict(const OutgoingRecord& local, const IncomingRecord& server) override;
  void CollectAll(std::function<void(std::vector<OutgoingRecord>)> done) override;

  // Syncing (signed in) and the received list is loaded.
  bool running() const { return started_ && clock_ && !clock_->device_id().empty(); }
  bool loaded() const { return loaded_; }

  // Sends |url| to |target_device_id| (another device of the account). False with a user-visible
  // reason when it can't be sent (not signed in, the URL is not http(s), the target is this device).
  bool Send(const std::string& target_device_id, const std::string& url, const std::string& title,
            const std::string& sender_profile, std::string* why);
  // Tabs sent to this device, oldest first, without expired ones (empty while not running).
  std::vector<ReceivedTab> Received();
  // The user opened or dismissed |id|: removed here and deleted on the server. False if unknown.
  bool Remove(const std::string& id, ReceivedTab* removed = nullptr);

  // |observer| runs (UI thread) after the received list changed. Returns a token for RemoveObserver.
  int AddObserver(std::function<void()> observer);
  void RemoveObserver(int token);

 private:
  void Load();
  void Prune(int64_t now_ms);
  void Notify();
  OutgoingRecord Tombstone(const std::string& id, int64_t sent_ms);
  int64_t NowMs() const { return env_.now_ms ? env_.now_ms() : 0; }

  std::shared_ptr<SyncMetaStore> meta_;
  AdapterEnv env_;
  SyncClock* clock_ = nullptr;
  std::function<void(OutgoingRecord)> sink_;
  bool started_ = false;
  bool loading_ = false;
  bool loaded_ = false;
  std::map<std::string, pb::PlainRecord> received_;  // by message ID
  std::map<std::string, int64_t> done_;              // message ID -> expiry (ms)
  std::vector<std::pair<std::vector<IncomingRecord>, std::function<void(std::vector<OutgoingRecord>)>>> waiting_;
  std::map<int, std::function<void()>> observers_;
  int next_token_ = 1;
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

// The process-wide send_tab adapter (created once with the sync engine), or null. UI thread.
SendTabAdapter* FindSendTabAdapter();

}  // namespace veyra::sync
