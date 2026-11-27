// Covers: UPD-003 (macOS updates: staged bundle swapped in atomically, the
// old one kept, location rules), UPD-004 (rollback of a version that does
// not start, never offered again). Fake file system on every platform; the
// real one (mac_fs_posix.h) with real folders and links on macOS.

#include "app/services/update/mac_install.h"

#include <cerrno>
#include <chrono>
#include <filesystem>
#include <map>
#include <set>
#include <string>

#include "app/services/update/package.h"
#include "tests/gtest/include/gtest/gtest.h"

#if defined(__APPLE__)
#include <sys/stat.h>
#include <unistd.h>

#include "app/services/update/mac_fs_posix.h"
#include "app/services/util/utf8_path.h"
#endif

using namespace veyra::update;
using namespace veyra::update::mac;

namespace {

// Paths are keys; a folder is a key with is_dir. Two "volumes": paths under
// /Volumes/Other are on another one (rename across them gives EXDEV).
class FakeFs : public FileSystem {
 public:
  struct Node {
    bool is_dir = false;
    std::string content;
  };
  std::map<std::string, Node> nodes;
  bool swap_unsupported = false;
  std::set<std::string> deny_rename_from;  // EACCES
  int swaps = 0;

  static std::string ParentOf(const std::string& p) {
    const size_t s = p.rfind('/');
    return s == 0 || s == std::string::npos ? "/" : p.substr(0, s);
  }
  static bool Under(const std::string& p, const std::string& root) {
    return p == root || (p.size() > root.size() && p.compare(0, root.size(), root) == 0 &&
                         p[root.size()] == '/');
  }
  static int Volume(const std::string& p) { return Under(p, "/Volumes/Other") ? 1 : 0; }

  void Dirs(const std::string& p) {
    for (std::string d = p; d != "/" && !d.empty(); d = ParentOf(d)) nodes[d].is_dir = true;
  }
  void File(const std::string& p, const std::string& content) {
    Dirs(ParentOf(p));
    nodes[p] = Node{false, content};
  }
  // A staged or installed Veyra.app of |version| at |bundle|.
  void Bundle(const std::string& bundle, const std::string& version) {
    File(bundle + "/Contents/MacOS/Veyra", "exe " + version);
    File(bundle + "/Contents/Info.plist", version);
  }
  std::string BundleVersion(const std::string& bundle) {
    auto it = nodes.find(bundle + "/Contents/Info.plist");
    return it == nodes.end() ? "" : it->second.content;
  }
  std::map<std::string, Node> Take(const std::string& root) {
    std::map<std::string, Node> out;
    for (auto it = nodes.begin(); it != nodes.end();) {
      if (Under(it->first, root)) {
        out[it->first.substr(root.size())] = it->second;
        it = nodes.erase(it);
      } else {
        ++it;
      }
    }
    return out;
  }
  void Put(const std::string& root, const std::map<std::string, Node>& tree) {
    for (const auto& [rel, n] : tree) nodes[root + rel] = n;
  }

