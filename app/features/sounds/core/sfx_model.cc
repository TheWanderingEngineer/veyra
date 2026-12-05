#include "app/features/sounds/core/sfx_model.h"

namespace veyra::sounds {

namespace {

// Order = Event values.
constexpr EventInfo kEvents[kEventCount] = {
    {Event::kClick, "click", "Click a button", "Buttons and menu items in the sidebar.",
     Event::kClick, true, true, 45, Priority::kLow, 45, true},
    {Event::kTabOpen, "tabOpen", "Open a tab",
     "New tab, a link opened in a new tab, reopened tabs.", Event::kTabOpen, true, true, 75,
     Priority::kNormal, 70, false},
    {Event::kTabClose, "tabClose", "Close a tab",
     "The close button, the middle mouse button or Ctrl+W.", Event::kTabClose, true, true, 75,
     Priority::kNormal, 70, false},
    {Event::kTabSwitch, "tabSwitch", "Switch tabs", "Clicking another tab, Ctrl+Tab, tab search.",
     Event::kTabSwitch, true, true, 55, Priority::kLow, 60, false},
    {Event::kMenuOpen, "menuOpen", "Open a menu", "Menus, popovers and lists in the sidebar.",
     Event::kMenuOpen, true, true, 60, Priority::kLow, 60, true},
    {Event::kMenuClose, "menuClose", "Close a menu", "When a menu or popover goes away.",
     Event::kMenuClose, true, true, 45, Priority::kLow, 60, true},
    {Event::kPin, "pin", "Pin or unpin a tab", "Unpinning plays the same sound backwards.",
     Event::kPin, true, true, 75, Priority::kNormal, 120, false},
    {Event::kUnpin, "unpin", "Unpin a tab", "", Event::kPin, false, true, 75, Priority::kNormal,
     120, false},
    {Event::kBookmark, "bookmark", "Add a bookmark",
     "The star in the address field, Ctrl+D, the bookmarks manager.", Event::kBookmark, true, true,
     85, Priority::kHigh, 200, false},
    {Event::kDownload, "download", "Download finished", "A file finished downloading.",
     Event::kDownload, true, true, 90, Priority::kHigh, 300, false},
    {Event::kError, "error", "Something went wrong",
     "A download failed, or an error notice in the sidebar.", Event::kError, true, true, 80,
     Priority::kHigh, 250, true},
    {Event::kDrop, "drop", "Drop a tab", "A dragged tab or group lands.", Event::kDrop, true, true,
     70, Priority::kNormal, 120, true},
    {Event::kToggle, "toggle", "Flip a switch", "A switch or checkbox in the sidebar.",
     Event::kToggle, true, true, 45, Priority::kLow, 60, true},
};

constexpr PackInfo kPacks[kPackCount] = {
    {Pack::kSoft, "soft", "Soft clicks",
     "Muted, tactile taps, like a good keyboard. The quietest style."},
    {Pack::kGlass, "glass", "Glass", "Light, clear chimes with a short shimmer."},
    {Pack::kWood, "wood", "Wood", "Warm wooden knocks, like a small marimba."},
    {Pack::kTones, "tones", "Minimal tones", "Pure, rounded tones. Nothing else."},
    {Pack::kVeyra, "veyra", "Veyra", "Soft felt taps with a warm, quiet body."},
};

// The order Settings shows them in: the default first.
constexpr Pack kListedPacks[kPackCount] = {Pack::kVeyra, Pack::kSoft, Pack::kGlass, Pack::kWood,
                                           Pack::kTones};

float Taper(int v) {
  if (v <= 0) return 0;
  if (v >= kMaxVolume) return 1;
  const float x = static_cast<float>(v) / kMaxVolume;
  return x * x;
}

}  // namespace

const EventInfo& Info(Event e) {
  const int i = static_cast<int>(e);
  return kEvents[i >= 0 && i < kEventCount ? i : 0];
}

const PackInfo& Info(Pack p) {
  const int i = static_cast<int>(p);
  return kPacks[i >= 0 && i < kPackCount ? i : 0];
}

std::optional<Event> ParseEvent(std::string_view id) {
  for (const EventInfo& e : kEvents) {
    if (id == e.id) return e.event;
  }
  return std::nullopt;
}

std::optional<Pack> ParsePack(std::string_view id) {
  for (const PackInfo& p : kPacks) {
    if (id == p.id) return p.pack;
  }
  return std::nullopt;
}

const char* EventId(Event e) { return Info(e).id; }
const char* PackId(Pack p) { return Info(p).id; }

Pack ListedPack(int i) { return kListedPacks[i >= 0 && i < kPackCount ? i : 0]; }

Settings DefaultSettings() {
  Settings s;
  for (const EventInfo& e : kEvents) {
    s.events[static_cast<int>(e.event)] = {e.default_on, e.default_volume};
  }
  return s;
}

std::string EventOnPref(Event e) { return std::string("sounds.on.") + Info(Info(e).setting).id; }
std::string EventVolumePref(Event e) { return std::string("sounds.level.") + Info(Info(e).setting).id; }

Verdict Decide(const Settings& s, Event e, bool is_private, bool system_busy, bool preview) {
  if (s.volume <= 0) return Verdict::kSilent;
  if (preview) return Verdict::kPlay;
  if (!s.enabled) return Verdict::kDisabled;
  const EventSetting& es = s.For(e);
  if (!es.on || es.volume <= 0) return Verdict::kEventOff;
  if (is_private && !s.in_private) return Verdict::kPrivate;
  if (system_busy && s.quiet_when_busy) return Verdict::kBusy;
  return Verdict::kPlay;
}

float EventGain(const Settings& s, Event e) { return Taper(s.volume) * Taper(s.For(e).volume); }

std::array<bool, kEventCount> UiEvents(const Settings& s) {
  std::array<bool, kEventCount> out{};
  if (!s.enabled || s.volume <= 0) return out;
  for (const EventInfo& e : kEvents) {
    const EventSetting& es = s.For(e.event);
    out[static_cast<int>(e.event)] = e.from_ui && es.on && es.volume > 0;
  }
  return out;
}

}  // namespace veyra::sounds
