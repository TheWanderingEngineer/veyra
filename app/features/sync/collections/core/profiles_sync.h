// The account-wide "profiles" collection (docs/SYNC_PROTOCOL.md 13, SYNC_ACCOUNTS_SPEC B.6).
//
// A local profile is synced when it is linked to an account profile: its profiles.db row has a
// sync ID ([a-z2-7]{8}); the per-profile collections are then named "<type>_<sync id>". The
// adapter keeps per profile (Profile::sync_meta) the merged record and the name/color/avatar it
// last saw locally, so local edits are found by comparison and values this device could not take
// (duplicate name, unknown color) are not echoed back.
//
// Rules as implemented: per-field LWW (name, color, avatar, order); deletes final. Deleting a
// linked local profile uploads a tombstone; a downloaded tombstone unlinks the local copy (its
// data stays, it stops syncing, ProfileListHost::ProfileUnlinked tells the user). A downloaded
// profile this device lacks is created locally (unless the sign-in mapping said not to). Linked
// profiles are shown in account order (sort by (order, sync ID)); unlinked ones keep their
// places. Local reorders renumber the linked profiles 0..n-1 (only changed values upload).
//
// First sync (sign-in dialog, see ProfileMapping): before the first download of "profiles" is
// applied, the engine may call SetFirstSyncProfileMapping(); by default the local Default
// profile links to the account's first profile (or becomes a new account profile if the account
// has none) and account profiles this device lacks are created. The engine must sync "profiles"
// before the per-profile collections (their names need the sync IDs).
//
// Threading: UI thread (ProfileStore lives there).

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "app/features/sync/collection_adapter.h"
#include "app/features/sync/collections/core/adapter_env.h"

namespace veyra::profiles {
class ProfileStore;
struct Profile;
}  // namespace veyra::profiles

namespace veyra::sync {

// What the profiles adapter needs besides the store (ProfileHub in the app, a fake in tests).
class ProfileListHost {
 public:
  virtual ~ProfileListHost() = default;
  virtual profiles::ProfileStore& store() = 0;
  // Is <root>/<dir> taken on disk (ProfileStore::Create)?
  virtual bool DirExists(const std::string& dir) = 0;
  // The list changed (names, order, new profiles): refresh windows and the picker.
  virtual void ProfilesChanged() = 0;
  // A linked profile was deleted on another device and is no longer synced here.
  virtual void ProfileUnlinked(const profiles::Profile& profile) = 0;
};

// An account profile as the sign-in dialog shows it.
struct AccountProfile {
  std::string sync_id;
  std::string name;
  std::string color;
  std::string avatar;
  std::string order;
  std::string local_dir;  // "" if no local profile is linked to it
};

// What the sign-in dialog decided for the first sync of this install.
inline constexpr char kLinkToFirst[] = "";       // the account's first profile (default)
inline constexpr char kLinkAsNew[] = "new";      // a new account profile
inline constexpr char kDoNotSync[] = "none";     // not synced
struct ProfileMapping {
  // The local Default profile: kLinkToFirst, kLinkAsNew, kDoNotSync or an account sync ID.
  std::string default_profile = kLinkToFirst;
  // Create local profiles for account profiles this device lacks (now and later).
  bool create_missing = true;
  // Upload the other local profiles as new account profiles.
  bool link_other_profiles = false;
};

// --- API for the engine's sign-in dialog and Settings -> Sync (UI thread) ---
// Account profiles in downloaded "profiles" records (to show before applying them).
std::vector<AccountProfile> AccountProfilesFromRecords(const std::vector<IncomingRecord>& records);
// Used by the next first sync of the profiles adapter (kept until then).
void SetFirstSyncProfileMapping(const ProfileMapping& mapping);
// Account profiles known to the running profiles adapter (linked ones and those seen in
// downloads), sorted by (order, sync ID).
std::vector<AccountProfile> KnownAccountProfiles();
// "Sync this profile" on: links |profile_id| to |sync_id| (an account profile; its values replace
// the local name/color/avatar) or, with "", to a new account profile. False if not possible.
bool LinkProfile(int64_t profile_id, const std::string& sync_id);
// "Sync this profile" off: the profile stops syncing; nothing is deleted anywhere.
bool UnlinkProfile(int64_t profile_id);

// Sync ID helpers on a store (SyncIdForProfileDir/ProfileDirForSyncId use the app's store).
std::string SyncIdForProfileDirIn(const profiles::ProfileStore& store, const std::string& dir);
std::string ProfileDirForSyncIdIn(const profiles::ProfileStore& store, const std::string& sync_id);

std::unique_ptr<CollectionAdapter> CreateProfilesAdapterWith(std::shared_ptr<ProfileListHost> host, AdapterEnv env);

}  // namespace veyra::sync
