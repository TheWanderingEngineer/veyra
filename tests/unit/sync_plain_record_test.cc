// Covers: SYNC-047 (unknown fields kept), SYNC-041 (merge rules commutative/associative/
// idempotent), PlainRecord wire format (proto/veyra/sync/v1/records.proto), sync helpers.

#include <random>
#include <string>
#include <vector>

#include "app/features/sync/collections/core/merge.h"
#include "app/features/sync/collections/core/plain_record.h"
#include "app/features/sync/collections/core/sync_util.h"
#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::sync {
namespace {

std::string Unhex(std::string_view hex) {
  std::string out;
  EXPECT_TRUE(HexDecode(hex, &out)) << hex;
  return out;
}

pb::PlainRecord Full() {
  pb::PlainRecord r;
  r.schema = 1;
  r.hlc = (1'800'000'000'000ULL << 16) | 7;
  r.device_id = "dev-A";
  pb::Bookmark& b = r.bookmark.emplace();
  b.guid = "0f0e0d0c-0000-4000-8000-000000000001";
  b.kind = pb::Bookmark::kUrl;
  b.title = Lww("Title", 5, "dev-A");
  b.url = Lww("https://example.com/", 6, "dev-B");
  b.placement.emplace();
  b.placement->parent_guid = "00000000-0000-4000-8000-000000000001";
  b.placement->position = "i";
  b.placement->hlc = 9;
  b.placement->device_id = "dev-A";
  b.date_added_ms = 1'700'000'000'000;
  return r;
}

TEST(SyncPlainRecord, GoReferenceVectorRoundTrips) {
  // server/veyra-sync/synccrypto/testdata/vectors.json "record_body" (Go proto.Marshal).
  const std::string bytes = Unhex("0801188080808080808001221642424242424242424242424242424242424242424242");
  pb::PlainRecord r;
  ASSERT_TRUE(pb::Decode(bytes, &r));
  EXPECT_EQ(r.schema, 1u);
  EXPECT_EQ(r.hlc, 1ULL << 49);
  EXPECT_EQ(r.device_id, std::string(22, 'B'));
  EXPECT_EQ(pb::EncodeToString(r), bytes);
}

TEST(SyncPlainRecord, EncodesLikeProtobuf) {
  // Hand-assembled proto3 encodings (field order, implicit presence, nested lengths).
  pb::PlainRecord r;
  r.schema = 1;
  r.hlc = 300;
  r.device_id = "d";
  pb::Bookmark& b = r.bookmark.emplace();
  b.guid = "g";
  b.kind = pb::Bookmark::kFolder;
  b.title = Lww("T", 5, "");
  EXPECT_EQ(HexEncode(pb::EncodeToString(r)), "080118ac02220164520c0a016710021a050a01541005");

  pb::PlainRecord p;
  p.profile.emplace().sync_id = "abcdefgh";
  EXPECT_EQ(HexEncode(pb::EncodeToString(p)), "8a010a0a086162636465666768");

  pb::PlainRecord pw;
  pb::PasswordEntry& e = pw.password.emplace();
  e.entry_id = "ab";
  e.created_ms = 1;
  EXPECT_EQ(HexEncode(pb::EncodeToString(pw)), "820106320261623801");

  // Negative enum values take 10 bytes (sign extension).
  pb::PlainRecord neg;
  neg.history_delete.emplace().kind = -1;
  EXPECT_EQ(HexEncode(pb::EncodeToString(neg)), "620b08ffffffffffffffffff01");

  // HistoryDeleteRule.rule_id = 7 (string): tag 0x3a.
  pb::PlainRecord rid;
  rid.history_delete.emplace().rule_id = "ab";
  EXPECT_EQ(HexEncode(pb::EncodeToString(rid)), "62043a026162");
}

TEST(SyncPlainRecord, HistoryDeleteRuleIdIsOptional) {
  // A rule from a client before rule_id existed (kind URL, url "u", created_hlc 5): no ID.
  const std::string old_rule = Unhex("620708011201753005");
  pb::PlainRecord r;
  ASSERT_TRUE(pb::Decode(old_rule, &r));
  ASSERT_TRUE(r.history_delete);
  EXPECT_TRUE(r.history_delete->rule_id.empty());
  EXPECT_TRUE(r.history_delete->unknown.empty());
  EXPECT_EQ(pb::EncodeToString(r), old_rule);
  // A new rule: the ID round-trips, after the older fields and before unknown ones.
  r.history_delete->rule_id = "00112233445566778899aabbccddeeff";
  r.history_delete->unknown = std::string("\x40\x01", 2);  // field 8, varint 1 (a newer client)
  pb::PlainRecord back;
  ASSERT_TRUE(pb::Decode(pb::EncodeToString(r), &back));
  EXPECT_EQ(back, r);
  EXPECT_EQ(back.history_delete->rule_id, "00112233445566778899aabbccddeeff");
  EXPECT_TRUE(IsHexId(back.history_delete->rule_id));
  EXPECT_FALSE(IsHexId("00112233445566778899AABBCCDDEEFF"));
  EXPECT_FALSE(IsHexId("0011"));
}

TEST(SyncUtil, BookmarkGuidsAreSeededV4Uuids) {
  SeedIdsForTesting(99);
  const std::string a = NewBookmarkGuid();
  SeedIdsForTesting(99);
  EXPECT_EQ(NewBookmarkGuid(), a);
  ASSERT_EQ(a.size(), 36u);
  EXPECT_EQ(a[8], '-');
  EXPECT_EQ(a[14], '4');
  EXPECT_NE(std::string("89ab").find(a[19]), std::string::npos) << a;
  EXPECT_NE(NewBookmarkGuid(), a);
}

TEST(SyncPlainRecord, RoundTripsEveryBody) {
  std::vector<pb::PlainRecord> records;
  records.push_back(Full());
  {
    pb::PlainRecord r;
    pb::HistoryPage& h = r.history.emplace();
    h.url = "https://a.test/";
    h.title = Lww("A", 1, "x");
    pb::Visit v;
    v.visit_id = std::string(16, '\x01');
    v.time_us = 123456789;
    v.transition = 1;
    v.device_id = "x";
    h.visits = {v, v};
    records.push_back(r);
  }
  {
    pb::PlainRecord r;
    pb::HistoryDeleteRule& d = r.history_delete.emplace();
    d.kind = pb::HistoryDeleteRule::kHost;
    d.host = "a.test";
    d.from_us = -5;
    d.to_us = 99;
    d.created_hlc = 77;
    d.rule_id = "0f0e0d0c0b0a09080706050403020100";
    records.push_back(r);
  }
  {
    pb::PlainRecord r;
    pb::DeviceTabs& t = r.tabs.emplace();
    t.device_name = "Laptop";
    pb::TabWindow w;
    pb::Tab tab;
    tab.url = "https://b.test/";
    tab.title = "B";
    tab.pinned = true;
    tab.group_id = "1";
    tab.last_active_ms = 5;
    tab.custom_title = "Mine";
    w.tabs.push_back(tab);
    pb::TabGroup g;
    g.group_id = "1";
    g.title = "G";
    g.color = "blue";
    g.collapsed = true;
    w.groups.push_back(g);
    w.focused = true;
    t.windows.push_back(w);
    t.updated_ms = 42;
    records.push_back(r);
  }
  {
    pb::PlainRecord r;
    r.setting.emplace();
    r.setting->key = "appearance.theme";
    r.setting->value_json = "\"dark\"";
    records.push_back(r);
  }
  {
    pb::PlainRecord r;
    pb::SendTab& s = r.send_tab.emplace();
    s.target_device_id = "t";
    s.url = "https://c.test/";
    s.title = "C";
    s.sent_ms = 9;
    s.sender_device_id = "s";
    records.push_back(r);
  }
  {
    pb::PlainRecord r;
    pb::PasswordEntry& p = r.password.emplace();
    p.origin = "https://login.test";
    p.username = "me";
    p.password = Lww("pw", 3, "a");
    p.notes = Lww("n", 4, "b");
    p.history.push_back({"old", 11, {}});
    p.entry_id = std::string(32, 'f');
    p.created_ms = 12;
    records.push_back(r);
  }
  {
    pb::PlainRecord r;
    r.deleted = true;
    pb::SyncProfile& p = r.profile.emplace();
    p.sync_id = "k7q29xmd";
    p.name = Lww("Work", 1, "a");
    p.color = Lww("teal", 2, "a");
    p.avatar = Lww("", 3, "a");
    p.order = Lww("1.5", 4, "a");
    p.created_ms = 13;
    p.picture = Lww("data:image/webp;base64,UklGRg==", 5, "a");  // field 7 (0.2.6)
    records.push_back(r);
  }
  for (const pb::PlainRecord& r : records) {
    const std::string bytes = pb::EncodeToString(r);
    pb::PlainRecord back;
    ASSERT_TRUE(pb::Decode(bytes, &back));
    EXPECT_EQ(back, r);
    EXPECT_EQ(pb::EncodeToString(back), bytes);
  }
}

TEST(SyncPlainRecord, KeepsUnknownFieldsAtEveryLevel) {
  // A newer client's record: unknown fields in PlainRecord (99 varint, 100 fixed64, 101 group,
  // 30 = a future body), in Bookmark (50 bytes) and in LwwString (9 fixed32).
  const std::string lww = std::string("\x0a\x01T", 3) + "\x10\x05" + std::string("\x4d\x01\x02\x03\x04", 5);
  std::string bookmark = std::string("\x0a\x01g", 3) + "\x1a" + static_cast<char>(lww.size()) + lww +
                         std::string("\x92\x03\x02hi", 5);
  std::string bytes = std::string("\x08\x01", 2) + "\x52" + static_cast<char>(bookmark.size()) + bookmark;
  const std::string unknown = std::string("\x98\x06\x2a", 3) +                       // 99: 42
                              std::string("\xa1\x06\x01\x02\x03\x04\x05\x06\x07\x08", 10) +  // 100
                              std::string("\xab\x06\x08\x01\xac\x06", 6) +            // 101 group {1: 1}
                              std::string("\xf2\x01\x00", 3);                          // 30: empty message
  bytes += unknown;
  pb::PlainRecord r;
  ASSERT_TRUE(pb::Decode(bytes, &r));
  ASSERT_TRUE(r.bookmark && r.bookmark->title);
  EXPECT_EQ(r.bookmark->title->value, "T");
  EXPECT_EQ(r.unknown, unknown);
  EXPECT_EQ(r.bookmark->unknown, std::string("\x92\x03\x02hi", 5));
  EXPECT_EQ(r.bookmark->title->unknown, std::string("\x4d\x01\x02\x03\x04", 5));
  EXPECT_EQ(pb::EncodeToString(r), bytes);
  // A merge keeps them too.
  pb::PlainRecord other = r;
  other.unknown.clear();
  other.hlc = 0;
  r.hlc = 10;
  const pb::PlainRecord merged = MergeBookmark(r, other);
  EXPECT_EQ(merged.unknown, unknown);
}

TEST(SyncPlainRecord, WrongWireTypeOfKnownFieldStaysUnknown) {
  // schema (1) sent as a string: kept as an unknown field, schema stays 0.
  const std::string bytes = std::string("\x0a\x02hi", 4);
  pb::PlainRecord r;
  ASSERT_TRUE(pb::Decode(bytes, &r));
  EXPECT_EQ(r.schema, 0u);
  EXPECT_EQ(pb::EncodeToString(r), bytes);
}

TEST(SyncPlainRecord, OneofLastBodyWinsAndRepeatedMessageMerges) {
  pb::PlainRecord a;
  a.setting.emplace().key = "k";
  pb::PlainRecord b;
  b.bookmark.emplace().guid = "g";
  pb::PlainRecord r;
  ASSERT_TRUE(pb::Decode(pb::EncodeToString(a) + pb::EncodeToString(b), &r));
  EXPECT_FALSE(r.setting);
  ASSERT_TRUE(r.bookmark);
  // Same body twice: merged (later scalar wins, earlier fields kept).
  pb::PlainRecord c;
  c.bookmark.emplace().date_added_ms = 5;
  ASSERT_TRUE(pb::Decode(pb::EncodeToString(b) + pb::EncodeToString(c), &r));
  ASSERT_TRUE(r.bookmark);
  EXPECT_EQ(r.bookmark->guid, "g");
  EXPECT_EQ(r.bookmark->date_added_ms, 5);
}

TEST(SyncPlainRecord, MalformedInputNeverCrashes) {
  const std::string good = pb::EncodeToString(Full());
  pb::PlainRecord r;
  for (size_t n = 0; n < good.size(); ++n) pb::Decode(std::string_view(good.data(), n), &r);
  EXPECT_FALSE(pb::Decode(std::string("\x08", 1), &r));                     // truncated varint
  EXPECT_FALSE(pb::Decode(std::string("\x52\x05\x0a", 3), &r));             // length past the end
  EXPECT_FALSE(pb::Decode(std::string("\x0c", 1), &r));                     // end group outside a group
  EXPECT_FALSE(pb::Decode(std::string("\x0f", 1), &r));                     // wire type 7
  EXPECT_FALSE(pb::Decode(std::string("\x00\x00", 2), &r));                 // field 0
  EXPECT_FALSE(pb::Decode(std::string(11, '\xff'), &r));                    // varint > 10 bytes
  EXPECT_FALSE(pb::Decode(std::string("\xab\x06\x08\x01", 4), &r));         // unterminated group
  EXPECT_FALSE(pb::Decode(std::string(200, '\x0b'), &r));                   // groups nested too deep
  std::mt19937_64 rng(4711);
  for (int i = 0; i < 20000; ++i) {
    std::string bytes = good;
    const int edits = 1 + static_cast<int>(rng() % 4);
    for (int k = 0; k < edits; ++k) bytes[rng() % bytes.size()] = static_cast<char>(rng());
    if (rng() % 3 == 0) bytes.resize(rng() % bytes.size());
    if (pb::Decode(bytes, &r)) {
      pb::PlainRecord again;
      EXPECT_TRUE(pb::Decode(pb::EncodeToString(r), &again));
    }
  }
  for (int i = 0; i < 5000; ++i) {
    std::string bytes(rng() % 64, '\0');
    for (char& c : bytes) c = static_cast<char>(rng());
    pb::Decode(bytes, &r);
  }
}

// ------------------------------------------------------------------ helpers

TEST(SyncUtil, PositionsAreOrderedAndValid) {
  std::mt19937_64 rng(1);
  std::vector<std::string> list;
  for (int i = 0; i < 2000; ++i) {
    const size_t at = list.empty() ? 0 : rng() % (list.size() + 1);
    const std::string a = at == 0 ? "" : list[at - 1];
    const std::string b = at == list.size() ? "" : list[at];
    const std::string p = PositionBetween(a, b);
    ASSERT_TRUE(IsValidPosition(p)) << p;
    if (!a.empty()) ASSERT_LT(a, p);
    if (!b.empty()) ASSERT_LT(p, b);
    list.insert(list.begin() + static_cast<std::ptrdiff_t>(at), p);
  }
  EXPECT_TRUE(std::is_sorted(list.begin(), list.end()));
  EXPECT_FALSE(IsValidPosition(""));
  EXPECT_FALSE(IsValidPosition("a0"));
  EXPECT_FALSE(IsValidPosition("A"));
}

TEST(SyncUtil, IdsUrlsAndJson) {
  for (int i = 0; i < 100; ++i) EXPECT_TRUE(IsValidSyncId(NewSyncId()));
  EXPECT_FALSE(IsValidSyncId("abcdefg1"));
  EXPECT_EQ(NewHexId().size(), 32u);
  EXPECT_EQ(NormalizeHistoryUrl("HTTPS://Example.COM/Path?Q=1#frag"), "https://example.com/Path?Q=1");
  EXPECT_EQ(NormalizeHistoryUrl("no scheme"), "");
  EXPECT_EQ(HostOfUrl("https://user@Sub.Example.com:8443/x"), "sub.example.com");
  EXPECT_TRUE(HostMatchesRule("a.example.com", "example.com"));
  EXPECT_FALSE(HostMatchesRule("badexample.com", "example.com"));
  EXPECT_EQ(ValueToJson(prefs::Value(true)), "true");
  EXPECT_EQ(ValueToJson(prefs::Value(int64_t{-5})), "-5");
  EXPECT_EQ(ValueToJson(prefs::Value(std::string("a\"b\\\n\x01"))), "\"a\\\"b\\\\\\n\\u0001\"");
  const prefs::Value s = std::string("x");
  EXPECT_EQ(ValueFromJson("\"a\\u00e9\\ud83d\\ude00\"", s), prefs::Value(std::string("a\xc3\xa9\xf0\x9f\x98\x80")));
  EXPECT_FALSE(ValueFromJson("\"unterminated", s));
  EXPECT_FALSE(ValueFromJson("1", s));
  EXPECT_FALSE(ValueFromJson("\"1\"", prefs::Value(int64_t{0})));
  EXPECT_EQ(ValueFromJson("false", prefs::Value(true)), prefs::Value(false));
  for (const std::string& v : {std::string(""), std::string("plain"), std::string("q\"\\\t\x1f")}) {
    EXPECT_EQ(ValueFromJson(ValueToJson(prefs::Value(v)), s), prefs::Value(v));
  }
}

// ------------------------------------------------------------------ merge properties

class RandomRecords {
 public:
  explicit RandomRecords(uint64_t seed) : rng_(seed) {}
  uint64_t Hlc() { return HlcFromMs(1'800'000'000'000 + static_cast<int64_t>(rng_() % 50)) | (rng_() % 3); }
  std::string Dev() { return std::string("dev") + static_cast<char>('A' + rng_() % 3); }
  std::optional<pb::LwwString> Field() {
    if (rng_() % 5 == 0) return std::nullopt;
    return Lww(std::string("v") + std::to_string(rng_() % 4), Hlc(), Dev());
  }
  void Stamp(pb::PlainRecord* r) {
    r->schema = 1;
    r->hlc = Hlc();
    r->device_id = Dev();
    r->deleted = rng_() % 6 == 0;
  }
  pb::PlainRecord Bookmark() {
    pb::PlainRecord r;
    Stamp(&r);
    pb::Bookmark& b = r.bookmark.emplace();
    b.guid = "g";
    b.kind = pb::Bookmark::kUrl;
    b.title = Field();
    b.url = Field();
    if (rng_() % 4) {
      b.placement.emplace();
      b.placement->parent_guid = std::string("p") + std::to_string(rng_() % 3);
      b.placement->position = std::string(1, static_cast<char>('a' + rng_() % 5));
      b.placement->hlc = Hlc();
      b.placement->device_id = Dev();
    }
    b.date_added_ms = static_cast<int64_t>(rng_() % 3);
    return r;
  }
  pb::PlainRecord History() {
    pb::PlainRecord r;
    Stamp(&r);
    pb::HistoryPage& h = r.history.emplace();
    h.url = "https://a.test/";
    h.title = Field();
    const int n = static_cast<int>(rng_() % 6);
    for (int i = 0; i < n; ++i) {
      pb::Visit v;
      v.visit_id = std::string(1, static_cast<char>('0' + rng_() % 8));
      v.time_us = (1'800'000'000'000 - static_cast<int64_t>(rng_() % 5) * 3'000'000'000) * 1000;
      v.device_id = Dev();
      h.visits.push_back(v);
    }
    return r;
  }
  pb::PlainRecord Password() {
    pb::PlainRecord r;
    Stamp(&r);
    pb::PasswordEntry& p = r.password.emplace();
    p.entry_id = "e";
    p.origin = "https://o.test";
    p.username = "u";
    p.password = Field();
    p.notes = Field();
    const int n = static_cast<int>(rng_() % 4);
    for (int i = 0; i < n; ++i) p.history.push_back({std::string("h") + std::to_string(rng_() % 14), static_cast<int64_t>(rng_() % 9), {}});
    return r;
  }
  pb::PlainRecord Profile() {
    pb::PlainRecord r;
    Stamp(&r);
    pb::SyncProfile& p = r.profile.emplace();
    p.sync_id = "abcdefgh";
    p.name = Field();
    p.color = Field();
    p.avatar = Field();
    p.order = Field();
    p.created_ms = static_cast<int64_t>(rng_() % 3);
    p.picture = Field();
    return r;
  }

 private:
  std::mt19937_64 rng_;
};

template <typename Gen, typename Merge>
void CheckLattice(Gen gen, Merge merge) {
  for (int i = 0; i < 3000; ++i) {
    const pb::PlainRecord a = gen(), b = gen(), c = gen();
    auto enc = [](const pb::PlainRecord& r) { return pb::EncodeToString(r); };
    ASSERT_EQ(enc(merge(a, b)), enc(merge(b, a))) << "commutative, iteration " << i;
    ASSERT_EQ(enc(merge(merge(a, b), c)), enc(merge(a, merge(b, c)))) << "associative, iteration " << i;
    const pb::PlainRecord ab = merge(a, b);
    ASSERT_EQ(enc(merge(ab, ab)), enc(ab)) << "idempotent, iteration " << i;
    ASSERT_EQ(enc(merge(ab, a)), enc(ab)) << "absorbs inputs, iteration " << i;
  }
}

TEST(SyncMerge, BookmarkIsALattice) {
  RandomRecords g(11);
  CheckLattice([&] { return g.Bookmark(); }, MergeBookmark);
}

TEST(SyncMerge, HistoryIsALattice) {
  RandomRecords g(12);
  pb::HistoryDeleteRule rule;
  rule.kind = pb::HistoryDeleteRule::kTimeRange;
  rule.from_us = (1'800'000'000'000 - 3'000'000'000LL) * 1000;
  rule.to_us = rule.from_us + 1000;
  const std::vector<pb::HistoryDeleteRule> rules = {rule};
  CheckLattice([&] { return g.History(); },
               [&](const pb::PlainRecord& a, const pb::PlainRecord& b) {
                 return MergeHistory(a, b, rules, 1'800'000'000'000);
               });
}

TEST(SyncMerge, PasswordIsALattice) {
  RandomRecords g(13);
  CheckLattice([&] { return g.Password(); }, MergePassword);
}

TEST(SyncMerge, ProfileIsALattice) {
  RandomRecords g(14);
  CheckLattice([&] { return g.Profile(); }, MergeProfile);
}

TEST(SyncMerge, BookmarkRules) {
  pb::PlainRecord a = Full();
  pb::PlainRecord b = Full();
  a.bookmark->title = Lww("A title", 100, "dev-A");
  b.bookmark->url = Lww("https://b.test/", 200, "dev-B");
  const pb::PlainRecord m = MergeBookmark(a, b);
  EXPECT_EQ(m.bookmark->title->value, "A title");  // per field: both edits survive
  EXPECT_EQ(m.bookmark->url->value, "https://b.test/");
  // Delete wins over a later edit.
  pb::PlainRecord del = BookmarkTombstone(a.bookmark->guid, 1, "dev-C");
  b.bookmark->title = Lww("edited later", 999, "dev-B");
  b.hlc = 999;
  const pb::PlainRecord d = MergeBookmark(b, del);
  EXPECT_TRUE(d.deleted);
  EXPECT_FALSE(d.bookmark->title);
  EXPECT_EQ(d.bookmark->guid, a.bookmark->guid);
}

TEST(SyncMerge, HistoryRules) {
  const int64_t now = 1'800'000'000'000;
  pb::PlainRecord a;
  a.history.emplace().url = "https://a.test/x";
  for (int i = 0; i < 150; ++i) {
    pb::Visit v;
    v.visit_id = "a" + std::to_string(i);
    v.time_us = (now - i * 1000) * 1000;
    a.history->visits.push_back(v);
  }
  pb::PlainRecord b = a;
  for (int i = 0; i < 150; ++i) b.history->visits[static_cast<size_t>(i)].visit_id = "b" + std::to_string(i);
  pb::Visit old;
  old.visit_id = "old";
  old.time_us = (now - 91 * kDayMs) * 1000;
  b.history->visits.push_back(old);
  pb::PlainRecord m = MergeHistory(a, b, {}, now);
  EXPECT_EQ(m.history->visits.size(), kMaxSyncedVisits);  // union of 300, capped
  EXPECT_FALSE(m.deleted);
  // A URL rule without an upper bound deletes visits before it was made, not later ones.
  pb::HistoryDeleteRule rule;
  rule.kind = pb::HistoryDeleteRule::kUrl;
  rule.url = "https://A.test/x#frag";
  rule.created_hlc = HlcFromMs(now - 50 * 1000);
  m = MergeHistory(a, b, {rule}, now);
  for (const pb::Visit& v : m.history->visits) EXPECT_GE(v.time_us, (now - 50 * 1000) * 1000);
  EXPECT_EQ(m.history->visits.size(), 102u);  // 51 visits at or after the rule from each side
  // Everything deleted: a tombstone without visits.
  rule.created_hlc = HlcFromMs(now + 1);
  m = MergeHistory(a, b, {rule}, now);
  EXPECT_TRUE(m.deleted);
  EXPECT_TRUE(m.history->visits.empty());
}

TEST(SyncMerge, PasswordLoserGoesToHistory) {
  pb::PlainRecord a, b;
  a.password.emplace().entry_id = "e";
  b.password.emplace().entry_id = "e";
  a.password->password = Lww("first", HlcFromMs(1000), "A");
  b.password->password = Lww("second", HlcFromMs(2000), "B");
  const pb::PlainRecord m = MergePassword(a, b);
  EXPECT_EQ(m.password->password->value, "second");
  ASSERT_EQ(m.password->history.size(), 2u);  // newest first; the current one included
  EXPECT_EQ(m.password->history[0].password, "second");
  EXPECT_EQ(m.password->history[1].password, "first");
  EXPECT_EQ(m.password->history[1].replaced_ms, 1000);
}

}  // namespace
}  // namespace veyra::sync
