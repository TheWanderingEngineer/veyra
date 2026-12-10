#include "app/core/tabs/tab_sleep.h"

#include <algorithm>
#include <cmath>
#include <set>

namespace veyra::tabs {
namespace {

char Lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

bool StartsWithNoCase(std::string_view s, std::string_view prefix) {
  if (s.size() < prefix.size()) return false;
  for (size_t i = 0; i < prefix.size(); ++i) {
    if (Lower(s[i]) != prefix[i]) return false;
  }
  return true;
}

bool IsSpace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; }

bool IsAlnum(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

std::string ToLower(std::string_view s) {
  std::string out(s);
  for (char& c : out) c = Lower(c);
  return out;
}

// Host part of "host[:port]" or "[v6]:port" (lowercased; "" if malformed).
std::string HostOfAuthority(std::string_view authority) {
  if (const size_t at = authority.rfind('@'); at != std::string_view::npos) {
    authority.remove_prefix(at + 1);
  }
  if (!authority.empty() && authority[0] == '[') {
    const size_t close = authority.find(']');
    return close == std::string_view::npos ? std::string() : ToLower(authority.substr(0, close + 1));
  }
  return ToLower(authority.substr(0, authority.find(':')));
}

bool HostMatches(std::string_view host, std::string_view site) {
  if (site.empty() || host.size() < site.size()) return false;
  if (host == site) return true;
  return host.substr(host.size() - site.size()) == site &&
         host[host.size() - site.size() - 1] == '.';
}

std::string FormatCoordinate(double v) {
  if (!std::isfinite(v) || v < 0) v = 0;
  if (v > 1e7) v = 1e7;
  return std::to_string(static_cast<int64_t>(std::llround(v)));
}

}  // namespace

// ----------------------------------------------------------------- timeout

bool IsValidSleepAfter(std::string_view choice) {
  return std::find(kSleepAfterChoices.begin(), kSleepAfterChoices.end(), choice) !=
         kSleepAfterChoices.end();
}

int AutoSleepMinutes(uint64_t installed_ram_bytes) {
  constexpr uint64_t kGiB = 1024ull * 1024 * 1024;
  if (installed_ram_bytes == 0 || installed_ram_bytes <= 12 * kGiB) return 15;
  if (installed_ram_bytes < 28 * kGiB) return 30;
  return 60;
}

int SleepAfterMinutes(std::string_view choice, uint64_t installed_ram_bytes) {
  if (choice == "off") return 0;
  if (choice != "auto" && IsValidSleepAfter(choice)) {
    int minutes = 0;
    for (char c : choice) minutes = minutes * 10 + (c - '0');
    return minutes;
  }
  return AutoSleepMinutes(installed_ram_bytes);
}

// ------------------------------------------------------------------- sites

std::string SleepHostOf(std::string_view url) {
  std::string_view rest;
  if (StartsWithNoCase(url, "https://")) {
    rest = url.substr(8);
  } else if (StartsWithNoCase(url, "http://")) {
    rest = url.substr(7);
  } else if (StartsWithNoCase(url, "file://")) {
    rest = url.substr(7);
  } else {
    return {};
  }
  return HostOfAuthority(rest.substr(0, rest.find_first_of("/?#\\")));
}

std::string NormalizeSite(std::string_view input) {
  while (!input.empty() && IsSpace(input.front())) input.remove_prefix(1);
  while (!input.empty() && IsSpace(input.back())) input.remove_suffix(1);
  if (input.empty() || input.size() > 2048) return {};
  std::string host;
  if (const size_t scheme = input.find("://"); scheme != std::string_view::npos) {
    std::string_view rest = input.substr(scheme + 3);
    host = HostOfAuthority(rest.substr(0, rest.find_first_of("/?#\\")));
  } else {
    // Bare host, maybe with a port or path: "example.com/x", "localhost:3000".
    host = HostOfAuthority(input.substr(0, input.find_first_of("/?#\\")));
  }
  while (!host.empty() && host.back() == '.') host.pop_back();
  if (host.empty() || host.size() > kMaxSiteBytes) return {};
  const bool ipv6 = host.front() == '[';
  if (ipv6 && (host.size() < 3 || host.back() != ']')) return {};
  for (size_t i = 0; i < host.size(); ++i) {
    const char c = host[i];
    const bool ok = IsAlnum(c) || c == '.' || c == '-' || c == '_' ||
                    (ipv6 && (c == ':' || (c == '[' && i == 0) ||
                              (c == ']' && i == host.size() - 1)));
    if (!ok) return {};
  }
  if (host.front() == '.' || host.find("..") != std::string::npos) return {};
  return host;
}

std::vector<std::string> ParseSiteList(std::string_view stored) {
  std::vector<std::string> out;
  std::set<std::string> seen;
  size_t pos = 0;
  while (pos <= stored.size() && out.size() < kMaxNeverSleepSites) {
    const size_t end = std::min(stored.find('\n', pos), stored.size());
    std::string site = NormalizeSite(stored.substr(pos, end - pos));
    if (!site.empty() && seen.insert(site).second) out.push_back(std::move(site));
    pos = end + 1;
  }
  return out;
}

std::string JoinSiteList(const std::vector<std::string>& sites) {
  std::string out;
  for (const std::string& s : sites) {
    if (!out.empty()) out += '\n';
    out += s;
  }
  return out;
}

bool SiteListMatches(std::string_view url, const std::vector<std::string>& sites) {
  if (sites.empty()) return false;
  const std::string host = SleepHostOf(url);
  if (host.empty()) return false;
  return std::any_of(sites.begin(), sites.end(),
                     [&](const std::string& site) { return HostMatches(host, site); });
}

// --------------------------------------------------------------- URL rules

bool IsSleepableUrl(std::string_view url) {
  if (url.empty() || url.size() > 2 * 1024 * 1024) return false;
  for (std::string_view scheme : {"https://", "http://", "file://", "veyra://"}) {
    if (StartsWithNoCase(url, scheme)) return url.size() > scheme.size();
  }
  return StartsWithNoCase(url, "data:");
}

bool NeedsPageProbe(std::string_view url) {
  return IsSleepableUrl(url) && !StartsWithNoCase(url, "veyra://");
}

bool CanRestoreScroll(std::string_view url) {
  return StartsWithNoCase(url, "https://") || StartsWithNoCase(url, "http://");
}

// ----------------------------------------------------------------- outcome

std::string_view SleepOutcomeName(SleepOutcome outcome) {
  switch (outcome) {
    case SleepOutcome::kSlept: return "slept";
    case SleepOutcome::kUnknownTab: return "unknown-tab";
    case SleepOutcome::kActive: return "active";
    case SleepOutcome::kNotLoaded: return "not-loaded";
    case SleepOutcome::kUnsupportedPage: return "unsupported-page";
    case SleepOutcome::kPinned: return "pinned";
    case SleepOutcome::kNeverSleepSite: return "never-sleep-site";
    case SleepOutcome::kCapturing: return "capturing";
    case SleepOutcome::kPlayingMedia: return "playing-media";
    case SleepOutcome::kUnsavedInput: return "unsaved-input";
    case SleepOutcome::kDevTools: return "devtools";
    case SleepOutcome::kProbeFailed: return "probe-failed";
    case SleepOutcome::kBusyPage: return "busy-page";
    case SleepOutcome::kKeptAwake: return "kept-awake";
  }
  return "unknown";
}

// -------------------------------------------------------------- page check

SleepOutcome DecideAfterProbe(const PageProbe& probe, bool manual_single) {
  if (!probe.ok) return SleepOutcome::kProbeFailed;
  if (probe.live_stream) return SleepOutcome::kCapturing;
  if (probe.dirty_form || (probe.beforeunload && probe.typed)) return SleepOutcome::kUnsavedInput;
  if (!manual_single && (probe.audible || probe.picture_in_picture)) {
    return SleepOutcome::kPlayingMedia;
  }
  return SleepOutcome::kSlept;
}

std::string ProbeScript() {
  // Runs in an isolated world: DOM state is shared with the page, its
  // JavaScript (and any patched prototypes) is not. Audible = playing, not
  // muted, volume > 0 (a muted background video does not keep a tab awake).
  // Live stream: a camera/microphone/screen capture preview or a call
  // (CEF 158 does not report capture for Chrome-style tabs, so the DOM
  // is the signal).
  // Edited fields: text-like inputs and textareas whose non-empty value
  // differs from the markup's, changed checkboxes/radios/selects, chosen
  // files. Search boxes are ignored (sites fill them from the query).
  return R"JS((() => {
  const r = {a: false, p: !!document.pictureInPictureElement, c: false, f: false,
             x: Math.round(scrollX), y: Math.round(scrollY)};
  const skip = ['hidden', 'submit', 'button', 'reset', 'image', 'range', 'color', 'search'];
  const docs = [document];
  for (let i = 0; i < docs.length && i < 32; i++) {
    const d = docs[i];
    for (const m of d.querySelectorAll('video, audio')) {
      if (!m.paused && !m.ended && !m.muted && m.volume > 0) r.a = true;
      const s = m.srcObject;
      if (s && typeof s.getTracks === 'function' &&
          s.getTracks().some((t) => t.readyState === 'live')) r.c = true;
    }
    for (const e of d.querySelectorAll('input, textarea, select')) {
      if (e.disabled) continue;
      const t = (e.type || '').toLowerCase();
      if (e.tagName === 'SELECT') {
        for (const o of e.options) if (o.selected !== o.defaultSelected) r.f = true;
      } else if (t === 'checkbox' || t === 'radio') {
        if (e.checked !== e.defaultChecked) r.f = true;
      } else if (t === 'file') {
        if (e.files && e.files.length) r.f = true;
      } else if (!skip.includes(t) && !e.readOnly) {
        if (e.value !== e.defaultValue && e.value.trim() !== '') r.f = true;
      }
    }
    for (const f of d.querySelectorAll('iframe, frame')) {
      try { if (f.contentDocument) docs.push(f.contentDocument); } catch (_) {}
    }
  }
  return r;
})())JS";
}

