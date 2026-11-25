// veyra_release_tool: the signing half of the update system (UPD-002,
// UPD-007, UPD-009; docs/RELEASE.md, ADR-0004). Uses exactly the same code as
// the browser and the launcher (app/services/update/), so what it signs is
// what they verify.
//
//   veyra_release_tool version | build-info
//   veyra_release_tool keygen --secret <file> --public <file> [--force]
//   veyra_release_tool package --dir <version folder> --out <zip>
//   veyra_release_tool manifest --secret <file> --package <zip> --version X.Y.Z
//       --channel stable|dev [--platform windows-x64] --cef <v> --chromium <v>
//       [--notes-file <txt>] [--published <ISO 8601>] [--critical] --out <file>
//   veyra_release_tool verify --manifest <file> [--package <zip>]
//       [--public <file>] [--channel stable|dev] [--platform windows-x64]
//   veyra_release_tool make-installer --launcher <exe> --package <zip>
//       --secret <file> --version X.Y.Z --out <setup.exe>
//   veyra_release_tool hash --file <file>
//
// The secret key file never belongs in the repository (docs/RELEASE.md,
// "Signing key"). Exit code 0 = success.

#include <cstdio>
#include <ctime>
#include <filesystem>
#include <string>
#include <vector>

#if defined(_WIN32)
#include <windows.h>

#include <bcrypt.h>
#else
#include <sys/random.h>  // getentropy (macOS declares it here, not in unistd.h)
#include <unistd.h>
#endif

#include "app/services/update/crypto.h"
#include "app/services/update/manifest.h"
#include "app/services/update/package.h"
#include "app/services/update/setup_payload.h"
#include "app/services/update/sha256.h"
#include "app/services/update/version.h"
#include "app/services/update/win_args.h"
#include "app/services/util/utf8_path.h"
#include "veyra_build_config.h"

