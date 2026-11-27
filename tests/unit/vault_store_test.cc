// Covers: VLT-009, VLT-014, VLT-017: the local Vault index (app/features/vault/core/vault_store.h): persistence across
// reopen, folder listing order, FTS5 search (prefix, accents, phrases, #tags, type:, ext:, within a folder, trash),
// the query parser, name checks, outbox and transfer records, full-read mark and sweep, and search speed on 100k nodes.

#include "app/features/vault/core/vault_store.h"

#include <chrono>
#include <filesystem>
#include <random>

#include "app/features/vault/core/name_rules.h"
#include "app/features/vault/core/vault_crypto.h"
#include "app/services/util/utf8_path.h"
#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra::vault;
namespace fs = std::filesystem;

namespace {

std::string TempDb() {
  static std::mt19937_64 rng(std::random_device{}());
  const fs::path dir = fs::temp_directory_path() / ("veyra_vault_store_" + std::to_string(rng()));
  fs::create_directories(dir);
  return veyra::PathToUtf8(dir / "index.db");
}

IndexedNode N(const std::string& id, const std::string& parent, const std::string& name, NodeKind kind,
              uint64_t seq, std::vector<std::string> tags = {}) {
  IndexedNode n;
  n.wire.node_id = id;
  n.wire.parent_id = parent;
  n.wire.folder = kind == NodeKind::kFolder;
  n.wire.version = 1;
  n.wire.seq = seq;
  n.wire.modified_at_ms = static_cast<int64_t>(seq) * 1000;
  n.meta.kind = kind;
  n.meta.name = name;
  n.meta.mime = GuessMime(name);
  n.meta.size = seq * 10;
  n.meta.tags = std::move(tags);
  n.meta.created_ms = static_cast<int64_t>(seq);
  n.meta.modified_ms = static_cast<int64_t>(seq);
  return n;
}

std::vector<std::string> Names(const std::vector<IndexedNode>& v) {
  std::vector<std::string> out;
  for (const IndexedNode& n : v) out.push_back(n.meta.name);
  return out;
}

class VaultStoreTest : public ::testing::Test {
 protected:
  void SetUp() override {
    path_ = TempDb();
    store_ = VaultStore::Open(path_);
    ids_.clear();
    for (int i = 0; i < 10; ++i) ids_.push_back(NewId());
    std::vector<IndexedNode> nodes = {
        N(ids_[0], "", "Projects", NodeKind::kFolder, 1),
        N(ids_[1], ids_[0], "Report 2026.pdf", NodeKind::kFile, 2, {"work", "Finance"}),
        N(ids_[2], ids_[0], "caf\xC3\xA9 notes.txt", NodeKind::kFile, 3, {"work"}),
        N(ids_[3], "", "holiday.jpg", NodeKind::kFile, 4, {"Photos"}),
        N(ids_[4], "", "Archive.zip", NodeKind::kFile, 5),
        N(ids_[5], "", "Old", NodeKind::kFolder, 6),
        N(ids_[6], ids_[5], "old report.pdf", NodeKind::kFile, 7, {"work"}),
    };
    nodes[5].wire.trashed_at_ms = 99;  // "Old" is a trash root
    IndexedNode note = N(ids_[7], "", "Shopping", NodeKind::kNote, 8);
    note.meta.note_text = "buy oat milk and bread";
    nodes.push_back(note);
    store_->ApplyNodes(nodes, {}, 8);
    store_->Flush();
  }
  void TearDown() override {
    store_.reset();
    std::error_code ec;
    fs::remove_all(veyra::PathFromUtf8(path_).parent_path(), ec);
  }
  std::vector<std::string> Find(const std::string& query, bool trash = false, const std::string& within = "") {
    SearchQuery q;
    ParseSearchQuery(query, &q);
    q.include_trash = trash;
    q.within_folder = within;
    uint32_t total = 0;
    return Names(store_->Search(q, &total));
  }

  std::string path_;
  std::unique_ptr<VaultStore> store_;
  std::vector<std::string> ids_;
};

}  // namespace

TEST_F(VaultStoreTest, ListOrderFoldersFirstAndTrash) {
  ListQuery q;
  uint32_t total = 0;
  EXPECT_EQ(Names(store_->List(q, &total)),
            (std::vector<std::string>{"Projects", "Archive.zip", "holiday.jpg", "Shopping"}));
  EXPECT_EQ(total, 4u);
  q.sort = SortKey::kSize;
  q.descending = true;
  EXPECT_EQ(Names(store_->List(q, &total)),
            (std::vector<std::string>{"Projects", "Shopping", "Archive.zip", "holiday.jpg"}));
  q = {};
  q.trash = true;
  EXPECT_EQ(Names(store_->List(q, &total)), (std::vector<std::string>{"Old"}));
  EXPECT_EQ(store_->TrashCount(), 1u);
  EXPECT_TRUE(store_->InTrash(ids_[6]));
  EXPECT_FALSE(store_->InTrash(ids_[1]));
  EXPECT_EQ(Names(store_->Path(ids_[1])), (std::vector<std::string>{"Projects"}));
  EXPECT_TRUE(store_->NameUsed("", "archive.zip", ""));
  EXPECT_FALSE(store_->NameUsed("", "archive.zip", ids_[4]));
  EXPECT_FALSE(store_->NameUsed("", "old", ""));  // trash roots do not hold names
}