std::string ScrollRestoreScript(double x, double y) {
  return "(() => {"
         " const x = " + FormatCoordinate(x) + ", y = " + FormatCoordinate(y) + ";"
         " let n = 0, stop = false;"
         " const quit = () => { stop = true; };"
         " for (const t of ['wheel', 'keydown', 'mousedown', 'touchstart'])"
         "   addEventListener(t, quit, {once: true, capture: true, passive: true});"
         " const go = () => {"
         "   if (stop) return;"
         "   scrollTo(x, y);"
         "   if ((Math.abs(scrollY - y) > 1 || Math.abs(scrollX - x) > 1) && ++n < 20)"
         "     setTimeout(go, 250);"
         " };"
         " go();"
         " return {x: Math.round(scrollX), y: Math.round(scrollY)};"
         "})()";
}

// -------------------------------------------------------------- scheduling

std::optional<SleepOutcome> AutomaticExemption(const SleepCandidate& tab,
                                               const SleepPolicy& policy,
                                               int64_t now_ms) {
  if (tab.sleeping) return SleepOutcome::kNotLoaded;
  if (tab.active) return SleepOutcome::kActive;
  if (!IsSleepableUrl(tab.url)) return SleepOutcome::kUnsupportedPage;
  if (tab.keep_awake) return SleepOutcome::kKeptAwake;
  if (tab.pinned && !policy.sleep_pinned) return SleepOutcome::kPinned;
  if (SiteListMatches(tab.url, policy.never_sleep_sites)) return SleepOutcome::kNeverSleepSite;
  if (tab.capturing) return SleepOutcome::kCapturing;
  if (tab.retry_after_ms > now_ms) return SleepOutcome::kProbeFailed;
  return std::nullopt;
}

