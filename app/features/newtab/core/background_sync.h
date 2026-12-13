// The new tab page's background, the same on every device of a sync account (NTP-003; through the settings
// collection). CEF-free, unit tested (tests/unit/newtab_background_sync_test.cc).
//
// The background lives in newtab.db with the rest of the page's configuration, which is device-local. What is
// shared is mirrored into one pref, "newtab.background", that the settings collection syncs like any other
// (per-key last-writer-wins; settings_sync.h allow-list): a small JSON object of these config keys:
//   search.background, minimal.background, clock.background,  the choice for each layout (presets, scenes,
//   pomodoro.background, dashboard.background, zen.background,  "live:<id>"; never "image"; the last six since
//   split.background, agenda.background, cinema.background      round 37, NTP-008: older builds ignore them)
//   backdrop.dim, backdrop.blur, backdrop.brightness, backdrop.text   the adjustments that go with it
// Device-local on purpose: the layout itself ("style"), "backdrop.motion" (an animated scene or a video costs
// power; a laptop may want them still while the desktop plays them), "backdrop.imageTone" and the user's own
// image: it is up to 3 MiB and a sync record holds at most 256 KiB (SYNC_PROTOCOL 11), so the picture stays on the
// device that chose it ("Your own picture stays on this device"). Choosing it sends nothing; other devices keep
// the background they had, and removing it (the layout falls back to "none") sends nothing either.
//
// Each device remembers the last state it synced ("newtab.backgroundSeen", device-local), so it applies only the
// fields another device actually changed and sends only what its user changed:
//  - a local change of a synced key: pref = seen (or, the first time, every synced field of the local config)
//    with the changed fields replaced; seen = pref;
//  - the pref changes (another device; or it was found changed at start): every field that differs from seen is
//    applied to the local config (unknown live backgrounds and invalid values are skipped); seen = pref;
//  - "syncBackground" (newtab config, default on) off: neither happens, the device keeps its background. Turning
//    it on again adopts the account's background (every field of the pref), or sends this device's when the account
//    has none yet.
// A new device that has not changed anything sends nothing (its pref stays at its default ""), so it never
// overwrites the account's choice. 0.2.5 and older do not list "newtab.background": they ignore the record.

#pragma once

#include <functional>
#include <optional>
#include <string>
#include <string_view>

#include "app/features/newtab/core/newtab_config.h"

namespace veyra::newtab {

inline constexpr char kBackgroundPref[] = "newtab.background";
inline constexpr char kBackgroundSeenPref[] = "newtab.backgroundSeen";
inline constexpr char kSyncBackgroundKey[] = "syncBackground";

bool IsSyncedBackgroundKey(std::string_view key);

// Whether this build knows the live background |id| (its catalog). Null: any syntactically valid id.
using LiveKnown = std::function<bool(std::string_view id)>;

// The synced fields of |config| ("image" choices left out).
ConfigPatch SyncedFieldsOf(const Config& config);

// Canonical JSON of synced fields (sorted keys, then "v":1). Only synced keys are written.
std::string EncodeSyncedBackground(const ConfigPatch& fields);
// The valid synced fields of a pref value; "" or anything malformed gives none. Unknown keys, wrong types, values
// that do not validate, "image" and live backgrounds |known| rejects are dropped.
ConfigPatch DecodeSyncedBackground(std::string_view json, const LiveKnown& known = nullptr);

// A local change: |changed| holds the keys the user set (validated values), |before| the config before the change.
// Returns the new pref value (also the new "seen"), or nullopt if no synced field changes. Choices of "image", and
// a layout dropping back from "image" to "none" (the picture was removed), are not sent.
std::optional<std::string> OutgoingBackground(std::string_view seen_json, const ConfigPatch& changed,
                                              const Config& before, const Config& after);

// The pref changed: the fields of |pref_json| that differ from |seen_json| (all of them when nothing was seen yet)
// and from the local config.
ConfigPatch IncomingBackground(std::string_view seen_json, std::string_view pref_json, const Config& local,
                               const LiveKnown& known = nullptr);

// Sync turned on: every field of |pref_json| that differs from the local config.
ConfigPatch AdoptBackground(std::string_view pref_json, const Config& local, const LiveKnown& known = nullptr);

}  // namespace veyra::newtab
