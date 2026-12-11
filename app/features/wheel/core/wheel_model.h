// Quick Wheel (UI-060): hold the right mouse button on a page and a ring of actions opens at the pointer; move
// toward one and release to run it. This file is the CEF-free model: the contexts a wheel opens in, the catalog of
// actions, the default ring of each context, the stored settings and their validation.
//
// Contexts: what was under the pointer (CefContextMenuParams): selected text, a link, an image, a video, a Veyra
// page (veyra://), else the page itself. Each context has its own ordered action list.
//
// Layout: the enabled actions of a context go clockwise from the top, one wedge each, all the same size (2..8).
// The defaults have 8, so the four main directions stay the same everywhere (muscle memory): up = new tab (or
// "open in a new tab"), right = save to Vault, down = move to Stash, left = Back. An action that cannot run in the
// moment (Back with no history, Vault while signed out, Picture in Picture on a video that refuses it) is left
// out of that one ring rather than shown dead; the others then share the circle.
//
// Settings (prefs, all synced with the other settings through Veyra Sync unless kPrefSync is off on this device):
//   wheel.enabled     bool    on (default true)
//   wheel.holdMs      int     250 | 500 | 700 | 1000 | 1500 | 2000 (default 250)
//   wheel.activation  string  "release" (hover, then release; default) | "click" (the ring stays; click one)
//   wheel.labels      bool    icon and label (default true) / icon only
//   wheel.size        string  "comfortable" (default) | "compact"
//   wheel.fingers     bool    macOS trackpad: two fingers resting (no press) for the hold time open the wheel
//                     (default true; synced, Windows ignores it; core/finger_hold.h)
//   wheel.actions.<context>   the context's actions in ring order, comma-separated, a disabled one prefixed with
//                     "!" ("newTab,!history,vault,..."); always the complete list of the actions that context
//                     allows (NormalizeActions adds missing ones disabled at the end).
//   wheel.sync        bool    this device's "Sync Quick Wheel settings" switch (default true; never synced).
//
// Unit tested in tests/unit/wheel_model_test.cc.

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace veyra::wheel {

enum class Context : int { kPage = 0, kLink, kImage, kSelection, kVideo, kVeyra };
inline constexpr int kContextCount = 6;
inline constexpr std::string_view kContextNames[kContextCount] = {"page",      "link",  "image",
                                                                  "selection", "video", "veyra"};
std::string_view ContextName(Context c);
bool ParseContext(std::string_view name, Context* out);

// Wedges per ring.
inline constexpr int kMinWedges = 2;
inline constexpr int kMaxWedges = 8;

// Prefs.
inline constexpr char kPrefEnabled[] = "wheel.enabled";
inline constexpr char kPrefHoldMs[] = "wheel.holdMs";
inline constexpr char kPrefActivation[] = "wheel.activation";
inline constexpr char kPrefLabels[] = "wheel.labels";
inline constexpr char kPrefSize[] = "wheel.size";
inline constexpr char kPrefFingers[] = "wheel.fingers";
inline constexpr char kPrefSync[] = "wheel.sync";
inline constexpr char kPrefActionsPrefix[] = "wheel.actions.";
std::string ActionsPrefKey(Context c);

inline constexpr int kHoldChoicesMs[] = {250, 500, 700, 1000, 1500, 2000};
inline constexpr int kDefaultHoldMs = 250;
// The nearest allowed hold time (ties go to the shorter one).
int NormalizeHoldMs(int64_t ms);
bool IsValidActivation(std::string_view v);  // "release" | "click"
bool IsValidSize(std::string_view v);        // "comfortable" | "compact"

// True for a pref key this feature owns and Veyra Sync carries when kPrefSync is on (every wheel.* key but
// kPrefSync itself).
bool IsSyncedWheelKey(std::string_view key);

// One action of the catalog.
struct ActionInfo {
  std::string_view id;     // camelCase, stable (stored in prefs).
  std::string_view label;  // Short, shown under the icon.
  std::string_view icon;   // Icon name of the wheel page (ui/src/pages/wheel/icons.ts).
  uint32_t contexts;       // Bit (1 << Context) for each context it is offered in.
};
inline constexpr uint32_t Bit(Context c) { return 1u << static_cast<int>(c); }

const std::vector<ActionInfo>& Catalog();
const ActionInfo* FindAction(std::string_view id);
bool ActionAllowedIn(std::string_view id, Context c);
// The catalog's actions for |c|, in catalog order.
std::vector<std::string_view> ActionsFor(Context c);

struct Entry {
  std::string id;
  bool on = true;
};
// The default ring of |c| (8 enabled actions, then the rest of the context's catalog disabled).
std::vector<Entry> DefaultActions(Context c);
std::string DefaultActionsPref(Context c);
// |stored| read as a complete list for |c|: unknown, repeated or not-allowed ids dropped, the context's missing
// actions added disabled at the end, at most kMaxWedges enabled (later ones are turned off). Reads at most 1 KiB.
std::vector<Entry> ParseActions(std::string_view stored, Context c);
std::string SerializeActions(const std::vector<Entry>& entries);
std::string NormalizeActions(std::string_view stored, Context c);
// The enabled actions in ring order (at most kMaxWedges).
std::vector<std::string> EnabledActions(std::string_view stored, Context c);

// The ring's slots: every enabled action in ring order, each marked whether it can run in this moment. An action that
// cannot run keeps its slot (dimmed, not selectable), so slot i is always at i * 360 / count degrees: Back stays at
// the left whether or not the tab has history (muscle memory).
struct Slot {
  std::string id;
  bool available = true;
};
template <typename CanRun>
std::vector<Slot> RingSlots(std::string_view stored, Context c, CanRun&& can_run) {
  std::vector<Slot> out;
  for (std::string& id : EnabledActions(stored, c)) {
    const bool ok = can_run(id);
    out.push_back({std::move(id), ok});
  }
  return out;
}
// A ring is worth showing with at least kMinWedges slots and one that can run.
bool RingCanOpen(const std::vector<Slot>& slots);

// "Copy link at current time": the page's address with the time, for YouTube watch / shorts / youtu.be pages
// ("https://youtu.be/<id>?t=<seconds>"); "" for any other page (the action is then not offered).
std::string LinkAtTime(std::string_view page_url, double seconds);
bool SupportsLinkAtTime(std::string_view page_url);

// The text of a "Save quote to Vault" note: the quote, then where it came from.
std::string QuoteNote(std::string_view quote, std::string_view page_title, std::string_view page_url);
// A short title for that note (the quote's first words, at most |max_chars| characters, whole UTF-8 sequences).
std::string QuoteTitle(std::string_view quote, size_t max_chars = 60);

}  // namespace veyra::wheel