  bool Exists(const std::string& p) override { return nodes.count(p) > 0; }
  bool ReadFile(const std::string& p, std::string* out) override {
    auto it = nodes.find(p);
    if (it == nodes.end() || it->second.is_dir) return false;
    *out = it->second.content;
    return true;
  }
  bool WriteFile(const std::string& p, std::string_view c) override {
    if (!Exists(ParentOf(p))) return false;
    nodes[p] = Node{false, std::string(c)};
    return true;
  }
  bool RemoveFile(const std::string& p) override {
    nodes.erase(p);
    return true;
  }
  bool MakeDirs(const std::string& p) override {
    Dirs(p);
    return true;
  }
  bool RemoveTree(const std::string& p) override {
    Take(p);
    return true;
  }
  std::vector<std::string> List(const std::string& dir) override {
    std::vector<std::string> names;
    for (const auto& [p, n] : nodes) {
      if (ParentOf(p) == dir && p != dir) names.push_back(p.substr(dir.size() + 1));
    }
    return names;
  }
  int Rename(const std::string& from, const std::string& to) override {
    if (deny_rename_from.count(from)) return EACCES;
    if (!Exists(from) || !Exists(ParentOf(to))) return ENOENT;
    if (Exists(to)) return EEXIST;
    if (Volume(from) != Volume(to)) return EXDEV;
    Put(to, Take(from));
    return 0;
  }
  int Swap(const std::string& a, const std::string& b) override {
    if (swap_unsupported) return ENOTSUP;
    if (!Exists(a) || !Exists(b)) return ENOENT;
    if (Volume(a) != Volume(b)) return EXDEV;
    auto ta = Take(a);
    auto tb = Take(b);
    Put(a, tb);
    Put(b, ta);
    ++swaps;
    return 0;
  }
  bool CopyTree(const std::string& from, const std::string& to) override {
    if (!Exists(from) || Exists(to)) return false;
    std::map<std::string, Node> copy;
    for (const auto& [p, n] : nodes) {
      if (Under(p, from)) copy[p.substr(from.size())] = n;
    }
    Put(to, copy);
    return true;
  }
  void ClearQuarantine(const std::string& p) override { cleared.insert(p); }
  std::set<std::string> cleared;
};

constexpr char kApp[] = "/Applications/Veyra.app";
constexpr char kUpdates[] = "/Users/me/Library/Application Support/Veyra/Updates";

Layout TheLayout(const std::string& bundle = kApp) { return Layout{bundle, kUpdates}; }

// Installed 0.2.2, 0.2.3 staged by the browser (unpacked, marker, pending).
void Stage(FakeFs& fs, const Layout& l, const std::string& v) {
  fs.Bundle(l.VersionBundle(v), v);
  fs.File(l.VersionDir(v) + "/" + kCompleteMarker, v);
  fs.File(l.PendingPath(), SerializePending(v));
}

FakeFs Installed(const std::string& bundle = kApp, const std::string& v = "0.2.2") {
  FakeFs fs;
  fs.Bundle(bundle, v);
  fs.Dirs(kUpdates);
  return fs;
}

}  // namespace

TEST(UpdateMacInstall, BundlePaths) {
  EXPECT_EQ(BundleFromExecutable("/Applications/Veyra.app/Contents/MacOS/Veyra"), kApp);
  EXPECT_EQ(BundleFromExecutable("/x/y/Veyra.app/Contents/MacOS/Veyra"), "/x/y/Veyra.app");
  EXPECT_EQ(BundleFromExecutable("/x/veyra"), "");
  EXPECT_EQ(BundleFromExecutable("/x/Veyra/Contents/MacOS/Veyra"), "");  // Not a .app
  EXPECT_EQ(BundleFromExecutable("relative/Veyra.app/Contents/MacOS/Veyra"), "");
  EXPECT_EQ(BundleFromExecutable("/Veyra.app/Contents/MacOS/"), "");
  EXPECT_EQ(HelperExecutable(kApp), "/Applications/Veyra.app/Contents/MacOS/veyra-updater");
  const Layout l = TheLayout();
  EXPECT_EQ(l.Beside("0.2.3.new"), "/Applications/.Veyra.app.0.2.3.new");
  EXPECT_EQ(l.VersionBundle("0.2.3"), std::string(kUpdates) + "/app/0.2.3/Veyra.app");
  EXPECT_EQ(l.HealthPath("0.2.3"), std::string(kUpdates) + "/health/0.2.3");
}

