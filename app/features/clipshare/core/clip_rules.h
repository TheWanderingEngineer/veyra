// Universal clipboard (SYNC-019; docs/SYNC_PROTOCOL.md 13 / 13.1, docs/bridge/clipshare.md): the CEF-free rules.
//
//  - What a copy becomes (ClipItem): text, a link (one http(s) URL and nothing else) or an image (re-encoded by the
//    sender, at most kMaxImageBytes; ImagePlan / ResizeBgra choose the size).
//  - The records of one copy (ClipRecordsOf): a head (natural ID "clip:<device id>") and, when the data is larger
//    than kInlineBytes, chunk records ("clip:<device id>:<n>", at most kChunkBytes of data each). Every device writes
//    only its own records, with ttl_seconds = kClipTtlSeconds; its next copy overwrites them (one live head per
//    device on the server).
//  - Validation (ValidClipRecord) and merge (MergeClipRecords: last writer wins by (hlc, device_id)).
//  - Reassembly on the receiver (ClipAssembler): a head is used once every chunk with its item_id is there and the
//    data has the head's size and SHA-256.
//  - Whether a copy is shared (DecideShare) and whether a remote copy goes onto this device's clipboard
//    (DecideApply): only the newest item matters; a newer local copy (in Veyra or any other app) wins; items older
//    than kClipLifetimeMs, or written before this run started (minus kStartGraceMs), are not applied. A hidden
//    command of a fake "verify you are human" page (SAFE-004, app/features/clipguard) is never shared.
//
// Unit tested in tests/unit/clipshare_test.cc.

#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "app/features/sync/collections/core/plain_record.h"

namespace veyra::clipshare {

enum class ClipKind : uint32_t { kText = 1, kLink = 2, kImage = 3 };

inline constexpr uint32_t kClipTtlSeconds = 3600;                      // server copy expires after 1 h
inline constexpr int64_t kClipLifetimeMs = int64_t{kClipTtlSeconds} * 1000;
inline constexpr int64_t kClockSkewMs = 5 * 60 * 1000;                 // items "from the future" up to this
inline constexpr int64_t kStartGraceMs = 60 * 1000;                    // items copied just before this run
inline constexpr size_t kMaxTextBytes = 1024 * 1024;                   // longer text is not shared
inline constexpr size_t kMaxImageBytes = 2 * 1024 * 1024;              // re-encoded image cap (~2 MB)
inline constexpr size_t kMaxSourceImageBytes = 64 * 1024 * 1024;       // larger clipboard images are skipped
inline constexpr uint32_t kMaxImageSide = 16384;                       // decoded width / height
inline constexpr uint32_t kTargetImageSide = 4096;                     // re-encoded images fit in this box
inline constexpr size_t kInlineBytes = 160 * 1024;                     // data inline in the head up to this
inline constexpr size_t kChunkBytes = 160 * 1024;                      // data per chunk record
inline constexpr uint32_t kMaxParts = 16;                              // 16 x 160 KiB > 2 MiB
inline constexpr size_t kMaxUrlBytes = 4096;
inline constexpr size_t kMaxTitleBytes = 512;
inline constexpr size_t kMaxDeviceNameBytes = 128;

// One copy, assembled.
struct ClipItem {
  std::string item_id;  // 32 lowercase hex
  ClipKind kind = ClipKind::kText;
  std::string data;     // UTF-8 text, the URL, or the image bytes
  std::string mime;     // images: "image/png" | "image/jpeg"
  uint32_t width = 0;
  uint32_t height = 0;
  std::string title;    // links: page title if known
  int64_t created_ms = 0;
  std::string device_id;
  std::string device_name;
  std::string platform;  // "windows" | "macos" | "linux"
  uint64_t hlc = 0;
  bool operator==(const ClipItem&) const = default;
};

// ---- what a copy is ----

// True for valid UTF-8 without NUL characters.
bool IsCleanUtf8(std::string_view s);
// A single http(s) URL with a host and no whitespace (surrounding whitespace ignored): the trimmed URL, else "".
std::string AsLink(std::string_view text);
// The item of copied text: a link if AsLink finds one, else text. Empty, too long (kMaxTextBytes) or not clean
// UTF-8: nullopt (not shared).
std::optional<ClipItem> TextItem(std::string_view text);
// 32 lowercase hex characters of |random16| (16 random bytes).
std::string ItemIdOf(const std::vector<uint8_t>& random16);
bool IsItemId(std::string_view id);

// ---- images ----

// The size an image of |w| x |h| is re-encoded at (scale 1/step until both sides are <= kTargetImageSide), and
// after a failed attempt (encoded > kMaxImageBytes) the next smaller one (3/4 of the sides). {0, 0}: give up.
std::pair<uint32_t, uint32_t> ImagePlan(uint32_t w, uint32_t h, int attempt);
// Box-filter downscale of top-down 4-byte pixels (BGRA or RGBA; channels are averaged alike). |to_w| <= |w|,
// |to_h| <= |h|, both >= 1. Empty on bad sizes.
std::vector<uint8_t> ResizeBgra(const std::vector<uint8_t>& px, uint32_t w, uint32_t h, uint32_t to_w, uint32_t to_h);
// True if any pixel is not fully opaque (decides PNG over JPEG for screenshots with transparency).
bool HasAlpha(const std::vector<uint8_t>& bgra);

// ---- records ----

std::string HeadNaturalId(std::string_view device_id);
std::string ChunkNaturalId(std::string_view device_id, uint32_t part);
// The head and chunk records of |item| (written by item.device_id with item.hlc), natural IDs first.
std::vector<std::pair<std::string, sync::pb::PlainRecord>> ClipRecordsOf(const ClipItem& item);
// True if |r| is a clipboard record this client accepts (sizes, kinds, IDs; see records.proto ClipboardItem).
bool ValidClipRecord(const sync::pb::PlainRecord& r);
// Last writer wins by (hlc, device_id), then by encoding (deterministic).
sync::pb::PlainRecord MergeClipRecords(const sync::pb::PlainRecord& a, const sync::pb::PlainRecord& b);

// Collects heads and chunks per writer device; Add returns the item once its head and every chunk are there and the
// data matches size and SHA-256. Keeps only the newest head per device (and the chunks of that head's item).
class ClipAssembler {
 public:
  std::optional<ClipItem> Add(const sync::pb::PlainRecord& r);
  // Drops everything of |device_id| (e.g. this device's own records).
  void Forget(const std::string& device_id) { devices_.erase(device_id); }
  size_t pending_devices() const { return devices_.size(); }