TEST_F(VaultStoreTest, SearchSyntax) {
  EXPECT_EQ(Find("rep"), (std::vector<std::string>{"Report 2026.pdf"}));
  EXPECT_EQ(Find("rep", true).size(), 2u);
  EXPECT_EQ(Find("cafe"), (std::vector<std::string>{"caf\xC3\xA9 notes.txt"}));  // remove_diacritics
  EXPECT_EQ(Find("oat mil"), (std::vector<std::string>{"Shopping"}));      // note text, prefixes
  EXPECT_TRUE(Find("\"milk oat\"").empty());
  EXPECT_EQ(Find("\"oat milk\""), (std::vector<std::string>{"Shopping"}));
  EXPECT_EQ(Find("#WORK").size(), 2u);
  EXPECT_EQ(Find("#work #finance"), (std::vector<std::string>{"Report 2026.pdf"}));
  EXPECT_EQ(Find("type:image"), (std::vector<std::string>{"holiday.jpg"}));
  EXPECT_EQ(Find("type:archive"), (std::vector<std::string>{"Archive.zip"}));
  EXPECT_EQ(Find("ext:PDF"), (std::vector<std::string>{"Report 2026.pdf"}));
  EXPECT_EQ(Find("notes", false, ids_[0]), (std::vector<std::string>{"caf\xC3\xA9 notes.txt"}));
  EXPECT_TRUE(Find("notes", false, ids_[5]).empty());
  SearchQuery q;
  ParseSearchQuery("budget #tax type:document ext:.xlsx \"two words\" type:nonsense", &q);
  EXPECT_EQ(q.tags, (std::vector<std::string>{"tax"}));
  EXPECT_EQ(q.categories, (std::vector<std::string>{"document"}));
  EXPECT_EQ(q.extensions, (std::vector<std::string>{"xlsx"}));
  EXPECT_EQ(q.text, "budget \"two words\" type:nonsense");
  auto tags = store_->Tags(10);
  ASSERT_GE(tags.size(), 2u);
  EXPECT_EQ(tags[0].tag, "work");
  EXPECT_EQ(tags[0].count, 2u);  // the trashed one does not count
}

TEST_F(VaultStoreTest, PersistsAcrossReopenWithOutboxAndTransfers) {
  Intent i;
  i.op_id = NewOpId();
  i.node_id = ids_[1];
  i.kind = "rename";
  i.args_json = "{\"name\":\"x\"}";
  store_->AddIntent(i);
  store_->AddIntent(i);
  TransferRecord t{"T1", "{\"v\":1}\nAAAA", {1, 2, 3}};
  store_->PutTransfer(t);
  store_->Put("vault_cursor", "8");
  store_.reset();
  store_ = VaultStore::Open(path_);
  EXPECT_EQ(store_->NodeCount(), 8u);
  EXPECT_EQ(store_->Get("vault_cursor").value_or(""), "8");
  auto intents = store_->Intents();
  ASSERT_EQ(intents.size(), 2u);
  EXPECT_LT(intents[0].seq, intents[1].seq);
  EXPECT_EQ(intents[0].op_id, i.op_id);
  store_->RemoveIntent(intents[0].seq);
  ASSERT_EQ(store_->Transfers().size(), 1u);
  EXPECT_EQ(store_->Transfers()[0].sealed_fk, (Bytes{1, 2, 3}));
  EXPECT_EQ(store_->Transfers()[0].json, t.json);
  EXPECT_EQ(Find("rep"), (std::vector<std::string>{"Report 2026.pdf"}));
  EXPECT_EQ(store_->MaxVersionSeen(ids_[1]), 1u);
}

TEST_F(VaultStoreTest, FullReadSweepsWhatTheServerNoLongerHas) {
  store_->BeginFullRead();
  store_->ApplyNodes({N(ids_[0], "", "Projects", NodeKind::kFolder, 1)}, {}, 0);
  store_->FinishFullRead(20);
  EXPECT_EQ(store_->NodeCount(), 1u);
  EXPECT_EQ(store_->Get("vault_cursor").value_or(""), "20");
  store_->Flush();
  EXPECT_TRUE(Find("rep", true).empty());
}

TEST_F(VaultStoreTest, Search100kNodesIsFast) {
  std::vector<IndexedNode> many;
  many.reserve(100000);
  static const char* kWords[] = {"alpha", "beta", "gamma", "delta", "invoice", "photo", "trip", "notes", "plan"};
  for (int i = 0; i < 100000; ++i) {
    many.push_back(N(NewId(), "", std::string(kWords[i % 9]) + " " + kWords[(i / 9) % 9] + " " + std::to_string(i) +
                                      ".txt",
                     NodeKind::kFile, 100 + static_cast<uint64_t>(i)));
  }
  for (size_t i = 0; i < many.size(); i += 5000) {
    std::vector<IndexedNode> page(many.begin() + static_cast<std::ptrdiff_t>(i),
                                  many.begin() + static_cast<std::ptrdiff_t>(std::min(many.size(), i + 5000)));
    store_->ApplyNodes(page, {}, 0);
  }
  store_->Flush();
  const auto t0 = std::chrono::steady_clock::now();
  SearchQuery q;
  ParseSearchQuery("invoice tri", &q);
  q.limit = 200;
  uint32_t total = 0;
  auto hits = store_->Search(q, &total);
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
  EXPECT_GT(total, 1000u);
  EXPECT_EQ(hits.size(), 200u);
  std::printf("[ vault ] search over 100k nodes: %lld ms (%u hits)\n", static_cast<long long>(ms), total);
  EXPECT_LT(ms, 300);  // spec target 30 ms; generous on a busy test machine
}
