// Covers: UPD-002 (package signature bound to hash, size, platform and
// version), UPD-004 (complete-folder marker), SEC-008 (no path escapes when
// unpacking).

#include "app/services/update/package.h"
#include "app/services/update/setup_payload.h"
#include "app/services/update/sha256.h"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>

#include "miniz.h"
#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra::update;
namespace fs = std::filesystem;

namespace {

fs::path TempDir(const char* name) {
  const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
  fs::path p = fs::temp_directory_path() / (std::string("veyra_update_") + name + "_" +
                                            std::to_string(stamp));
  fs::create_directories(p);
  return p;
}

void WriteText(const fs::path& p, const std::string& text) {
  fs::create_directories(p.parent_path());
  ASSERT_TRUE(WriteFileAtomically(Utf8Path(p), text));
}

// A zip with arbitrary (possibly malicious) entry names.
void MakeRawZip(const fs::path& zip_path, const std::vector<std::string>& names) {
  mz_zip_archive zip;
  std::memset(&zip, 0, sizeof(zip));
  ASSERT_TRUE(mz_zip_writer_init_file(&zip, Utf8Path(zip_path).c_str(), 0));
  for (const std::string& n : names) {
    ASSERT_TRUE(mz_zip_writer_add_mem(&zip, n.c_str(), "x", 1, MZ_DEFAULT_LEVEL)) << n;
  }
  ASSERT_TRUE(mz_zip_writer_finalize_archive(&zip));
  mz_zip_writer_end(&zip);
}

SecretSeed Seed() {
  SecretSeed s;
  s.fill(7);
  return s;
}

}  // namespace

TEST(UpdatePackage, SafeArchivePaths) {
  for (const char* ok : {"veyra.exe", "locales/en-US.pak", "resources/ui/assets/index-abc.js",
                         "a b/c-d_e.f"}) {
    EXPECT_TRUE(IsSafeArchivePath(ok)) << ok;
  }
  for (const char* bad : {"", "/etc/passwd", "../x", "a/../../x", "a/./b", "a//b", "a/",
                          "C:/Windows/x", "C:x", "a\\b", "..", ".", "a/..", "con.", "x ", "a\x01",
                          "a|b", "a?b", "\xc3\xa9"}) {
    EXPECT_FALSE(IsSafeArchivePath(bad)) << bad;
  }
  EXPECT_FALSE(IsSafeArchivePath(std::string(241, 'a')));
}

TEST(UpdatePackage, CreateUnpackRoundTripIsReproducible) {
  const fs::path dir = TempDir("roundtrip");
  // The files IsCompleteVersionDir requires on this platform.
#if defined(_WIN32)
  WriteText(dir / "src/veyra.exe", "exe");
  WriteText(dir / "src/veyra.dll", std::string(200000, 'd'));
#else
  WriteText(dir / "src/Veyra.app/Contents/MacOS/Veyra", "exe");
  WriteText(dir / "src/Veyra.app/Contents/Frameworks/lib.dylib", std::string(200000, 'd'));
#endif
  WriteText(dir / "src/locales/en-US.pak", "pak");
  std::string error;
  ASSERT_TRUE(CreatePackage(Utf8Path(dir / "src"), Utf8Path(dir / "a.zip"), &error)) << error;
  ASSERT_TRUE(CreatePackage(Utf8Path(dir / "src"), Utf8Path(dir / "b.zip"), &error)) << error;
  Sha256Digest a, b;
  uint64_t size = 0;
  ASSERT_TRUE(Sha256File(Utf8Path(dir / "a.zip"), &a, &size));
  ASSERT_TRUE(Sha256File(Utf8Path(dir / "b.zip"), &b));
  EXPECT_EQ(a, b);  // Same input, same bytes (fixed timestamps, sorted).
  EXPECT_LT(size, 200000u);  // Deflated.

  const UnpackResult r = UnpackPackage(Utf8Path(dir / "a.zip"), Utf8Path(dir / "out"));
  ASSERT_TRUE(r.ok) << r.error;
  EXPECT_EQ(r.files, 3u);
  std::string text;
  ASSERT_TRUE(ReadSmallFile(Utf8Path(dir / "out/locales/en-US.pak"), &text));
  EXPECT_EQ(text, "pak");
  EXPECT_FALSE(IsCompleteVersionDir(Utf8Path(dir / "out"), "0.2.0"));
  ASSERT_TRUE(WriteCompleteMarker(Utf8Path(dir / "out"), "0.2.0"));
  EXPECT_TRUE(IsCompleteVersionDir(Utf8Path(dir / "out"), "0.2.0"));
  EXPECT_FALSE(IsCompleteVersionDir(Utf8Path(dir / "out"), "0.3.0"));
  // Never unpacks over an existing folder.
  EXPECT_FALSE(UnpackPackage(Utf8Path(dir / "a.zip"), Utf8Path(dir / "out")).ok);
  fs::remove_all(dir);
}

