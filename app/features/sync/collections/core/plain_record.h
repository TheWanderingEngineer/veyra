// PlainRecord (proto/veyra/sync/v1/records.proto) as plain C++ structs with a hand-written protobuf
// wire codec. The sync engine encrypts the encoded bytes; the collection adapters
// (app/features/sync/collections) build, merge and decode them.
//
// Compatibility rules (docs/SYNC_PROTOCOL.md 13, SYNC-047):
//  - Every message keeps the fields it does not know (newer clients) as raw wire bytes in
//    |unknown| and writes them back after its known fields, so decode -> encode keeps them.
//  - Known fields are written in field-number order with proto3 implicit presence (zero values
//    are omitted), sub-messages when present. That is the Go reference's output for the same
//    values (cross-checked in tests/unit/sync_plain_record_test.cc).
//  - A known field with an unexpected wire type is kept as an unknown field (as protobuf does).
//  - A sub-message that appears twice is merged into the first (protobuf semantics); a second
//    body of the oneof replaces the first.
//  - Decode never crashes on malformed input; it returns false (truncated varints/lengths,
//    bad wire types, unbalanced groups, nesting deeper than kMaxDepth).
//
// Field numbers added in round 11 (docs/SYNC_ACCOUNTS_SPEC.md B.6): PlainRecord.profile = 17
// (SyncProfile), PasswordEntry.entry_id = 6, created_ms = 7, as committed in records.proto
// ("MILESTONE proto", 78f3c06), HistoryDeleteRule.rule_id = 7 (round 12) and SyncProfile.picture = 7
// (profile pictures, 0.2.6; older clients keep it as an unknown field), PlainRecord.shared_group = 18
// (mirrored tab groups, SharedGroupItem). CEF-free; unit tested (tests/unit/sync_plain_record_test.cc).

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace veyra::sync::pb {

using Bytes = std::vector<uint8_t>;

// Unknown fields: raw wire bytes (tag + value), in input order.
using UnknownFields = std::string;

struct LwwString {
  std::string value;       // 1
  uint64_t hlc = 0;        // 2
  std::string device_id;   // 3
  UnknownFields unknown;
  bool operator==(const LwwString&) const = default;
};

struct Placement {
  std::string parent_guid;  // 1
  std::string position;     // 2
  uint64_t hlc = 0;         // 3
  std::string device_id;    // 4
  UnknownFields unknown;
  bool operator==(const Placement&) const = default;
};

struct Bookmark {
  enum Kind : int32_t { kUnspecified = 0, kUrl = 1, kFolder = 2, kSeparator = 3 };
  std::string guid;                    // 1
  int32_t kind = kUnspecified;         // 2
  std::optional<LwwString> title;      // 3
  std::optional<LwwString> url;        // 4
  std::optional<Placement> placement;  // 5
  int64_t date_added_ms = 0;           // 6
  UnknownFields unknown;
  bool operator==(const Bookmark&) const = default;
};

struct Visit {
  std::string visit_id;     // 1 (bytes, 16 random bytes)
  int64_t time_us = 0;      // 2
  uint32_t transition = 0;  // 3
  std::string device_id;    // 4
  UnknownFields unknown;
  bool operator==(const Visit&) const = default;
};

struct HistoryPage {
  std::string url;                 // 1
  std::optional<LwwString> title;  // 2
  std::vector<Visit> visits;       // 3
  UnknownFields unknown;
  bool operator==(const HistoryPage&) const = default;
};

struct HistoryDeleteRule {
  enum Kind : int32_t { kUnspecified = 0, kUrl = 1, kHost = 2, kTimeRange = 3, kAll = 4 };
  int32_t kind = kUnspecified;  // 1
  std::string url;              // 2
  std::string host;             // 3
  int64_t from_us = 0;          // 4
  int64_t to_us = 0;            // 5
  uint64_t created_hlc = 0;     // 6
  std::string rule_id;          // 7 (32 lowercase hex; empty in rules written before it existed)
  UnknownFields unknown;
  bool operator==(const HistoryDeleteRule&) const = default;
};

struct Tab {
  std::string url;           // 1
  std::string title;         // 2
  bool pinned = false;       // 3
  std::string group_id;      // 4
  int64_t last_active_ms = 0;  // 5
  std::string custom_title;  // 6
  UnknownFields unknown;
  bool operator==(const Tab&) const = default;
};

struct TabGroup {
  std::string group_id;  // 1
  std::string title;     // 2
  std::string color;     // 3
  bool collapsed = false;  // 4
  UnknownFields unknown;
  bool operator==(const TabGroup&) const = default;
};

struct TabWindow {
  std::vector<Tab> tabs;          // 1
  std::vector<TabGroup> groups;   // 2
  bool focused = false;           // 3
  UnknownFields unknown;
  bool operator==(const TabWindow&) const = default;
};

struct DeviceTabs {
  std::string device_name;         // 1
  std::vector<TabWindow> windows;  // 2
  int64_t updated_ms = 0;          // 3
  UnknownFields unknown;
  bool operator==(const DeviceTabs&) const = default;
};

struct Setting {
  std::string key;         // 1
  std::string value_json;  // 2
  UnknownFields unknown;
  bool operator==(const Setting&) const = default;
};

struct SendTab {
  std::string target_device_id;  // 1
  std::string url;               // 2
  std::string title;             // 3
  int64_t sent_ms = 0;           // 4
  std::string sender_device_id;  // 5
  std::string message_id;        // 6
  std::string sender_profile;    // 7
  UnknownFields unknown;
  bool operator==(const SendTab&) const = default;
};

struct PasswordHistory {
  std::string password;     // 1
  int64_t replaced_ms = 0;  // 2
  UnknownFields unknown;
  bool operator==(const PasswordHistory&) const = default;
};

struct PasswordEntry {
  std::string origin;                    // 1
  std::string username;                  // 2
  std::optional<LwwString> password;     // 3
  std::optional<LwwString> notes;        // 4
  std::vector<PasswordHistory> history;  // 5
  std::string entry_id;                  // 6
  int64_t created_ms = 0;                // 7
  UnknownFields unknown;
  bool operator==(const PasswordEntry&) const = default;
};

struct SyncProfile {
  std::string sync_id;              // 1
  std::optional<LwwString> name;    // 2
  std::optional<LwwString> color;   // 3
  std::optional<LwwString> avatar;  // 4
  std::optional<LwwString> order;   // 5 (decimal)
  int64_t created_ms = 0;           // 6
  std::optional<LwwString> picture;  // 7 (data URL or "" = removed; added 2026-12, 0.2.6)
  UnknownFields unknown;
  bool operator==(const SyncProfile&) const = default;
};

// Mirrored tab groups (PlainRecord.shared_group = 18, collection "sharedgroups_<sync id>"): the group
// (group_id set) or one of its tabs (tab_id set; its group is placement->parent_guid).
struct SharedGroupItem {
  std::string group_id;                // 1
  std::string tab_id;                  // 2
  std::optional<LwwString> title;      // 3
  std::optional<LwwString> color;      // 4
  std::optional<LwwString> url;        // 5
  std::optional<Placement> placement;  // 6
  std::optional<LwwString> favicon;    // 7
  int64_t created_ms = 0;              // 8
  bool keep_open = false;              // 9
  UnknownFields unknown;
  bool operator==(const SharedGroupItem&) const = default;
};

// Reading list (PlainRecord.reading_list = 19, client 0.2.8; RL-002): readinglist_sync.h has the merge rules.
struct ReadingListInfo {
  std::string title;       // 1
  std::string site;        // 2
  std::string excerpt;     // 3
  std::string lead_image;  // 4
  uint32_t minutes = 0;    // 5
  std::string lang;        // 6
  std::string dir;         // 7
  uint64_t hlc = 0;        // 8
  std::string device_id;   // 9
  UnknownFields unknown;
  bool operator==(const ReadingListInfo&) const = default;
};

struct ReadingListState {
  bool read = false;      // 1
  uint64_t hlc = 0;       // 2
  std::string device_id;  // 3
  UnknownFields unknown;
  bool operator==(const ReadingListState&) const = default;
};

struct ReadingListProgress {
  uint32_t permille = 0;  // 1
  uint64_t hlc = 0;       // 2
  std::string device_id;  // 3
  UnknownFields unknown;
  bool operator==(const ReadingListProgress&) const = default;
};

struct ReadingListItem {
  std::string item_id;                          // 1
  std::optional<LwwString> url;                 // 2 (the add stamp)
  std::optional<ReadingListInfo> info;          // 3
  std::optional<ReadingListState> state;        // 4
  std::optional<ReadingListProgress> progress;  // 5
  uint64_t deleted_hlc = 0;                     // 6
  std::string deleted_device;                   // 7
  UnknownFields unknown;
  bool operator==(const ReadingListItem&) const = default;
};

// Universal clipboard (PlainRecord.clipboard = 20, client 0.2.9, collection "clipboard_<sync id>"): a device's latest
// copy, as a head record (part 0) and chunk records (part 1..parts). clipboard_sync.h has the rules.
struct ClipboardItem {
  std::string item_id;      // 1
  uint32_t part = 0;        // 2
  uint32_t kind = 0;        // 3 (1 text, 2 link, 3 image)
  std::string data;         // 4 (bytes)
  uint32_t parts = 0;       // 5
  uint64_t size = 0;        // 6
  std::string digest;       // 7 (bytes, SHA-256)
  std::string mime;         // 8
  uint32_t width = 0;       // 9
  uint32_t height = 0;      // 10
  std::string title;        // 11
  int64_t created_ms = 0;   // 12
  std::string device_name;  // 13
  std::string platform;     // 14
  UnknownFields unknown;
  bool operator==(const ClipboardItem&) const = default;
};

// Ambient mixes (PlainRecord.ambient = 21, client 0.2.10, collection "ambient_<sync id>"; AMB-011): a saved mix
// (kind 1), a YouTube source (kind 2) or the default mix (kind 3). ambient_sync.h has the rules.
struct AmbientItem {
  std::string item_id;       // 1
  uint32_t kind = 0;         // 2
  std::string name;          // 3
  std::string spec;          // 4
  std::string video_id;      // 5
  std::string title;         // 6
  uint64_t duration_ms = 0;  // 7
  std::string options;       // 8
  std::string thumb;         // 9
  int64_t created_ms = 0;    // 10
  std::string value;         // 11
  UnknownFields unknown;
  bool operator==(const AmbientItem&) const = default;
};

// Spaces (PlainRecord.space = 22, client 0.4.0, collection "spaces_<sync id>"; WS-002): one space of the profile's
// list. spaces_sync.h has the rules.
struct SpaceItem {
  std::string space_id;  // 1
  std::string name;      // 2
  std::string icon;      // 3
  std::string color;     // 4
  int64_t order = 0;     // 5
  UnknownFields unknown;
  bool operator==(const SpaceItem&) const = default;
};

struct PlainRecord {
  uint32_t schema = 0;    // 1
  bool deleted = false;   // 2
  uint64_t hlc = 0;       // 3
  std::string device_id;  // 4
  // oneof body: at most one is set.
  std::optional<Bookmark> bookmark;                 // 10
  std::optional<HistoryPage> history;               // 11
  std::optional<HistoryDeleteRule> history_delete;  // 12
  std::optional<DeviceTabs> tabs;                   // 13
  std::optional<Setting> setting;                   // 14
  std::optional<SendTab> send_tab;                  // 15
  std::optional<PasswordEntry> password;            // 16
  std::optional<SyncProfile> profile;               // 17
  std::optional<SharedGroupItem> shared_group;      // 18
  std::optional<ReadingListItem> reading_list;      // 19
  std::optional<ClipboardItem> clipboard;           // 20
  std::optional<AmbientItem> ambient;               // 21
  std::optional<SpaceItem> space;                   // 22
  UnknownFields unknown;
  bool operator==(const PlainRecord&) const = default;

  void ClearBody();
};

inline constexpr int kMaxDepth = 32;

// Serialization. Encode is deterministic (same struct -> same bytes).
std::string EncodeToString(const PlainRecord& record);
Bytes Encode(const PlainRecord& record);
// Parses |data| into a fresh record. False (and |out| unspecified) on malformed input.
bool Decode(std::string_view data, PlainRecord* out);
bool Decode(const Bytes& data, PlainRecord* out);

// Lower-level entry points for the bodies (tests, adapters storing parts).
std::string EncodeLww(const LwwString& v);
bool DecodeLww(std::string_view data, LwwString* out);

}  // namespace veyra::sync::pb
