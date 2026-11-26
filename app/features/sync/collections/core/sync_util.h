// Small helpers shared by the collection adapters: HLC ordering, IDs, fractional-index
// positions, URL normalization for history, JSON for settings values. CEF-free; unit tested in
// tests/unit/sync_util_test.cc.

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "app/features/sync/collections/core/plain_record.h"
#include "app/services/prefs/prefs.h"

namespace veyra::sync {

// ------------------------------------------------------------------ HLC (SYNC_PROTOCOL 5)

inline int64_t HlcPhysicalMs(uint64_t hlc) { return static_cast<int64_t>(hlc >> 16); }
inline uint64_t HlcFromMs(int64_t ms) { return static_cast<uint64_t>(ms) << 16; }

// Orders two writes: by HLC, then the writer's device ID bytewise. <0, 0, >0.
int CompareStamp(uint64_t hlc_a, std::string_view device_a, uint64_t hlc_b, std::string_view device_b);

// Per-field LWW: the later write; equal stamps (never written by two different writers) fall back
// to the value bytewise so the result does not depend on the argument order.
const pb::LwwString& LwwWinner(const pb::LwwString& a, const pb::LwwString& b);
// Missing fields lose against present ones.
std::optional<pb::LwwString> LwwMerge(const std::optional<pb::LwwString>& a,
                                      const std::optional<pb::LwwString>& b);
// A field value written now by this device.
pb::LwwString Lww(std::string value, uint64_t hlc, std::string device_id);

// Record-level stamp of a merge: the later of the two (hlc, device_id); schema = max.
void MergeStamp(const pb::PlainRecord& a, const pb::PlainRecord& b, pb::PlainRecord* out);
// Which input is "later" by record stamp (for fields without their own clock, unknown fields).
const pb::PlainRecord& LaterRecord(const pb::PlainRecord& a, const pb::PlainRecord& b);

// ------------------------------------------------------------------ bytes and IDs

std::string HexEncode(std::string_view bytes);
// False on odd length or non-hex characters.
bool HexDecode(std::string_view hex, std::string* out);
std::string RandomBytes(size_t n);
// Tests: RandomBytes (and every ID below) comes from a generator seeded with |seed| from now on,
// so simulation runs are reproducible. Single-threaded tests only.
void SeedIdsForTesting(uint64_t seed);
// 16 random bytes as 32 lowercase hex characters (history_deletes rule IDs).
std::string NewHexId();
// |id| has that form (32 lowercase hex characters: rule IDs, password entry IDs).
bool IsHexId(std::string_view id);
// A version-4 UUID in lowercase text form, for bookmark GUIDs the adapter assigns (from the same
// generator as RandomBytes, so seeded tests are reproducible).
std::string NewBookmarkGuid();
// Profile sync ID: 8 characters [a-z2-7].
std::string NewSyncId();
bool IsValidSyncId(std::string_view id);

// ------------------------------------------------------------------ fractional index

// Positions are strings over [0-9a-z] (ASCII order) that never end in '0'. PositionBetween
// returns a valid position strictly between |a| and |b| ("" = unbounded on that side). Requires
// a < b when both are set and both valid.
std::string PositionBetween(std::string_view a, std::string_view b);
bool IsValidPosition(std::string_view p);

// ------------------------------------------------------------------ history URLs

// Natural ID of a history page: lowercase scheme and host, fragment removed. "" if |url| has no
// "scheme://".
std::string NormalizeHistoryUrl(std::string_view url);
// Lowercase host of |url| (no port, no userinfo), "" if none.
std::string HostOfUrl(std::string_view url);
// |host| equals |rule_host| or is a subdomain of it.
bool HostMatchesRule(std::string_view host, std::string_view rule_host);

// ------------------------------------------------------------------ settings JSON

// JSON text of a pref value: true/false, an integer, or a string with escapes.
std::string ValueToJson(const prefs::Value& value);
// Parses JSON text into a value of the same type as |like| (bool / integer / string). nullopt for
// anything else (other JSON types, wrong type, malformed).
std::optional<prefs::Value> ValueFromJson(std::string_view json, const prefs::Value& like);

}  // namespace veyra::sync