namespace {

using namespace veyra::update;
namespace fs = std::filesystem;

int Usage() {
  std::fprintf(stderr,
               "usage: veyra_release_tool <version|keygen|package|manifest|verify|make-installer|hash> "
               "[--option=value ...]\nSee docs/RELEASE.md.\n");
  return 2;
}

int Fail(const std::string& message) {
  std::fprintf(stderr, "error: %s\n", message.c_str());
  return 1;
}

// Options are "--name=value" or "--name value".
std::string Opt(const std::vector<std::string>& args, const char* name) {
  const std::string flag = std::string("--") + name;
  for (size_t i = 0; i < args.size(); ++i) {
    if (args[i] == flag && i + 1 < args.size()) return args[i + 1];
  }
  return SwitchValue(args, name);
}

bool Flag(const std::vector<std::string>& args, const char* name) {
  return HasSwitch(args, name);
}

bool RandomBytes(uint8_t* out, size_t n) {
#if defined(_WIN32)
  return BCryptGenRandom(nullptr, out, static_cast<ULONG>(n), BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0;
#else
  return getentropy(out, n) == 0;
#endif
}

bool LoadSecret(const std::vector<std::string>& args, SecretSeed* seed) {
  const std::string path = Opt(args, "secret");
  std::string text;
  if (path.empty() || !ReadSmallFile(path, &text, 4096)) return false;
  const auto s = ParseSecretKeyFile(text);
  if (!s) return false;
  *seed = *s;
  return true;
}

bool WriteText(const std::string& path, const std::string& text) {
  return WriteFileAtomically(path, text);
}

std::string NowIso() {
  const std::time_t now = std::time(nullptr);
  std::tm tm = {};
#if defined(_WIN32)
  gmtime_s(&tm, &now);
#else
  gmtime_r(&now, &tm);
#endif
  char buf[32];
  std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &tm);
  return buf;
}

int Keygen(const std::vector<std::string>& args) {
  const std::string secret_path = Opt(args, "secret");
  const std::string public_path = Opt(args, "public");
  if (secret_path.empty() || public_path.empty()) return Usage();
  std::error_code ec;
  if (fs::exists(veyra::PathFromUtf8(secret_path), ec) && !Flag(args, "force")) {
    return Fail(secret_path + " exists; refusing to overwrite a signing key (use --force)");
  }
  SecretSeed seed;
  if (!RandomBytes(seed.data(), seed.size())) return Fail("no system randomness");
  const PublicKey pub = Ed25519PublicKey(seed);
  if (!WriteText(secret_path, FormatSecretKeyFile(seed)) ||
      !WriteText(public_path, FormatPublicKeyFile(pub))) {
    return Fail("cannot write the key files");
  }
  seed.fill(0);
  std::printf("key id %s\npublic key written to %s\nSECRET key written to %s (keep it offline)\n",
              KeyId(pub).c_str(), public_path.c_str(), secret_path.c_str());
  return 0;
}

int Package(const std::vector<std::string>& args) {
  const std::string dir = Opt(args, "dir");
  const std::string out = Opt(args, "out");
  if (dir.empty() || out.empty()) return Usage();
  std::string error;
  if (!CreatePackage(dir, out, &error)) return Fail(error);
  Sha256Digest d;
  uint64_t size = 0;
  if (!Sha256File(out, &d, &size)) return Fail("cannot hash " + out);
  std::printf("%s\n%llu bytes\nsha256 %s\n", out.c_str(), static_cast<unsigned long long>(size),
              ToHex(d).c_str());
  return 0;
}

int MakeManifest(const std::vector<std::string>& args) {
  SecretSeed seed;
  if (!LoadSecret(args, &seed)) return Fail("--secret: cannot read a signing key");
  Manifest m;
  m.platform = Opt(args, "platform");
  if (m.platform.empty()) m.platform = std::string(kPlatformWindowsX64);
  const auto version = ParseVersion(Opt(args, "version"));
  const auto channel = ParseChannel(Opt(args, "channel"));
  if (!version) return Fail("--version must be MAJOR.MINOR.PATCH");
  if (!channel) return Fail("--channel must be stable or dev");
  m.version = *version;
  m.channel = *channel;
  m.cef = Opt(args, "cef");
  m.chromium = Opt(args, "chromium");
  m.published = Opt(args, "published");
  if (m.published.empty()) m.published = NowIso();
  m.critical = Flag(args, "critical");
  const std::string notes = Opt(args, "notes-file");
  if (!notes.empty() && !ReadSmallFile(notes, &m.notes, kMaxNotesBytes)) {
    return Fail("cannot read --notes-file (at most 8 KB)");
  }
  const std::string pkg = Opt(args, "package");
  const std::string out = Opt(args, "out");
  if (pkg.empty() || out.empty()) return Usage();
  Sha256Digest d;
  uint64_t size = 0;
  if (!Sha256File(pkg, &d, &size)) return Fail("cannot read " + pkg);
  m.package.file = Utf8Path(veyra::PathFromUtf8(pkg).filename());
  if (!IsValidPackageFileName(m.package.file)) return Fail("bad package file name " + m.package.file);
  m.package.size = static_cast<int64_t>(size);
  m.package.sha256 = ToHex(d);
  m.package.signature = SignPackage(seed, m.platform, m.version.ToString(), m.package.size,
                                    m.package.sha256);
  const std::string signed_text = SignManifestJson(ManifestToJson(m), seed);
  // Self-check with the key just used: never publish what would not verify.
  const std::vector<PublicKey> self_keys{Ed25519PublicKey(seed)};
  seed.fill(0);
  const ManifestResult check = VerifyManifest(signed_text, self_keys, m.platform, m.channel);
  if (!check.manifest) return Fail("self-check failed: " + check.error);
  if (!WriteText(out, signed_text)) return Fail("cannot write " + out);
  std::printf("%s: %s %s, package %s (%lld bytes, sha256 %s)%s\n", out.c_str(),
              std::string(ChannelName(m.channel)).c_str(), m.version.ToString().c_str(),
              m.package.file.c_str(), static_cast<long long>(m.package.size),
              m.package.sha256.c_str(), m.critical ? ", CRITICAL" : "");
  return 0;
}

int Verify(const std::vector<std::string>& args) {
  std::vector<PublicKey> keys;
  const std::string pub = Opt(args, "public");
  if (!pub.empty()) {
    std::string text;
    if (!ReadSmallFile(pub, &text, 4096)) return Fail("cannot read " + pub);
    keys = ParsePublicKeyFile(text);
  } else {
    static const char* const kEmbedded[] = VEYRA_UPDATE_PUBLIC_KEYS;
    keys = ParseTrustedKeys(kEmbedded);
  }
  if (keys.empty()) return Fail("no trusted public key (placeholder key file?)");
  const std::string path = Opt(args, "manifest");
  std::string text;
  if (path.empty() || !ReadSmallFile(path, &text, kMaxManifestBytes + 1)) {
    return Fail("cannot read --manifest");
  }
  std::string platform = Opt(args, "platform");
  if (platform.empty()) platform = std::string(kPlatformWindowsX64);
  const std::string chan = Opt(args, "channel");
  const auto channel = ParseChannel(chan.empty() ? "stable" : chan);
  if (!channel) return Fail("--channel must be stable or dev");
  const ManifestResult r = VerifyManifest(text, keys, platform, *channel);
  if (!r.manifest) return Fail("manifest rejected: " + r.error);
  const Manifest& m = *r.manifest;
  std::printf("manifest OK: %s %s (CEF %s, Chromium %s)%s\n", std::string(ChannelName(m.channel)).c_str(),
              m.version.ToString().c_str(), m.cef.c_str(), m.chromium.c_str(),
              m.critical ? ", critical" : "");
  const std::string pkg = Opt(args, "package");
  if (!pkg.empty()) {
    Sha256Digest d;
    uint64_t size = 0;
    if (!Sha256File(pkg, &d, &size)) return Fail("cannot read " + pkg);
    if (static_cast<int64_t>(size) != m.package.size || ToHex(d) != m.package.sha256) {
      return Fail("package does not match the manifest (size or SHA-256)");
    }
    if (!VerifyPackageSignature(keys, platform, m.version.ToString(), m.package.size,
                                m.package.sha256, m.package.signature)) {
      return Fail("package signature invalid");
    }
    std::printf("package OK: %s\n", pkg.c_str());
  }
  return 0;
}

int MakeInstaller(const std::vector<std::string>& args) {
  SecretSeed seed;
  if (!LoadSecret(args, &seed)) return Fail("--secret: cannot read a signing key");
  const std::string launcher = Opt(args, "launcher");
  const std::string pkg = Opt(args, "package");
  const std::string out = Opt(args, "out");
  const auto version = ParseVersion(Opt(args, "version"));
  if (launcher.empty() || pkg.empty() || out.empty() || !version) return Usage();
  std::string exe, zip;
  if (!ReadSmallFile(launcher, &exe, 64 << 20)) return Fail("cannot read " + launcher);
  if (!ReadSmallFile(pkg, &zip, size_t{1} << 31)) return Fail("cannot read " + pkg);
  SetupTrailer t;
  t.payload_offset = exe.size();
  t.payload_size = zip.size();
  t.version = version->ToString();
  t.platform = std::string(kPlatformWindowsX64);
  t.sha256 = ToHex(Sha256Of(zip));
  t.signature = SignPackage(seed, t.platform, t.version, static_cast<int64_t>(zip.size()), t.sha256);
  seed.fill(0);
  std::string all = std::move(exe);
  all += zip;
  all += SerializeTrailer(t);
  if (!WriteText(out, all)) return Fail("cannot write " + out);
  std::printf("%s (%llu bytes, payload sha256 %s)\n", out.c_str(),
              static_cast<unsigned long long>(all.size()), t.sha256.c_str());
  return 0;
}

int Hash(const std::vector<std::string>& args) {
  const std::string path = Opt(args, "file");
  Sha256Digest d;
  if (path.empty() || !Sha256File(path, &d)) return Fail("cannot read --file");
  std::printf("%s\n", ToHex(d).c_str());
  return 0;
}

}  // namespace

