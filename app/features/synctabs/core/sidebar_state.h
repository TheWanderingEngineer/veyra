// The sidebar's "other devices" section (SYNC-011, docs/bridge/synctabs.md): whether it is shown
// and which devices the user folded or unfolded there. Both are prefs of the profile, device-local
// (the "synctabs." prefix is not on the synced-settings allow-list, settings_sync.h):
//   synctabs.sidebar        bool, default true: the section under this window's tabs is shown;
//   synctabs.sidebarFolded  string: "<device id>:<0|1>,..." the devices folded (1) or unfolded (0)
//                           by the user, oldest change first, at most kMaxFoldedEntries. Devices
//                           not listed use the default (folded when inactive for 30 days).
// Pure C++ (no CEF): unit tested in tests/unit/synctabs_sidebar_test.cc.

#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace veyra::synctabs {

inline constexpr char kSidebarPref[] = "synctabs.sidebar";
inline constexpr char kSidebarFoldedPref[] = "synctabs.sidebarFolded";
// Oldest changes are forgotten beyond this (removed devices fall off over time).
inline constexpr size_t kMaxFoldedEntries = 64;

struct FoldedEntry {
  std::string device_id;
  bool folded = false;
};

// A sync device ID: 1..64 characters of base64url ("16 random bytes, b64u", SYNC_PROTOCOL.md).
bool IsDeviceId(std::string_view id);

// Reads the pref's text. Malformed entries are skipped; a device listed twice keeps its last
// value at the position of its last change; at most the kMaxFoldedEntries newest are kept.
std::vector<FoldedEntry> ParseFolded(std::string_view text);
std::string SerializeFolded(const std::vector<FoldedEntry>& entries);

// |text| with |device_id| folded / unfolded (moved to the end, the newest change). An invalid
// |device_id| leaves the text as it is (normalized).
std::string WithFolded(std::string_view text, std::string_view device_id, bool folded);

}  // namespace veyra::synctabs
