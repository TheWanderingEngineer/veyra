// The "settings" collection (docs/SYNC_PROTOCOL.md 13; requirement 18.2: device-local keys are
// never uploaded).
//
// Which prefs sync is an allow-list (IsSyncedSettingKey): appearance, search, Shields, privacy,
// tab sleeping, sound effects and ambient preferences, the bookmarks bar, "ask where to save",
// what a link click does (tabs.linkClick), custom keyboard shortcuts (shortcuts.win / shortcuts.mac: each device
// applies only its own platform's and passes the other along, KEY-002), the new tab page's background (newtab.background, a JSON mirror
// of the background keys of newtab.db; app/features/newtab/core/background_sync.h) and favorite live backgrounds
// (newtab.liveFavorites, merged mark by mark on arrival; app/features/newtab/core/live_favorites.h), and the Quick Wheel's settings
// (wheel.*, UI-060) while this device's own switch wheel.sync (never synced) is on.
// Everything else stays on the device, in particular window sizes and sidebar state, paths
// (downloads.directory), volumes (sounds.volume, sounds.level.*), state that is not a preference
// (ambient.lastMix/lastSource, palette.recentCommands), references to device-local libraries
// (ambient.defaultMix) and every key of features not listed (update channel, default browser,
// sync's own settings, profiles, hardware acceleration, newtab.backgroundSeen, ...). Keys added later are device-local
// until listed here. Downloaded records for keys that are not synced are ignored.
//
// Rules: per-key LWW by HLC (whole record). A key at its default value that was never synced is
// not uploaded, so a new device does not overwrite the account's choices; until the first
// CollectAll only downloaded values are applied. Downloaded values are type-checked and, for keys
// the settings page edits, validated (settings::ValidateSetting); a value this device cannot take
// stays in the record and is not echoed back. Values for prefs no feature registered yet are kept
// and applied once the key is registered.
//
// State: the merged record and the last local value per key in SyncMetaStore namespace
// "settings" (loaded at Start).

#pragma once

#include <memory>
#include <string_view>

#include "app/features/sync/collection_adapter.h"
#include "app/features/sync/collections/core/adapter_env.h"

namespace veyra::prefs {
class Prefs;
}

namespace veyra::sync {

class SyncMetaStore;

bool IsSyncedSettingKey(std::string_view key);

std::unique_ptr<CollectionAdapter> CreateSettingsAdapter(prefs::Prefs* prefs, std::shared_ptr<SyncMetaStore> meta,
                                                         AdapterEnv env);

}  // namespace veyra::sync
