// The process-wide list of browser profiles (PRF-001..003, PRF-007): id,
// name, color, avatar, picture, directory, order, created/last used, plus the few
// process-wide settings (startup picker, macOS "keep running without
// windows", profiles open at the last exit, directories waiting to be
// deleted).
//
// Storage: <root>/Veyra/profiles.db (SQLite on its own db::DbWorker, like
// prefs). The list lives in memory (reads are free); every change rewrites
// the small tables in one transaction on the worker thread. A file that
// cannot be opened or read is moved aside (profiles.db.corrupt-<ms>) and a
// fresh list with only the Default profile is started.
//
// The Default profile (id 1, directory "Default") always exists: it is the
// global CEF request context and the pre-profiles data directory.
//
// Threading: one thread only (the CEF UI thread in the app). No CEF
// dependency: unit tested in tests/unit/profiles_*_test.cc.

#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace veyra::db {
class DbWorker;
}

namespace veyra::profiles {

inline constexpr int64_t kDefaultProfileId = 1;
inline constexpr char kDefaultDirName[] = "Default";
inline constexpr size_t kMaxNameChars = 40;
inline constexpr size_t kMaxNameBytes = 120;
inline constexpr size_t kMaxAvatarBytes = 32;
inline constexpr size_t kMaxAvatarCodePoints = 8;
// Profile pictures (PRF-003): a small square image the UI re-encoded (docs/bridge/profiles.md), kept as a
// data URL "data:image/(webp|png|jpeg);base64,..." so it can be shown directly and synced as text. At most
// kMaxPictureBytes of image data (the UI aims for 24 KiB): the data URL (at most 54,639 bytes) fits in one
// bridge request (64 KiB, VeyraWindow::OnQuery) and a synced profile record stays far below the server's
// 256 KiB record limit (docs/SYNC_PROTOCOL.md 13).
inline constexpr size_t kMaxPictureBytes = 40 * 1024;
inline constexpr size_t kMaxPictureDataUrlBytes = 23 + 4 * ((kMaxPictureBytes + 2) / 3);

// Preset palette (the UI maps ids to colors). The first is the Default's.
inline constexpr std::string_view kColorIds[] = {
    "indigo", "blue", "teal", "green", "amber", "orange", "red", "pink", "slate"};

struct Profile {
  int64_t id = 0;
  std::string name;
  std::string color;   // One of kColorIds.
  std::string avatar;  // "" (initials) or one emoji.
  std::string picture;  // "" (none: the avatar shows) or a data URL (IsValidPicture).
  std::string dir;     // Directory name under the CEF root cache path.
  int order = 0;       // Display position (0 = first).
  int64_t created_at_ms = 0;
  int64_t last_used_ms = 0;
  // Sync (app/features/sync/collections): the account profile this profile is linked to
  // ([a-z2-7]{8}, "" = not synced) and the adapter's opaque state for it.
  std::string sync_id;
  std::string sync_meta;

  bool is_default() const { return id == kDefaultProfileId; }
  bool operator==(const Profile&) const = default;
};

// Trimmed name if |name| is a valid profile name: 1..kMaxNameChars code
// points, at most kMaxNameBytes bytes, valid UTF-8, no control characters.
std::optional<std::string> NormalizeName(std::string_view name);
bool IsValidColor(std::string_view color);
// "" or a single emoji (see docs/bridge/profiles.md).
bool IsValidAvatar(std::string_view avatar);
// "" or "data:image/<webp|png|jpeg>;base64,<standard base64 with padding>" whose bytes start with that
// format's signature and are at most kMaxPictureBytes long.
bool IsValidPicture(std::string_view picture);
// ASCII case-insensitive equality (duplicate names).
bool SameName(std::string_view a, std::string_view b);

// A safe directory name for a new profile called |name|: "Profile-<slug>"
// where the slug keeps lowercase ASCII letters and digits (everything else
// becomes '-', at most 24 characters), so it is valid on every platform and
// can never escape the root ("..", separators, drive letters, reserved
// device names). |taken| says whether a candidate (compared
// case-insensitively by the caller) is already used; "-2", "-3", ... are
// appended until it is free.
std::string MakeDirectoryName(std::string_view name,
                              const std::function<bool(const std::string&)>& taken);

enum class Error {
  kNone,
  kInvalidName,
  kDuplicateName,
  kInvalidColor,
  kInvalidAvatar,
  kInvalidPicture,
  kNotFound,
  kIsDefault,
  kInvalidOrder,
  kStorage,
};

class ProfileStore {
 public:
  ProfileStore();
  ~ProfileStore();
  ProfileStore(const ProfileStore&) = delete;
  ProfileStore& operator=(const ProfileStore&) = delete;

