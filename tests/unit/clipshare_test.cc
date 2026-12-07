// Covers: SYNC-019 (universal clipboard): the ClipboardItem codec (PlainRecord.clipboard = 20, unknown fields kept),
// what a copy becomes (text, link), the record layout (inline head, chunked data up to 2 MiB), validation,
// last-writer-wins merge, reassembly in any order (missing / altered chunks, newer copies), the share rules (private
// windows, concealed and password-manager copies, other apps), the apply rules (own, expired, older, newer local
// copy, before start), image sizing and the clipboard adapter between two devices (TTL, CollectAll, conflicts).

#include <algorithm>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "app/features/clipshare/core/clip_rules.h"
#include "app/features/clipshare/core/clip_sync_access.h"
#include "app/features/sync/collections/core/clipboard_sync.h"
#include "tests/gtest/include/gtest/gtest.h"
#include "tests/unit/sync_sim_harness.h"

namespace veyra::clipshare {
namespace {

namespace pb = sync::pb;

constexpr int64_t kT0 = 1'800'000'000'000;  // a wall clock in ms

ClipItem MakeItem(const std::string& device, ClipKind kind, std::string data, uint64_t hlc, int64_t created) {
  ClipItem item;
  item.item_id = ItemIdOf(std::vector<uint8_t>(16, static_cast<uint8_t>(hlc & 0xFF)));
  item.kind = kind;
  item.data = std::move(data);
  if (kind == ClipKind::kImage) {
    item.mime = "image/png";
    item.width = 10;
    item.height = 20;
  }
  item.created_ms = created;
  item.device_id = device;
  item.device_name = "Dont-pry";
  item.platform = "macos";
  item.hlc = hlc;
  return item;
}

std::string Bytes(size_t n, uint32_t seed) {
  std::mt19937 rng(seed);
  std::string s(n, '\0');
  for (char& c : s) c = static_cast<char>(rng() & 0xFF);
  return s;
}

TEST(ClipShare, CodecRoundTripKeepsUnknownFields) {
  pb::PlainRecord r;
  r.schema = 1;
  r.hlc = 42;
  r.device_id = "dev";
  r.clipboard.emplace();
  r.clipboard->item_id = std::string(32, 'a');
  r.clipboard->kind = 3;
  r.clipboard->data = std::string("\x00\x01\xff", 3);
  r.clipboard->size = 3;
  r.clipboard->digest = std::string(32, 'x');
  r.clipboard->mime = "image/png";
  r.clipboard->width = 7;
  r.clipboard->height = 9;
  r.clipboard->created_ms = kT0;
  r.clipboard->device_name = "PC";
  r.clipboard->platform = "windows";
  r.clipboard->unknown = std::string("\xa8\x01\x05", 3);  // field 21, varint 5 (a newer client)
  const std::string bytes = pb::EncodeToString(r);
  pb::PlainRecord back;
  ASSERT_TRUE(pb::Decode(bytes, &back));
  EXPECT_EQ(back, r);
  EXPECT_EQ(pb::EncodeToString(back), bytes);
}

TEST(ClipShare, TextAndLinks) {
  auto link = TextItem("  https://example.org/a?b=1#c \n");
  ASSERT_TRUE(link);
  EXPECT_EQ(link->kind, ClipKind::kLink);
  EXPECT_EQ(link->data, "https://example.org/a?b=1#c");
  EXPECT_EQ(TextItem("HTTP://Example.org")->kind, ClipKind::kLink);
  EXPECT_EQ(TextItem("see https://example.org")->kind, ClipKind::kText);
  EXPECT_EQ(TextItem("https://exa mple.org")->kind, ClipKind::kText);
  EXPECT_EQ(TextItem("ftp://example.org")->kind, ClipKind::kText);
  EXPECT_EQ(TextItem("https:///nohost")->kind, ClipKind::kText);
  EXPECT_EQ(TextItem("javascript:alert(1)")->kind, ClipKind::kText);
  EXPECT_EQ(TextItem("مرحبا بالعالم")->kind, ClipKind::kText);  // Arabic text stays text
  EXPECT_FALSE(TextItem(""));
  EXPECT_FALSE(TextItem("   \n\t"));
  EXPECT_FALSE(TextItem(std::string("a\0b", 3)));
  EXPECT_FALSE(TextItem("\xff\xfe"));
  EXPECT_FALSE(TextItem(std::string(kMaxTextBytes + 1, 'a')));
  EXPECT_TRUE(TextItem(std::string(kMaxTextBytes, 'a')));
  EXPECT_TRUE(IsCleanUtf8("\xf0\x9f\x98\x80"));       // emoji
  EXPECT_FALSE(IsCleanUtf8("\xc0\xaf"));              // overlong
  EXPECT_FALSE(IsCleanUtf8("\xed\xa0\x80"));          // surrogate
  EXPECT_FALSE(IsCleanUtf8("\xe2\x82"));              // truncated
}

TEST(ClipShare, SmallItemIsOneInlineRecord) {
  const ClipItem item = MakeItem("devA", ClipKind::kText, "hello", 100, kT0);
  const auto records = ClipRecordsOf(item);
  ASSERT_EQ(records.size(), 1u);
  EXPECT_EQ(records[0].first, "clip:devA");
  EXPECT_TRUE(ValidClipRecord(records[0].second));
  EXPECT_EQ(records[0].second.clipboard->parts, 0u);
  ClipAssembler as;
  auto out = as.Add(records[0].second);
  ASSERT_TRUE(out);
  EXPECT_EQ(*out, item);
  EXPECT_FALSE(as.Add(records[0].second));  // returned once
}

TEST(ClipShare, LargeImageIsChunkedAndReassembledInAnyOrder) {
  const ClipItem item = MakeItem("devA", ClipKind::kImage, Bytes(kMaxImageBytes, 7), 200, kT0);
  auto records = ClipRecordsOf(item);
  const size_t parts = (kMaxImageBytes + kChunkBytes - 1) / kChunkBytes;
  ASSERT_EQ(records.size(), parts + 1);
  EXPECT_EQ(records.back().first, "clip:devA");
  EXPECT_EQ(records[0].first, "clip:devA:1");
  for (const auto& [id, r] : records) {
    EXPECT_TRUE(ValidClipRecord(r)) << id;
    EXPECT_LE(pb::EncodeToString(r).size(), kChunkBytes + 512);  // fits a 256 KiB record after sealing
  }
  std::mt19937 rng(3);
  for (int round = 0; round < 5; ++round) {
    std::shuffle(records.begin(), records.end(), rng);
    ClipAssembler as;
    std::optional<ClipItem> got;
    for (size_t i = 0; i < records.size(); ++i) {
      auto out = as.Add(records[i].second);
      if (i + 1 < records.size()) {
        EXPECT_FALSE(out) << "complete before the last record";
      } else {
        got = out;
      }
    }
    ASSERT_TRUE(got);
    EXPECT_EQ(*got, item);
  }
}

TEST(ClipShare, MissingOrAlteredChunkNeverCompletes) {
  const ClipItem item = MakeItem("devA", ClipKind::kText, std::string(400 * 1024, 'q'), 300, kT0);
  auto records = ClipRecordsOf(item);
  ASSERT_EQ(records.size(), 4u);  // 3 chunks + head
  {
    ClipAssembler as;
    for (size_t i = 1; i < records.size(); ++i) EXPECT_FALSE(as.Add(records[i].second));
  }
  {
    ClipAssembler as;
    auto altered = records;
    altered[1].second.clipboard->data[5] = 'Z';
    for (const auto& [id, r] : altered) EXPECT_FALSE(as.Add(r));
  }
}

TEST(ClipShare, NewerCopyReplacesOlderAndOldHeadsAreIgnored) {
  const ClipItem a = MakeItem("devA", ClipKind::kText, "first", 100, kT0);
  const ClipItem b = MakeItem("devA", ClipKind::kText, "second", 101, kT0 + 1000);
  ClipAssembler as;
  ASSERT_TRUE(as.Add(ClipRecordsOf(b)[0].second));
  EXPECT_FALSE(as.Add(ClipRecordsOf(a)[0].second));  // older head after the newer one
  // A large older item whose chunks arrive after the newer head: dropped.
  const ClipItem big_old = MakeItem("devA", ClipKind::kText, std::string(300 * 1024, 'o'), 99, kT0 - 1000);
  for (const auto& [id, r] : ClipRecordsOf(big_old)) EXPECT_FALSE(as.Add(r));
  // Another device is independent.
  EXPECT_TRUE(as.Add(ClipRecordsOf(MakeItem("devB", ClipKind::kText, "b", 50, kT0))[0].second));
}

TEST(ClipShare, ValidationRejectsBadRecords) {
  const ClipItem item = MakeItem("devA", ClipKind::kText, "hello", 100, kT0);
  const pb::PlainRecord good = ClipRecordsOf(item)[0].second;
  ASSERT_TRUE(ValidClipRecord(good));
  auto bad = [&](auto mutate) {
    pb::PlainRecord r = good;
    mutate(r);
    return !ValidClipRecord(r);
  };
  EXPECT_TRUE(bad([](pb::PlainRecord& r) { r.clipboard->item_id = "XYZ"; }));
  EXPECT_TRUE(bad([](pb::PlainRecord& r) { r.clipboard->item_id = std::string(32, 'G'); }));
  EXPECT_TRUE(bad([](pb::PlainRecord& r) { r.clipboard->kind = 4; }));
  EXPECT_TRUE(bad([](pb::PlainRecord& r) { r.clipboard->size = 6; }));
  EXPECT_TRUE(bad([](pb::PlainRecord& r) { r.clipboard->digest = "short"; }));
  EXPECT_TRUE(bad([](pb::PlainRecord& r) { r.clipboard->mime = "image/png"; }));  // text with a mime
  EXPECT_TRUE(bad([](pb::PlainRecord& r) { r.clipboard->created_ms = 0; }));
  EXPECT_TRUE(bad([](pb::PlainRecord& r) { r.clipboard->parts = 3; }));
  EXPECT_TRUE(bad([](pb::PlainRecord& r) { r.clipboard->device_name = std::string(200, 'n'); }));
  EXPECT_TRUE(bad([](pb::PlainRecord& r) { r.device_id.clear(); }));
  EXPECT_TRUE(bad([](pb::PlainRecord& r) { r.hlc = 0; }));
  EXPECT_TRUE(bad([](pb::PlainRecord& r) { r.clipboard.reset(); }));
  EXPECT_TRUE(bad([](pb::PlainRecord& r) {
    r.clipboard->kind = 3;  // image without a mime / size
  }));
  EXPECT_TRUE(bad([](pb::PlainRecord& r) {
    r.clipboard->part = 1;
    r.clipboard->data = std::string(kChunkBytes + 1, 'x');
  }));
  EXPECT_TRUE(bad([](pb::PlainRecord& r) { r.clipboard->part = kMaxParts + 1; }));
  // A link whose data is not a link is dropped at assembly.
  pb::PlainRecord fake_link = good;
  fake_link.clipboard->kind = 2;
  ClipAssembler as;
  EXPECT_FALSE(as.Add(fake_link));
  // Images over the cap.
  ClipItem huge = MakeItem("devA", ClipKind::kImage, std::string(kMaxImageBytes + 1, 'i'), 5, kT0);
  bool any_invalid = false;
  for (const auto& [id, r] : ClipRecordsOf(huge)) any_invalid = any_invalid || !ValidClipRecord(r);
  EXPECT_TRUE(any_invalid);
}

TEST(ClipShare, MergeIsLastWriterWinsAndCommutative) {
  const auto a = ClipRecordsOf(MakeItem("devA", ClipKind::kText, "a", 100, kT0))[0].second;
  const auto b = ClipRecordsOf(MakeItem("devA", ClipKind::kText, "b", 101, kT0))[0].second;
  auto c = a;
  c.device_id = "devB";
  EXPECT_EQ(MergeClipRecords(a, b), b);
  EXPECT_EQ(MergeClipRecords(b, a), b);
  EXPECT_EQ(MergeClipRecords(a, c), MergeClipRecords(c, a));
  EXPECT_EQ(MergeClipRecords(a, a), a);
}

TEST(ClipShare, ShareRules) {
  ShareInput in;
  in.syncing = true;
  EXPECT_EQ(DecideShare(in), ShareDecision::kShare);
  in.private_window = true;
  EXPECT_EQ(DecideShare(in), ShareDecision::kPrivate);
  in.private_window = false;
  in.excluded = true;
  EXPECT_EQ(DecideShare(in), ShareDecision::kExcluded);
  in.excluded = false;
  in.source = Source::kConcealed;
  EXPECT_EQ(DecideShare(in), ShareDecision::kConcealed);
  in.other_apps = true;
  EXPECT_EQ(DecideShare(in), ShareDecision::kConcealed);  // concealed even with other apps on
  in.source = Source::kOtherApp;
  in.other_apps = false;
  EXPECT_EQ(DecideShare(in), ShareDecision::kOtherApp);
  in.other_apps = true;
  EXPECT_EQ(DecideShare(in), ShareDecision::kShare);
  in.private_window = true;  // another app's copy while a private window is active: not a private-window copy
  EXPECT_EQ(DecideShare(in), ShareDecision::kShare);
  in.source = Source::kSelf;
  EXPECT_EQ(DecideShare(in), ShareDecision::kSelf);
  in = ShareInput{};
  in.syncing = false;
  EXPECT_EQ(DecideShare(in), ShareDecision::kNotSyncing);
}

TEST(ClipShare, ApplyRules) {
  ApplyState st;
  st.own_device_id = "me";
  st.started_ms = kT0;
  const int64_t now = kT0 + 10'000;
  ClipItem item = MakeItem("other", ClipKind::kText, "x", 500, kT0 + 5000);
  EXPECT_EQ(DecideApply(item, st, now), ApplyDecision::kApply);
  item.device_id = "me";
  EXPECT_EQ(DecideApply(item, st, now), ApplyDecision::kOwn);
  item.device_id = "other";
  EXPECT_EQ(DecideApply(item, st, item.created_ms + kClipLifetimeMs + 1), ApplyDecision::kExpired);
  EXPECT_EQ(DecideApply(item, st, item.created_ms - kClockSkewMs - 1), ApplyDecision::kExpired);  // from the future
  st.applied_hlc = 500;
  EXPECT_EQ(DecideApply(item, st, now), ApplyDecision::kOlder);
  st.applied_hlc = 0;
  st.last_local_change_ms = kT0 + 6000;
  EXPECT_EQ(DecideApply(item, st, now), ApplyDecision::kLocalNewer);
  st.last_local_change_ms = 0;
  item.created_ms = kT0 - kStartGraceMs - 1;
  EXPECT_EQ(DecideApply(item, st, now), ApplyDecision::kBeforeStart);
  item.created_ms = kT0 - kStartGraceMs + 1;
  EXPECT_EQ(DecideApply(item, st, now), ApplyDecision::kApply);
  st.lifetime_ms = 1000;
  EXPECT_EQ(DecideApply(item, st, now), ApplyDecision::kExpired);
  EXPECT_EQ(FromLabel(item), "Mac");
  item.platform = "windows";
  EXPECT_EQ(FromLabel(item), "PC");
}

TEST(ClipShare, ImageSizing) {
  EXPECT_EQ(ImagePlan(1920, 1080, 0), std::make_pair(1920u, 1080u));
  EXPECT_EQ(ImagePlan(8192, 4096, 0), std::make_pair(4096u, 2048u));
  EXPECT_EQ(ImagePlan(1920, 1080, 1), std::make_pair(1440u, 810u));
  EXPECT_EQ(ImagePlan(0, 10, 0), std::make_pair(0u, 0u));
  EXPECT_EQ(ImagePlan(20000, 10, 0), std::make_pair(0u, 0u));
  EXPECT_EQ(ImagePlan(100, 100, 8), std::make_pair(0u, 0u));  // too small to be useful: give up
  // 2x2 -> 1x1 averages every channel.
  const std::vector<uint8_t> px = {0, 0, 0, 255, 100, 100, 100, 255, 200, 200, 200, 255, 100, 100, 100, 255};
  EXPECT_EQ(ResizeBgra(px, 2, 2, 1, 1), (std::vector<uint8_t>{100, 100, 100, 255}));
  EXPECT_EQ(ResizeBgra(px, 2, 2, 2, 2), px);
  EXPECT_TRUE(ResizeBgra(px, 2, 2, 3, 1).empty());
  EXPECT_TRUE(ResizeBgra(px, 3, 2, 1, 1).empty());
  // 3x1 -> 2x1 keeps every source pixel in some box.
  const std::vector<uint8_t> row = {10, 10, 10, 255, 20, 20, 20, 255, 30, 30, 30, 255};
  EXPECT_EQ(ResizeBgra(row, 3, 1, 2, 1).size(), 8u);
  EXPECT_FALSE(HasAlpha(px));
  EXPECT_TRUE(HasAlpha({1, 2, 3, 254}));
}

// ---------------------------------------------------------------- the adapter between two devices

class FakeAccess : public ClipSyncAccess {
 public:
  void CollectionStarted(const std::string& dir, std::function<void(ClipItem)> publish) override {
    started[dir] = std::move(publish);
  }
  void CollectionStopped(const std::string& dir) override { started.erase(dir); }
  void RemoteItem(const std::string& dir, const ClipItem& item) override { received.push_back({dir, item}); }
  std::map<std::string, std::function<void(ClipItem)>> started;
  std::vector<std::pair<std::string, ClipItem>> received;
};

struct Device {
  Device(const std::string& id, int64_t* now) : clock(now, 0, id) {
    sync::AdapterEnv env;
    env.post_ui = [](std::function<void()> t) { t(); };
    env.now_ms = [now] { return *now; };
    adapter = sync::CreateClipboardAdapter("Default", [this] { return static_cast<ClipSyncAccess*>(&access); }, env);
  }
  void Start() {
    adapter->Start(&clock, [this](sync::OutgoingRecord r) { out.push_back(std::move(r)); });
  }
  void Receive(const std::vector<sync::OutgoingRecord>& records) {
    std::vector<sync::IncomingRecord> in;
    for (const auto& r : records) in.push_back({r.plain_record, r.deleted});
    bool called = false;
    adapter->ApplyRemote(in, [&](std::vector<sync::OutgoingRecord> up) {
      EXPECT_TRUE(up.empty());
      called = true;
    });
    EXPECT_TRUE(called);
  }
  sync::sim::FakeClock clock;
  FakeAccess access;
  std::unique_ptr<sync::CollectionAdapter> adapter;
  std::vector<sync::OutgoingRecord> out;
};

TEST(ClipShare, AdapterCarriesCopiesBetweenDevices) {
  int64_t now = kT0;
  Device a("devA", &now), b("devB", &now);
  a.Start();
  b.Start();
  ASSERT_TRUE(a.access.started.count("Default"));
  ClipItem copy = MakeItem("", ClipKind::kImage, Bytes(500 * 1024, 9), 0, now);
  copy.platform = "windows";
  a.access.started["Default"](copy);
  ASSERT_EQ(a.out.size(), 5u);  // 4 chunks + head
  for (const auto& r : a.out) EXPECT_EQ(r.ttl_seconds, kClipTtlSeconds);
  b.Receive(a.out);
  ASSERT_EQ(b.access.received.size(), 1u);
  const ClipItem& got = b.access.received[0].second;
  EXPECT_EQ(got.data, copy.data);
  EXPECT_EQ(got.device_id, "devA");
  EXPECT_EQ(got.kind, ClipKind::kImage);
  EXPECT_GT(got.hlc, 0u);
  // A's own records coming back from the server are ignored.
  a.Receive(a.out);
  EXPECT_TRUE(a.access.received.empty());
  // CollectAll: the latest copy while it is fresh.
  std::vector<sync::OutgoingRecord> all;
  a.adapter->CollectAll([&](std::vector<sync::OutgoingRecord> r) { all = std::move(r); });
  EXPECT_EQ(all.size(), 5u);
  now += kClipLifetimeMs + 1;
  a.adapter->CollectAll([&](std::vector<sync::OutgoingRecord> r) { all = std::move(r); });
  EXPECT_TRUE(all.empty());
  // Tombstones (expired on the server) are ignored.
  auto dead = a.out;
  for (auto& r : dead) r.deleted = true;
  b.access.received.clear();
  b.Receive(dead);
  EXPECT_TRUE(b.access.received.empty());
  // Stop unregisters.
  a.adapter->Stop();
  EXPECT_FALSE(a.access.started.count("Default"));
}

TEST(ClipShare, AdapterConflictKeepsTheNewerWrite) {
  int64_t now = kT0;
  Device a("devA", &now);
  a.Start();
  a.access.started["Default"](MakeItem("", ClipKind::kText, "old", 0, now));
  const sync::OutgoingRecord older = a.out.back();
  now += 1000;
  a.access.started["Default"](MakeItem("", ClipKind::kText, "new", 0, now));
  const sync::OutgoingRecord newer = a.out.back();
  const sync::OutgoingRecord kept = a.adapter->MergeConflict(newer, sync::IncomingRecord{older.plain_record, false});
  EXPECT_EQ(kept.plain_record, newer.plain_record);
  const sync::OutgoingRecord kept2 = a.adapter->MergeConflict(older, sync::IncomingRecord{newer.plain_record, false});
  EXPECT_EQ(kept2.plain_record, newer.plain_record);
  EXPECT_EQ(kept2.ttl_seconds, kClipTtlSeconds);
}

}  // namespace
}  // namespace veyra::clipshare
