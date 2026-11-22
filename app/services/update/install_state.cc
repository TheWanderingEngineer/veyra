#include "app/services/update/install_state.h"

#include <algorithm>

#include "app/services/update/crypto.h"
#include "app/services/update/sha256.h"
#include "app/services/update/version.h"

namespace veyra::update {
namespace {

// Calls |fn(key, value)| for every "key<TAB>value" line.
template <typename Fn>
void ForEachPair(std::string_view text, Fn&& fn) {
  while (!text.empty()) {
    const size_t nl = text.find('\n');
    std::string_view line = text.substr(0, nl);
    text = nl == std::string_view::npos ? std::string_view() : text.substr(nl + 1);
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    const size_t tab = line.find('\t');
    if (tab == std::string_view::npos) continue;
    fn(line.substr(0, tab), line.substr(tab + 1));
  }
}

std::string VersionOrEmpty(std::string_view v) {
  return IsVersion(v) ? std::string(v) : std::string();
}

}  // namespace

bool InstallState::IsSkipped(std::string_view version) const {
  return std::find(skipped.begin(), skipped.end(), version) != skipped.end();
}

std::string SerializeInstallState(const InstallState& s) {
  std::string out = "format\t1\n";
  out += "current\t" + s.current + "\n";
  out += "previous\t" + s.previous + "\n";
  out += "trial\t" + s.trial + "\n";
  out += "trial_launches\t" + std::to_string(s.trial_launches) + "\n";
  for (const std::string& v : s.skipped) out += "skipped\t" + v + "\n";
  return out;
}

InstallState ParseInstallState(std::string_view text) {
  InstallState s;
  ForEachPair(text, [&](std::string_view key, std::string_view value) {
    if (key == "current") {
      s.current = VersionOrEmpty(value);
    } else if (key == "previous") {
      s.previous = VersionOrEmpty(value);
    } else if (key == "trial") {
      s.trial = VersionOrEmpty(value);
    } else if (key == "trial_launches") {
      int n = 0;
      for (char c : value) {
        if (c < '0' || c > '9' || n > 1000) {
          n = 0;
          break;
        }
        n = n * 10 + (c - '0');
      }
      s.trial_launches = n;
    } else if (key == "skipped" && IsVersion(value) && !s.IsSkipped(value) &&
               s.skipped.size() < kMaxSkipped) {
      s.skipped.emplace_back(value);
    }
  });
  return s;
}

std::string SerializePending(std::string_view version) {
  return "version\t" + std::string(version) + "\n";
}

std::optional<std::string> ParsePending(std::string_view text) {
  std::optional<std::string> out;
  ForEachPair(text, [&](std::string_view key, std::string_view value) {
    if (key == "version" && IsVersion(value)) out = std::string(value);
  });
  return out;
}

LaunchDecision DecideLaunch(const LaunchInputs& in) {
  LaunchDecision d;
  InstallState& s = d.state;
  s = in.state;
  auto complete = [&](const std::string& v) { return !v.empty() && in.is_complete(v); };

  // 1. Apply a staged update ("apply on restart", UPD-001). Never while a
  //    browser of this install runs: it would switch versions under it.
  if (in.pending && !in.browser_running) {
    d.consume_pending = true;
    const std::string& v = *in.pending;
    if (v == s.current) {
      d.log.push_back("pending " + v + " is already current");
    } else if (s.IsSkipped(v)) {
      d.log.push_back("pending " + v + " was rolled back before; ignored");
    } else if (!complete(v)) {
      d.log.push_back("pending " + v + " is incomplete; ignored");
    } else {
      if (!s.current.empty()) s.previous = s.current;
      s.current = v;
      s.trial = v;
      s.trial_launches = 0;
      d.state_changed = true;
      d.log.push_back("applied " + v + (s.previous.empty() ? "" : " (previous " + s.previous + ")"));
    }
  }

  // 2. Probation of a freshly applied version (crash loop -> rollback, UPD-004).
  if (!s.trial.empty() && !in.browser_running) {
    if (s.trial != s.current) {
      s.trial.clear();
      s.trial_launches = 0;
      d.state_changed = true;
    } else if (in.is_healthy(s.trial)) {
      d.log.push_back(s.trial + " reported healthy");
      s.trial.clear();
      s.trial_launches = 0;
      d.state_changed = true;
    } else if (s.trial_launches >= kMaxTrialLaunches) {
      const std::string bad = s.trial;
      if (!s.IsSkipped(bad)) {
        s.skipped.push_back(bad);
        if (s.skipped.size() > kMaxSkipped) s.skipped.erase(s.skipped.begin());
      }
      if (complete(s.previous)) {
        d.log.push_back("rolled back " + bad + " to " + s.previous + " after " +
                        std::to_string(s.trial_launches) + " launches without a healthy start");
        s.current = s.previous;
        s.previous.clear();
      } else {
        d.log.push_back(bad + " is crash looping but no previous version is available");
      }
      s.trial.clear();
      s.trial_launches = 0;
      d.state_changed = true;
    } else {
      ++s.trial_launches;
      d.state_changed = true;
    }
  }

  // 3. Repair: a missing or broken current version falls back to previous.
  if (!complete(s.current) && complete(s.previous)) {
    d.log.push_back("current " + (s.current.empty() ? std::string("<none>") : s.current) +
                    " is not runnable; using " + s.previous);
    s.current = s.previous;
    s.previous.clear();
    s.trial.clear();
    s.trial_launches = 0;
    d.state_changed = true;
  }

  if (complete(s.current)) d.launch = s.current;
  for (const std::string* v : {&s.current, &s.previous}) {
    if (!v->empty()) d.keep.push_back(*v);
  }
  // A pending version that could not be applied now (browser running) stays.
  if (in.pending && in.browser_running) d.keep.push_back(*in.pending);
  return d;
}

std::string InstanceMutexName(std::string_view install_root) {
  std::string folded(install_root);
  for (char& c : folded) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    if (c == '/') c = '\\';
  }
  while (!folded.empty() && folded.back() == '\\') folded.pop_back();
  const Sha256Digest d = Sha256Of(folded);
  return "Veyra.Install." + ToHex(d.data(), 12);
}

}  // namespace veyra::update
