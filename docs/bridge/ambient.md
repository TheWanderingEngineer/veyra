# ambient bridge

The built-in ambient sound player (AMB-001..AMB-013): `app/features/ambient/`. One player per profile (PRF-001),
independent of web pages: it keeps playing across tab and window switches and while tabs close, and stops when the
profile's last window closes. Playback is native, in the browser process, on its own audio thread; the sounds are
synthesized there (no files, no network). UI: the sidebar footer button (`ui/src/components/ambient/AmbientButton.svelte` + `control.ts`),
the mini-player (`AmbientPopover.svelte`, lazy) and the settings section (`ui/src/pages/settings/AmbientSection.svelte`,
registered in `sections.ts`).

## Commands

| Command | Args | Reply | Callers |
|---|---|---|---|
| `ambient.getState` | `{}` | `State` | sidebar |
| `ambient.toggle` | `{}` | `State` | sidebar (footer button; also the `ambient.toggle` palette command) |
| `ambient.play` | `{preset: string}` \| `{mixId: number}` \| `{mix: MixArg}` \| `{}` | `State` | sidebar |
| `ambient.pause` | `{}` | `State` | sidebar |
| `ambient.setSound` | `{sound: SoundId, volume: 0..1}` (0 removes it) | `State` | sidebar |
| `ambient.setMaster` | `{volume: 0..1}` | `State` | sidebar |
| `ambient.setMix` | `MixArg` | `State` | sidebar |
| `ambient.setTimer` | `{minutes: 0..720}` (0 cancels) | `State` | sidebar |
| `ambient.getLibrary` | `{}` | `Library` | sidebar, `veyra://settings` |
| `ambient.saveMix` | `{name: string}` (saves the current mix) | `{id, name, mix: Mix}` | sidebar |
| `ambient.renameMix` | `{id: number, name: string}` | `{ok: true}` | sidebar, `veyra://settings` |
| `ambient.deleteMix` | `{id: number}` | `{ok: true}` | sidebar, `veyra://settings` |
| `ambient.getSettings` | `{}` | `Settings` | sidebar, `veyra://settings` |
| `ambient.setSettings` | `Partial<Settings>` (validated all or nothing) | `Settings` | sidebar, `veyra://settings` |

`ambient.play {}` resumes what the footer button would: the current mix, else the last mix (pref `ambient.lastMix`),
else the default mix. `ambient.setSound` with a volume > 0 while paused starts playing; turning off the last sound
pauses. Changing only the master volume keeps the mix's name; any other change makes it a custom mix.

| Event | Data | When |
|---|---|---|
| `ambient.changed` | `State` | after every change of the player state (play, pause, mix, ducking, timer, error, `showButton`) |
| `ambient.mixesChanged` | `Library` | after a mix was saved, renamed or deleted |
| `ambient.settingsChanged` | `Settings` | after a change of an `ambient.*` setting, whoever made it |

Types:

- `SoundId = "rain" | "storm" | "wind" | "waves" | "stream" | "crickets" | "fire" | "fan" | "white" | "pink" | "brown"`
- `Mix = {master: number, layers: {sound: SoundId, volume: number}[]}`: slider positions 0..1 (two decimals; gain is
  the square of the position), at most 8 layers, unique sounds. `MixArg = {master?, layers?}` (missing parts keep the
  current mix; unknown sounds or out-of-range values: 400).
- `State = {playing: boolean, pausedBy: "" | "user" | "ducking" | "timer" | "error", mix: Mix, source: string,
  name: string, ducked: boolean, otherAudio: boolean, timer: {endsAt: number, minutes: number} | null, error: string,
  showButton: boolean}`. `playing` is the intent (true while fading in, false while fading out). `source` is
  `"preset:<id>"`, `"mix:<id>"`, `"custom"` or `""`; `name` the preset or saved mix name (empty for a custom mix).
  `ducked`: lowered because a tab plays sound; `otherAudio`: some tab plays audible, unmuted sound. `timer.endsAt` is
  wall-clock ms. `error`: why playback stopped (e.g. "No audio output device").
- `Library = {sounds: {id, name, group: "nature" | "indoor" | "noise"}[], presets: {id, name, mix}[],
  mixes: {id: number, name, mix}[]}`. Presets: `focus`, `rainy-night`, `deep-sleep`, `cozy-fireplace`,
  `thunderstorm`, `summer-night`, `seaside`.
- `Settings = {showButton: boolean, defaultMix: string, startOnLaunch: boolean, duckMode: "duck" | "pause" | "ignore",
  duckLevel: 0..80, fadeInMs: 0..10000, fadeOutMs: 0..10000, timerFadeSec: 5..300}`. `defaultMix` is a preset id or
  `"mix:<id>"`.

Errors: 400 malformed arguments; 403 for `saveMix` / `renameMix` / `deleteMix` / `setSettings` from a private window;
404 unknown mix; 409 more than 8 sounds or 50 saved mixes; 503 the mixes database is unavailable (REL-004).

Storage (per profile): prefs `ambient.showButton` (true), `ambient.defaultMix` ("focus"), `ambient.startOnLaunch`
(false), `ambient.duckMode` ("duck"), `ambient.duckLevel` (20), `ambient.fadeInMs` (2000), `ambient.fadeOutMs`
(1500), `ambient.timerFadeSec` (30), `ambient.lastMix` / `ambient.lastSource` (what the button resumes; a setting,
not a log). Saved mixes in `<profile>/Veyra/ambient.db`, table `mixes(id, name, spec, created_at, updated_at)`:
names and mix specs only.

## Behavior