TEST(UpdateMacInstall, LocationRules) {
  LocationFacts f;
  f.bundle = kApp;
  f.home = "/Users/me";
  f.parent_writable = f.bundle_writable = true;
  EXPECT_EQ(ClassifyLocation(f), OffReason::kNone);
  f.bundle = "/Users/me/Applications/Veyra.app";
  EXPECT_EQ(ClassifyLocation(f), OffReason::kNone);
  f.bundle = "/Applications/Browsers/Veyra.app";
  EXPECT_EQ(ClassifyLocation(f), OffReason::kNone);
  // Build folders and other places never update (unless a test build says so).
  f.bundle = "/Users/me/VeyraBuilds.noindex/veyra-out/mac-arm64-release/app/Release/Veyra.app";
  EXPECT_EQ(ClassifyLocation(f), OffReason::kNotInstalled);
  f.any_folder = true;
  EXPECT_EQ(ClassifyLocation(f), OffReason::kNone);
  f.any_folder = false;
  f.bundle = "/ApplicationsX/Veyra.app";
  EXPECT_EQ(ClassifyLocation(f), OffReason::kNotInstalled);
  f.bundle = "";
  EXPECT_EQ(ClassifyLocation(f), OffReason::kNotInstalled);
  // Translocation and the disk image win over everything else.
  f.bundle = "/private/var/folders/xy/T/AppTranslocation/1234/d/Veyra.app";
  EXPECT_EQ(ClassifyLocation(f), OffReason::kTranslocated);
  f.bundle = "/Volumes/Veyra 0.2.2/Veyra.app";
  f.read_only_volume = true;
  EXPECT_EQ(ClassifyLocation(f), OffReason::kTranslocated);
  f.read_only_volume = false;
  f.bundle = kApp;
  f.parent_writable = false;
  EXPECT_EQ(ClassifyLocation(f), OffReason::kNotWritable);
  f.parent_writable = true;
  f.bundle_writable = false;
  EXPECT_EQ(ClassifyLocation(f), OffReason::kNotWritable);
  EXPECT_EQ(OffReasonName(OffReason::kNotWritable), "not-writable");
  EXPECT_EQ(OffReasonName(OffReason::kTranslocated), "translocated");
}

TEST(UpdateMacInstall, UpdateWaitingOnlyForCompleteNewerVersions) {
  FakeFs fs = Installed();
  const Layout l = TheLayout();
  EXPECT_FALSE(UpdateWaiting(fs, l, "0.2.2"));  // Nothing staged.
  Stage(fs, l, "0.2.3");
  EXPECT_TRUE(UpdateWaiting(fs, l, "0.2.2"));
  EXPECT_FALSE(UpdateWaiting(fs, l, "0.2.3"));  // Already running it.
  EXPECT_FALSE(UpdateWaiting(fs, l, "0.3.0"));  // Older than the running version.
  fs.RemoveFile(l.VersionDir("0.2.3") + "/" + kCompleteMarker);
  EXPECT_FALSE(UpdateWaiting(fs, l, "0.2.2"));  // Unpacking did not finish.
  Stage(fs, l, "0.2.3");
  InstallState s;
  s.skipped.push_back("0.2.3");
  ASSERT_TRUE(SaveState(fs, l, s));
  EXPECT_FALSE(UpdateWaiting(fs, l, "0.2.2"));  // Rolled back before.
}

TEST(UpdateMacInstall, ApplySwapsAtomicallyAndKeepsThePrevious) {
  FakeFs fs = Installed();
  const Layout l = TheLayout();
  Stage(fs, l, "0.2.3");
  const Outcome o = ApplyPending(fs, l, "0.2.2");
  ASSERT_TRUE(o.ok) << o.error;
  EXPECT_TRUE(o.changed);
  EXPECT_EQ(o.version, "0.2.3");
  EXPECT_EQ(fs.swaps, 1);  // One atomic exchange.
  EXPECT_EQ(fs.BundleVersion(kApp), "0.2.3");
  EXPECT_EQ(fs.BundleVersion(l.VersionBundle("0.2.2")), "0.2.2");
  EXPECT_TRUE(IsCompleteVersion(fs, l, "0.2.2"));  // Kept for a rollback.
  EXPECT_FALSE(fs.Exists(l.VersionDir("0.2.3")));
  EXPECT_FALSE(fs.Exists(l.PendingPath()));
  EXPECT_FALSE(fs.Exists(l.Beside("0.2.3.new")));
  EXPECT_TRUE(fs.cleared.count(l.Beside("0.2.3.new")));  // Quarantine cleared before the swap.
  const InstallState s = LoadState(fs, l);
  EXPECT_EQ(s.current, "0.2.3");
  EXPECT_EQ(s.previous, "0.2.2");
  EXPECT_EQ(s.trial, "0.2.3");
  EXPECT_EQ(s.trial_launches, 0);

  // Healthy: probation ends, the previous version stays.
  std::vector<std::string> log;
  EndTrial(fs, l, &log);
  EXPECT_EQ(LoadState(fs, l).trial, "");
  EXPECT_TRUE(IsCompleteVersion(fs, l, "0.2.2"));

  // The next update replaces the kept previous version.
  Stage(fs, l, "0.2.4");
  ASSERT_TRUE(ApplyPending(fs, l, "0.2.3").changed);
  EXPECT_EQ(fs.BundleVersion(kApp), "0.2.4");
  EXPECT_TRUE(IsCompleteVersion(fs, l, "0.2.3"));
  EXPECT_FALSE(fs.Exists(l.VersionDir("0.2.2")));
  EXPECT_EQ(LoadState(fs, l).previous, "0.2.3");
}

