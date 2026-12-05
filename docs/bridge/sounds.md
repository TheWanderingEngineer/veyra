# sounds bridge

UI sound effects (SFX-001..SFX-006): short, quiet, synthesized sounds for tabs, menus, pins, dropped tabs, switches,
bookmarks, downloads and errors. **Off by default.** Code: `app/features/sounds/` (CEF-free core in `core/`: model,
gate, synthesizer, player, outputs), sidebar cues in `ui/src/lib/sounds.ts`, settings in `ui/src/pages/settings/SoundsSection.svelte`.

| Command | Args | Reply | Callers |
|---|---|---|---|
| `sounds.getSettings` | `{}` | `Settings` | sidebar, `veyra://settings` |
| `sounds.getState` | `{}` | `Settings` (the sidebar reads `ui`) | sidebar |
| `sounds.setSettings` | `{enabled?: bool, pack?: PackId, volume?: 0..100, private?: bool, quietWhenBusy?: bool, events?: {[EventId]: {on?: bool, volume?: 0..100}}}` | `Settings`; all or nothing (400 on any bad value, `unpin` is not settable: it follows `pin`); 403 from a private window | sidebar, `veyra://settings` |
| `sounds.reset` | `{}` | `Settings`: every `sounds.*` pref back to its default except `enabled`; 403 from a private window | sidebar, `veyra://settings` |
| `sounds.preview` | `{event: EventId, pack?: PackId}` | `{played: bool, reason?: Reason}` | sidebar, `veyra://settings` |
| `sounds.play` | `{event: "click" \| "menuOpen" \| "menuClose" \| "error" \| "drop" \| "toggle"}` | `{played: bool, reason?: Reason}`; other events 400 (they are native) | sidebar |

| Event | Data | When |
|---|---|---|
| `sounds.changed` | `Settings` | after any change of a `sounds.*` pref (one event per `setSettings` / `reset`) |

Types:

```ts
EventId = 'click' | 'tabOpen' | 'tabClose' | 'tabSwitch' | 'menuOpen' | 'menuClose' | 'pin' | 'unpin'
        | 'bookmark' | 'download' | 'error' | 'drop' | 'toggle'
PackId = 'veyra' | 'soft' | 'glass' | 'wood' | 'tones'   // Veyra (the default), Soft clicks, Glass, Wood, Minimal tones
Settings = {
  enabled: boolean, pack: PackId, volume: number /* 0..100 */, private: boolean, quietWhenBusy: boolean,
  events: {id: EventId, name: string, hint: string, on: boolean, volume: number, defaultVolume: number}[],  // no 'unpin'
  packs: {id: PackId, name: string, description: string}[],  // in display order: Veyra first
  ui: EventId[],       // what the sidebar should report: [] while off; else the on, non-zero
                       // click / menuOpen / menuClose / error / drop / toggle events
  available: boolean,  // false where there is no sound output (true on Windows and macOS)
  error: string,       // the last output error, "" if none
}
Reason = 'disabled' | 'eventOff' | 'silent' | 'private' | 'busy' | 'rate' | 'player'
```

## Prefs (per profile)

