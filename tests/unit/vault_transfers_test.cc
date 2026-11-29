// Covers: VLT-004, VLT-005, VLT-024, VLT-025: the transfer state machines (app/features/vault/core/transfers.h)
// against the fake server: content-only uploads at the edge sizes, kill + resume at every request count (each run
// restarts the manager from index.db and must finish with exactly the original bytes and one committed content),
// spool uploads (bridge slices), downloads verified chunk by chunk and by the whole-file hash, never leaving a file
// under its real name when anything is wrong, and Mark-of-the-Web / free names on Windows.

#include "app/features/vault/core/transfers.h"

#include <filesystem>
#include <fstream>
#include <random>

#include "app/features/vault/core/chunk_layout.h"
#include "app/features/vault/core/local_file_io.h"
#include "app/features/vault/core/vault_crypto.h"
#include "app/features/vault/core/vault_store.h"
#include "app/services/crypto/crypto.h"
#include "app/services/util/utf8_path.h"
#include "tests/gtest/include/gtest/gtest.h"
#include "tests/unit/vault_fake_server.h"

using namespace veyra::vault;
using namespace vault_test;
namespace fs = std::filesystem;

namespace {

std::string TempDir() {
  static std::mt19937_64 rng(std::random_device{}());
  const fs::path p = fs::temp_directory_path() / ("veyra_vault_tx_" + std::to_string(rng()));
  fs::create_directories(p);
  return veyra::PathToUtf8(p);
}

Bytes Random(size_t n, uint32_t seed) {
  std::mt19937 rng(seed);
  Bytes b(n);
  for (auto& c : b) c = static_cast<uint8_t>(rng());
  return b;
}

void Write(const std::string& path, const Bytes& data) {
  std::ofstream f(veyra::PathFromUtf8(path), std::ios::binary);
  f.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
}

Bytes Read(const std::string& path) {
  std::ifstream f(veyra::PathFromUtf8(path), std::ios::binary);
  return Bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

struct Delegate : TransferManager::Delegate {
  std::vector<ContentRef> committed;
  std::vector<TransferView> views;
  void OnTransferChanged(const TransferView& v) override { views.push_back(v); }
  void OnUploadCommitted(const std::string&, const ContentRef& c, const CommitResult&) override {
    committed.push_back(c);
  }
  bool BuildAttach(const std::string&, const ContentRef&, NodeOp*, CreateStashItem*) override { return false; }
};

class VaultTransfersTest : public ::testing::Test {
 protected:
  void SetUp() override {
    veyra::crypto::Init();
    dir_ = TempDir();
    store_ = VaultStore::Open(dir_ + "/index.db");
    account_ = std::make_unique<FakeAccount>("dev", "PC");
    api_ = std::make_unique<VaultApi>(&server_, account_.get());
    Make();
  }
  void TearDown() override {
    tm_.reset();
    api_.reset();
    store_.reset();
    std::error_code ec;
    fs::remove_all(veyra::PathFromUtf8(dir_), ec);
  }
  void Make() {
    tm_ = std::make_unique<TransferManager>(&env_, api_.get(), &io_, store_.get(), &delegate_, dir_ + "/spool",
                                            dir_ + "/cache");
    tm_->Resume();
  }
  ContentRef UploadAndWait(const std::string& path, uint64_t size) {
    UploadSource s;
    s.path = path;
    s.size = size;
    s.mtime_ms = io_.Stat(path).mtime_ms;
    s.name = "f.bin";
    s.mime = "application/octet-stream";
    tm_->Upload(s, {});
    env_.RunFor(60000);
    EXPECT_FALSE(delegate_.committed.empty());
    return delegate_.committed.empty() ? ContentRef{} : delegate_.committed.back();
  }
  TransferState DownloadTo(const ContentRef& c, const std::string& dir, const std::string& name) {
    const std::string id = tm_->Download(c, dir, name, "");
    env_.RunFor(60000);
    for (const TransferView& v : tm_->List()) {
      if (v.id == id) return v.state;
    }
    return TransferState::kQueued;
  }

  FakeEnv env_;
  FakeVaultServer server_{&env_};
  LocalFileIo io_;
  std::string dir_;
  std::unique_ptr<VaultStore> store_;
  std::unique_ptr<FakeAccount> account_;
  std::unique_ptr<VaultApi> api_;
  Delegate delegate_;
  std::unique_ptr<TransferManager> tm_;
};

}  // namespace

TEST_F(VaultTransfersTest, EdgeSizesRoundTrip) {
  for (uint64_t size : {0ull, 1ull, 65536ull, static_cast<uint64_t>(kChunkSize), kChunkSize + 1ull}) {
    const std::string path = dir_ + "/in_" + std::to_string(size);
    const Bytes data = Random(static_cast<size_t>(size), static_cast<uint32_t>(size + 1));
    Write(path, data);
    delegate_.committed.clear();
    const ContentRef c = UploadAndWait(path, size);
    EXPECT_EQ(c.plain_size, size);
    EXPECT_EQ(c.cipher_size, CipherSize(size));
    EXPECT_EQ(c.content_hash, veyra::sync::Blake2b(data, {}, 32));
    const std::string out = dir_ + "/out_" + std::to_string(size);
    ASSERT_EQ(DownloadTo(c, out, "f.bin"), TransferState::kDone) << size;
    EXPECT_EQ(Read(out + "/f.bin"), data) << size;
  }
  EXPECT_TRUE(store_->Transfers().empty());  // finished uploads leave no record
}

TEST_F(VaultTransfersTest, KillAndResumeAtEveryStep) {
  const Bytes data = Random(2 * kChunkSize + 77, 99);
  const std::string path = dir_ + "/src.bin";
  Write(path, data);
  for (int cut = 1; cut <= 6; ++cut) {
    delegate_.committed.clear();
    const size_t before = server_.CommittedContents();
    server_.offline_after_ = server_.requests_ + cut;
    UploadSource s;
    s.path = path;
    s.size = data.size();
    s.mtime_ms = io_.Stat(path).mtime_ms;
    s.name = "src.bin";
    tm_->Upload(s, {});
    env_.RunFor(3000);
    // "Kill": the manager goes away without finishing; a new one resumes from index.db.
    tm_.reset();
    server_.offline_after_ = -1;
    Make();
    env_.RunFor(120000);
    ASSERT_EQ(delegate_.committed.size(), 1u) << "cut " << cut;
    EXPECT_EQ(server_.CommittedContents(), before + 1) << "cut " << cut;
    const std::string out = dir_ + "/out" + std::to_string(cut);
    ASSERT_EQ(DownloadTo(delegate_.committed[0], out, "src.bin"), TransferState::kDone);
    EXPECT_EQ(Read(out + "/src.bin"), data);
  }
}

TEST_F(VaultTransfersTest, RefusedLocalKeyKeepsUnfinishedUploads) {
  const Bytes data = Random(2 * kChunkSize + 5, 41);
  const std::string path = dir_ + "/src.bin";
  Write(path, data);
  server_.offline_after_ = server_.requests_ + 2;
  UploadSource s;
  s.path = path;
  s.size = data.size();
  s.mtime_ms = io_.Stat(path).mtime_ms;
  s.name = "src.bin";
  tm_->Upload(s, {});
  env_.RunFor(3000);
  tm_.reset();
  ASSERT_EQ(store_->Transfers().size(), 1u);
  auto key = env_.KeyRead(kLocalKeyName);
  ASSERT_TRUE(key.ok());
  // Restart while the OS keystore refuses vault.local: the record stays, no new local key replaces the old one.
  env_.keystore_locked = true;
  server_.offline_after_ = -1;
  Make();
  env_.RunFor(5000);
  EXPECT_EQ(store_->Transfers().size(), 1u);
  EXPECT_TRUE(delegate_.committed.empty());
  env_.keystore_locked = false;
  EXPECT_EQ(env_.KeyRead(kLocalKeyName).value, key.value);
  // Readable again at the next start: the upload resumes and finishes.
  tm_.reset();
  Make();
  env_.RunFor(120000);
  ASSERT_EQ(delegate_.committed.size(), 1u);
  const std::string out = dir_ + "/out-refused";
  ASSERT_EQ(DownloadTo(delegate_.committed[0], out, "src.bin"), TransferState::kDone);
  EXPECT_EQ(Read(out + "/src.bin"), data);
}

TEST_F(VaultTransfersTest, LostCommitAnswerIsSafe) {
  const Bytes data = Random(1000, 5);
  Write(dir_ + "/a", data);
  UploadSource s;
  s.path = dir_ + "/a";
  s.size = data.size();
  s.mtime_ms = io_.Stat(s.path).mtime_ms;
  s.name = "a";
  tm_->Upload(s, {});
  env_.RunFor(5);  // create
  server_.drop_answers_ = 1;  // the chunk arrives, its answer is lost: resent, the server says "replayed"
  env_.RunFor(60000);
  ASSERT_EQ(delegate_.committed.size(), 1u);
  EXPECT_EQ(server_.CommittedContents(), 1u);
}

TEST_F(VaultTransfersTest, SpoolUploadKeepsNoPlaintext) {
  const Bytes data = Random(kChunkSize + 3000, 7);
  UploadSource s;
  s.size = data.size();
  s.name = "pasted.png";
  s.mime = "image/png";
  const std::string id = tm_->BeginSpool(s, {});
  for (size_t off = 0; off < data.size(); off += 1 << 20) {
    const size_t n = std::min<size_t>(1 << 20, data.size() - off);
    ASSERT_TRUE(tm_->AppendSpool(id, off, Bytes(data.begin() + off, data.begin() + off + n)));
  }
  EXPECT_FALSE(tm_->EndSpool("nope"));
  ASSERT_TRUE(tm_->EndSpool(id));
  // Only ciphertext on disk: no 64-byte run of the plaintext appears in the spool files.
  for (const auto& e : fs::recursive_directory_iterator(veyra::PathFromUtf8(dir_ + "/spool"))) {
    if (!e.is_regular_file()) continue;
    const Bytes f = Read(veyra::PathToUtf8(e.path()));
    EXPECT_EQ(std::search(f.begin(), f.end(), data.begin() + 1000, data.begin() + 1064), f.end());
  }
  env_.RunFor(60000);
  ASSERT_EQ(delegate_.committed.size(), 1u);
  EXPECT_EQ(tm_->SpoolFilesForTesting(), 0u);  // removed after the commit
  const std::string out = dir_ + "/out";
  ASSERT_EQ(DownloadTo(delegate_.committed[0], out, "pasted.png"), TransferState::kDone);
  EXPECT_EQ(Read(out + "/pasted.png"), data);
}

TEST_F(VaultTransfersTest, VerificationFailuresNeverLeaveAFile) {
  const Bytes data = Random(kChunkSize + 10, 3);
  Write(dir_ + "/x", data);
  const ContentRef good = UploadAndWait(dir_ + "/x", data.size());
  const std::string out = dir_ + "/dl";
  fs::create_directories(veyra::PathFromUtf8(out));
  // Wrong whole-file hash (a client bug in the meta): refused.
  ContentRef bad_hash = good;
  bad_hash.content_hash[0] ^= 1;
  EXPECT_EQ(DownloadTo(bad_hash, out, "x"), TransferState::kFailed);
  // Wrong manifest.
  ContentRef bad_manifest = good;
  bad_manifest.manifest_hash[3] ^= 1;
  EXPECT_EQ(DownloadTo(bad_manifest, out, "x"), TransferState::kFailed);
  // Wrong key: AEAD fails.
  ContentRef bad_key = good;
  bad_key.file_key = NewKey();
  EXPECT_EQ(DownloadTo(bad_key, out, "x"), TransferState::kFailed);
  // Bytes changed in transit (header checksum mismatch); not from the local cache.
  tm_->ClearCache();
  server_.corrupt_chunk_gets_ = 1;
  EXPECT_EQ(DownloadTo(good, out, "x"), TransferState::kFailed);
  EXPECT_TRUE(fs::is_empty(veyra::PathFromUtf8(out)));
  // Then a good one, twice: free names, never overwritten.
  EXPECT_EQ(DownloadTo(good, out, "x"), TransferState::kDone);
  EXPECT_EQ(DownloadTo(good, out, "x"), TransferState::kDone);
  EXPECT_EQ(Read(out + "/x"), data);
  EXPECT_EQ(Read(out + "/x (1)"), data);
#if defined(_WIN32)
  // Mark-of-the-Web: Internet zone, no URL.
  std::ifstream zone(veyra::PathFromUtf8(out + "/x:Zone.Identifier"));
  std::string text((std::istreambuf_iterator<char>(zone)), std::istreambuf_iterator<char>());
  EXPECT_NE(text.find("ZoneId=3"), std::string::npos);
#endif
}

TEST_F(VaultTransfersTest, CancelAbortsOnTheServer) {
  const Bytes data = Random(3 * kChunkSize, 1);
  Write(dir_ + "/c", data);
  UploadSource s;
  s.path = dir_ + "/c";
  s.size = data.size();
  s.mtime_ms = io_.Stat(s.path).mtime_ms;
  s.name = "c";
  server_.latency_ms_ = 100;
  const std::string id = tm_->Upload(s, {});
  env_.RunFor(150);
  tm_->Cancel(id);
  env_.RunFor(10000);
  EXPECT_TRUE(delegate_.committed.empty());
  EXPECT_EQ(server_.CommittedContents(), 0u);
  EXPECT_TRUE(store_->Transfers().empty());
  bool aborted = false;
  for (const auto& [cid, c] : server_.contents_) aborted = aborted || c.aborted;
  EXPECT_TRUE(aborted);
}