TEST(UpdateMacInstall, ApplyRefusesAndConsumesBadPending) {
  const Layout l = TheLayout();
  for (const std::string& v : {std::string("0.2.2"), std::string("0.2.1")}) {
    FakeFs fs = Installed();
    Stage(fs, l, v);
    const Outcome o = ApplyPending(fs, l, "0.2.2");
    EXPECT_TRUE(o.ok);
    EXPECT_FALSE(o.changed) << v;
    EXPECT_EQ(fs.BundleVersion(kApp), "0.2.2");
    EXPECT_FALSE(fs.Exists(l.PendingPath()));  // Consumed: no loop.
  }
  {
    FakeFs fs = Installed();
    Stage(fs, l, "0.2.3");
    fs.RemoveFile(l.VersionDir("0.2.3") + "/" + kCompleteMarker);
    EXPECT_FALSE(ApplyPending(fs, l, "0.2.2").changed);
    EXPECT_FALSE(fs.Exists(l.VersionDir("0.2.3")));
  }
  {
    FakeFs fs = Installed();
    fs.File(l.PendingPath(), "garbage");
    EXPECT_FALSE(ApplyPending(fs, l, "0.2.2").changed);
    EXPECT_FALSE(fs.Exists(l.PendingPath()));
  }
  {
    FakeFs fs = Installed();
    EXPECT_TRUE(ApplyPending(fs, l, "0.2.2").ok);  // Nothing pending.
  }
}

TEST(UpdateMacInstall, ApplyWithoutAtomicSwapUndoesAFailedReplace) {
  const Layout l = TheLayout();
  {
    // No RENAME_SWAP on this volume: two renames.
    FakeFs fs = Installed();
    fs.swap_unsupported = true;
    Stage(fs, l, "0.2.3");
    const Outcome o = ApplyPending(fs, l, "0.2.2");
    ASSERT_TRUE(o.changed) << o.error;
    EXPECT_EQ(fs.BundleVersion(kApp), "0.2.3");
    EXPECT_EQ(fs.BundleVersion(l.VersionBundle("0.2.2")), "0.2.2");
    EXPECT_FALSE(fs.Exists(l.Beside("0.2.2.old")));
  }
  {
    // The installed bundle cannot be moved: everything stays as it was.
    FakeFs fs = Installed();
    fs.swap_unsupported = true;
    fs.deny_rename_from.insert(kApp);
    Stage(fs, l, "0.2.3");
    const Outcome o = ApplyPending(fs, l, "0.2.2");
    EXPECT_FALSE(o.ok);
    EXPECT_FALSE(o.changed);
    EXPECT_EQ(fs.BundleVersion(kApp), "0.2.2");
    EXPECT_EQ(fs.BundleVersion(l.VersionBundle("0.2.3")), "0.2.3");  // Moved back.
    EXPECT_FALSE(fs.Exists(l.Beside("0.2.3.new")));
    EXPECT_EQ(LoadState(fs, l).current, "");
  }
  {
    // The staged bundle cannot be moved next to the installed one.
    FakeFs fs = Installed();
    Stage(fs, l, "0.2.3");
    fs.deny_rename_from.insert(l.VersionBundle("0.2.3"));
    const Outcome o = ApplyPending(fs, l, "0.2.2");
    EXPECT_FALSE(o.ok);
    EXPECT_EQ(fs.BundleVersion(kApp), "0.2.2");
  }
}