namespace {

// Eligible tabs (by AutomaticExemption), least recently used first.
std::vector<const SleepCandidate*> EligibleByAge(const std::vector<SleepCandidate>& tabs,
                                                 const SleepPolicy& policy, int64_t now_ms) {
  std::vector<const SleepCandidate*> out;
  if (policy.timeout_ms <= 0) return out;
  for (const SleepCandidate& t : tabs) {
    if (!AutomaticExemption(t, policy, now_ms)) out.push_back(&t);
  }
  std::stable_sort(out.begin(), out.end(), [](const SleepCandidate* a, const SleepCandidate* b) {
    return a->inactive_since_ms < b->inactive_since_ms;
  });
  return out;
}

}  // namespace

std::vector<int> DueForSleep(const std::vector<SleepCandidate>& tabs,
                             const SleepPolicy& policy, int64_t now_ms) {
  std::vector<int> out;
  for (const SleepCandidate* t : EligibleByAge(tabs, policy, now_ms)) {
    if (now_ms - t->inactive_since_ms >= policy.timeout_ms) out.push_back(t->id);
  }
  return out;
}

std::optional<int64_t> NextSleepDue(const std::vector<SleepCandidate>& tabs,
                                    const SleepPolicy& policy, int64_t now_ms) {
  if (policy.timeout_ms <= 0) return std::nullopt;
  std::optional<int64_t> next;
  for (const SleepCandidate& t : tabs) {
    // A refused tab comes back when its back-off ends (or its timeout, if
    // that is later); other exemptions only change with a tab event.
    const std::optional<SleepOutcome> why = AutomaticExemption(t, policy, now_ms);
    if (why && *why != SleepOutcome::kProbeFailed) continue;
    const int64_t due = std::max(t.inactive_since_ms + policy.timeout_ms, t.retry_after_ms);
    if (!next || due < *next) next = due;
  }
  return next;
}

size_t PressureBatchSize(size_t eligible) {
  if (eligible == 0) return 0;
  return std::clamp<size_t>((eligible + 2) / 3, 1, 4);
}

std::vector<int> PressureVictims(const std::vector<SleepCandidate>& tabs,
                                 const SleepPolicy& policy, int64_t now_ms,
                                 int64_t min_inactive_ms) {
  std::vector<const SleepCandidate*> eligible = EligibleByAge(tabs, policy, now_ms);
  const size_t batch = PressureBatchSize(eligible.size());
  std::vector<int> out;
  for (const SleepCandidate* t : eligible) {
    if (out.size() >= batch) break;
    if (now_ms - t->inactive_since_ms >= min_inactive_ms) out.push_back(t->id);
  }
  return out;
}

}  // namespace veyra::tabs
