// What sync needs from the built-in password manager (PWD-002, PWD-004). The password manager
// (app/features/passwords) implements PasswordSyncSource per profile and registers it; the sync
// "passwords" collection adapter (app/features/sync/collections) uses it. This header is the
// contract between the two: extend it, do not change existing declarations without updating both.
//
// Threading: everything on the browser UI thread; callbacks also run on the UI thread.

#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace veyra::passwords {

struct PreviousPassword {
  std::string password;
  int64_t replaced_ms = 0;
};

struct SyncedPassword {
  std::string entry_id;   // stable random ID (32 lowercase hex chars), the sync natural ID
  std::string origin;     // "https://example.com" (scheme://host[:port]) or an Android/app realm
  std::string username;
  std::string password;
  std::string notes;
  std::vector<PreviousPassword> history;  // newest first, at most 10
  int64_t created_ms = 0;
  int64_t modified_ms = 0;
  bool deleted = false;    // tombstone (kept 90 days so the deletion syncs)
  // Opaque to the password manager: stored and returned unchanged. The sync adapter keeps its
  // HLCs, writer device IDs and unknown protobuf fields here.
  std::string sync_meta;
};

class PasswordSyncSource {
 public:
  virtual ~PasswordSyncSource() = default;

  // Every entry, tombstones included.
  virtual void GetAll(std::function<void(std::vector<SyncedPassword>)> done) = 0;

  // Insert, update or (deleted = true) delete an entry that came from sync. Does not call the
  // local-change observer. |done| gets false if storage failed.
  virtual void ApplyFromSync(const SyncedPassword& entry, std::function<void(bool)> done) = 0;

  // Called after every local add, edit or delete (not for ApplyFromSync). Pass nullptr to stop.
  virtual void SetLocalChangeObserver(std::function<void(const SyncedPassword&)> observer) = 0;
};

// Registry keyed by the profile's directory name ("Default", "Profile 2", ...). The password
// manager registers its source when the profile's features start and unregisters on shutdown.
inline std::map<std::string, PasswordSyncSource*>& PasswordSyncSources() {
  static std::map<std::string, PasswordSyncSource*> sources;
  return sources;
}
inline void RegisterPasswordSyncSource(const std::string& profile_dir, PasswordSyncSource* s) {
  PasswordSyncSources()[profile_dir] = s;
}
inline void UnregisterPasswordSyncSource(const std::string& profile_dir) {
  PasswordSyncSources().erase(profile_dir);
}
inline PasswordSyncSource* FindPasswordSyncSource(const std::string& profile_dir) {
  auto it = PasswordSyncSources().find(profile_dir);
  return it == PasswordSyncSources().end() ? nullptr : it->second;
}

}  // namespace veyra::passwords