TEST(UpdateMacInstall, ApplyAcrossVolumesCopies) {
  const std::string app = "/Volumes/Other/Apps/Veyra.app";
  FakeFs fs = Installed(app);
  const Layout l = TheLayout(app);
  Stage(fs, l, "0.2.3");
  const Outcome o = ApplyPending(fs, l, "0.2.2");
  ASSERT_TRUE(o.changed) << o.error;
  EXPECT_EQ(fs.BundleVersion(app), "0.2.3");
  EXPECT_EQ(fs.BundleVersion(l.VersionBundle("0.2.2")), "0.2.2");  // Copied back for a rollback.
  EXPECT_FALSE(fs.Exists(l.Beside("0.2.3.new")));
}

TEST(UpdateMacInstall, RollBackRestoresThePreviousAndSkips) {
  FakeFs fs = Installed();
  const Layout l = TheLayout();
  Stage(fs, l, "0.2.3");
  ASSERT_TRUE(ApplyPending(fs, l, "0.2.2").changed);
  const Outcome o = RollBack(fs, l);
  ASSERT_TRUE(o.ok) << o.error;
  EXPECT_EQ(o.version, "0.2.2");
  EXPECT_EQ(fs.BundleVersion(kApp), "0.2.2");
  EXPECT_FALSE(fs.Exists(l.VersionDir("0.2.2")));  // The failed bundle is gone.
  const InstallState s = LoadState(fs, l);
  EXPECT_EQ(s.current, "0.2.2");
  EXPECT_EQ(s.previous, "");
  EXPECT_EQ(s.trial, "");
  EXPECT_TRUE(s.IsSkipped("0.2.3"));
  // Staged again later: never applied.
  Stage(fs, l, "0.2.3");
  EXPECT_FALSE(UpdateWaiting(fs, l, "0.2.2"));
  EXPECT_FALSE(ApplyPending(fs, l, "0.2.2").changed);
  EXPECT_EQ(fs.BundleVersion(kApp), "0.2.2");
}

TEST(UpdateMacInstall, RollBackWithoutAtomicSwapAndWithoutPrevious) {
  const Layout l = TheLayout();
  {
    FakeFs fs = Installed();
    Stage(fs, l, "0.2.3");
    ASSERT_TRUE(ApplyPending(fs, l, "0.2.2").changed);
    fs.swap_unsupported = true;
    ASSERT_TRUE(RollBack(fs, l).ok);
    EXPECT_EQ(fs.BundleVersion(kApp), "0.2.2");
    EXPECT_FALSE(fs.Exists(l.Beside("0.2.3.bad")));
  }
  {
    FakeFs fs = Installed();
    Stage(fs, l, "0.2.3");
    ASSERT_TRUE(ApplyPending(fs, l, "0.2.2").changed);
    fs.RemoveTree(l.VersionDir("0.2.2"));  // Previous lost.
    const Outcome o = RollBack(fs, l);
    EXPECT_FALSE(o.ok);
    EXPECT_EQ(fs.BundleVersion(kApp), "0.2.3");     // Nothing to go back to.
    EXPECT_TRUE(LoadState(fs, l).IsSkipped("0.2.3"));  // But never offered again.
    EXPECT_EQ(LoadState(fs, l).trial, "");
  }
}

TEST(UpdateMacInstall, EndTrialKeepsWhatTheBrowserMayStage) {
  FakeFs fs = Installed();
  const Layout l = TheLayout();
  Stage(fs, l, "0.2.3");
  ASSERT_TRUE(ApplyPending(fs, l, "0.2.2").changed);
  fs.Bundle(l.VersionBundle("0.1.0"), "0.1.0");     // An old leftover.
  fs.Bundle(l.VersionBundle("0.2.4"), "0.2.4");     // Newer: being staged.
  fs.Dirs(l.updates + "/app/0.2.5.partial");          // Being unpacked.
  EndTrial(fs, l, nullptr);
  EXPECT_FALSE(fs.Exists(l.VersionDir("0.1.0")));
  EXPECT_TRUE(fs.Exists(l.VersionDir("0.2.2")));
  EXPECT_TRUE(fs.Exists(l.VersionDir("0.2.4")));
  EXPECT_TRUE(fs.Exists(l.updates + "/app/0.2.5.partial"));
}