- **Engine (AMB-010).** `core/player.h`: one audio thread, started on play, ended after the fade-out of a pause or the
  timer; no thread, device, mixer or buffer exists while stopped. Output (`core/audio_sink.h`): WASAPI shared mode on
  the default multimedia endpoint, always 48 kHz float stereo (the audio engine converts: AUTOCONVERTPCM), timer
  driven (wakes every ~40 ms, ~120 ms queued: about 25 wake-ups per second), session named "Veyra ambient sounds" in
  the Windows volume mixer. A lost device (unplugged, default changed) is opened again (5 tries, 300 ms apart), then
  the player stops with an error. DSP in 256-frame blocks, denormals flushed, soft limiter on the master bus.
- **Sounds (AMB-003)** (`core/sounds.h`): synthesized, endless and non-repeating (seeded random processes; no loops,
  so no seams): colored noise; rain (band-limited pink bed, dense noise-grain patter on two surface timbres, sparse
  resonant drop "plinks" with a rising pitch, low body); thunderstorm (heavy rain + brown-noise thunder made of
  several rolls through a down-sweeping low-pass, sometimes a close crack, every 18-50 s); wind (two gust-driven
  band-passes, whistle, rumble); ocean waves (approach/crash/wash swells shaping a low-pass, foam fizz, surf bed);
  stream (water bed, jittering band-pass babble, Minnaert-style bubbles with van den Doel damping); fireplace (roar,
  whoosh, hiss, power-law crackles in clusters with resonant bodies, rare pops); night crickets (four field crickets,
  two tree crickets, distances, rests, distant chorus); fan (airflow, blade-pass tone and modulation). Not
  synthesized because it would not sound convincing: **birdsong / forest & birds and café murmur need CC0
  recordings** (AMB-003, LIC-008), not included.
- **Fades and timer (AMB-007).** S-curve fades: in on play (`fadeInMs`), out on pause (`fadeOutMs`). The sleep timer
  fades out over the last `timerFadeSec` (shortened to the timer's length) and then stops; pausing by hand cancels it.
- **Ducking (AMB-008).** From the tabs' speaker state (TAB-005, `Feature::OnTabAudioChanged`: playing, unmuted media
  in any frame, held 2 s after it stops; private windows count too; muted tabs do not). `duck`: the player moves to
  `duckLevel` % in 0.6 s and back in 1.8 s; `pause`: it pauses (fade-out) and resumes when no tab plays, unless the
  user pressed play or pause meanwhile; `ignore`: nothing. Not covered yet: WebRTC calls without an audible media
  element.
- **Private windows (INC-001).** They may play and change the mix; nothing they do is written (no `lastMix`, saving
  and settings refused with 403).
- **Privacy (AMB-012).** No network requests (nothing to fetch), nothing about what or when anyone listens is logged or
  stored (the only log lines are device errors).
- **Footer button (AMB-002, AMB-013).** Shown while `showButton`. Click toggles; the chevron or a right-click opens the
  mini-player. While playing the icon becomes four animated bars (compositor transform animation; still with reduced
  motion). The startup bundle holds only the button's static markup (no CSS); its behavior, the chevron and the
  indicator styles (`control.ts`, a small lazy chunk) load right after the sidebar mounts, and the buttons stay hidden
  until the state is known; the mini-player (`open.ts` + `AmbientPopover.svelte`) loads on first open. In the icon rail the chevron is
  hidden (right-click still opens the mixer).

## Tests

- Unit (`tests/unit/ambient_dsp_test.cc`, `ambient_mixer_test.cc`, `ambient_model_test.cc`): every generator bounded,
  finite, DC-free, calibrated (RMS -24..-18 dBFS at 48 kHz) and seed-reproducible; filters, fade curve, limiter;
  mixer volumes/master/fades/ducking/layer freeing; player lifecycle on the null sink (no thread before play and after
  stop, fade-out ends the thread, play during a fade-out, device errors, lost-device reopen); mix text form, presets,
  names, ducking state machine, timer plan; saved mixes in SQLite. `VEYRA_AMBIENT_WAV_DIR=<dir>` writes 20 s of every
  sound as WAV to listen to.
- End to end: `tests/ambient/ambient_e2e.ps1` (`--veyra-ambient-test`, null sink: no device, nothing heard) drives the
  bridge commands: play, real tab audio ducking (silent WAV with autoplay allowed), pause mode, timer fade and stop,
  private window writes nothing, save/delete mixes, the device released after every stop. `-Measure`
  (`--veyra-ambient-test=measure`) plays rain + wind + fire on the real device fed with silence only
  (`--veyra-ambient-silent-device`) and logs CPU and memory.
- UI: `ui/tests/ambient.test.mjs` (data layer).

## Measurements (Windows 11, i5-8600K 6 cores, dev build, other builds running in parallel)

| | Value |
|---|---|
| Audio thread CPU, rain + wind + fire, real device (silent) | 0.31-0.89 % of one core (0.05-0.15 % of the machine), 0 underruns in 30 s |
| Render cost per sound (unit test, 48 kHz stereo) | 0.05 % (white) to ~0.35 % (storm, waves) of one core |
| Memory while playing (vs settled idle browser) | +0.5 MB private, +3.1 MB working set |
| Memory after stop | +0.3 MB private; working set back below idle; no thread, no device |
| Sidebar startup bundle | +0.33 KB JS, no CSS (lazy: control 0.7 KB JS + 0.8 KB CSS, mini-player 12.4 KB JS + 6.9 KB CSS) |

## Not done yet

Local music files and folders (AMB-005), internet radio (AMB-006), OS media controls / media keys (AMB-009), sync of
settings and mixes (AMB-011, no sync yet), button placement other than the sidebar footer (toolbar in horizontal-tab
mode), the right-side panel library, CC0 recordings (birds, café). macOS: the CoreAudio sink is a stub (never
compiled).