| Key | Type | Default |
|---|---|---|
| `sounds.enabled` | bool | `false` |
| `sounds.pack` | string | `veyra` (earlier versions: `soft`; a stored choice is kept, an unknown id falls back to the default) |
| `sounds.volume` | int 0..100 | `70` |
| `sounds.private` | bool | `false` (private windows make no sound) |
| `sounds.quietWhenBusy` | bool | `true` |
| `sounds.on.<event>` | bool | `true` (every listed event; `unpin` uses `pin`'s) |
| `sounds.level.<event>` | int 0..100 | per event: click 45, tabOpen / tabClose / pin 75, tabSwitch 55, menuOpen 60, menuClose 45, bookmark 85, download 90, error 80, drop 70, toggle 45 |

They are not on the `settings.set` allow-list; `veyra://settings` uses `sounds.setSettings`.

## Behavior

- **Where cues come from.** Native: tab events (`Feature::OnTabCreated / OnTabClosing / OnTabClosed / OnTabActivated /
  OnTabStripChanged`) mapped by `sounds::TabCues` (a window's first 800 ms — startup, session restore, a new or
  reopened window — are silent; a tab sounds closed at `OnTabClosing`, the moment it is closed and before its neighbour
  is activated, or at `OnTabClosed` if it closed by itself; the activation within 350 ms after opening or closing a
  tab is not a switch; a closing
  window is silent; a pinned flag that flips is `pin` / `unpin`), and other features through
  `FeatureHost::Cue(cue, is_private)` → `Feature::OnCue` (downloads: `download` when one completes, `error` when one is
  interrupted by a file, network or server error — not on cancel, quit or crash; bookmarks: `bookmark` when Ctrl+D or
  `bookmarks.add` creates a bookmark, not a folder). Sidebar (`sounds.play`): `click` (a button, menu item, option,
  tab-role or switch, not one with `aria-haspopup` (its menu has the sound), unless something else was cued in the
  same task: the click that closes a tab
  already has that sound), `menuOpen` / `menuClose` (every menu, popover and dropdown registered with
  `ui/src/lib/dismiss.ts`, once per task), `error` (an error toast in the sidebar), `drop` (a dragged tab or group
  lands), `toggle` (a switch or checkbox in the sidebar flips). The sidebar sends nothing for events not in `ui`, so
  while sound effects are off a click costs no message.
- **Decision** (`sounds::Decide`, then the gate): off → nothing; event off or at 0 → nothing; master volume 0 →
  nothing; a private window (`TabInfo::is_private`, `BridgeRequest::is_private`, the download's own flag) → nothing
  unless `private`; `quietWhenBusy` and Windows reports presentation mode, quiet hours, a locked screen, or a
  full-screen app or game that is not Veyra (`SHQueryUserNotificationState`, cached 2 s; Veyra's own full screen does
  not count) → nothing. System mute and the volume mixer apply as to any app (the stream is just quiet). Windows 11's
  Do Not Disturb switch itself is not exposed through a documented API; when Windows maps it to quiet hours it counts.
  macOS: no busy detection yet (Focus / Do Not Disturb has no public API for other apps' state), so `quietWhenBusy`
  has no effect there.
- **Rate limits** (`sounds::Gate`): the same event again within its minimum interval (45 ms click … 300 ms download)
  is dropped (drop 120 ms, toggle 60 ms); repeats within 500 ms get quieter (×0.82 each, down to ×0.45); at most 6
  low-priority (click, switch, menus, toggle) and 9 normal (tab open / close, pin, drop) cues per rolling second,
  high-priority ones (bookmark, download, error) always pass; a click within 250 ms after another cue is dropped. Then the synthesizer: a new instance of an event chokes the old one
  (6 ms release), at most 4 voices sound at once (the oldest is released), every sound ends by itself within ~1.1 s.
- **Previews** (`sounds.preview`, the palette's toggle): play even while sound effects or the event are off, in
  private windows and while busy; only the volumes apply (`silent` at master 0, `eventOff` at event volume 0) and a
  40 ms interval per event.
- **Gain**: master and event volume each on a squared taper, times the gate's repeat factor. At 100 / 100 sounds
  peak between about -15 dBFS (Veyra, a click or menu closing) and -4 dBFS (Glass / Tones, a finished download); at
  the defaults (70 / 45..90) between about -35 and -12 dBFS. Veyra and Soft clicks are the quietest styles: Veyra's
  peaks are at or under Soft's for every event, its loudness (K-weighted, loudest 100 ms) 2-4.5 dB above Soft's
  because its body rings longer (`tools/sounds/`).
- **Packs** (`sounds::Timbre`, `sfx_synth.cc`; gestures are shared, one key: every pitch is in the major pentatonic
  over the pack's base, so overlapping sounds are consonant). **Veyra** (default): a soft felt tap on D5 (587 Hz),
  partials 1 / 2 / 3 (amplitudes 1 / 0.22 / 0.06, decays 42 / 20 / 10 ms), a 6 ms smooth attack (a -43.5 dB toe
  within 0.25 ms, then smoothstep cubed; decay held until the attack ends), a quiet band-passed noise tap (1.8 kHz,
  Q 0.8, 4 ms), a 3.2 kHz low-pass. Measured: under 0.1 % of the energy above 3 kHz, the first millisecond 43-46 dB
  under the peak, single taps silent (-60 dB) within 150 ms, two-note gestures within 260 ms, bookmark / download /
  error within 480 ms. Soft clicks, Glass, Wood and Minimal tones keep their linear attacks.
- **Output** (`sounds::Output`, `sounds::Player`): its own WASAPI stream (shared mode, event driven, the endpoint's
  mix format, IAudioClient3 at ~3 ms when the driver offers it, else the default ~10 ms period; category "sound
  effects"; default *console* endpoint; audio session "Veyra sound effects", separate from ambient sounds, so the
  ambient player's ducking and volume never touch it and it never ducks ambient sounds). A sound is rendered into the
  very next buffer (a stopped stream is filled and started at once; a running one is topped up without waiting for
  its period). Measured on a 48 kHz device with a 10 ms engine period (fed silence): from the cue to its first frame
  in the device buffer 0.7–0.9 ms; what is heard adds the engine period and the hardware (about 10–20 ms in all;
  less where the driver offers IAudioClient3's shorter periods). The first start of a new stream wakes the endpoint
  (~80 ms measured), so opening the output also starts and stops it once with silence.
  The stream runs only while a voice sounds (+80 ms), so idle costs no wake-ups; the thread and the device are
  released after 5 minutes of silence and when sound effects are turned off, and opened again by the next sound (a
  changed default output is picked up then). With sound effects on, the output is opened 3 s after the profile
  starts, so the first sound is on time. One player per profile.
- **Output on macOS** (`sfx_output_device.cc`, `app/services/audio/coreaudio_output.h`): a CoreAudio AUHAL output
  unit on the system's sound-effects output (System Settings > Sound > "Play sound effects through"; it follows the
  default output unless the user picked another), in the device's own rate (no conversion), asking the device for a
  ~10 ms I/O period (480 frames at 48 kHz), event driven (each device cycle wakes the thread, at most two periods
  queued in a lock-free ring), "user interactive" QoS for the thread. Started only while a voice sounds, released
  after the idle time, as on Windows. A device that goes away, the default moving to another device or a rate change
  counts as lost (the next write opens the new one). No per-app mixer on macOS: system volume and mute apply.
  Measured on a MacBook Air (M2, built-in speakers, fed silence): opening ~100 ms the first time in a process, ~3 ms
  after; start 5-8 ms, first device pull 14-26 ms after the start; the speakers' own latency plus safety offset is
  ~23 ms, so a sound is heard about 35-50 ms after its cue (`lastLatencyMs` 37.7 ms, it includes the device latency).
- **Private windows** write nothing: `setSettings` / `reset` answer 403 there.
- **Palette**: `sounds.toggle` "Turn sound effects on or off" (category Media); turning them on plays a short
  confirmation.

## Test switches and hooks

- `--veyra-sounds-null-sink` (also `--veyra-ambient-null-sink`): render to a null output (10 ms period, real time,
  no device, nothing heard). `--veyra-sounds-silent-device`: the real device, fed only silence.
- In `VEYRA_TEST_HOOKS` builds and only with one of those switches (callers: sidebar, `veyra://settings`):
  `sounds.testCue {cue, private?}` (exactly what `FeatureHost::Cue` does), `sounds.testConfig {idleCloseMs?: 50..3600000,
  busy?: "busy" | "free" | "auto"}`, `sounds.testReset {}` (counters and gate), `sounds.testStats {}` →
  `{playerMade, threadAlive, outputOpen, device, running, sampleRate, periodFrames, triggers, frames, starts, opens,
  openFailures, peak, nonFinite, maxVoices, stolen, choked, lastLatencyMs, maxLatencyMs, cpuSeconds, previews,
  lastEvent, error, played: {[EventId]: n}, dropped: {[Reason]: n}}`. Nothing of this is stored or logged.
- Tests: `tests/unit/sounds_model_test.cc`, `tests/unit/sounds_synth_test.cc`, `tests/unit/sounds_veyra_test.cc` (the
  Veyra pack against its sound targets), `tests/unit/audio_ring_test.cc` (the macOS output's ring and period helpers),
  `tools/sounds/` (`veyra_sfx_render`: every pack and event to WAV files, with measurements),
  `tests/sounds/sounds_e2e.ps1` (Windows; on macOS run the app with the same switches and `node tests/sounds/sounds_cdp.mjs <port> ""`, see `docs/MAC_BUILD.md`).