#if defined(__APPLE__)
// The real file system: atomic exchange of two folders with links inside.
TEST(UpdateMacInstall, PosixApplyAndRollBack) {
  namespace stdfs = std::filesystem;
  const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
  const stdfs::path dir =
      stdfs::temp_directory_path() / ("veyra_mac_install_" + std::to_string(stamp));
  auto make_bundle = [](const stdfs::path& b, const std::string& v) {
    stdfs::create_directories(b / "Contents/MacOS");
    stdfs::create_directories(b / "Contents/Frameworks/F.framework/Versions/A");
    ASSERT_TRUE(WriteFileAtomically(veyra::PathToUtf8(b / "Contents/MacOS/Veyra"), v));
    ::chmod((b / "Contents/MacOS/Veyra").c_str(), 0755);
    ASSERT_TRUE(WriteFileAtomically(
        veyra::PathToUtf8(b / "Contents/Frameworks/F.framework/Versions/A/F"), "lib " + v));
    stdfs::create_symlink("A", b / "Contents/Frameworks/F.framework/Versions/Current");
    stdfs::create_symlink("Versions/Current/F", b / "Contents/Frameworks/F.framework/F");
  };
  const std::string app = veyra::PathToUtf8(dir / "Applications/Veyra.app");
  const Layout l{app, veyra::PathToUtf8(dir / "Updates")};
  make_bundle(dir / "Applications/Veyra.app", "0.2.2");
  make_bundle(veyra::PathFromUtf8(l.VersionBundle("0.2.3")), "0.2.3");
  PosixFileSystem fs;
  ASSERT_TRUE(fs.WriteFile(l.VersionDir("0.2.3") + "/" + kCompleteMarker, "0.2.3"));
  ASSERT_TRUE(fs.WriteFile(l.PendingPath(), SerializePending("0.2.3")));
  ASSERT_TRUE(UpdateWaiting(fs, l, "0.2.2"));

  const Outcome o = ApplyPending(fs, l, "0.2.2");
  ASSERT_TRUE(o.changed) << o.error;
  std::string text;
  ASSERT_TRUE(fs.ReadFile(app + "/Contents/Frameworks/F.framework/F", &text));  // Through links.
  EXPECT_EQ(text, "lib 0.2.3");
  EXPECT_TRUE(stdfs::is_symlink(veyra::PathFromUtf8(app + "/Contents/Frameworks/F.framework/F")));
  EXPECT_EQ(::access((app + "/Contents/MacOS/Veyra").c_str(), X_OK), 0);
  ASSERT_TRUE(fs.ReadFile(l.VersionBundle("0.2.2") + "/Contents/MacOS/Veyra", &text));
  EXPECT_EQ(text, "0.2.2");
  EXPECT_FALSE(fs.Exists(l.Beside("0.2.3.new")));

  // Copying a tree keeps links as links (the cross-volume path).
  const std::string copy = veyra::PathToUtf8(dir / "copy.app");
  ASSERT_TRUE(fs.CopyTree(app, copy));
  EXPECT_TRUE(stdfs::is_symlink(veyra::PathFromUtf8(copy + "/Contents/Frameworks/F.framework/F")));
  EXPECT_EQ(::access((copy + "/Contents/MacOS/Veyra").c_str(), X_OK), 0);

  const Outcome back = RollBack(fs, l);
  ASSERT_TRUE(back.ok) << back.error;
  ASSERT_TRUE(fs.ReadFile(app + "/Contents/MacOS/Veyra", &text));
  EXPECT_EQ(text, "0.2.2");
  EXPECT_TRUE(LoadState(fs, l).IsSkipped("0.2.3"));
  std::error_code ec;
  stdfs::remove_all(dir, ec);
}
#endif