TEST(UpdatePackage, RejectsZipSlipAndGarbage) {
  const fs::path dir = TempDir("slip");
  for (const std::string& evil : {std::string("../evil.txt"), std::string("a/../../evil.txt"),
                                  std::string("C:/evil.txt"),
                                  std::string("a\\..\\..\\evil.txt")}) {
    MakeRawZip(dir / "evil.zip", {"ok.txt", evil});
    const UnpackResult r = UnpackPackage(Utf8Path(dir / "evil.zip"), Utf8Path(dir / "out"));
    EXPECT_FALSE(r.ok) << evil;
    EXPECT_FALSE(fs::exists(dir / "out")) << evil;  // Cleaned up.
    EXPECT_FALSE(fs::exists(dir / "evil.txt")) << evil;
    EXPECT_FALSE(fs::exists(dir.parent_path() / "evil.txt")) << evil;
  }
  WriteText(dir / "garbage.zip", "PK\x03\x04 not really a zip");
  EXPECT_FALSE(UnpackPackage(Utf8Path(dir / "garbage.zip"), Utf8Path(dir / "out")).ok);
  EXPECT_FALSE(UnpackPackage(Utf8Path(dir / "missing.zip"), Utf8Path(dir / "out")).ok);
  fs::remove_all(dir);
}

TEST(UpdatePackage, UnpacksAtOffset) {
  // The installer's payload is a zip appended to the launcher executable.
  const fs::path dir = TempDir("offset");
  WriteText(dir / "src/veyra.exe", "exe");
  std::string error;
  ASSERT_TRUE(CreatePackage(Utf8Path(dir / "src"), Utf8Path(dir / "p.zip"), &error));
  std::string zip;
  ASSERT_TRUE(ReadSmallFile(Utf8Path(dir / "p.zip"), &zip));
  const std::string prefix(1000, 'M');
  WriteText(dir / "setup.exe", prefix + zip + "TRAILER");
  const UnpackResult r = UnpackPackage(Utf8Path(dir / "setup.exe"), Utf8Path(dir / "out"),
                                       prefix.size(), zip.size());
  ASSERT_TRUE(r.ok) << r.error;
  EXPECT_TRUE(fs::exists(dir / "out/veyra.exe"));
  fs::remove_all(dir);
}

TEST(UpdatePackage, SetupTrailerRoundTrip) {
  SetupTrailer t;
  t.payload_offset = 1000;
  t.payload_size = 5000;
  t.version = "0.2.0";
  t.platform = "windows-x64";
  t.sha256 = std::string(64, 'e');
  t.signature.fill(9);
  const std::string tail = SerializeTrailer(t);
  ASSERT_EQ(tail.size(), kTrailerSize);
  const auto p = ParseTrailer(tail, 1000 + 5000 + kTrailerSize);
  ASSERT_TRUE(p.has_value());
  EXPECT_EQ(p->payload_offset, 1000u);
  EXPECT_EQ(p->payload_size, 5000u);
  EXPECT_EQ(p->version, "0.2.0");
  EXPECT_EQ(p->platform, "windows-x64");
  EXPECT_EQ(p->sha256, t.sha256);
  EXPECT_EQ(p->signature, t.signature);
  // Sizes that do not add up, a plain launcher (no magic), bad version.
  EXPECT_FALSE(ParseTrailer(tail, 1000 + 5000 + kTrailerSize + 1));
  EXPECT_FALSE(ParseTrailer(std::string(kTrailerSize, 'M'), 100000));
  t.version = "../x";
  EXPECT_FALSE(ParseTrailer(SerializeTrailer(t), 1000 + 5000 + kTrailerSize));
}

TEST(UpdatePackage, SignatureBindsEveryField) {
  const std::vector<PublicKey> keys{Ed25519PublicKey(Seed())};
  const std::string sha(64, 'b');
  const Signature sig = SignPackage(Seed(), "windows-x64", "0.2.0", 1000, sha);
  EXPECT_TRUE(VerifyPackageSignature(keys, "windows-x64", "0.2.0", 1000, sha, sig));
  EXPECT_FALSE(VerifyPackageSignature(keys, "macos-arm64", "0.2.0", 1000, sha, sig));
  EXPECT_FALSE(VerifyPackageSignature(keys, "windows-x64", "0.3.0", 1000, sha, sig));
  EXPECT_FALSE(VerifyPackageSignature(keys, "windows-x64", "0.2.0", 1001, sha, sig));
  EXPECT_FALSE(VerifyPackageSignature(keys, "windows-x64", "0.2.0", 1000, std::string(64, 'c'), sig));
  EXPECT_FALSE(VerifyPackageSignature({}, "windows-x64", "0.2.0", 1000, sha, sig));
}