 private:
  struct Device {
    std::optional<sync::pb::PlainRecord> head;
    std::map<std::string, std::map<uint32_t, std::string>> chunks;  // item_id -> part -> data
    std::string done_item;  // item already returned
  };
  std::optional<ClipItem> TryComplete(Device& d);
  std::map<std::string, Device> devices_;
};

// ---- decisions ----

enum class Source {
  kVeyra,      // a copy made in Veyra (page, Ctrl/Cmd+C, menus, Veyra's own buttons)
  kOtherApp,   // another app
  kSelf,       // Veyra wrote a remote item: never shared again
  kConcealed,  // marked concealed / transient / excluded from history and monitors (password managers)
};

struct ShareInput {
  Source source = Source::kVeyra;
  bool private_window = false;  // the active Veyra window is private
  bool excluded = false;        // the copy came from Veyra's password manager (clipshare::ExcludeSequence)
  bool other_apps = false;      // the profile's "Also share copies from other apps" setting
  bool syncing = false;         // the profile's clipboard collection runs (signed in, type on)
  // SAFE-004: the copied text is a hidden command of a fake "verify you are human" page (clipguard::Check rates it
  // kDangerous): never sent to the other devices, whoever copied it.
  bool dangerous = false;
};
enum class ShareDecision { kShare, kNotSyncing, kPrivate, kConcealed, kExcluded, kOtherApp, kSelf, kDangerous };
ShareDecision DecideShare(const ShareInput& in);
const char* ShareDecisionName(ShareDecision d);

struct ApplyState {
  std::string own_device_id;
  int64_t last_local_change_ms = 0;  // last clipboard change on this device not made by this feature
  uint64_t applied_hlc = 0;          // the newest remote item put on the clipboard (or seen) so far
  int64_t started_ms = 0;            // this run
  int64_t lifetime_ms = kClipLifetimeMs;  // items older than this are not applied (tests shorten it)
};
enum class ApplyDecision { kApply, kOwn, kExpired, kOlder, kLocalNewer, kBeforeStart };
ApplyDecision DecideApply(const ClipItem& item, const ApplyState& st, int64_t now_ms);
const char* ApplyDecisionName(ApplyDecision d);

// "Mac", "Windows PC" or the device name: the sender in the first-time hint.
std::string FromLabel(const ClipItem& item);

}  // namespace veyra::clipshare
