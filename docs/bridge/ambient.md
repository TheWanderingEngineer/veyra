# ambient bridge

The built-in ambient sound player (AMB-001..AMB-013): `app/features/ambient/`. One player per profile (PRF-001),
independent of web pages: it keeps playing across tab and window switches and while tabs close, and stops when the
profile's last window closes. Playback is native, in the browser process, on its own audio thread; the sounds are
synthesized there (no files, no network). A mix may also hold **custom sources added from YouTube links**
(AMB-006): those play in YouTube's own embedded player inside a hidden browser and are the one part of this feature
that uses the network (see "YouTube sources" below). UI: the sidebar footer button (`ui/src/components/ambient/AmbientButton.svelte` + `control.ts`),
the mini-player (`AmbientPopover.svelte`, lazy) and the settings section (`ui/src/pages/settings/AmbientSection.svelte`,
registered in `sections.ts`); the YouTube parts are `YoutubeSources.svelte`, `YoutubeAdd.svelte`, `YoutubeOptions.svelte`, `YoutubeSeek.svelte`
(+ `youtube.ts`) and `pages/settings/AmbientYoutube.svelte`.

## Commands

| Command | Args | Reply | Callers |
|---|---|---|---|
| `ambient.getState` | `{}` | `State` | sidebar, `veyra://settings` (seek bar) |
| `ambient.toggle` | `{}` | `State` | sidebar (footer button; also the `ambient.toggle` palette command) |
| `ambient.play` | `{preset: string}` \| `{mixId: number}` \| `{mix: MixArg}` \| `{}` | `State` | sidebar |
| `ambient.pause` | `{}` | `State` | sidebar |
| `ambient.setSound` | `{sound: SoundId, volume: 0..1}` (0 removes it) | `State` | sidebar |
| `ambient.setMaster` | `{volume: 0..1}` | `State` | sidebar |
| `ambient.setMix` | `MixArg` | `State` | sidebar |
| `ambient.setYoutube` | `{source: number, volume?: 0..1, muted?: boolean, solo?: boolean}` (volume 0 takes it out of the mix; a volume adds it) | `State` | sidebar |
| `ambient.seekYoutube` | `{source: number, position: seconds}` (kept inside A-B while the source loops a section, and 0.5 s before its end) | `State` | sidebar, `veyra://settings` |
| `ambient.addYoutube` | `{url: string, name?: string, play?: boolean}` | `YtSource` (after the player answered: 1-3 s) | sidebar, `veyra://settings` |
| `ambient.updateYoutube` | `{id: number, name?: string, options?: Partial<YtOptions>}` | `YtSource` | sidebar, `veyra://settings` |
| `ambient.deleteYoutube` | `{id: number}` | `{ok: true}` | sidebar, `veyra://settings` |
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
| `ambient.mixesChanged` | `Library` | after a mix was saved, renamed or deleted, or a YouTube source was added, changed or removed |
| `ambient.settingsChanged` | `Settings` | after a change of an `ambient.*` setting, whoever made it |

Types:

- `SoundId = "rain" | "storm" | "wind" | "waves" | "stream" | "crickets" | "fire" | "fan" | "white" | "pink" | "brown"`
- `Mix = {master: number, layers: {sound: SoundId, volume: number}[]}`: slider positions 0..1 (two decimals; gain is
  the square of the position), at most 8 layers, unique sounds. `MixArg = {master?, layers?, yt?}` (missing parts keep the
  current mix; unknown sounds or out-of-range values: 400). `Mix.yt = {source: number, volume: number, muted: boolean,
  solo: boolean}[]`: the YouTube layers (at most 3, unique sources; `source` is a `YtSource.id`). While a layer is
  solo, only solo layers are heard: the others and every generated sound are silent (solo wins over mute).
