// Covers: VLT-001..VLT-019, VLT-024, VLT-025, STH-001..STH-009: the Veyra Vault engine
// (app/features/vault/core/vault_engine.h) with two devices of one account against an in-memory fake server
// (tests/unit/vault_fake_server.h) on a manual clock: keyring creation, multi-chunk upload + download on the other
// device (byte-exact), resume after a restart mid-upload, concurrent renames, keep-both names and note edits,
// trash / restore / purge, the Stash (text, file, lifetime expiry, move to the Vault without a second upload),
// the offline outbox across restarts, rollback and integrity checks, the rotation hook, crash-safe downloads.

#include "app/features/vault/core/vault_engine.h"

#include <filesystem>
#include <fstream>
#include <random>

#include "app/features/vault/core/chunk_layout.h"
#include "app/features/vault/core/local_file_io.h"
#include "app/features/vault/core/vault_crypto.h"
#include "app/services/crypto/crypto.h"
#include "app/services/util/utf8_path.h"
#include "tests/gtest/include/gtest/gtest.h"
#include "tests/unit/vault_fake_server.h"

using namespace veyra::vault;
using namespace vault_test;
namespace fs = std::filesystem;

namespace {

std::string TempDir(const std::string& tag) {
  static std::mt19937_64 rng(std::random_device{}());
  const fs::path p = fs::temp_directory_path() / ("veyra_vault_" + tag + "_" + std::to_string(rng()));
  fs::create_directories(p);
  return veyra::PathToUtf8(p);
}

Bytes RandomBytes(size_t n, uint32_t seed) {
  std::mt19937 rng(seed);
  Bytes b(n);
  for (auto& c : b) c = static_cast<uint8_t>(rng());
  return b;
}

void WriteFile(const std::string& path, const Bytes& data) {
  std::ofstream f(veyra::PathFromUtf8(path), std::ios::binary);
  f.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
}

Bytes ReadFile(const std::string& path) {
  std::ifstream f(veyra::PathFromUtf8(path), std::ios::binary);
  return Bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

struct Recorder : VaultEngine::Observer {
  std::vector<Notice> notices;
  int changed = 0, stash = 0;
  void OnNotice(const Notice& n) override { notices.push_back(n); }
  void OnVaultChanged(uint64_t, const std::vector<std::string>&, bool) override { ++changed; }
  void OnStashChanged(int, int64_t, uint32_t) override { ++stash; }
  bool Has(const std::string& kind) const {
    for (const Notice& n : notices) {
      if (n.kind == kind) return true;
    }
    return false;
  }
};

struct Device {
  std::unique_ptr<FakeAccount> acct;
  LocalFileIo io;
  std::unique_ptr<VaultEngine> eng;
  std::string dir;
  Recorder rec;
};

class VaultEngineTest : public ::testing::Test {
 protected:
  void SetUp() override {
    veyra::crypto::Init();
    arks_ = std::make_shared<std::map<uint32_t, Bytes>>();
    (*arks_)[1] = NewKey();
    Make(a_, "devA", "PC");
    Make(b_, "devB", "Mac");
  }
  void TearDown() override {
    for (Device* d : {&a_, &b_}) {
      if (d->eng) d->eng->Shutdown();
      d->eng.reset();
      std::error_code ec;
      fs::remove_all(veyra::PathFromUtf8(d->dir), ec);
    }
    for (const std::string& t : temp_) {
      std::error_code ec;
      fs::remove_all(veyra::PathFromUtf8(t), ec);
    }
  }
  void Make(Device& d, const std::string& id, const std::string& name) {
    d.dir = TempDir(id);
    d.acct = std::make_unique<FakeAccount>(id, name);
    d.acct->arks_ = arks_;
    Start(d);
  }
  void Start(Device& d) {
    EngineConfig c;
    c.dir = d.dir;
    d.eng = std::make_unique<VaultEngine>(&env_, &server_, d.acct.get(), &d.io, c);
    d.eng->AddObserver(&d.rec);
    d.eng->Start();
  }
  void Restart(Device& d) {
    d.eng->RemoveObserver(&d.rec);
    d.eng->Shutdown();
    d.eng.reset();
    Start(d);
  }
  void Run(int64_t ms = 3000) { env_.RunFor(ms); }
  void Sync(Device& d, int64_t ms = 3000) {
    d.eng->SyncNow();
    Run(ms);
  }
  std::string Temp(const std::string& tag) {
    temp_.push_back(TempDir(tag));
    return temp_.back();
  }
  std::vector<ItemView> Root(Device& d) {
    ListQuery q;
    uint32_t total = 0;
    return d.eng->List(q, &total, nullptr);
  }
  std::vector<ItemView> In(Device& d, const std::string& folder) {
    ListQuery q;
    q.folder_id = folder;
    uint32_t total = 0;
    return d.eng->List(q, &total, nullptr);
  }
  ItemView Folder(Device& d, const std::string& parent, const std::string& name) {
    ItemView out;
    d.eng->CreateFolder(parent, name, [&](const Failure* f, ItemView v) {
      EXPECT_EQ(f, nullptr) << (f ? f->message : "");
      out = v;
    });
    return out;
  }
  int PendingOps(Device& d) { return d.eng->Status().pending_ops; }

  FakeEnv env_;
  FakeVaultServer server_{&env_};
  std::shared_ptr<std::map<uint32_t, Bytes>> arks_;
  Device a_, b_;
  std::vector<std::string> temp_;
};

}  // namespace

TEST_F(VaultEngineTest, FirstUseCreatesKeyringAndFoldersSync) {
  Run();
  EXPECT_EQ(server_.keyring_.version, 1u);  // exactly one keyring, though both devices started at once
  EXPECT_EQ(a_.eng->Status().state, "ready");
  EXPECT_EQ(b_.eng->Status().state, "ready");
  const ItemView f = Folder(a_, "", "Projects");
  EXPECT_EQ(f.state, ItemState::kPending);
  ASSERT_EQ(Root(a_).size(), 1u);  // optimistic view before the server answers
  Run();
  EXPECT_EQ(PendingOps(a_), 0);
  ASSERT_NE(server_.Node(f.id), nullptr);
  Sync(b_);
  auto rb = Root(b_);
  ASSERT_EQ(rb.size(), 1u);
  EXPECT_EQ(rb[0].name, "Projects");
  EXPECT_EQ(rb[0].kind, NodeKind::kFolder);
  EXPECT_EQ(rb[0].added_by.device_name, "PC");
  // The server never sees the name.
  const Bytes& meta = server_.Node(f.id)->meta;
  EXPECT_EQ(std::search(meta.begin(), meta.end(), std::begin("Projects"), std::end("Projects") - 1), meta.end());
  // Interactive name rules.
  a_.eng->CreateFolder("", "projects", [](const Failure* fl, ItemView) {
    ASSERT_NE(fl, nullptr);
    EXPECT_EQ(fl->reason, "name_taken");
  });
  a_.eng->CreateFolder("", "a:b", [](const Failure* fl, ItemView) {
    ASSERT_NE(fl, nullptr);
    EXPECT_EQ(fl->reason, "invalid_name");
  });
}

TEST_F(VaultEngineTest, MultiChunkUploadDownloadsByteExactOnOtherDevice) {
  Run();
  const std::string src = Temp("src");
  const Bytes data = RandomBytes(2 * kChunkSize + 12345, 7);
  WriteFile(src + "/movie.mp4", data);
  const ItemView folder = Folder(a_, "", "Videos");
  Run();
  VaultEngine::NativeInput in;
  in.paths = {src + "/movie.mp4"};
  VaultEngine::Target t;
  t.folder_id = folder.id;
  EXPECT_EQ(a_.eng->AddNative(in, t, "drop"), 1);
  Run(20000);
  auto items = In(a_, folder.id);
  ASSERT_EQ(items.size(), 1u);
  EXPECT_EQ(items[0].name, "movie.mp4");
  EXPECT_EQ(items[0].size, data.size());
  EXPECT_EQ(items[0].category, "video");
  EXPECT_FALSE(items[0].file_url.empty());
  EXPECT_EQ(server_.CommittedContents(), 1u);
  // Device B: sees it, downloads it, gets the same bytes.
  Sync(b_);
  auto on_b = In(b_, folder.id);
  ASSERT_EQ(on_b.size(), 1u);
  const std::string out = Temp("dl");
  int started = 0;
  b_.eng->Download({on_b[0].id}, out, false, [&](const Failure* f, int n) {
    EXPECT_EQ(f, nullptr);
    started = n;
  });
  EXPECT_EQ(started, 1);
  Run(20000);
  auto ts = b_.eng->Transfers();
  ASSERT_FALSE(ts.empty());
  EXPECT_EQ(ts.back().state, TransferState::kDone) << ts.back().error;
  EXPECT_EQ(ReadFile(out + "/movie.mp4"), data);
  size_t files = 0;
  for (const auto& e : fs::directory_iterator(veyra::PathFromUtf8(out))) files += e.is_regular_file() ? 1 : 0;
  EXPECT_EQ(files, 1u);  // no .vaultpart left behind
  Properties props;
  ASSERT_TRUE(b_.eng->Get(on_b[0].id, &props));
  EXPECT_TRUE(props.verified);
  EXPECT_EQ(props.content_hash_hex.size(), 16u);
  // A second download of the same name does not overwrite: "movie (1).mp4".
  b_.eng->Download({on_b[0].id}, out, false, [](const Failure*, int) {});
  Run(20000);
  EXPECT_EQ(ReadFile(out + "/movie (1).mp4"), data);
  // The viewer path resolves and serves verified chunks.
  ContentRef c;
  std::string type, name;
  const std::string path = on_b[0].file_url.substr(std::string("veyra://vault-file/").size());
  ASSERT_TRUE(b_.eng->ResolveViewerPath(path, &c, &type, &name));
  EXPECT_EQ(type, "video/mp4");
  std::shared_ptr<const Bytes> chunk;
  b_.eng->ReadChunk(c, 2, [&](const TransferError& e, std::shared_ptr<const Bytes> p) {
    EXPECT_TRUE(e.empty());
    chunk = p;
  });
  Run();
  ASSERT_TRUE(chunk);
  EXPECT_EQ(*chunk, Bytes(data.begin() + 2 * kChunkSize, data.end()));
}

TEST_F(VaultEngineTest, UploadResumesAfterRestartAndOthersNeverSeePartial) {
  Run();
  const std::string src = Temp("src");
  const Bytes data = RandomBytes(3 * kChunkSize + 1, 11);
  WriteFile(src + "/big.bin", data);
  VaultEngine::NativeInput in;
  in.paths = {src + "/big.bin"};
  // The network dies after a few requests: some chunks arrive, the commit does not.
  server_.offline_after_ = server_.requests_ + 4;
  a_.eng->AddNative(in, {}, "drop");
  Run(5000);
  Sync(b_);
  EXPECT_TRUE(Root(b_).empty());  // nothing half-uploaded is ever visible
  // Restart device A (as after a crash), the server comes back.
  Restart(a_);
  server_.offline_after_ = -1;
  const int puts_before = server_.chunk_puts_;
  Run(30000);
  auto items = Root(a_);
  ASSERT_EQ(items.size(), 1u);
  EXPECT_EQ(items[0].size, data.size());
  EXPECT_LT(server_.chunk_puts_ - puts_before, 4 + 1);  // only the missing chunks were sent again
  EXPECT_EQ(server_.CommittedContents(), 1u);
  Sync(b_);
  auto on_b = Root(b_);
  ASSERT_EQ(on_b.size(), 1u);
  const std::string out = Temp("dl");
  b_.eng->Download({on_b[0].id}, out, false, [](const Failure*, int) {});
  Run(20000);
  EXPECT_EQ(ReadFile(out + "/big.bin"), data);
}

TEST_F(VaultEngineTest, ChunkFailuresRetryAndStorageFullPauses) {
  Run();
  const std::string src = Temp("src");
  const Bytes data = RandomBytes(kChunkSize + 10, 3);
  WriteFile(src + "/f.bin", data);
  server_.fail_chunk_puts_ = 3;  // 503 three times
  VaultEngine::NativeInput in;
  in.paths = {src + "/f.bin"};
  a_.eng->AddNative(in, {}, "drop");
  Run(60000);
  ASSERT_EQ(Root(a_).size(), 1u);
  // A damaged chunk in transit (422) is sent again.
  WriteFile(src + "/g.bin", RandomBytes(1000, 4));
  server_.fail_chunk_puts_ = 1;
  server_.fail_chunk_status_ = 422;
  server_.fail_chunk_code_ = "chunk_hash_mismatch";
  in.paths = {src + "/g.bin"};
  a_.eng->AddNative(in, {}, "drop");
  Run(20000);
  EXPECT_EQ(Root(a_).size(), 2u);
  // Storage full: the upload pauses with the reason, then goes on once there is room.
  WriteFile(src + "/h.bin", RandomBytes(1000, 5));
  server_.quota_full_ = true;
  in.paths = {src + "/h.bin"};
  a_.eng->AddNative(in, {}, "drop");
  Run(5000);
  bool paused = false;
  for (const TransferView& t : a_.eng->Transfers()) paused = paused || (t.state == TransferState::kPaused && t.error == "quota");
  EXPECT_TRUE(paused);
  server_.quota_full_ = false;
  a_.eng->SyncNow();
  Run(20000);
  EXPECT_EQ(Root(a_).size(), 3u);
}

TEST_F(VaultEngineTest, SourceChangedWhileUploadingStartsOver) {
  Run();
  const std::string src = Temp("src");
  WriteFile(src + "/doc.txt", RandomBytes(kChunkSize + 100, 1));
  VaultEngine::NativeInput in;
  in.paths = {src + "/doc.txt"};
  server_.latency_ms_ = 200;
  a_.eng->AddNative(in, {}, "drop");
  Run(300);  // the upload is under way
  const Bytes changed = RandomBytes(5000, 2);
  WriteFile(src + "/doc.txt", changed);
  fs::last_write_time(veyra::PathFromUtf8(src + "/doc.txt"), fs::file_time_type::clock::now() + std::chrono::hours(1));
  Run(60000);
  EXPECT_TRUE(a_.rec.Has("source_changed"));
  auto items = Root(a_);
  ASSERT_EQ(items.size(), 1u);
  EXPECT_EQ(items[0].size, changed.size());
  const std::string out = Temp("dl");
  a_.eng->Download({items[0].id}, out, false, [](const Failure*, int) {});
  Run(20000);
  EXPECT_EQ(ReadFile(out + "/doc.txt"), changed);
}

TEST_F(VaultEngineTest, DamagedDownloadNeverProducesAFile) {
  Run();
  const std::string src = Temp("src");
  WriteFile(src + "/p.png", RandomBytes(300000, 9));
  VaultEngine::NativeInput in;
  in.paths = {src + "/p.png"};
  a_.eng->AddNative(in, {}, "drop");
  Run(10000);
  Sync(b_);
  auto items = Root(b_);
  ASSERT_EQ(items.size(), 1u);
  server_.corrupt_chunk_gets_ = 1;
  const std::string out = Temp("dl");
  b_.eng->Download({items[0].id}, out, false, [](const Failure*, int) {});
  Run(10000);
  auto ts = b_.eng->Transfers();
  ASSERT_FALSE(ts.empty());
  EXPECT_EQ(ts.back().state, TransferState::kFailed);
  EXPECT_EQ(ts.back().error, "integrity");
  EXPECT_TRUE(fs::is_empty(veyra::PathFromUtf8(out)));
}

TEST_F(VaultEngineTest, ConcurrentRenamesConvergeWithoutDuplicates) {
  Run();
  const ItemView f = Folder(a_, "", "Draft");
  Run();
  Sync(b_);
  server_.offline_ = true;
  a_.eng->Rename(f.id, "From PC", [](const Failure* fl, ItemView) { EXPECT_EQ(fl, nullptr); });
  b_.eng->Rename(f.id, "From Mac", [](const Failure* fl, ItemView) { EXPECT_EQ(fl, nullptr); });
  Run();
  EXPECT_EQ(Root(a_)[0].name, "From PC");  // offline: the change shows at once and waits
  EXPECT_EQ(Root(a_)[0].state, ItemState::kPending);
  server_.offline_ = false;
  Sync(a_);
  Sync(b_);  // B loses the CAS race, rebases, its rename wins (last writer)
  Sync(a_);
  ASSERT_EQ(Root(a_).size(), 1u);
  ASSERT_EQ(Root(b_).size(), 1u);
  EXPECT_EQ(Root(a_)[0].name, "From Mac");
  EXPECT_EQ(Root(b_)[0].name, "From Mac");
  EXPECT_EQ(server_.LiveNodes(), 1u);
  EXPECT_EQ(PendingOps(a_) + PendingOps(b_), 0);
}

TEST_F(VaultEngineTest, SameNameFromTwoDevicesKeepsBoth) {
  Run();
  server_.offline_ = true;
  Folder(a_, "", "Docs");
  Folder(b_, "", "Docs");
  server_.offline_ = false;
  Sync(a_);
  Sync(b_);
  Sync(a_);
  auto ra = Root(a_);
  ASSERT_EQ(ra.size(), 2u);
  std::set<std::string> names{ra[0].name, ra[1].name};
  EXPECT_TRUE(names.count("Docs"));
  EXPECT_TRUE(names.count("Docs (2)"));
  EXPECT_TRUE(b_.rec.Has("renamed"));
}

TEST_F(VaultEngineTest, ConcurrentNoteEditsKeepBoth) {
  Run();
  ItemView note;
  a_.eng->CreateNote("", "Plan", "first", [&](const Failure* f, ItemView v) {
    ASSERT_EQ(f, nullptr);
    note = v;
  });
  Run();
  Sync(b_);
  server_.offline_ = true;
  a_.eng->UpdateNote(note.id, 1, "Plan", "PC text", [](const Failure* f, ItemView) { EXPECT_EQ(f, nullptr); });
  b_.eng->UpdateNote(note.id, 1, "Plan", "Mac text", [](const Failure* f, ItemView) { EXPECT_EQ(f, nullptr); });
  Run();
  server_.offline_ = false;
  Sync(a_);
  Sync(b_);
  Sync(a_);
  auto ra = Root(a_);
  ASSERT_EQ(ra.size(), 2u);
  std::string original_text, copy_name, copy_text;
  for (const ItemView& v : ra) {
    std::string text;
    a_.eng->NoteText(v.id, [&](const Failure*, std::pair<std::string, uint64_t> t) { text = t.first; });
    if (v.id == note.id) {
      original_text = text;
    } else {
      copy_name = v.name;
      copy_text = text;
    }
  }
  EXPECT_EQ(original_text, "PC text");
  EXPECT_EQ(copy_text, "Mac text");
  EXPECT_NE(copy_name.find("conflict from Mac"), std::string::npos) << copy_name;
  EXPECT_TRUE(b_.rec.Has("conflict"));
  // Two edits in a row on one device are not a conflict with itself.
  a_.eng->UpdateNote(note.id, 0, "", "one", [](const Failure*, ItemView) {});
  a_.eng->UpdateNote(note.id, 0, "", "two", [](const Failure*, ItemView) {});
  Run();
  EXPECT_EQ(Root(a_).size(), 2u);
  std::string now_text;
  a_.eng->NoteText(note.id, [&](const Failure*, std::pair<std::string, uint64_t> t) { now_text = t.first; });
  EXPECT_EQ(now_text, "two");
}

TEST_F(VaultEngineTest, TrashRestorePurgeAndMoves) {
  Run();
  const ItemView docs = Folder(a_, "", "Docs");
  const ItemView inner = Folder(a_, docs.id, "Inner");
  Run();
  // A folder never moves into itself.
  a_.eng->Move({docs.id}, inner.id, [](const Failure* f, BulkResult r) {
    ASSERT_EQ(f, nullptr);
    ASSERT_EQ(r.failed.size(), 1u);
    EXPECT_EQ(r.failed[0].second, "cycle");
  });
  a_.eng->Trash({docs.id}, [](const Failure*, BulkResult r) { EXPECT_EQ(r.done, 1); });
  Run();
  EXPECT_TRUE(Root(a_).empty());
  ListQuery tq;
  tq.trash = true;
  uint32_t total = 0;
  ASSERT_EQ(a_.eng->List(tq, &total, nullptr).size(), 1u);
  EXPECT_EQ(a_.eng->Status().trash_count, 1);
  // Restore: back where it was; a new "Docs" meanwhile means "Docs (2)".
  Folder(a_, "", "Docs");
  Run();
  a_.eng->Restore({docs.id}, [](const Failure*, BulkResult r) { EXPECT_EQ(r.renamed.size(), 1u); });
  Run();
  ASSERT_EQ(Root(a_).size(), 2u);
  // Purge: trash, delete forever, gone on both devices with its subtree.
  a_.eng->Trash({docs.id}, [](const Failure*, BulkResult) {});
  Run();
  a_.eng->Purge({docs.id}, [](const Failure*, BulkResult r) { EXPECT_EQ(r.done, 1); });
  Run();
  EXPECT_EQ(server_.Node(docs.id), nullptr);
  EXPECT_EQ(server_.Node(inner.id), nullptr);
  Sync(b_);
  EXPECT_EQ(Root(b_).size(), 1u);
}

TEST_F(VaultEngineTest, OfflineOutboxSurvivesRestart) {
  Run();
  server_.offline_ = true;
  const ItemView f = Folder(a_, "", "Offline");
  ItemView link;
  a_.eng->CreateLink(f.id, "https://example.com/x", "", [&](const Failure* fl, ItemView v) {
    ASSERT_EQ(fl, nullptr);
    link = v;
  });
  a_.eng->SetTags({link.id}, {"Work"}, {}, [](const Failure*, BulkResult) {});
  Run();
  EXPECT_EQ(a_.eng->Status().state, "offline");
  EXPECT_EQ(PendingOps(a_), 3);
  Restart(a_);
  EXPECT_EQ(In(a_, f.id).size(), 1u);  // still shown from the outbox
  server_.offline_ = false;
  Sync(a_, 5000);
  EXPECT_EQ(PendingOps(a_), 0);
  Sync(b_);
  auto items = In(b_, f.id);
  ASSERT_EQ(items.size(), 1u);
  EXPECT_EQ(items[0].link_url, "https://example.com/x");
  EXPECT_EQ(items[0].name, "example.com");
  ASSERT_EQ(items[0].tags.size(), 1u);
  EXPECT_EQ(items[0].tags[0], "Work");
}

TEST_F(VaultEngineTest, CopySharesContentWithoutUpload) {
  Run();
  const std::string src = Temp("src");
  WriteFile(src + "/a.txt", RandomBytes(1000, 8));
  VaultEngine::NativeInput in;
  in.paths = {src + "/a.txt"};
  a_.eng->AddNative(in, {}, "drop");
  Run(10000);
  const ItemView dest = Folder(a_, "", "Copies");
  Run();
  const std::string id = Root(a_)[0].kind == NodeKind::kFile ? Root(a_)[0].id : Root(a_)[1].id;
  const int puts = server_.chunk_puts_;
  a_.eng->Copy({id}, dest.id, [](const Failure* f, BulkResult r) {
    EXPECT_EQ(f, nullptr);
    EXPECT_EQ(r.done, 1);
  });
  Run();
  EXPECT_EQ(server_.chunk_puts_, puts);
  auto copies = In(a_, dest.id);
  ASSERT_EQ(copies.size(), 1u);
  EXPECT_EQ(server_.Node(copies[0].id)->content_id, server_.Node(id)->content_id);
}

TEST_F(VaultEngineTest, StashTextFileLifetimeAndMoveToVault) {
  Run();
  a_.eng->StashAddText("https://example.org/page", [](const Failure* f, StashView v) {
    ASSERT_EQ(f, nullptr);
    EXPECT_EQ(v.kind, StashKind::kLink);
  });
  a_.eng->StashAddText("remember the milk", [](const Failure* f, StashView v) {
    ASSERT_EQ(f, nullptr);
    EXPECT_EQ(v.kind, StashKind::kText);
  });
  const std::string src = Temp("src");
  const Bytes photo = RandomBytes(200000, 21);
  WriteFile(src + "/photo.jpg", photo);
  VaultEngine::NativeInput in;
  in.paths = {src + "/photo.jpg"};
  VaultEngine::Target st;
  st.stash = true;
  a_.eng->AddNative(in, st, "drop");
  Run(10000);
  Sync(b_);
  int64_t now = 0;
  auto items = b_.eng->StashList(&now);
  ASSERT_EQ(items.size(), 3u);
  std::string photo_id;
  for (const StashView& v : items) {
    EXPECT_EQ(v.device.device_name, "PC");
    EXPECT_GT(v.expires_ms, now);
    if (v.kind == StashKind::kImage) photo_id = v.id;
  }
  ASSERT_FALSE(photo_id.empty());
  // Move to Vault: the same content, no second upload, gone from the Stash on both devices.
  const int puts = server_.chunk_puts_;
  b_.eng->StashToVault(photo_id, "", [](const Failure* f, ItemView v) {
    ASSERT_EQ(f, nullptr);
    EXPECT_EQ(v.name, "photo.jpg");
  });
  Run();
  EXPECT_EQ(server_.chunk_puts_, puts);
  auto vault = Root(b_);
  ASSERT_EQ(vault.size(), 1u);
  EXPECT_EQ(vault[0].category, "image");
  Sync(a_);
  EXPECT_EQ(a_.eng->StashList(&now).size(), 2u);
  const std::string out = Temp("dl");
  int started = 0;
  a_.eng->Download({vault[0].id}, out, false, [&](const Failure*, int n) { started = n; });
  EXPECT_EQ(started, 1);
  Run(10000);
  for (const TransferView& t : a_.eng->Transfers()) {
    std::printf("[ vault ] transfer %d state %d error %s saved %s\n", static_cast<int>(t.direction),
                static_cast<int>(t.state), t.error.c_str(), t.saved_path.c_str());
    if (t.direction == TransferDirection::kDown) EXPECT_EQ(t.state, TransferState::kDone) << t.error;
  }
  EXPECT_EQ(ReadFile(out + "/photo.jpg"), photo);
  // Lifetime: shortening applies to every item; the server deletes, clients follow.
  EXPECT_EQ(a_.eng->StashWouldDelete(600), 0);
  env_.RunFor(2 * 3600 * 1000);
  EXPECT_EQ(a_.eng->StashWouldDelete(3600), 2);
  a_.eng->SetStashTtl(3600, [](const Failure* f, uint32_t ttl) {
    EXPECT_EQ(f, nullptr);
    EXPECT_EQ(ttl, 3600u);
  });
  Run();
  EXPECT_TRUE(a_.eng->StashList(&now).empty());  // hidden at once (expired by the server clock)
  server_.ExpireStash();
  Sync(b_);
  EXPECT_TRUE(b_.eng->StashList(&now).empty());
  EXPECT_EQ(b_.eng->StashTtl(), 3600u);
}

TEST_F(VaultEngineTest, RollbackAndIntegrityWarnings) {
  Run();
  const ItemView f = Folder(a_, "", "A");
  Folder(a_, "", "B");
  Run();
  // A tampered meta: the item is hidden and counted, never shown.
  server_.nodes_[f.id].n.meta[40] ^= 1;
  server_.nodes_[f.id].n.seq = ++server_.vault_seq_;
  Sync(b_);
  auto rb = Root(b_);
  ASSERT_EQ(rb.size(), 1u);
  EXPECT_EQ(rb[0].name, "B");
  EXPECT_EQ(b_.eng->Status().integrity_errors, 1);
  // The server went back in time (restored backup): warning.
  server_.vault_seq_ -= 2;
  Sync(b_);
  EXPECT_TRUE(b_.eng->Status().rollback_warning);
}

TEST_F(VaultEngineTest, RotationHookResealsKeyringAndOldMetasStayReadable) {
  Run();
  const ItemView f = Folder(a_, "", "Before rotation");
  Run();
  const Bytes old_ark = (*arks_)[1];
  const Bytes new_ark = NewKey();
  (*arks_)[2] = new_ark;
  bool ok = false;
  a_.eng->rotation_hook()->OnArkRotated(old_ark, 1, new_ark, 2, [&](bool r) { ok = r; });
  Run();
  EXPECT_TRUE(ok);
  EXPECT_EQ(KeyringEpoch(server_.keyring_.envelope).value_or(0), 2u);
  // Idempotent: a second call writes nothing.
  const uint64_t version = server_.keyring_.version;
  a_.eng->rotation_hook()->OnArkRotated(old_ark, 1, new_ark, 2, [&](bool r) { ok = r; });
  Run();
  EXPECT_TRUE(ok);
  EXPECT_EQ(server_.keyring_.version, version);
  // Both devices move to epoch 2; old metas (generation 1) stay readable, new ones use generation 2.
  for (Device* d : {&a_, &b_}) {
    d->acct->info_.epoch = 2;
    d->acct->Notify();
  }
  Sync(a_);
  Folder(a_, "", "After rotation");
  Run();
  Sync(b_);
  EXPECT_EQ(Root(b_).size(), 2u);
  EXPECT_EQ(b_.eng->Diag().keyring_gen, 2u);
  EXPECT_EQ(server_.nodes_[f.id].n.meta_gen, 1u);
}

TEST_F(VaultEngineTest, ServerWithoutVaultIsUnavailable) {
  server_.vault_enabled_ = false;
  Run();
  EXPECT_EQ(a_.eng->Status().state, "unavailable");
}

TEST_F(VaultEngineTest, SignOutWipesLocalData) {
  Run();
  Folder(a_, "", "Mine");
  Run();
  a_.acct->info_.signed_in = false;
  a_.acct->info_.account_id.clear();
  a_.acct->Notify();
  Run();
  EXPECT_EQ(a_.eng->Status().state, "signed_out");
  EXPECT_TRUE(Root(a_).empty());
  EXPECT_EQ(server_.LiveNodes(), 1u);  // the server keeps the Vault
}

TEST_F(VaultEngineTest, SyncKeysLockedIsNotASignOut) {
  Run();
  Folder(a_, "", "Mine");
  Run();
  // Sync can't read its keys from the OS keystore (signed_in false, keys_locked): nothing is wiped.
  a_.acct->info_.signed_in = false;
  a_.acct->info_.keys_locked = true;
  a_.acct->Notify();
  Run();
  EXPECT_EQ(a_.eng->Status().state, "error");
  EXPECT_EQ(Root(a_).size(), 1u);
  // The keys can be read again: the Vault carries on with its local data.
  a_.acct->info_.signed_in = true;
  a_.acct->info_.keys_locked = false;
  a_.acct->Notify();
  Run();
  EXPECT_EQ(a_.eng->Status().state, "ready");
  EXPECT_EQ(Root(a_).size(), 1u);
}

TEST_F(VaultEngineTest, CacheStaysUnderItsLimit) {
  Run();
  const std::string src = Temp("src");
  const Bytes data = RandomBytes(3 * kChunkSize, 5);
  WriteFile(src + "/v.webm", data);
  VaultEngine::NativeInput in;
  in.paths = {src + "/v.webm"};
  a_.eng->AddNative(in, {}, "drop");
  Run(20000);
  Sync(b_);
  b_.eng->SetCacheLimit(kChunkStride + 100);  // room for one chunk
  auto items = Root(b_);
  ASSERT_EQ(items.size(), 1u);
  ContentRef c;
  std::string type, name;
  ASSERT_TRUE(b_.eng->ResolveViewerPath(items[0].file_url.substr(19), &c, &type, &name));
  for (uint32_t i = 0; i < 3; ++i) b_.eng->ReadChunk(c, i, [](const TransferError&, std::shared_ptr<const Bytes>) {});
  Run();
  EXPECT_LE(b_.eng->CacheBytes(), kChunkStride + 100);
  EXPECT_GT(b_.eng->CacheBytes(), 0u);
}

TEST_F(VaultEngineTest, SliceUploadAndThumbnail) {
  Run();
  std::string tid;
  Failure f;
  const Bytes data = RandomBytes(1500000, 13);
  VaultEngine::Target t;
  ASSERT_TRUE(a_.eng->UploadBegin(t, "clip.png", data.size(), "image/png", 0, &tid, &f));
  for (size_t off = 0; off < data.size(); off += 1 << 20) {
    const size_t n = std::min<size_t>(1 << 20, data.size() - off);
    ASSERT_TRUE(a_.eng->UploadChunk(tid, off, Bytes(data.begin() + off, data.begin() + off + n), &f));
  }
  EXPECT_FALSE(a_.eng->UploadChunk(tid, 5, {1, 2}, &f));  // wrong offset
  ASSERT_TRUE(a_.eng->UploadEnd(tid, &f));
  Run(10000);
  auto items = Root(a_);
  ASSERT_EQ(items.size(), 1u);
  EXPECT_EQ(items[0].size, data.size());
  a_.eng->SetThumbnail(items[0].id, items[0].version, RandomBytes(2000, 1), 100, 80, false,
                       [](const Failure* fl) { EXPECT_EQ(fl, nullptr); });
  Run(10000);
  Sync(b_);
  auto on_b = Root(b_);
  ASSERT_EQ(on_b.size(), 1u);
  EXPECT_FALSE(on_b[0].thumb_url.empty());
  const std::string out = Temp("dl");
  b_.eng->Download({on_b[0].id}, out, false, [](const Failure*, int) {});
  Run(10000);
  EXPECT_EQ(ReadFile(out + "/clip.png"), data);
}

TEST_F(VaultEngineTest, FolderDropCreatesTreeAndSkipsSystemFiles) {
  Run();
  const std::string src = Temp("src");
  fs::create_directories(veyra::PathFromUtf8(src + "/Album/Day 1"));
  WriteFile(src + "/Album/a.jpg", RandomBytes(100, 1));
  WriteFile(src + "/Album/Day 1/b.jpg", RandomBytes(100, 2));
  WriteFile(src + "/Album/Thumbs.db", RandomBytes(10, 3));
  VaultEngine::NativeInput in;
  in.paths = {src + "/Album"};
  a_.eng->AddNative(in, {}, "drop");
  Run(20000);
  auto root = Root(a_);
  ASSERT_EQ(root.size(), 1u);
  EXPECT_EQ(root[0].name, "Album");
  auto album = In(a_, root[0].id);
  ASSERT_EQ(album.size(), 2u);  // "Day 1" and a.jpg (Thumbs.db skipped)
  EXPECT_EQ(album[0].name, "Day 1");
  EXPECT_EQ(In(a_, album[0].id).size(), 1u);
  EXPECT_EQ(PendingOps(a_), 0);
}
