#include "app/services/update/mac_install.h"

#include <cerrno>
#include <optional>

#include "app/services/update/package.h"
#include "app/services/update/version.h"

namespace veyra::update::mac {
namespace {

constexpr std::string_view kExecutableSuffix = "/Contents/MacOS/";

std::string_view Parent(std::string_view path) {
  const size_t slash = path.rfind('/');
  return slash == std::string_view::npos || slash == 0 ? std::string_view("/") : path.substr(0, slash);
}

std::string_view BaseName(std::string_view path) {
  const size_t slash = path.rfind('/');
  return slash == std::string_view::npos ? path : path.substr(slash + 1);
}

// |path| is |dir| or inside it.
bool IsInside(std::string_view path, std::string_view dir) {
  if (dir.empty()) return false;
  if (path == dir) return true;
  return path.size() > dir.size() && path.substr(0, dir.size()) == dir && path[dir.size()] == '/';
}

// Rename, or copy + remove across volumes.
bool MoveTree(FileSystem& fs, const std::string& from, const std::string& to) {
  const int rc = fs.Rename(from, to);
  if (rc == 0) return true;
  if (rc != EXDEV) return false;
  if (!fs.CopyTree(from, to)) {
    fs.RemoveTree(to);
    return false;
  }
  fs.RemoveTree(from);
  return true;
}

std::optional<std::string> ReadPending(FileSystem& fs, const Layout& l, bool* present) {
  std::string text;
  *present = fs.ReadFile(l.PendingPath(), &text);
  if (!*present) return std::nullopt;
  return ParsePending(text);
}

}  // namespace

std::string BundleFromExecutable(std::string_view exe) {
  const size_t at = exe.rfind(kExecutableSuffix);
  if (at == std::string_view::npos || at == 0) return {};
  const std::string_view name = exe.substr(at + kExecutableSuffix.size());
  if (name.empty() || name.find('/') != std::string_view::npos) return {};
  const std::string_view bundle = exe.substr(0, at);
  if (bundle.size() < 5 || bundle.substr(bundle.size() - 4) != ".app" || bundle.front() != '/') {
    return {};
  }
  return std::string(bundle);
}

std::string BundleExecutable(std::string_view bundle) {
  return std::string(bundle) + "/Contents/MacOS/Veyra";
}

std::string HelperExecutable(std::string_view bundle) {
  return std::string(bundle) + "/Contents/MacOS/" + kHelperName;
}

OffReason ClassifyLocation(const LocationFacts& f) {
  if (f.bundle.empty() || f.bundle.front() != '/') return OffReason::kNotInstalled;
  if (f.bundle.find("/AppTranslocation/") != std::string::npos || f.read_only_volume) {
    return OffReason::kTranslocated;
  }
  const std::string_view parent = Parent(f.bundle);
  const bool in_applications =
      IsInside(parent, "/Applications") ||
      (!f.home.empty() && f.home.front() == '/' && IsInside(parent, f.home + "/Applications"));
  if (!in_applications && !f.any_folder) return OffReason::kNotInstalled;
  if (!f.parent_writable || !f.bundle_writable) return OffReason::kNotWritable;
  return OffReason::kNone;
}

std::string Layout::StatePath() const { return updates + "/" + kInstallStateFile; }
std::string Layout::PendingPath() const { return updates + "/" + kPendingFile; }
std::string Layout::VersionDir(std::string_view v) const {
  return updates + "/" + kAppDir + "/" + std::string(v);
}
std::string Layout::VersionBundle(std::string_view v) const {
  return VersionDir(v) + "/" + kBundleName;
}
std::string Layout::HealthPath(std::string_view v) const {
  return updates + "/" + kHealthDir + "/" + std::string(v);
}
std::string Layout::LogPath() const { return updates + "/" + kLogFile; }
std::string Layout::LockPath() const { return updates + "/" + kLockFile; }
std::string Layout::Beside(std::string_view tag) const {
  return std::string(Parent(bundle)) + "/." + std::string(BaseName(bundle)) + "." + std::string(tag);
}

bool IsCompleteVersion(FileSystem& fs, const Layout& l, std::string_view version) {
  if (!IsVersion(version)) return false;
  std::string marker;
  return fs.ReadFile(l.VersionDir(version) + "/" + kCompleteMarker, &marker) && marker == version &&
         fs.Exists(BundleExecutable(l.VersionBundle(version)));
}

InstallState LoadState(FileSystem& fs, const Layout& l) {
  std::string text;
  return fs.ReadFile(l.StatePath(), &text) ? ParseInstallState(text) : InstallState{};
}

bool SaveState(FileSystem& fs, const Layout& l, const InstallState& s) {
  return fs.MakeDirs(l.updates) && fs.WriteFile(l.StatePath(), SerializeInstallState(s));
}

bool UpdateWaiting(FileSystem& fs, const Layout& l, std::string_view running_version) {
  bool present = false;
  const std::optional<std::string> v = ReadPending(fs, l, &present);
  const auto running = ParseVersion(running_version);
  if (!v || !running) return false;
  const auto staged = ParseVersion(*v);
  return staged && *staged > *running && !LoadState(fs, l).IsSkipped(*v) &&
         IsCompleteVersion(fs, l, *v);
}

Outcome ApplyPending(FileSystem& fs, const Layout& l, std::string_view running_version) {
  Outcome o;
  bool present = false;
  const std::optional<std::string> pending = ReadPending(fs, l, &present);
  if (!present) {
    o.ok = true;
    o.log.push_back("nothing to apply");
    return o;
  }
  fs.RemoveFile(l.PendingPath());  // Consumed whatever happens next.
  if (!pending) {
    o.ok = true;
    o.log.push_back("pending file is damaged; ignored");
    return o;
  }
  InstallState s = LoadState(fs, l);
  const std::string v = *pending;
  const std::string running(running_version);
  auto drop = [&](const std::string& why) {
    o.log.push_back("pending " + v + " " + why);
    if (v != s.previous) fs.RemoveTree(l.VersionDir(v));
    o.ok = true;
    return o;
  };
  const auto run = ParseVersion(running);
  const auto staged_version = ParseVersion(v);
  if (v == running) return drop("is already installed");
  if (s.IsSkipped(v)) return drop("was rolled back before; ignored");
  if (!run || !staged_version || !(*staged_version > *run)) {
    return drop("is not newer than " + running + "; ignored");
  }
  if (!IsCompleteVersion(fs, l, v)) return drop("is incomplete; ignored");

  // 1. The new bundle next to the installed one (same volume), then one
  //    atomic exchange: the installed path always names a complete bundle.
  const std::string staged = l.VersionBundle(v);
  const std::string beside = l.Beside(v + ".new");
  fs.RemoveTree(beside);
  if (!MoveTree(fs, staged, beside)) {
    o.error = "cannot move version " + v + " next to " + l.bundle;
    return o;
  }
  fs.ClearQuarantine(beside);
  std::string old_bundle = beside;  // After the exchange it holds the old bundle.
  if (fs.Swap(beside, l.bundle) != 0) {
    // No atomic exchange on this volume: two renames, undone on failure.
    old_bundle = l.Beside(running + ".old");
    fs.RemoveTree(old_bundle);
    if (fs.Rename(l.bundle, old_bundle) != 0) {
      MoveTree(fs, beside, staged);
      o.error = "cannot replace " + l.bundle;
      return o;
    }
    if (fs.Rename(beside, l.bundle) != 0) {
      fs.Rename(old_bundle, l.bundle);
      MoveTree(fs, beside, staged);
      o.error = "cannot replace " + l.bundle;
      return o;
    }
  }
  o.log.push_back("installed " + v + " in place of " + running);

  // 2. Keep the old bundle as the previous version (N-1) for a rollback.
  std::string kept;
  if (run) {
    const std::string dir = l.VersionDir(running);
    fs.RemoveTree(dir);
    if (fs.MakeDirs(dir) && MoveTree(fs, old_bundle, l.VersionBundle(running)) &&
        fs.WriteFile(dir + "/" + kCompleteMarker, running)) {
      kept = running;
    } else {
      o.log.push_back("could not keep " + running + " for a rollback");
      fs.RemoveTree(old_bundle);
      fs.RemoveTree(dir);
    }
  }
  fs.RemoveTree(l.VersionDir(v));  // Only the marker is left there.
  if (!s.previous.empty() && s.previous != kept) fs.RemoveTree(l.VersionDir(s.previous));

  s.previous = kept;
  s.current = v;
  s.trial = v;
  s.trial_launches = 0;
  if (!SaveState(fs, l, s)) o.log.push_back("cannot save install.state");
  o.ok = true;
  o.changed = true;
  o.version = v;
  return o;
}

Outcome RollBack(FileSystem& fs, const Layout& l) {
  Outcome o;
  InstallState s = LoadState(fs, l);
  const std::string bad = s.current;
  const std::string prev = s.previous;
  auto skip_bad = [&]() {
    if (IsVersion(bad) && !s.IsSkipped(bad)) {
      s.skipped.push_back(bad);
      if (s.skipped.size() > kMaxSkipped) s.skipped.erase(s.skipped.begin());
    }
    s.trial.clear();
    s.trial_launches = 0;
  };
  if (prev.empty() || !IsCompleteVersion(fs, l, prev)) {
    skip_bad();  // Never offered again, even though it stays installed.
    SaveState(fs, l, s);
    o.error = "no previous version to go back to";
    return o;
  }
  const std::string prev_bundle = l.VersionBundle(prev);
  fs.ClearQuarantine(prev_bundle);
  if (fs.Swap(prev_bundle, l.bundle) == 0) {
    fs.RemoveTree(l.VersionDir(prev));  // Now holds the failed bundle.
  } else {
    const std::string bad_at = l.Beside((IsVersion(bad) ? bad : std::string("failed")) + ".bad");
    fs.RemoveTree(bad_at);
    if (fs.Rename(l.bundle, bad_at) != 0) {
      o.error = "cannot move the failed version away";
      return o;
    }
    if (!MoveTree(fs, prev_bundle, l.bundle)) {
      fs.Rename(bad_at, l.bundle);
      o.error = "cannot put " + prev + " back";
      return o;
    }
    fs.RemoveTree(bad_at);
    fs.RemoveTree(l.VersionDir(prev));
  }
  o.log.push_back("rolled back " + (bad.empty() ? std::string("<unknown>") : bad) + " to " + prev);
  skip_bad();
  s.current = prev;
  s.previous.clear();
  if (!SaveState(fs, l, s)) o.log.push_back("cannot save install.state");
  o.ok = true;
  o.changed = true;
  o.version = prev;
  return o;
}

void EndTrial(FileSystem& fs, const Layout& l, std::vector<std::string>* log) {
  InstallState s = LoadState(fs, l);
  if (!s.trial.empty()) {
    if (log) log->push_back(s.trial + " reported healthy");
    s.trial.clear();
    s.trial_launches = 0;
    SaveState(fs, l, s);
  }
  // Old version folders only: never the previous version, and nothing the
  // running browser may be staging right now (newer versions, *.partial).
  bool present = false;
  const std::optional<std::string> pending = ReadPending(fs, l, &present);
  const auto current = ParseVersion(s.current);
  for (const std::string& name : fs.List(l.updates + "/" + kAppDir)) {
    const auto v = ParseVersion(name);
    if (!v || !current || *v > *current) continue;
    if (name == s.previous || (pending && name == *pending)) continue;
    fs.RemoveTree(l.updates + "/" + kAppDir + "/" + name);
  }
}

}  // namespace veyra::update::mac