- `State = {playing: boolean, pausedBy: "" | "user" | "ducking" | "timer" | "error", mix: Mix, source: string,
  name: string, ducked: boolean, otherAudio: boolean, timer: {endsAt: number, minutes: number} | null, error: string,
  showButton: boolean}`. `playing` is the intent (true while fading in, false while fading out). `source` is
  `"preset:<id>"`, `"mix:<id>"`, `"custom"` or `""`; `name` the preset or saved mix name (empty for a custom mix).
  `ducked`: lowered because a tab plays sound; `otherAudio`: some tab plays audible, unmuted sound. `timer.endsAt` is
  wall-clock ms. `error`: why playback stopped (e.g. "No audio output device"). `State.youtube = {source, status:
  "idle" | "loading" | "playing" | "buffering" | "paused" | "ended" | "error", error: "" | "invalid" | "playback" |
  "unavailable" | "embed-disabled" | "config" | "offline" | "timeout" | "error", message, position, duration, speed,
  at}[]`: one entry per YouTube layer of the mix; `message` is the sentence for the user, `position` (seconds) was
  true at `at` (wall-clock ms) and moves on at `speed` while `status` is "playing" (no event per second is sent).
- `Library = {sounds: {id, name, group: "nature" | "indoor" | "noise"}[], presets: {id, name, mix}[],
  mixes: {id: number, name, mix}[]}`. Presets: `focus`, `rainy-night`, `deep-sleep`, `cozy-fireplace`,
  `thunderstorm`, `summer-night`, `seaside`. `Library.youtube = YtSource[]`.
