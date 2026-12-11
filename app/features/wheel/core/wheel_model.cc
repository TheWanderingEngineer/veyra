#include "app/features/wheel/core/wheel_model.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>

namespace veyra::wheel {
namespace {

constexpr uint32_t kAll = (1u << kContextCount) - 1;
constexpr uint32_t P = Bit(Context::kPage);
constexpr uint32_t L = Bit(Context::kLink);
constexpr uint32_t I = Bit(Context::kImage);
constexpr uint32_t S = Bit(Context::kSelection);
constexpr uint32_t V = Bit(Context::kVideo);
constexpr uint32_t Y = Bit(Context::kVeyra);

// The catalog. Order = the order of the settings list's "more actions". Labels are short (they sit in a wedge);
// the settings page shows the longer title (ui/src/pages/settings/wheelModel.ts keeps the same ids).
const std::vector<ActionInfo>& BuildCatalog() {
  static const std::vector<ActionInfo> catalog = {
      // Anywhere.
      {"newTab", "New tab", "plus", kAll},
      {"back", "Back", "back", kAll},
      {"forward", "Forward", "forward", kAll},
      {"reload", "Reload", "reload", kAll},
      {"reopenClosed", "Reopen", "reopen", kAll},
      {"commandCenter", "Command", "command", kAll},
      {"history", "History", "history", kAll},
      {"downloads", "Downloads", "download", kAll},
      {"openVault", "Open Vault", "vault", kAll},
      {"openStash", "Open Stash", "stash", kAll},
      {"pinTab", "Pin", "pin", kAll},
      {"muteTab", "Mute", "mute", kAll},
      {"duplicateTab", "Duplicate", "duplicate", kAll},
      {"closeTab", "Close tab", "close", kAll},
      {"ghostTab", "Ghost tab", "ghost", kAll},
      {"privateWindow", "Private", "private", kAll},
      {"pomodoroToggle", "Focus", "timer", kAll},
      {"pomodoroSkip", "Skip", "skip", kAll},
      {"settings", "Settings", "settings", kAll},
      // The page (and a video's page).
      {"vaultPage", "Vault", "vault", P | V},
      {"stashPage", "Stash", "stash", P | V},
      {"screenshot", "Screenshot", "camera", P | V},
      {"sendPage", "Send", "send", P | V},
      {"copyPageLink", "Copy link", "link", P | V},
      {"bookmark", "Bookmark", "bookmark", P},
      {"readingList", "Read later", "glasses", P},
      {"translatePage", "Translate", "translate", P},
      {"find", "Find", "search", P | Y},
      // A link.
      {"openLinkTab", "New tab", "open", L},
      {"openLinkBackground", "Background", "layers", L},
      {"openLinkWindow", "New window", "window", L},
      {"openLinkPrivate", "Private", "private", L},
      {"copyLink", "Copy link", "link", L},
      {"vaultLink", "Vault", "vault", L},
      {"stashLink", "Stash", "stash", L},
      {"sendLink", "Send", "send", L},
      {"readingListLink", "Read later", "glasses", L},
      // An image.
      {"openImage", "Open", "image", I},
      {"copyImage", "Copy", "copy", I},
      {"saveImage", "Save", "save", I},
      {"copyImageAddress", "Address", "link", I},
      {"vaultImage", "Vault", "vault", I},
      {"stashImage", "Stash", "stash", I},
      // Selected text.
      {"searchText", "Search", "search", S},
      {"copyText", "Copy", "copy", S},
      {"translateText", "Translate", "translate", S},
      {"vaultQuote", "Vault", "vault", S},
      {"stashText", "Stash", "stash", S},
      // A video.
      {"pip", "Pop out", "pip", V},
      {"speed", "Speed", "speed", V},
      {"copyLinkAtTime", "Link at time", "clock", V},
  };
  return catalog;
}

// The default rings: clockwise from the top (N, NE, E, SE, S, SW, W, NW).
constexpr std::string_view kDefaults[kContextCount][kMaxWedges] = {
    // page
    {"newTab", "screenshot", "vaultPage", "sendPage", "stashPage", "reopenClosed", "back", "commandCenter"},
    // link
    {"openLinkTab", "openLinkBackground", "vaultLink", "sendLink", "stashLink", "copyLink", "back",
     "openLinkPrivate"},
    // image
    {"openImage", "copyImage", "vaultImage", "saveImage", "stashImage", "copyImageAddress", "back",
     "commandCenter"},
    // selection
    {"searchText", "translateText", "vaultQuote", "newTab", "stashText", "copyText", "back", "commandCenter"},
    // video
    {"pip", "speed", "vaultPage", "sendPage", "stashPage", "copyLinkAtTime", "back", "muteTab"},
    // veyra
    {"newTab", "reopenClosed", "openVault", "downloads", "openStash", "history", "back", "commandCenter"},
};

std::string_view Trim(std::string_view s) {
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
  return s;
}

// The value of query parameter |name| in |query| ("a=1&v=xyz"), or "".
std::string_view QueryParam(std::string_view query, std::string_view name) {
  size_t start = 0;
  while (start <= query.size()) {
    const size_t amp = query.find('&', start);
    const std::string_view part = query.substr(start, amp == std::string_view::npos ? std::string_view::npos
                                                                                     : amp - start);
    const size_t eq = part.find('=');
    if (eq != std::string_view::npos && part.substr(0, eq) == name) return part.substr(eq + 1);
    if (amp == std::string_view::npos) break;
    start = amp + 1;
  }
  return {};
}

bool IsVideoId(std::string_view id) {
  return id.size() >= 6 && id.size() <= 32 && std::all_of(id.begin(), id.end(), [](char c) {
           return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-' ||
                  c == '_';
         });
}

// The YouTube video id of |url|, or "".
std::string YouTubeId(std::string_view url) {
  std::string_view rest;
  if (url.rfind("https://", 0) == 0) {
    rest = url.substr(8);
  } else if (url.rfind("http://", 0) == 0) {
    rest = url.substr(7);
  } else {
    return {};
  }
  const size_t slash = rest.find_first_of("/?#");
  std::string host(rest.substr(0, slash));
  std::transform(host.begin(), host.end(), host.begin(), [](unsigned char c) { return std::tolower(c); });
  std::string_view path = slash == std::string_view::npos ? std::string_view() : rest.substr(slash);
  if (const size_t hash = path.find('#'); hash != std::string_view::npos) path = path.substr(0, hash);
  std::string_view query;
  if (const size_t q = path.find('?'); q != std::string_view::npos) {
    query = path.substr(q + 1);
    path = path.substr(0, q);
  }
  std::string_view id;
  if (host == "youtu.be") {
    id = path.size() > 1 ? path.substr(1) : std::string_view();
  } else if (host == "youtube.com" || host == "www.youtube.com" || host == "m.youtube.com" ||
             host == "music.youtube.com") {
    if (path == "/watch") {
      id = QueryParam(query, "v");
    } else if (path.rfind("/shorts/", 0) == 0) {
      id = path.substr(8);
    } else if (path.rfind("/live/", 0) == 0) {
      id = path.substr(6);
    }
  }
  if (const size_t s = id.find('/'); s != std::string_view::npos) id = id.substr(0, s);
  return IsVideoId(id) ? std::string(id) : std::string();
}

}  // namespace

std::string_view ContextName(Context c) {
  const int i = static_cast<int>(c);
  return i >= 0 && i < kContextCount ? kContextNames[i] : std::string_view("page");
}

bool ParseContext(std::string_view name, Context* out) {
  for (int i = 0; i < kContextCount; ++i) {
    if (kContextNames[i] == name) {
      *out = static_cast<Context>(i);
      return true;
    }
  }
  return false;
}

std::string ActionsPrefKey(Context c) { return std::string(kPrefActionsPrefix) + std::string(ContextName(c)); }

int NormalizeHoldMs(int64_t ms) {
  int best = kDefaultHoldMs;
  int64_t best_d = -1;
  for (int choice : kHoldChoicesMs) {
    const int64_t d = std::llabs(ms - choice);
    if (best_d < 0 || d < best_d) {
      best = choice;
      best_d = d;
    }
  }
  return best;
}

bool IsValidActivation(std::string_view v) { return v == "release" || v == "click"; }
bool IsValidSize(std::string_view v) { return v == "comfortable" || v == "compact"; }

bool IsSyncedWheelKey(std::string_view key) {
  if (key.rfind("wheel.", 0) != 0 || key == kPrefSync) return false;
  if (key == kPrefEnabled || key == kPrefHoldMs || key == kPrefActivation || key == kPrefLabels ||
      key == kPrefSize || key == kPrefFingers) {
    return true;
  }
  if (key.rfind(kPrefActionsPrefix, 0) == 0) {
    Context c;
    return ParseContext(key.substr(sizeof(kPrefActionsPrefix) - 1), &c);
  }
  return false;
}

const std::vector<ActionInfo>& Catalog() { return BuildCatalog(); }

const ActionInfo* FindAction(std::string_view id) {
  for (const ActionInfo& a : Catalog()) {
    if (a.id == id) return &a;
  }
  return nullptr;
}

bool ActionAllowedIn(std::string_view id, Context c) {
  const ActionInfo* a = FindAction(id);
  return a && (a->contexts & Bit(c)) != 0;
}

std::vector<std::string_view> ActionsFor(Context c) {
  std::vector<std::string_view> out;
  for (const ActionInfo& a : Catalog()) {
    if (a.contexts & Bit(c)) out.push_back(a.id);
  }
  return out;
}

std::vector<Entry> DefaultActions(Context c) {
  std::vector<Entry> out;
  for (std::string_view id : kDefaults[static_cast<int>(c)]) out.push_back({std::string(id), true});
  for (std::string_view id : ActionsFor(c)) {
    if (std::none_of(out.begin(), out.end(), [&](const Entry& e) { return e.id == id; })) {
      out.push_back({std::string(id), false});
    }
  }
  return out;
}

std::string DefaultActionsPref(Context c) { return SerializeActions(DefaultActions(c)); }

std::vector<Entry> ParseActions(std::string_view stored, Context c) {
  if (stored.size() > 1024) stored = stored.substr(0, 1024);
  std::vector<Entry> out;
  int enabled = 0;
  size_t start = 0;
  while (start <= stored.size()) {
    const size_t comma = stored.find(',', start);
    std::string_view part =
        Trim(stored.substr(start, comma == std::string_view::npos ? std::string_view::npos : comma - start));
    const bool off = !part.empty() && part.front() == '!';
    if (off) part.remove_prefix(1);
    if (ActionAllowedIn(part, c) &&
        std::none_of(out.begin(), out.end(), [&](const Entry& e) { return e.id == part; })) {
      const bool on = !off && enabled < kMaxWedges;
      if (on) ++enabled;
      out.push_back({std::string(part), on});
    }
    if (comma == std::string_view::npos) break;
    start = comma + 1;
  }
  for (std::string_view id : ActionsFor(c)) {
    if (std::none_of(out.begin(), out.end(), [&](const Entry& e) { return e.id == id; })) {
      out.push_back({std::string(id), false});
    }
  }
  return out;
}

std::string SerializeActions(const std::vector<Entry>& entries) {
  std::string out;
  for (const Entry& e : entries) {
    if (!out.empty()) out += ',';
    if (!e.on) out += '!';
    out += e.id;
  }
  return out;
}

std::string NormalizeActions(std::string_view stored, Context c) {
  return SerializeActions(ParseActions(stored, c));
}

std::vector<std::string> EnabledActions(std::string_view stored, Context c) {
  std::vector<std::string> out;
  for (const Entry& e : ParseActions(stored, c)) {
    if (e.on) out.push_back(e.id);
  }
  return out;
}

bool RingCanOpen(const std::vector<Slot>& slots) {
  if (slots.size() < static_cast<size_t>(kMinWedges)) return false;
  for (const Slot& s : slots) {
    if (s.available) return true;
  }
  return false;
}

bool SupportsLinkAtTime(std::string_view page_url) { return !YouTubeId(page_url).empty(); }

std::string LinkAtTime(std::string_view page_url, double seconds) {
  const std::string id = YouTubeId(page_url);
  if (id.empty()) return {};
  const long long t = std::isfinite(seconds) && seconds > 0 ? static_cast<long long>(std::floor(seconds)) : 0;
  return "https://youtu.be/" + id + "?t=" + std::to_string(t);
}

std::string QuoteTitle(std::string_view quote, size_t max_chars) {
  // Collapse whitespace, then cut at a character boundary (and a word boundary when there is one nearby).
  std::string flat;
  bool space = false;
  for (char ch : quote) {
    const bool ws = ch == ' ' || ch == '\n' || ch == '\r' || ch == '\t';
    if (ws) {
      space = !flat.empty();
      continue;
    }
    if (space) flat += ' ';
    space = false;
    flat += ch;
  }
  size_t chars = 0;
  size_t cut = flat.size();
  for (size_t i = 0; i < flat.size(); ++i) {
    if ((static_cast<unsigned char>(flat[i]) & 0xC0) == 0x80) continue;  // UTF-8 continuation byte.
    if (chars == max_chars) {
      cut = i;
      break;
    }
    ++chars;
  }
  if (cut == flat.size()) return flat.empty() ? std::string("Quote") : flat;
  std::string head = flat.substr(0, cut);
  const size_t sp = head.rfind(' ');
  if (sp != std::string::npos && sp > head.size() / 2) head.resize(sp);
  return head + "\xE2\x80\xA6";  // "…"
}

std::string QuoteNote(std::string_view quote, std::string_view page_title, std::string_view page_url) {
  std::string out(quote);
  while (!out.empty() && (out.back() == '\n' || out.back() == ' ' || out.back() == '\r')) out.pop_back();
  out += "\n\n\xE2\x80\x94 ";  // "— "
  out += page_title.empty() ? page_url : page_title;
  if (!page_title.empty() && !page_url.empty()) {
    out += "\n";
    out += page_url;
  }
  return out;
}

}  // namespace veyra::wheel