  // Reads |db_path| (blocking; the file is tiny) and keeps it open for
  // writes. ":memory:" for tests. Recovers from a corrupted file (see top).
  // Returns false only if even a fresh database could not be created (the
  // list then lives in memory only).
  bool Load(const std::string& db_path, int64_t now_ms);
  // Finishes pending writes and closes the database. Idempotent.
  void Shutdown();
  // True if Load() had to move a corrupted file aside.
  bool recovered_from_corruption() const { return recovered_; }
  // The file exists but could not be used (newer schema, locked): this run
  // keeps the list in memory only and leaves the file untouched.
  bool unavailable() const { return unavailable_; }

  // In display order. Never empty (the Default profile).
  const std::vector<Profile>& profiles() const { return profiles_; }
  const Profile* Find(int64_t id) const;
  // By name (case-insensitive) or directory name.
  const Profile* FindByNameOrDir(std::string_view text) const;

  // Creates a profile at the end of the list. Empty |name| picks
  // "Profile N", empty |color| the first palette color not used yet.
  // |dir_exists| reports directories present on disk (never reused).
  Error Create(std::string_view name, std::string_view color,
               std::string_view avatar, int64_t now_ms,
               const std::function<bool(const std::string&)>& dir_exists,
               Profile* out);
  // Changes the given fields (nullopt = unchanged).
  Error Update(int64_t id, std::optional<std::string_view> name,
               std::optional<std::string_view> color,
               std::optional<std::string_view> avatar);
  // Sets (a data URL) or removes ("") the profile's picture. kInvalidPicture if !IsValidPicture.
  Error SetPicture(int64_t id, std::string_view picture);
  // Removes a profile from the list and records its directory as pending
  // deletion (removed from disk by the caller, see ClearPendingDeletion).
  Error Remove(int64_t id);
  // |ids| must hold every profile id exactly once.
  Error Reorder(const std::vector<int64_t>& ids);
  void Touch(int64_t id, int64_t now_ms);

  bool picker_at_startup() const { return picker_at_startup_; }
  void SetPickerAtStartup(bool enabled);

  // macOS: the app keeps running (in the Dock, no window) after its last
  // window closes, until Quit. Off by default: closing the last window quits
  // Veyra on every platform. Ignored outside macOS (VeyraWindow::QuitIfIdle).
  bool keep_running_without_windows() const { return keep_running_without_windows_; }
  void SetKeepRunningWithoutWindows(bool enabled);

  // Profiles that had windows open when the app last stopped (or crashed).
  const std::vector<int64_t>& open_profiles() const { return open_profiles_; }
  void SetOpenProfiles(std::vector<int64_t> ids);

  // Directory names of deleted profiles not removed from disk yet.
  const std::vector<std::string>& pending_deletions() const { return pending_deletions_; }
  void ClearPendingDeletion(const std::string& dir);

  // --- Sync (app/features/sync/collections; nothing here changes without sync) ---
  // Links a profile to an account profile (|sync_id| valid or "" to unlink) and stores the
  // adapter's state. kInvalidName for a malformed sync ID, kDuplicateName if another profile has
  // it. Does not notify the observers.
  Error SetSyncInfo(int64_t id, std::string_view sync_id, std::string_view sync_meta);
  const Profile* FindBySyncId(std::string_view sync_id) const;
  // Opaque account-wide state of the profiles adapter (stored in meta).
  const std::string& sync_state() const { return sync_state_; }
  void SetSyncState(std::string state);
  // Called after Create, Update, SetPicture, Remove and Reorder (not Touch, picker or sync calls).
  int AddObserver(std::function<void()> observer);
  void RemoveObserver(int id);

 private:
  void NotifyObservers();
  Profile* FindMutable(int64_t id);
  bool NameTaken(std::string_view name, int64_t except_id) const;
  void EnsureDefault(int64_t now_ms);
  void Normalize();
  void Persist();
  bool ReadAll();

  std::vector<Profile> profiles_;
  int64_t next_id_ = kDefaultProfileId + 1;
  bool picker_at_startup_ = false;
  bool keep_running_without_windows_ = false;
  std::vector<int64_t> open_profiles_;
  std::vector<std::string> pending_deletions_;
  bool recovered_ = false;
  bool unavailable_ = false;
  std::string sync_state_;
  std::map<int, std::function<void()>> observers_;
  int next_observer_id_ = 1;
  std::unique_ptr<db::DbWorker> worker_;
};

}  // namespace veyra::profiles