- `YtSource = {id: number, videoId: string, name: string, title: string, duration: number, thumb: string, url: string,
  options: YtOptions}`: `name` is the user's (the video title at first), `duration` in seconds (0: live or unknown),
  `thumb` a small JPEG as a `data:` URL (or ""), `url` the video's page on youtube.com.
  `YtOptions = {loop: "off" | "all" | "section", start: number, a: number, b: number, speed: 0.25..2, fadeInMs: 0..10000,
  fadeOutMs: 0..10000, fadeLoop: boolean}`: times in seconds; `start` is where playback begins (from the link's `t=`),
  `a`..`b` the looped section (`b` 0 = the end of the video), `fadeLoop` fades out and in around the loop point.
  Values are clamped to the video (B at least 1 s after A; a start behind B moves to A).
- `Settings = {showButton: boolean, defaultMix: string, startOnLaunch: boolean, duckMode: "duck" | "pause" | "ignore",
  duckLevel: 0..80, fadeInMs: 0..10000, fadeOutMs: 0..10000, timerFadeSec: 5..300}`. `defaultMix` is a preset id or
  `"mix:<id>"`.

Errors: 400 malformed arguments (for `addYoutube`: not a link to a YouTube video); 403 for `saveMix` / `renameMix` /
`deleteMix` / `setSettings` / `addYoutube` / `updateYoutube` / `deleteYoutube` from a private window; 404 unknown mix or
source (for `addYoutube`: the video does not exist or is private); 409 more than 8 sounds, 3 YouTube layers, 50 saved
mixes or 50 YouTube sources, or `seekYoutube` for a source that is not part of the mix; 422 `addYoutube`: the video cannot be played in an embedded player (its owner disabled
that, or the player failed); 504 `addYoutube`: YouTube was not reached or did not answer in 15 s; 503 the mixes
database is unavailable (REL-004). The message of a failed `addYoutube` is written for the user.

Storage (per profile): prefs `ambient.showButton` (true), `ambient.defaultMix` ("focus"), `ambient.startOnLaunch`
(false), `ambient.duckMode` ("duck"), `ambient.duckLevel` (20), `ambient.fadeInMs` (2000), `ambient.fadeOutMs`
(1500), `ambient.timerFadeSec` (30), `ambient.lastMix` / `ambient.lastSource` (what the button resumes; a setting,
not a log). Saved mixes in `<profile>/Veyra/ambient.db`, table `mixes(id, name, spec, created_at, updated_at)`:
names and mix specs only (`master=0.80;rain=0.60;yt:12=0.50;yt:12:m=1`). YouTube sources in the same file (schema v2),
table `yt_sources(id, video_id, name, title, duration, options, thumb, created_at, updated_at)`: what was added and
how it loops; no positions, play times or counts. Deleting a source removes it from every saved mix.

## Behavior

- **Engine (AMB-010).** `core/player.h`: one audio thread, started on play, ended after the fade-out of a pause or the
  timer; no thread, device, mixer or buffer exists while stopped. Output (`core/audio_sink.h`): WASAPI shared mode on
  the default multimedia endpoint, always 48 kHz float stereo (the audio engine converts: AUTOCONVERTPCM), timer
  driven (wakes every ~40 ms, ~120 ms queued: about 25 wake-ups per second), session named "Veyra ambient sounds" in
  the Windows volume mixer. A lost device (unplugged, default changed) is opened again (5 tries, 300 ms apart), then
  the player stops with an error. macOS: a CoreAudio AUHAL output unit on the default output device
  (`app/services/audio/coreaudio_output.h`), the same 48 kHz float stereo (the unit converts rate and channels to the
  device), the same timing (~40 ms wake-ups, ~120 ms in a lock-free ring the device callback pops; the device keeps
  its own I/O period), "user initiated" QoS for the thread; the default output moving to another device (headphones,
  AirPods), the device going away or dying counts as lost (same reopening). No per-app volume mixer on macOS: the
  system volume applies. DSP in 256-frame blocks, denormals flushed, soft limiter on the master bus.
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

## YouTube sources (AMB-006)

Decided design: **nothing is downloaded or ripped.** A source is a YouTube video id; it plays in YouTube's own embedded
player (`https://www.youtube-nocookie.com/embed/<id>?enablejsapi=1&controls=0...`), which Veyra drives with the IFrame
Player API's messages (play, pause, seek, volume, speed) and which reports its state, position, title and errors.

- **Link** (`core/youtube_url.h`): `youtube.com/watch?v=`, `youtu.be/`, `/shorts/`, `/embed/`, `/live/`, `/v/` on
  `youtube.com` (`www.`, `m.`, `music.`), `youtube-nocookie.com` and `youtu.be`, with or without `https://`, with
  `t=` / `start=` (`90`, `1m30s`). Anything else is refused before anything is contacted: other hosts and
  look-alikes, user names and ports in the link, playlists and channels, bare ids.
- **Only after a user action.** YouTube is contacted when the user adds a source, presses play on a mix that holds
  one, or turns one on; never by an idle profile. "Play when Veyra starts" and the restored last mix start the
  generated sounds only: the YouTube layers of that mix stay silent (and a mix made of them alone does not start)
  until the user presses play once in that session.
- **Adding** (`ambient.addYoutube`): the player is loaded without playing and says what the video is (title, length,
  whether it may play here); the small poster image (`https://i.ytimg.com/vi/<id>/default.jpg`, about 3 KB) is
  fetched once and stored with the source. No other API, no key.
- **Hidden browser** (`youtube_host.h`): one Alloy-style browser per profile hosts every playing source (one
  `<iframe>` each, all in one renderer process) on a page served from memory at `https://app.veyra.browser` (the
  app's identifier; `.browser` is no top-level domain, nothing of that origin reaches the network). YouTube gets that
  origin as the embedding site (Referer and the API's `origin`); its player refuses to start without one.
  - Not a tab: its native window is never shown and lies outside every monitor (`youtube_host_window.h`); it is not
    in the tab list, the session, the history or "recently closed", has no speaker state and does not duck the ambient
    player by its own sound. Popups, navigations away, downloads, permission requests, dialogs and focus are refused;
    every frame stays on `https://www.youtube-nocookie.com` (the page's CSP `frame-src` and the browser's navigation
    check: what a player tries to frame from elsewhere, e.g. an ad frame, is not loaded). Neither the page nor its
    frames get the bridge: `cefQuery` exists only on `veyra://` pages and this browser routes no queries.
  - Its own **in-memory request context**: no cookies, cache or storage on disk, nothing shared with the profile or
    with private windows; YouTube sees no signed-in account. It is created when a source is added or played and
    discarded with the browser. Autoplay is allowed in that context only (`media.autoplay_allowed`), so no page of
    the user gains anything from it.
  - Shields and the referrer cap (`FeatureHost::RequestHandlers`) see every request of the players. Only the player
    document itself is exempt, so no filter list and no strict referrer setting can break the embed. With the bundled
    lists the player's own telemetry (`/youtubei/v1/log_event`, `/api/stats/qoe`, `/api/stats/atr`, `/ptracking`,
    `/generate_204`) is blocked and playback is unaffected.
  - Chromium starts media only in a page that has been visible, and gives a hidden page's processes little CPU time.
    While a player loads or starts, the page is **awake**: DevTools' "emulate a focused page"
    (`Emulation.setFocusEmulationEnabled`, sent from the browser process; no window is shown). Once it plays the page
    sleeps again: it keeps playing audio and renders nothing. While players are in use the page also holds a silent
    audio stream, so Chromium keeps its process (which relays every command and event) out of background priority.
  - Muted whenever nothing should be heard; **closed after 2 minutes without anything playing** (its memory goes
    with it). A source played again then continues from where it stopped (positions are kept in memory only).
  - Closing: the page first drops its players, then the browser closes. The app's exit waits for it
    (`BackgroundBrowserOpened/Closed` in `app/core/veyra_app.h`), at most 4 s.
- **Playback** (`core/youtube_channel.h`, CEF-free): one state machine per source turns "play, stop, this volume,
  these options" into player commands. Loop "all": restart when the player reports "ended"; loop "section": seek to A
  when the position (extrapolated from the player's reports and the speed) reaches B; `fadeLoop` fades out before
  and in after the loop point (at most a quarter of the loop each). The player's volume (0..100) is the
  layer's gain (slider squared) x master squared x 0.5 (YouTube is louder than the generated sounds at the same
  position) x the source's own fades x the shared gain (play / pause fade, sleep timer, ducking), sent as a whole
  number (the player drops fractions: 0.6 would be silence), at least 1 while the source is to be heard at all.
- **Volume that sticks** (round 11: "plays, silently, after the footer button turned it off and on, until its
  slider moves"). The volume used to be sent only by fade steps and slider glides: a change without a fade (fade-in
  "Off", in the settings or the source's own, a ducking jump, a resume whose fade was over before the hidden page's
  player actually played) left the player at its last volume, 0 from the end of the fade-out, until the slider moved
  (or up to 30 s, the next loop-point check); and volumes below 1 were silence (fractions are dropped). Now every
  change is sent at once; whenever a player reports "playing", its volume is sent again and once more a second
  later; and the player's own reports of its volume and mute (`infoDelivery`, passed on by the page once they settle,
  250 ms) are compared with what was sent: a different volume is sent again, a mute is undone with `unMute` (at most
  5 times in a row; not sent otherwise: YouTube's `unMute` first raises a low volume to 5). That covers every way back
  to sound: footer button, play / pause, sleep timer and play again, ducking ending, the idle browser closed and a new
  player, another mix.
- **Seeking** (`ambient.seekYoutube`): a playing source seeks at once; a paused one (or one whose player was closed
  when idle) only moves where it will go on, and nothing plays. Decided: while the source loops a section a seek is
  **kept inside A-B** (clamped; the loop stays on: to hear the rest, change the section or the loop), elsewhere inside
  the video, and at least 0.5 s before the end of either. Nothing is stored. UI: the seek bar (`YoutubeSeek.svelte`)
  in an unfolded source of the mini-player and in a source's options in the settings (while it is part of the mix):
  current time / length, drag, arrows 5 s, Page Up / Page Down 30 s, Home / End; the section is a tinted band on the
  track. Thinner and neutral, its knob shows on hover, focus and drag, so it does not read as a second volume slider.
  The position moves on from `State.youtube[].position/at/speed` in the page (redrawn 4 times a second while it plays
  and the bar is shown): nothing is polled. A held key sends at most one seek per 200 ms.
- **With the rest of the player**: pause and the sleep timer fade the sources out and then pause the players; ducking
  lowers them like the generated sounds; "pause" ducking pauses them. A mix of YouTube sources only starts no audio
  thread. Presets never contain YouTube sources; saved mixes and `ambient.lastMix` keep them.
- **Errors** are per source (`State.youtube[].error` / `message`), the rest of the mix keeps playing: video removed or
  private, embedding disabled by its owner, YouTube not reachable (offline), no answer in time. A player that says
  nothing for 6 s is loaded once more. If nothing else is left to hear, the player stops with that message.
- **Ads**: whatever YouTube's player decides to show plays inside that player (same volume, same fades); Veyra does
  not skip, block beyond the user's Shields lists, or detect them.
- **Private windows**: they may layer saved sources, change volumes, mute and solo (nothing written); adding, editing
  and removing are refused (403). The hidden browser never uses the private windows' context.
- **Host window**: Windows: an off-screen, disabled tool window that is never shown (`youtube_host_window.cc`).
  macOS (`youtube_host_window_mac.mm`): a borderless `NSWindow` that refuses every way of being ordered on screen,
  cannot become key or main, ignores the mouse and is left out of the Window menu, the Cmd+` cycle, Mission Control
  and full screen; the browser is an Alloy browser inside its content view (as tabs on macOS), closed by removing
  CEF's view. Chromium counts the page as hidden on both, and `YoutubeHost::SetAwake` wakes it while sources play.
  On a Retina display the players are 320 x 200 points, so YouTube may pick a larger stream than at 100 % on Windows.
  Other platforms: a stub; sources fail with a "player" error (PLT-008).

## Sync (AMB-011)

Saved mixes, custom YouTube sources and the default mix are the same on every device of the account that syncs the
profile (Veyra Sync, collection `ambient_<sync id>`, `PlainRecord.ambient = 21`, `docs/SYNC_PROTOCOL.md` 13 and 13.1
"Ambient mixes"), end-to-end encrypted. On by default; Settings → Sync → "Ambient mixes" turns it off for the profile.
No bridge commands of its own: a change from another device arrives as `ambient.mixesChanged` (the new library) and `ambient.changed`, like a
local one.

- **What syncs:** saving, renaming, changing and deleting a mix (its sounds, volumes and YouTube layers); adding,
  changing (loop options, title) and deleting a YouTube source; the default mix ("Play on start"). The order is the
  UI's (mixes by name, sources oldest first).
- **What does not:** what is playing, the current unsaved mix and its volumes, the last mix played, playback
  positions. The other ambient preferences travel with the "settings" collection.
- **Conflicts:** last writer wins per mix / source (the whole item); a delete wins over older edits, a later save
  brings it back. The same mix saved on two devices before they synced becomes one; two different mixes with the same
  name are both kept and the one that arrives is renamed "<name> (2)" everywhere. A mix that uses a YouTube source
  arrives with it (the source first). Limits as in the UI: 50 mixes, 50 sources.
- **The player:** a remote change never starts, stops or changes what is playing. If the mix that is playing was
  changed or deleted elsewhere, the mini-player shows it as a custom mix; a default mix that was deleted elsewhere goes
  back to the built-in default.
- Where: `app/features/sync/collections/core/ambient_sync.{h,cc}` (rules and the reconcile, one SQLite transaction on
  `ambient.db`: tables `sync_items`, `sync_meta`, migration 3; never any playback data),
  `app/features/ambient/core/ambient_sync_access.h` and `AmbientFeature::SyncAccess` (the feature tells the adapter
  after every local change and reloads after a synced one). Tests: `tests/unit/sync_ambient_test.cc` (two and three
  devices), `tests/sync/syncpin_e2e.ps1` / `tests/sync/sync_pair_e2e_mac.sh syncpin` (two browsers, live server).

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
- YouTube sources, unit (`tests/unit/ambient_youtube_test.cc`): links (every accepted form, start times, everything
  refused), options (round trip, clamping), the channel state machine (load / play / fade in, volume from level and
  shared gain, speed, stop and resume, whole and section loops with and without fades, loop off, new options while
  playing, errors, the player pausing itself, position across players, the volume sent again when a resumed player
  plays, a new player without fade heard at once, a player that lost its volume or muted itself, whole-number volumes,
  seeking inside the video and the section, while playing, paused, loading and without a player), mixes with YouTube
  layers (text form, solo and mute), storage (add / update / delete, limits, deleting a source cleans saved mixes, no
  playback columns). UI: `ui/tests/ambient-youtube.test.mjs` (also where a seek lands and the seek bar's keys).
- YouTube sources, end to end: `tests/ambient/ambient_youtube_e2e.ps1` (`--veyra-ambient-yt-test`). **Needs the
  network** and plays a real 19 s video at a whisper (player volume 1, the quietest it has) for about a minute;
  **skips cleanly (exit 0, "SKIPPED") when YouTube is not reachable**. Checks: no browser before use, bad links and
  private "add" refused, add through the player (title, length, poster), plays in one hidden browser that is no tab,
  asleep while playing, heard again after the footer button (fades off, then on) and after play / pause, ducking, section loop wraps,
  heard after ducking, mute, solo silences generated sounds, saved mix restores the source (heard), sleep timer and
  play again (heard), idle browser closed and a new one continues the position (heard), delete cleans everything, a
  missing video is refused with a message. "Heard" means playing, the hidden browser not muted, and the player's own
  report of its volume equal to what was sent, its mute off (not only what Veyra sent). It logs every host the hidden
  browser talked to.

## Measurements (Windows 11, i5-8600K 6 cores, dev build, other builds running in parallel)

| | Value |
|---|---|
| Audio thread CPU, rain + wind + fire, real device (silent) | 0.31-0.89 % of one core (0.05-0.15 % of the machine), 0 underruns in 30 s |
| Render cost per sound (unit test, 48 kHz stereo) | 0.05 % (white) to ~0.35 % (storm, waves) of one core |
| Memory while playing (vs settled idle browser) | +0.5 MB private, +3.1 MB working set |
| Memory after stop | +0.3 MB private; working set back below idle; no thread, no device |
| A playing YouTube source: CPU on top of a generated mix | +3.7 % of one core (player renderer 1.6 %, GPU +1.4 %); kept awake instead of asleep it would be +13 % |
| A playing YouTube source: memory (private bytes, all processes) | first source +264..274 MB (player renderer ~100 MB, page renderer ~17 MB, GPU +25..40 MB, Chromium's video-capture service 68 MB and audio service 9 MB, both started by YouTube's player as in any YouTube tab); second +49 MB, third +36 MB (same renderer) |
| After pausing / after the idle browser closed (2 min) | unchanged while paused; +70..77 MB left after the close (the two Chromium utility services stay, as after closing a YouTube tab) |
| Adding a source (the player answers) / play to sound | 1.9-2.8 s / 1.1-1.5 s (resume from pause: at once) |
| YouTube UI bundle | startup bundle +0 (all lazy): mini-player chunk 27.5 KB JS + 14.1 KB CSS (was 12.7 + 6.6), settings section 20.1 KB JS + 4.2 KB CSS (was 9.6 + 0.4) |
| Seek bar (round 11) | startup bundle +0: mini-player chunk 30.0 KB JS + 15.5 KB CSS (was 27.5 + 14.1), settings section 24.3 KB JS + 5.8 KB CSS (was 20.1 + 4.2) |
| Sidebar startup bundle | +0.33 KB JS, no CSS (lazy: control 0.7 KB JS + 0.8 KB CSS, mini-player 12.4 KB JS + 6.9 KB CSS) |

## Measurements (macOS 26.5, Apple M2 8 GB MacBook Air, `mac-arm64-dev`, other builds running in parallel)

| | Value |
|---|---|
| Audio thread CPU, rain + wind + fire, real device (silent, `--veyra-ambient-test=measure`) | 1.06 % of one core (0.13 % of the machine, 8 cores), 0 underruns in 30 s |
| Memory while playing (vs idle) | +1.6 MB footprint, +3.9 MB resident; after stop +1.5 MB footprint, no thread, no device |
| Opening the output | ~100 ms the first time in a process (CoreAudio loads its plug-ins), ~3 ms after |
| Client rates other than the device's (44.1 / 22.05 / 96 kHz on a 48 kHz device) | converted by the unit, real-time pace, 0 underruns |

## Not done yet

YouTube sources: mute / solo buttons for the generated sounds (solo already silences them), playlists and live
streams as loops. Known weakness: on a machine whose cores are all busy (seen while several
builds ran in parallel, in bursts: about 8 of 60 test runs) a new player can take longer than the time limits to load:
Chromium runs the processes of pages without a visible window at idle priority until they play audio. The player is
loaded once more after 6 s, then the source reports "did not answer in time" (adding: after 15 s, playing: after
25 s) and can be tried again; the end-to-end test then skips or fails. Not solved: giving those processes normal
priority while they load needs a hook CEF does not offer (only the page's own process is kept out of it).
Local music files and folders (AMB-005), internet radio (the rest of AMB-006), OS media controls / media keys (AMB-009), a manual
order of saved mixes (they sort by name; sync AMB-011 is done, see "Sync"), button placement other than the sidebar footer (toolbar in horizontal-tab
mode), the right-side panel library, CC0 recordings (birds, café). macOS: switching the default output while playing (headphones) and a device
whose rate changes were not tried by hand (the test Mac's settings were not touched); the ducking self-test opens its
audio tab in the foreground there (a background tab on macOS is a hidden Alloy view, whose media Chromium defers until
it is first shown).
