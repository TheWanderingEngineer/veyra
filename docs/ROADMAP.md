# Veyra roadmap

What's next, in rough priority order, as of 2026-12-15 (version 0.3.10). The owner decides the order; this list
is the starting point for a new chat. Requirement IDs refer to `requirements.md` / `docs/STATUS.md`. When an
item is done, move it to the history in `docs/HANDBOOK.md` §10 and update STATUS/KNOWN_GAPS.

## Now / next (the owner asked for these or they block daily use)

1. **Mac automatic updates** (UPD-003): done 2026-11-27 (Veyra's own updater, ship.ps1 builds the Mac too); first real
   update after 0.2.3 is installed by hand once. Watch the first update on the owner's Mac (App Management prompt?).
2. **Stable Mac code signature**: self-signed release signing done 2026-11-29 (`tools/release/mac_sign.sh`, from
   0.2.4); notarization (Apple Developer account, $99/year) needed before giving the `.dmg` to friends
   without Gatekeeper warnings. Owner decision (cost).
3. **Mac: Chrome-style tabs** (KNOWN_GAPS #14): built 2026-12-14 (ADR-0002 "macOS") as an **opt-in**: start Veyra
   with `--veyra-chrome-tabs` (`open -a Veyra --args --veyra-chrome-tabs`, release builds too); without it Mac tabs
   stay Alloy style as in 0.3.8. Each tab is then its own frameless Chrome-style window over the tab area, so
   permission bubbles, print preview, the PDF viewer and extensions work as on Windows; FedCM is on for them (REL-012
   stays blocked for Alloy tabs). **Before it becomes the default** (KNOWN_GAPS #14): a page's full screen in a normal
   window (a fix is in, not yet seen working: the Mac screen was locked for every run), a lost first click right after
   activation (seen twice, not reproduced since), then the owner's hand checks (video full screen and Esc, tab drag,
   trackpad, Mission Control/Spaces with two windows, a real camera prompt, a Web Store extension, IME). To make it the
   default: `ChromeTabsChosen()` in `app/platform/mac/tab_host_mac.mm`. **Owner, 2026-12-16: add a setting** (Settings,
   Mac only, "Chrome-style tabs (try-out)", applies after a restart) so no Terminal switch is needed; not now, with a
   later batch. The switch keeps working; the setting must be read before the first window (a pref or a marker file
   in the user data root, like `clear-site-data.pending`).
4. **Hand checks the owner should do** (never seen by a person yet): Windows Hello / Windows password prompt before
   showing a saved password; Mac LocalAuthentication prompt; Mac Keychain behavior on the installed app; live
   Google/Microsoft/Apple/Amazon two-step sign-ins; drag-select, right-click menus and hover on the Mac.
5. **Mirrored shared group**: built 2026-12-06 (SYNC-018, `docs/bridge/sharedgroups.md`): a tab group marked "Mirror
   on all devices" opens, closes, moves and navigates on every device; all other tabs stay local. Left: hand checks on
   real use (several windows, long offline periods), and maybe a "Mirrored groups" list in Settings → Sync.
6. **Renderer crash from Nov 22–24**: 11 old dumps in the owner's Crashpad folder are renderer access violations at one
   instruction offset (from an older build, could not be symbolized). Watch for new ones; investigate if it recurs.

7. **Small follow-ups from round 15** (2026-11-29): the Mac (Alloy) menu lacks copy video frame (Loop, Show controls,
   Picture in picture and Copy image added 2026-12-01); Mac 1080p is AV1 in software (YouTube's choice, as in Chrome). (Windows
   YouTube 1440p60/4K60 measured 2026-12-01: 3/1199 and 0/1200 dropped, like Chrome: PERF_REFERENCE.)

## 0.4.0 follow-ups (shipped 2026-12-17: split view, Spaces, commands, shortcuts, themes, screenshot, import, welcome, Mac menu/swipe/Touch ID, task manager)

- **Owner decisions asked, defaults used until answered:** Touch ID grace 5 min (1/15?); swipe between pages Mac only
  (Windows too?); first space only from the palette (sidebar "New space" button?); link preview on Shift+click; split
  view Ctrl/Cmd+Shift+.; screenshot Ctrl/Cmd+Shift+X; Comfortable density keeps the 34 px nav row.
- **YouTube first click** (owner report 2026-12-16): not reproduced with CDP, posted Win32 messages (the full
  WM_SETCURSOR / WM_MOUSEACTIVATE / button sequence) or posted NSEvents, with the owner's settings copied into a test
  profile. Fixed on the way: page full screen left the keys on the frame. Ask the owner for exact steps if it recurs.
- **Hand checks** for everything in 0.4.0 (no person has used it yet): real mouse/trackpad for split view, Spaces swipe,
  link preview long press; Touch ID / Windows Hello prompts; import from real Chrome/Edge/Brave profiles; themes in daily
  use; Mac menu Services/Share.
- Moving tabs between spaces is not undoable (KNOWN_GAPS #27); "Open as tab" from a preview reloads the page; Shift+click
  on target=_blank links still opens a window; pinned tabs cannot be split.
- spaces_e2e_mac.sh has no option for Chrome-style tabs (the helper ran it with a temporary copy).
- Mac clipguard e2e fails while the test Mac is locked (also on a 0.3.9-era build): check once unlocked.

## 0.3.9 follow-ups (shipped 2026-12-15: Shields first-start wait, tab drag race, Mac Chrome-style tabs opt-in, test debts)

- Notes: `tools/release/notes/0.3.9.txt`.
- **Mac updates blocked by the Claude connector (fixed in 0.3.10, shipped 2026-12-15)**: the Claude app
  keeps `Veyra --mcp-stdio` relays running from `/Applications/Veyra.app` for days; the Mac updater counted them as
  "Veyra still runs", left the update and quit without reopening Veyra, so every click on Veyra opened nothing and
  the owner's Mac stayed on 0.3.6 (updater.log 2026-12-15 20:22-20:40). Now the relays don't count and a hand-off
  that cannot install opens Veyra again (`veyra_updater_mac.cc`, `update_e2e_mac.sh` F and G). Copies before the fix
  still need the Claude app quit once to update. Windows is not blocked (versioned `app\<v>` folders; an old folder
  in use by a relay is only removed at a later start).
- **Before Chrome-style tabs can be the Mac default** (ADR-0002): see page full screen in a normal window with
  `--veyra-chrome-tabs` (fix written, not seen: the Mac was locked), run `mac_chrome_tabs_e2e_mac.sh` 10 times, check
  the lost first click after activation, then the owner's hand checks.

## 0.3.8 follow-ups (shipped 2026-12-14: clipboard command warning, SAFE-004, ADR-0018)

- **Why it exists**: the owner typed `neverssl.co` (not .com) and got a fake Cloudflare "verify you are human" page that
  went full screen and put a hidden `curl` download-and-run command on the clipboard for Win+R. Nothing ran.
- **Hand checks**: the red and amber notice bars in light and dark themes (fixed colours); a real fake-verification page.
- **Gaps** (ADR-0018): copies from the find bar, the command palette window or an extension popup are blamed on the
  last focused page; an extension writing to the clipboard in the background too; the classifier is rules: a new
  trick needs a new rule (add the sample to `tests/unit/clipguard_test.cc` first).

## 0.3.7 follow-ups (shipped 2026-12-14: security round, new tab layouts/clocks/favorites, hover submenus)

- **Hand checks** (never seen by a person): the new tab layouts and clock faces on the owner's screens (flip face with
  seconds costs ~10% GPU on Windows: keep or simplify?); favorites syncing between two real devices; the dangerous-site
  page on a real phishing link; HTTPS-Only on everyday sites; the Quick Wheel beam and hover submenus by hand on both
  machines; secure DNS (Quad9) on the owner's networks (captive portals in hotels/cafes need "Secure DNS: off" briefly).
- **Submenus beside the menu** (UI-052): at the normal 264 px sidebar width the list opens under its item, overlapping
  the menu; a true side flyout needs a native overlay window (multi-day). Sidebar JS is at 95.99/96 KB: anything new
  there must be a lazy chunk.
- **YouTube live on the Mac** needs H.264/AAC: custom CEF build for macOS on a rented cloud Mac (owner: not now,
  2026-12-14; see "Soon").
- **Test debts** (pre-existing, not from 0.3.7): (Mac shields_v2 first start: fixed in 0.3.9, see the 0.3.5
  follow-ups). Mac full screen + wheel trackpad suites need the Mac unlocked.
  Done in 0.3.9 (lead): `private_disk_diff`'s `newtab.db-wal modified` was the test, not a private-window write: the
  file's own write time never changed; the snapshot read Windows' folder-listing copy, which the live background
  cleanup's read-only open 20 s after start refreshed. The snapshot now stats each file (3/3 PASS).
  Owner decided 2026-12-14: the new tab page in a private window keeps saving its settings, shortcuts and today's
  focus (explicit user actions, like bookmarking there); only the wallpaper and live downloads are refused.
  Window suite, FSTEST `minimize-maximized-views-page-never-resized`: passed in the afternoon run, then failed 3/3
  late on 2026-12-14 on two different builds (also the one that had passed): one resize to the SAME size
  (`1656x1000`) while a maximized window is minimized. Environment-dependent (display idle/asleep?), not a code
  change; check whether a same-size resize should count.
  Seen while fixing the wheel test: right after the Pomodoro starts or stops, the Quick Wheel can show the old
  Focus label for a moment (it labels from a copy the browser re-reads after the page's save).
  Done in 0.3.9 (testdebt): self-test error-page checks wait for their state (crashed page was slow under load);
  palette check passes when no build runs (its hidden second-window tab stalls at 100 % CPU); Quick Wheel pomodoro
  checks wait for the real state; `SoundsPlayer.*` without wall-clock limits; `sync_tabs` run live (61/0);
  `run_all_win` reports `agent_tools_srv` SKIPPED without a server on `:8791`.
- **Small gaps**: Veyra's error pages don't pass their titles through `OnTitleChange`; certificate data is used from
  the next start (no live reload); the certdata job's `--prodversion` (default 158.0.8127.18) must follow CEF upgrades
  (`server/veyra-feed/docker-compose.yml`); HTTPS-First fallback when HTTPS-Only is off is not built (SEC-020).
- **Still open from the 2026-12-12 audits**: client-hint brand; S9 manifest expiry; S11 workspace isolation; perf items
  (delta updates, fewer locales, Mac framework size, Quick Wheel hidden browser, clipboard polling).

## 0.3.6 follow-ups (owner decisions of 2026-12-13: fingerprinting, deeper clear, Vault reads, risky downloads)

- **Owner decided 2026-12-13**: fingerprint protection "do it" (PRIV-018, done: Standard by default); Clear browsing data
  also clears Chromium's host lists "yes" (PRIV-022, done); Claude reading Vault/Stash content "configurable in settings"
  (AGT-031, done: Ask by default); risky download warnings "only if detection is good, not constant false alarms"
  (DL-010, done: Explorer-read types always, programs only with a real signal). Backgrounds questions: owner checks later.
- **Hand checks**: fingerprint protection on real sites (Google sign-in, captchas, Maps/Figma-style WebGL, banking);
  the Shields panel switch and Settings row by eye; the held-download notice bar, Keep/Discard and the multiple-downloads
  prompt by hand; real installers from real download sites (the 60 s allowance on countdown pages); the new Vault card
  with real Claude.
- **Gaps left**: fingerprinting does not cover fonts, workers / service workers / worklets, WebGPU, VideoFrame,
  captureStream (KNOWN_GAPS); a page error caught by the page still reaches `window.onerror` when it passes a replaced
  function; ("Cookies" now clears site storage and engagement lists: done in 0.3.7); on the Mac a SIGTERM while a download is held leaves a hidden temp file;
  a Mac profile that once answered Chromium's multiple-downloads question keeps that BLOCK (Settings site exceptions).
- **Owner questions**: wipe HTTP/3 hints and error-report lists at every start (slightly slower first loads) or only
  after a clear (current)? Fingerprint protection as one switch (current) or one switch per mitigation (PRIV-018 text)?
- **From the audits**: Secure DNS default and S8 component updates done in 0.3.7; the rest moved to the 0.3.7 list.

## 0.3.5 follow-ups (backgrounds library, VPN, hardening round)

- **First real use**: import a real provider's WireGuard files (Mullvad / Proton / IVPN…) and try it on both machines; a real Wi-Fi switch and sleep/wake with the VPN on; watch the new background loops by eye (review page `E:\veyra_wt\tmp\livebg_review\index.html`).
- **Owner decisions (from the audits, `E:\veyra_wt\tmp\*_findings.md`, `docs/audits/2026-12-12-*.md`)**: fingerprint protection like Brave (canvas/WebGL/audio noise, 3–5 days); Secure DNS default; Clear browsing data also clears Chromium's visited-host lists; client-hint brand; Claude reading Vault/Stash text asks first (S6); dangerous file types saved without a prompt (S7); `--disable-component-update` stops CRLSet/CT updates (S8); update manifest expiry (S9); workspace kind isolation (S11); perf: delta updates, fewer locales, Mac framework size, Quick Wheel hidden browser, clipboard polling.
- **Backgrounds questions**: borderline camera motion (Appa and the frog/starfield rejected; halo-angel and misty-moon-tree kept), franchise name guesses, the "2023 PIXEL JEFF" signature in pixel-game-room.
- **VPN gaps**: no badge in rail mode; private windows follow the Default profile's VPN; idle silence and the 10 s dead-server timing checked against the local test peer only.
- **Flaky Mac tests: fixed (0.3.9)**. shields_v2: a fresh profile compiles the Shields engine at its first start (~0.3 s); tabs created meanwhile (the test's page, and a user's first new tab) never got the scriptlet rules, so pages loaded unfiltered or once more ("stale Shields data"). New tabs now wait for the engine (at most 2 s, `Feature::ReadyForTabCreation`). tabsplus drag: a quick click's press could outlive its release (the drag code loads lazily) and take over the next drag; a new press now drops it (`ui/src/lib/tabDrag.ts`). layout "full screen left": the test now waits for macOS's exit-full-screen animation.

## 0.3.4 follow-ups (Agent Connector)

- **First real use**: connect real Claude Code (`claude mcp add` from Settings) and the Claude desktop app (`--mcp-stdio`) on both machines and try live sites; look at the approval cards, glow, pill and the Mac window flash by eye; press Copy, Show key and New key.
- Known gaps (KNOWN_GAPS): forms sent by page script are not seen as risky; cross-site frames unreadable; tabs a page opens after a Claude click in "current" mode are not marked; a sidebar toast can cover the pill.
- Untested tools: open_bookmarks, open_vault_item, open_stash_item, open_reading_list_item, retry/cancel/resume/remove_download, translate_page, send_tab_to_device to a real second device.

## 0.3.2 follow-ups (shipped 2026-12-11)

- **0.3.3 (same day)**: hand-check the Mac two-finger hold on the real trackpad (sliding speed, accidental opens when resting before a scroll); the Mac wheel_e2e trackpad scroll checks need an unlocked screen.
- **Hand checks**: Quick Wheel feel with a real mouse/trackpad on both machines (hold time, flick selection, the Mac
  menu opening on release, multi-display placement); invisible sidebar slide and the Mac page under the panel; Kanban
  checklist/drag, Mind map drag/width handle, Canvas list shortcuts with a real keyboard (IME too); Dashboard and
  Pomodoro look; the crash-loop notice ("Load it anyway") after real crashes; reddit sign-in on the real Mac; Recent /
  Recently deleted with the owner's real boards; Mac full screen suite on an unlocked screen.
- **Not done yet**: Quick Wheel image search, annotate, create task, add to note, wheel on the sidebar; custom tab
  names and never-sleep not carried by pinned-tab sync; Quick Wheel settings sync tested PC↔PC only; Mind map minimap,
  org-chart connector bunching, free-layout shared trunks; Dashboard and Kanban page budgets nearly full (lazy-split
  the next feature); sidebar index bundle 95.93/96 KB.
- **Owner decisions**: invisible-sidebar shortcut (Ctrl+Shift+H Win, Ctrl+Cmd+S Mac); FedCM ("Sign in with Google"
  one-tap) is off on the Mac until Alloy tabs get an account chooser; the 8 default wedges per context.
- **Owner's earlier question still open**: extensions on the Mac need Chrome-style tabs (KNOWN_GAPS #14/#21).

## 0.3.0 follow-ups (shipped 2026-12-09)

- **Hand checks**: the five workspace pages (Kanban, Canvas, Mind map, Dashboard, Pomodoro) by eye with a real mouse
  and trackpad, Pomodoro chimes and custom sounds, the sidebar right-click menu; the real Save dialog of "Save
  report…"; Google sign-in with a passkey account on the Mac (expect one Bluetooth prompt); Mac rename and page full
  screen by hand; a real OS shutdown/logoff restoring the session; mixes and pinned tabs syncing PC ↔ Mac in real use.
- **Known limits**: workspace boards are local (not synced); Dashboard watches only script-free page content and keeps
  its tab awake while watching; restored tabs have no Back/Forward history (CEF, KNOWN_GAPS #24); Kanban drag at 300+
  cards is not 60 fps on Windows (one long frame at the drop); Canvas has no rotation; iCloud Keychain passkeys on the
  Mac need an Apple entitlement (phone/security key still work).
- **Flaky tests seen in the 0.3.0 run** (passed on rerun): Win tabs_e2e (pin from the tab menu), Mac shields_v3 (one
  run each); Mac tabsplus drag, layout (full screen left) and shields_v2/$removeparam fixed in 0.3.9.

## 0.2.9 follow-ups (shipped 2026-12-08)

- **Hand checks (Mac screen was locked in every test run)**: Mac hover pictures (and whether a capture indicator
  shows), Mac Cmd+Z undo, universal clipboard copying in Veyra on an unlocked Mac → paste on the PC; pop-up guard on
  real ad-heavy movie sites and real OAuth pop-ups (Google, PayPal); extension menu with real extensions; palettes
  and the word card by eye; YouTube with the sidebar peeking.
- **Owner decisions**: ghost tab shortcut Ctrl/Cmd+Alt+N (AltGr+N on some layouts); Ctrl/Cmd+Z in web pages only 8 s
  after a tab change; the 5 suggested filter lists (uBO Badware, uBO Annoyances, AdGuard Base, Liste AR, Fanboy
  Social); sidebar peeks now push the page aside (page reflows) instead of covering it.
- **Known limits**: pop-ups from page-wide click handlers to unknown sites are blocked (fix: "Allow on this site",
  then reload); no pop-up icon in the address field; word card headline is rules-based (broken plurals stay);
  extension menu Windows only (Mac has no extensions, KNOWN_GAPS #14/#21); downloads page stops updating live if its
  own tab navigates (older issue).
- **From 0.2.8**: translation and reader view on live sites; reading list syncing PC ↔ Mac by hand; AI translation
  with a real key; more translation languages (~37 MB per pair); owner decisions: AI before on-device when a key is
  set? word card automatic or button mode?
## Veyra Vault next steps

- **Server 0.3.0 deployed 2026-11-28** (backup first, downtime ~1 s); use the Vault for real and watch the first days.
- **Off-disk backup of Vault files** (D-2): a USB disk on the mini PC + nightly restic, before the Vault holds only-copies.
- **v1.5**: share links (needs the VPS or Tailscale sharing, D-3), "Save to Vault/Stash" in page context menus, downloads in `veyra://downloads`.
- **Tuning**: client download speed (43 MB/s vs ~107 MB/s possible), vault page budget (69.8/70 KB).
- **Mac**: run vault_e2e on the Mac (Alloy tabs get native drops), Mac clipboard images.
- **v2**: mobile clients, folder download as zip, edit in place, offline folders, smart collections, search inside PDFs.

## Soon

- **Move servers to a rented VPS** when friends get Veyra (memory "server hosting plan"): ~$4–6/month (e.g.
  Hetzner), domain + HTTPS (Let's Encrypt), firewall, automatic security updates, sync registration in `token`
  (invite) mode, off-box backups; same Docker stacks; release presets get the new URLs. Until then friends
  would need the owner's tailnet (restrict them with Tailscale ACLs).
- **Off-disk backups** of the sync database (today: same disk on the mini PC, decision D6).
- **Mac codecs** (H.264/AAC): custom CEF build for macOS needs more RAM/disk than the 8 GB Mac — a rented cloud
  Mac for a day (ADR-0006). Needed for YouTube live streams on the Mac ("Your browser can't play this video",
  DEMUXER_ERROR_NO_SUPPORTED_STREAMS). Owner, 2026-12-14: not now.
- **Mac default browser** (ONB-002/003, Launch Services).
- **Web notifications with Veyra's identity on Windows** (KNOWN_GAPS #10): needs an engine rebuild (overnight).
- **New tab page budget** is at 69.5/70 KB: a "Tabs from other devices" widget there needs a lazy chunk or a budget
  decision.
- **Passwords**: two-step sign-ins that change site between steps; "Choose an account" Google flows; HIBP breach
  check (opt-in, PWD-006); address autofill of Veyra's own (PWD-008; Chromium's is off).
- **Sync**: devices away > 120 days can resurrect deleted items (documented); "Reset this collection" doesn't
  push devices already at the head into a resync; CollectAll has no "store unavailable" flag; two rare
  convergence cases found with 10× simulation seeds (history clock skew, empty "Recovered items" folder);
  old-epoch leftovers after rotation stay on the server; zstd compressor + metered code not exercised on Mac.
- **Housekeeping**: remove merged helper worktrees (`.claude\worktrees`) (the 92 old build folders in `E:\veyra_wt`
  were deleted 2026-12-14 with the owner's OK when E: was full: 168 GB free after); Mac: old clones `~/veyra-frame`, `~/veyra-audio`, helper clones; mini PC Docker build cache (~6 GB,
  owner decision); regenerate `server/veyra-sync/syncpb` for SendTab fields 6/7 (`buf generate` in Docker).

## Later (from requirements, not started)

- AI assistant panel (Section 20; providers, page context, safety rules AI-040..046).
- Send-tab history, history page sync views.
- Profiles: open link in another profile (PRF-005), guest window (PRF-006), per-site routing (PRF-008).
- Passkeys polish (PWD-007), payment card autofill (PWD-009).
- CI (`.github/workflows/windows.yml` written, never run) and a macOS CI runner.
- Public Suffix List and Shields list updates on a schedule (the PSL is pinned per release today).