namespace {

int Run(const std::vector<std::string>& all) {
  if (all.empty()) return Usage();
  const std::string& cmd = all[0];
  const std::vector<std::string> args(all.begin() + 1, all.end());
  if (cmd == "version") {
    std::printf("%s\n", VEYRA_VERSION);
    return 0;
  }
  if (cmd == "build-info") {
    // For scripts: version, whether this build has update test hooks (never
    // in a release build), and whether a real signing key is embedded.
    static const char* const kEmbedded[] = VEYRA_UPDATE_PUBLIC_KEYS;
    std::printf("version=%s\ntest_hooks=%d\nembedded_keys=%zu\n", VEYRA_VERSION,
                VEYRA_UPDATE_TEST_HOOKS, ParseTrustedKeys(kEmbedded).size());
    return 0;
  }
  if (cmd == "keygen") return Keygen(args);
  if (cmd == "package") return Package(args);
  if (cmd == "manifest") return MakeManifest(args);
  if (cmd == "verify") return Verify(args);
  if (cmd == "make-installer") return MakeInstaller(args);
  if (cmd == "hash") return Hash(args);
  return Usage();
}

}  // namespace

#if defined(_WIN32)
// Wide entry point: paths arrive as UTF-8 whatever the console code page.
int wmain(int argc, wchar_t** argv) {
  std::vector<std::string> all;
  for (int i = 1; i < argc; ++i) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, argv[i], -1, nullptr, 0, nullptr, nullptr);
    std::string s(n > 0 ? static_cast<size_t>(n - 1) : 0, '\0');
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, argv[i], -1, s.data(), n, nullptr, nullptr);
    all.push_back(std::move(s));
  }
  return Run(all);
}
#else
int main(int argc, char** argv) { return Run(std::vector<std::string>(argv + 1, argv + argc)); }
#endif
