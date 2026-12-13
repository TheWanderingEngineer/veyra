// Covers: PRIV-004 (certificate safety data from Veyra's own feed, security audit S8;
// docs/adr/0016-certificate-data-via-own-feed.md): CRX3 verification against the pinned
// component keys, RSA key parsing, the index format, component versions, safe ZIP entry
// names, the installed-version scan and Chromium's --component-updater value.
//
// Fixtures (tests/fixtures/certdata/): Google's genuine component files as Chromium 158
// downloads them, fetched 2026-12-13 from clients2.google.com/service/update2/crx
// (redirected to dl.google.com): CRLSet 10990 (hfnkpimlhhgieaddgfemjhofmfblmnib) and
// PKI Metadata 1863 (efniojlnjndmcbiieegkicadnoecjjef), unchanged.

#include "app/features/certdata/core/certdata.h"
#include "app/features/certdata/core/crx3.h"
#include "app/features/certdata/core/install.h"
#include "app/features/certdata/core/rsa_verify.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

#include "app/services/update/sha256.h"
#include "app/services/util/utf8_path.h"
#include "miniz.h"
#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra::certdata;
namespace fs = std::filesystem;

namespace {

std::string ReadFixture(const char* name) {
  std::ifstream f(veyra::PathFromUtf8(std::string(VEYRA_CERTDATA_FIXTURES) + "/" + name),
                  std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

const char kCrlSetFile[] = "hfnkpimlhhgieaddgfemjhofmfblmnib_10990.crx3";
const char kPkiFile[] = "efniojlnjndmcbiieegkicadnoecjjef_1863.crx3";

const ComponentSpec& Crl() { return *FindComponent("hfnkpimlhhgieaddgfemjhofmfblmnib"); }
const ComponentSpec& Pki() { return *FindComponent("efniojlnjndmcbiieegkicadnoecjjef"); }

// The SubjectPublicKeyInfo of the component key inside a fixture's header.
std::string ComponentSpki(const std::string& crx, const KeyHash& hash) {
  // Every RSA SPKI starts with SEQUENCE(0x30 0x82 ...) SEQUENCE(0x30 0x0d) OID rsaEncryption.
  const std::string marker("\x30\x0d\x06\x09\x2a\x86\x48\x86\xf7\x0d\x01\x01\x01", 13);
  for (size_t at = crx.find(marker); at != std::string::npos; at = crx.find(marker, at + 1)) {
    if (at < 4) continue;
    const size_t start = at - 4;
    const size_t len = 4 + ((static_cast<uint8_t>(crx[start + 2]) << 8) | static_cast<uint8_t>(crx[start + 3]));
    const std::string spki = crx.substr(start, len);
    const auto h = veyra::update::Sha256Of(spki);
    if (std::equal(h.begin(), h.end(), hash.begin())) return spki;
  }
  return {};
}

std::string Index(const std::string& components) {
  return "{\"format\": 1, \"generated\": \"2026-12-13T22:00:00Z\", \"components\": [" + components +
         "]}";
}

const char kGoodEntry[] =
    "{\"id\": \"hfnkpimlhhgieaddgfemjhofmfblmnib\", \"version\": \"10990\", "
    "\"file\": \"hfnkpimlhhgieaddgfemjhofmfblmnib_10990.crx3\", \"size\": 38598, "
    "\"sha256\": \"6407c2439a07258544a3f19e812f065b1b040f161c91b9591918eaeb2d5de15f\"}";

}  // namespace

TEST(CertData, ComponentIdsMatchTheirPinnedKeys) {
  ASSERT_EQ(Components().size(), 2u);
  for (const ComponentSpec& c : Components()) {
    EXPECT_EQ(CrxIdFromKeyHash(c.key_hash), c.id) << c.name;
  }
  EXPECT_STREQ(Crl().dir, "CertificateRevocation");
  EXPECT_STREQ(Crl().required_file, "crl-set");
  EXPECT_STREQ(Pki().dir, "PKIMetadata");
  EXPECT_EQ(FindComponent("ggkkehgbnfjpeggfpleeakpidbkibbmn"), nullptr);
}

TEST(CertData, GenuineComponentFilesVerify) {
  const std::string crl = ReadFixture(kCrlSetFile);
  ASSERT_EQ(crl.size(), 38598u);
  CrxCheck r = VerifyCrx3(crl, Crl().key_hash);
  EXPECT_TRUE(r.ok) << r.error;
  EXPECT_EQ(r.archive.substr(0, 4), std::string("PK\x03\x04", 4));
  EXPECT_EQ(r.archive.size(), 37277u);

  const std::string pki = ReadFixture(kPkiFile);  // RSA-4096 component key.
  ASSERT_EQ(pki.size(), 451990u);
  r = VerifyCrx3(pki, Pki().key_hash);
  EXPECT_TRUE(r.ok) << r.error;
  EXPECT_EQ(r.archive.size(), 450157u);
}

TEST(CertData, FileOfAnotherComponentIsRefused) {
  const CrxCheck r = VerifyCrx3(ReadFixture(kCrlSetFile), Pki().key_hash);
  EXPECT_FALSE(r.ok);
  EXPECT_EQ(r.error, "signed for another component");
  EXPECT_FALSE(VerifyCrx3(ReadFixture(kPkiFile), Crl().key_hash).ok);
}

TEST(CertData, AnyChangedByteIsRefused) {
  const std::string crl = ReadFixture(kCrlSetFile);
  ASSERT_TRUE(VerifyCrx3(crl, Crl().key_hash).ok);
  // Archive bytes (end, middle, start), the signed component ID, a byte of the component key's
  // signature (it follows the key's SubjectPublicKeyInfo), the magic, version and header size. The
  // publisher proofs Google adds are not part of the check: changing them changes nothing installed.
  const std::string spki = ComponentSpki(crl, Crl().key_hash);
  const size_t key_at = crl.find(spki);
  const size_t id_at = crl.find(std::string(reinterpret_cast<const char*>(Crl().key_hash.data()), 16));
  ASSERT_NE(key_at, std::string::npos);
  ASSERT_NE(id_at, std::string::npos);
  for (size_t at : {crl.size() - 1, crl.size() - 20000, crl.size() - 37277, id_at + 3,
                    key_at + spki.size() + 20, size_t{0}, size_t{4}, size_t{8}}) {
    std::string bad = crl;
    bad[at] = static_cast<char>(bad[at] ^ 0x01);
    EXPECT_FALSE(VerifyCrx3(bad, Crl().key_hash).ok) << "byte " << at;
  }
  // Appended or cut bytes.
  EXPECT_FALSE(VerifyCrx3(crl + "x", Crl().key_hash).ok);
  EXPECT_FALSE(VerifyCrx3(crl.substr(0, crl.size() - 1), Crl().key_hash).ok);
}

TEST(CertData, MalformedFilesFailCleanly) {
  const std::string crl = ReadFixture(kCrlSetFile);
  EXPECT_FALSE(VerifyCrx3("", Crl().key_hash).ok);
  EXPECT_FALSE(VerifyCrx3("Cr24", Crl().key_hash).ok);
  EXPECT_EQ(VerifyCrx3(std::string("Cr24\x02\0\0\0\0\0\0\0", 12) + std::string(40, 'x'),
                       Crl().key_hash).error,
            "not a CRX3 file");
  std::string huge = crl;
  huge[11] = '\x7f';  // Header size beyond the file.
  EXPECT_EQ(VerifyCrx3(huge, Crl().key_hash).error, "bad header size");
  for (size_t n = 0; n < 2000; n += 7) {
    EXPECT_FALSE(VerifyCrx3(crl.substr(0, n), Crl().key_hash).ok) << n;
  }
}

TEST(CertData, RsaKeyParsing) {
  const std::string crl = ReadFixture(kCrlSetFile);
  const std::string spki = ComponentSpki(crl, Crl().key_hash);
  ASSERT_EQ(spki.size(), 294u);
  const auto key = ParseRsaSpki(spki);
  ASSERT_TRUE(key);
  EXPECT_EQ(key->bits, 2048);
  EXPECT_EQ(key->exponent, std::string("\x01\x00\x01", 3));

  const std::string pki_spki = ComponentSpki(ReadFixture(kPkiFile), Pki().key_hash);
  ASSERT_EQ(pki_spki.size(), 550u);
  ASSERT_TRUE(ParseRsaSpki(pki_spki));
  EXPECT_EQ(ParseRsaSpki(pki_spki)->bits, 4096);

  EXPECT_FALSE(ParseRsaSpki(""));
  EXPECT_FALSE(ParseRsaSpki(spki + "x"));                    // Trailing bytes.
  EXPECT_FALSE(ParseRsaSpki(spki.substr(0, spki.size() - 1)));
  std::string other_alg = spki;
  other_alg[16] = '\x02';  // OID ...1.1.2: not rsaEncryption.
  EXPECT_FALSE(ParseRsaSpki(other_alg));
  // An ECDSA P-256 key (the publisher proof in the same files) is not RSA.
  const std::string ec = std::string("\x30\x59\x30\x13\x06\x07\x2a\x86\x48\xce\x3d\x02\x01\x06\x08"
                                     "\x2a\x86\x48\xce\x3d\x03\x01\x07\x03\x42\x00\x04",
                                     27) +
                         std::string(64, '\x11');
  ASSERT_EQ(ec.size(), 91u);
  EXPECT_FALSE(ParseRsaSpki(ec));
}

TEST(CertData, RsaSignatureNeedsTheRightDigest) {
  const std::string crl = ReadFixture(kCrlSetFile);
  const std::string spki = ComponentSpki(crl, Crl().key_hash);
  Digest zero{};
  EXPECT_FALSE(VerifyRsaPkcs1Sha256(spki, zero, std::string(256, '\x01')));
  EXPECT_FALSE(VerifyRsaPkcs1Sha256(spki, zero, std::string(255, '\x01')));  // Wrong length.
  EXPECT_FALSE(VerifyRsaPkcs1Sha256("", zero, std::string(256, '\x01')));
}

TEST(CertData, ComponentVersions) {
  for (const char* v : {"0", "10990", "1863", "1.0.0.0", "158.0.8127.18", "999999999"}) {
    EXPECT_TRUE(IsComponentVersion(v)) << v;
  }
  for (const char* v : {"", ".", "1.", ".1", "1..2", "01", "1.02", "1.2.3.4.5", "1e3", "-1", " 1",
                        "1234567890", "a", "1/2", ".veyra-staging"}) {
    EXPECT_FALSE(IsComponentVersion(v)) << v;
  }
  EXPECT_LT(CompareComponentVersions("10990", "10991"), 0);
  EXPECT_GT(CompareComponentVersions("10990", "9999"), 0);
  EXPECT_EQ(CompareComponentVersions("1", "1.0.0.0"), 0);
  EXPECT_LT(CompareComponentVersions("1.0.0.0", "1.0.0.1"), 0);
  EXPECT_GT(CompareComponentVersions("2", "1.99"), 0);
}

TEST(CertData, IndexParsing) {
  std::string error;
  auto list = ParseIndex(Index(kGoodEntry), &error);
  ASSERT_TRUE(list) << error;
  ASSERT_EQ(list->size(), 1u);
  EXPECT_EQ((*list)[0].spec, &Crl());
  EXPECT_EQ((*list)[0].version, "10990");
  EXPECT_EQ((*list)[0].file, "hfnkpimlhhgieaddgfemjhofmfblmnib_10990.crx3");
  EXPECT_EQ((*list)[0].size, 38598);
  EXPECT_EQ((*list)[0].sha256[0], 0x64);

  // Unknown components are skipped; an empty list is fine.
  list = ParseIndex(Index(std::string(kGoodEntry) +
                          ", {\"id\": \"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\", \"version\": \"1\", \"file\": "
                          "\"x.crx3\", \"size\": 1, \"sha256\": \"" + std::string(64, '0') + "\"}"),
                    &error);
  ASSERT_TRUE(list) << error;
  EXPECT_EQ(list->size(), 1u);
  EXPECT_TRUE(ParseIndex(Index(""), &error));

  auto with = [](const std::string& from, const std::string& to) {
    std::string e = kGoodEntry;
    e.replace(e.find(from), from.size(), to);
    return Index(e);
  };
  const std::string bad[] = {
      "", "[]", "{}", "{\"format\": 2, \"components\": []}", "{\"format\": 1}",
      Index(std::string(kGoodEntry) + "," + kGoodEntry),  // Twice.
      with("\"10990\"", "\"10990a\""),
      with("\"10990\"", "10990"),
      with("hfnkpimlhhgieaddgfemjhofmfblmnib_10990.crx3", "../x.crx3"),
      with("hfnkpimlhhgieaddgfemjhofmfblmnib_10990.crx3", "dir/x.crx3"),
      with("hfnkpimlhhgieaddgfemjhofmfblmnib_10990.crx3", ".hidden"),
      with("hfnkpimlhhgieaddgfemjhofmfblmnib_10990.crx3", "a\\\\b"),
      with("38598", "0"),
      with("38598", "-5"),
      with("38598", "99999999"),  // Larger than the CRLSet limit.
      with("38598", "1.5"),
      with("6407c2", "zz07c2"),
      with("6407c2", "6407c"),
      Index(std::string(kGoodEntry).replace(1, 4, "\"ID\"")),
  };
  for (const std::string& text : bad) {
    EXPECT_FALSE(ParseIndex(text, &error)) << text;
  }
  EXPECT_FALSE(ParseIndex(std::string(kMaxIndexSize + 1, ' '), &error));
}

TEST(CertData, ManifestVersion) {
  EXPECT_EQ(ManifestVersion("{\"manifest_version\": 2, \"name\": \"pkiMetadata\", \"version\": \"1863\"}"),
            "1863");
  EXPECT_FALSE(ManifestVersion("{\"version\": 1863}"));
  EXPECT_FALSE(ManifestVersion("{\"version\": \"../1\"}"));
  EXPECT_FALSE(ManifestVersion("{}"));
  EXPECT_FALSE(ManifestVersion("not json"));
}

TEST(CertData, SafeEntryNames) {
  for (const char* n : {"crl-set", "manifest.json", "_metadata/", "_metadata/verified_contents.json",
                        "LICENSE", "a/b/c.pb"}) {
    EXPECT_TRUE(IsSafeEntryName(n)) << n;
  }
  for (const char* n : {"", "/", "/etc/passwd", "../x", "a/../../x", "a/./b", "a//b", "..", ".",
                        "C:/x", "a\\b", "a:b", "a\tb", "\xc3\xa9"}) {
    EXPECT_FALSE(IsSafeEntryName(n)) << n;
  }
  EXPECT_FALSE(IsSafeEntryName(std::string(201, 'a')));
}

TEST(CertData, HighestInstalledVersion) {
  const fs::path dir = fs::temp_directory_path() / "veyra_certdata_test";
  std::error_code ec;
  fs::remove_all(dir, ec);
  fs::create_directories(dir);
  auto make = [&](const char* name, bool manifest, bool crl) {
    fs::create_directories(dir / name);
    if (manifest) std::ofstream(dir / name / "manifest.json") << "{}";
    if (crl) std::ofstream(dir / name / "crl-set") << "x";
  };
  EXPECT_FALSE(HighestInstalledVersion(dir, "crl-set"));
  EXPECT_FALSE(HighestInstalledVersion(dir / "missing", "crl-set"));
  make("9000", true, true);
  make("10990", true, true);
  make("20000", true, false);    // No crl-set: not a valid CRLSet install.
  make("30000", false, true);    // No manifest.
  make(".veyra-staging", true, true);
  make("abc", true, true);
  EXPECT_EQ(HighestInstalledVersion(dir, "crl-set"), "10990");
  EXPECT_EQ(HighestInstalledVersion(dir, ""), "20000");
  fs::remove_all(dir, ec);
}

TEST(CertData, ComponentUpdaterNeverReachesAServer) {
  // Chromium's update checks and pings must go nowhere: a loopback address on
  // port 9, which net::IsPortAllowedForScheme refuses (ERR_UNSAFE_PORT), and no
  // OS background downloader.
  const std::string v = kComponentUpdaterSwitchValue;
  EXPECT_EQ(std::string(kComponentUpdaterSwitch), "component-updater");
  EXPECT_EQ(v.find("url-source=http://127.0.0.1:9/"), 0u);
  EXPECT_NE(v.find(",disable-pings"), std::string::npos);
  EXPECT_NE(v.find(",disable-background-downloads"), std::string::npos);
  EXPECT_EQ(v.find("google"), std::string::npos);
}

TEST(CertData, FolderUrl) {
  EXPECT_EQ(FolderUrl("http://100.74.232.97:8787/"), "http://100.74.232.97:8787/certdata/");
  EXPECT_EQ(FolderUrl("http://127.0.0.1:5000"), "http://127.0.0.1:5000/certdata/");
  EXPECT_EQ(FolderUrl("https://feed.example/veyra//"), "https://feed.example/veyra/certdata/");
}

namespace {

// A stored (uncompressed) ZIP of |entries| (name, bytes), made by hand so names
// a ZIP writer would refuse can be tested. |unix_mode| != 0 marks entries as
// made on Unix with that st_mode.
std::string MakeZip(const std::vector<std::pair<std::string, std::string>>& entries,
                    uint32_t unix_mode = 0) {
  std::string out, central;
  auto le16 = [](std::string& s, uint16_t v) { s += static_cast<char>(v); s += static_cast<char>(v >> 8); };
  auto le32 = [&](std::string& s, uint32_t v) { le16(s, static_cast<uint16_t>(v)); le16(s, static_cast<uint16_t>(v >> 16)); };
  for (const auto& [name, data] : entries) {
    const uint32_t crc = static_cast<uint32_t>(
        mz_crc32(MZ_CRC32_INIT, reinterpret_cast<const unsigned char*>(data.data()), data.size()));
    const uint32_t offset = static_cast<uint32_t>(out.size());
    le32(out, 0x04034b50); le16(out, 20); le16(out, 0); le16(out, 0); le16(out, 0); le16(out, 0);
    le32(out, crc); le32(out, static_cast<uint32_t>(data.size())); le32(out, static_cast<uint32_t>(data.size()));
    le16(out, static_cast<uint16_t>(name.size())); le16(out, 0);
    out += name;
    out += data;
    le32(central, 0x02014b50); le16(central, static_cast<uint16_t>(unix_mode ? (3 << 8) | 20 : 20)); le16(central, 20);
    le16(central, 0); le16(central, 0); le16(central, 0); le16(central, 0);
    le32(central, crc); le32(central, static_cast<uint32_t>(data.size())); le32(central, static_cast<uint32_t>(data.size()));
    le16(central, static_cast<uint16_t>(name.size())); le16(central, 0); le16(central, 0); le16(central, 0); le16(central, 0);
    le32(central, unix_mode << 16); le32(central, offset);
    central += name;
  }
  const uint32_t cd_offset = static_cast<uint32_t>(out.size());
  out += central;
  le32(out, 0x06054b50); le16(out, 0); le16(out, 0);
  le16(out, static_cast<uint16_t>(entries.size())); le16(out, static_cast<uint16_t>(entries.size()));
  le32(out, static_cast<uint32_t>(central.size())); le32(out, cd_offset); le16(out, 0);
  return out;
}

struct TempRoot {
  TempRoot() {
    path = fs::temp_directory_path() / "veyra_certdata_install_test";
    std::error_code ec;
    fs::remove_all(path, ec);
    fs::create_directories(path);
  }
  ~TempRoot() {
    std::error_code ec;
    fs::remove_all(path, ec);
  }
  fs::path path;
};

std::string Slurp(const fs::path& p) {
  std::ifstream f(p, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

}  // namespace

TEST(CertData, InstallsGenuineFilesWhereChromiumLooks) {
  TempRoot root;
  EXPECT_EQ(InstallComponent(root.path, Crl(), "10990", ReadFixture(kCrlSetFile)), "");
  EXPECT_EQ(InstallComponent(root.path, Pki(), "1863", ReadFixture(kPkiFile)), "");
  const fs::path crl = root.path / "CertificateRevocation" / "10990";
  EXPECT_EQ(Slurp(crl / "crl-set").size(), 33572u);
  EXPECT_EQ(ManifestVersion(Slurp(crl / "manifest.json")), "10990");
  EXPECT_TRUE(fs::is_regular_file(crl / "_metadata" / "verified_contents.json"));
  const fs::path pki = root.path / "PKIMetadata" / "1863";
  for (const char* f : {"ct_config.pb", "crs.pb", "kp_pinslist.pb", "manifest.json"}) {
    EXPECT_TRUE(fs::is_regular_file(pki / f)) << f;
  }
  EXPECT_FALSE(fs::exists(root.path / "CertificateRevocation" / kStagingDir));
  EXPECT_EQ(HighestInstalledVersion(root.path / "CertificateRevocation", "crl-set"), "10990");
  EXPECT_EQ(HighestInstalledVersion(root.path / "PKIMetadata", ""), "1863");
}

TEST(CertData, InstallRefusesAndLeavesNothing) {
  TempRoot root;
  const std::string crl = ReadFixture(kCrlSetFile);
  std::string bad = crl;
  bad[bad.size() - 100] ^= 1;
  EXPECT_EQ(InstallComponent(root.path, Crl(), "10990", bad), "not signed by the component's key (bad signature)");
  EXPECT_EQ(InstallComponent(root.path, Pki(), "10990", crl),
            "not signed by the component's key (signed for another component)");
  // The index promised another version than the signed file holds.
  EXPECT_EQ(InstallComponent(root.path, Crl(), "10991", crl), "the file holds another version");
  EXPECT_EQ(InstallComponent(root.path, Crl(), "../x", crl), "bad version");
  EXPECT_FALSE(HighestInstalledVersion(root.path / "CertificateRevocation", "crl-set"));
  EXPECT_FALSE(fs::exists(root.path / "CertificateRevocation" / "10991"));
  EXPECT_FALSE(fs::exists(root.path / "CertificateRevocation" / kStagingDir));
  EXPECT_FALSE(fs::exists(root.path / "PKIMetadata" / "10990"));
}

TEST(CertData, InstallReplacesABrokenLeftover) {
  TempRoot root;
  const fs::path broken = root.path / "CertificateRevocation" / "10990";
  fs::create_directories(broken);
  std::ofstream(broken / "junk") << "x";
  EXPECT_FALSE(HighestInstalledVersion(root.path / "CertificateRevocation", "crl-set"));
  EXPECT_EQ(InstallComponent(root.path, Crl(), "10990", ReadFixture(kCrlSetFile)), "");
  EXPECT_FALSE(fs::exists(broken / "junk"));
  EXPECT_TRUE(fs::is_regular_file(broken / "crl-set"));
}

TEST(CertData, UnpackOnlySafeArchives) {
  TempRoot root;
  auto unpack = [&](const std::string& zip, int64_t max = 1 << 20) {
    const fs::path dest = root.path / "dest";
    std::error_code ec;
    fs::remove_all(dest, ec);
    fs::create_directories(dest);
    return UnpackArchive(zip, dest, max);
  };
  EXPECT_EQ(unpack(MakeZip({{"manifest.json", "{}"}, {"sub/", ""}, {"sub/a.pb", "abc"}})), "");
  EXPECT_EQ(Slurp(root.path / "dest" / "sub" / "a.pb"), "abc");
  EXPECT_EQ(unpack(MakeZip({{"../evil", "x"}})), "unsafe file name in the archive");
  EXPECT_FALSE(fs::exists(root.path / "evil"));
  EXPECT_EQ(unpack(MakeZip({{"a/../../evil", "x"}})), "unsafe file name in the archive");
  EXPECT_EQ(unpack(MakeZip({{"/abs", "x"}})), "unsafe file name in the archive");
  EXPECT_EQ(unpack(MakeZip({{"a\\b", "x"}})), "unsafe file name in the archive");
  EXPECT_EQ(unpack(MakeZip({{"C:/x", "x"}})), "unsafe file name in the archive");
  EXPECT_EQ(unpack(MakeZip({{"dup", "1"}, {"dup", "2"}})), "cannot create a file");
  EXPECT_EQ(unpack(MakeZip({{"link", "/etc/passwd"}}, 0120777)), "archive entry is not a file");
  EXPECT_EQ(unpack(MakeZip({{"file", "x"}}, 0100644)), "");
  EXPECT_EQ(unpack(MakeZip({{"big", std::string(2000, 'x')}}), 1000), "archive too large");
  EXPECT_EQ(unpack(""), "not a ZIP archive");
  EXPECT_EQ(unpack("PK\x03\x04garbage"), "not a ZIP archive");
  std::string bad_crc = MakeZip({{"f", "hello"}});
  bad_crc[30 + 1 + 1] ^= 1;  // A byte of the data (after the 30-byte header and the 1-byte name).
  EXPECT_EQ(unpack(bad_crc), "cannot unpack the archive");
  std::vector<std::pair<std::string, std::string>> many;
  for (int i = 0; i < 65; ++i) many.emplace_back("f" + std::to_string(i), "x");
  EXPECT_EQ(unpack(MakeZip(many)), "bad number of files in the archive");
}
