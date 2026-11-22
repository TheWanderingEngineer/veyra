# ADR-0011: Multiple profiles

- Status: Decided (2026-11-22, Phase 2)
- Covers: PRF-001, PRF-002, PRF-003, PRF-004 (Windows taskbar identity), PRF-007, ARC-008; keeps INC-001..003

## Context

Until now Veyra had one profile: the global CEF request context (`<root>/Default`), one prefs store, one
process-wide `FeatureRegistry` holding one instance of every feature, and process-wide state for the theme
(set on the global context) and the address-bar search template (`url_input.cc`). PRF-001 needs fully isolated
profiles (cookies, cache, storage, history, bookmarks, extensions, settings) with windows of several profiles
open at the same time, without migrating existing user data.

## Decision

1. **One request context per profile.** The Default profile *is* the global context and its directory
   (`<root>/Default`): existing data keeps working, nothing is migrated. Every other profile gets
   `<root>/Profile-<slug>` and its own `CefRequestContext` (`CefRequestContextSettings.cache_path` = that
   directory; Chrome style turns it into a separate Chromium profile with its own cookies, cache, storage,
   permissions and extension set). On that context Veyra registers the `veyra://` scheme handlers, switches
   Chromium's history off once it is initialized (ARC-021) and removes Chromium's session/history files
   before creating it (as for Default at startup). Tabs, `chrome://extensions` and extension popups of a window
   use its profile's context; the sidebar stays an Alloy view of the global context (it only shows
   `veyra://ui/`).
2. **The profile list is process-wide**: `app/services/profiles/` (CEF-free, unit tested) keeps id, name,
   palette color, avatar (initials or one emoji), directory, order, created/last used, plus the process-wide
   profile settings (startup picker, profiles open at the last exit, directories waiting to be deleted) in
   `<root>/Veyra/profiles.db` (SQLite on its own `DbWorker`, every change rewrites the tiny tables in one
   transaction). An unreadable file is moved aside (`profiles.db.corrupt-<ms>`) and a new list with only
   Default starts. Directory names are generated (`Profile-` + lowercase ASCII slug, `-2`, `-3`... when
   taken, never reused while a deleted profile's directory is pending), so names can never escape the root.
3. **Features become per profile.** `FeatureRegistry` is no longer a singleton: each loaded profile
   (`BrowserProfile`, `app/core/profile_hub.h`) owns its own registry (one instance of every feature, from
   the same global factories; `VEYRA_REGISTER_FEATURE` is unchanged), its own `prefs::Prefs`
   (`<profile>/Veyra/prefs.db`) and its own `FeatureHost`: `DataDir()` = `<profile>/Veyra`, `Prefs()`,
   `RequestContext()`, `SetSearchTemplate()`, and `Broadcast`/`OpenUrl`/`OpenWindow`/`AllTabs`/`CloseTab`/
   `ActivateTab`/`FindTabByBrowserId` act on that profile's windows only. Tab events, bridge commands and
   window-creation questions (`GetDownloadHandler`, `GetResourceRequestHandler`) go to the window's profile.
   `prefs::Prefs::Get()` and `FeatureRegistry::Get()` were removed.
4. **Per-profile state that used to be process-wide**: the theme (the settings feature calls
   `SetChromeColorScheme` on `host.RequestContext()`; `settings.changed` reaches only that profile's
   windows), the search template (each window resolves typed text with its profile's template;
   `url_input.cc` has no global state any more), cookie/cache clearing (the profile's context).
5. **Lifecycle.** A profile is loaded (context created, prefs loaded, features started) when its first window
   is created, and unloaded when its last window closes: features get `OnWindowClosed(id, last_window=true)`
   (the window stays in that profile's session), then `Shutdown()` (DbWorkers flushed), prefs are flushed and
   the context reference is dropped. The app quits after the last window of the last profile, after every
   profile was unloaded, so all writes finish before CEF shuts down. "Exit" (`app.quit`, macOS Quit) records
   the profiles that have windows and tells every profile's features `OnQuitRequested()` before closing.
6. **Startup.** `--veyra-profile=<name or dir>` opens that profile (`--veyra-create-profile=<name>` creates
   it first if missing: tests, scripted setup); else, if "Show profile picker at startup" is on and more
   than one profile exists, a small picker window (`veyra://profiles/`, no profile of its own) is shown;
   else every profile
   recorded as open at the last exit is opened, each with its own session feature restoring its own windows
   (crash recovery per profile: each profile's `session.db` knows whether its last run ended cleanly); with
   nothing recorded, Default opens as before. The "open profiles" record is kept up to date while running
   (a profile's last normal window closing removes it unless the app is quitting), so it is also right after
   a crash. Opening a profile that has no window (switcher, picker) asks its features to restore its last
   session (its own startup mode), else opens a new tab page. Chromium is started with
   `--profile-directory=Default`: otherwise it loads its own "last used" profile (`Local State`
   `profile.last_used`, i.e. whichever Veyra profile was used last) at startup even when no window of it
   opens, which keeps that profile's files open and blocked deleting it.
7. **Private windows** stay off-the-record windows of the **global (Default) context**, as before (CEF has no
   API for an off-the-record context of another profile). "New private window" works from any profile: the
   window uses the shared in-memory context for storage, and the opening profile's features (its bookmarks,
   settings and search engine, which never record private tabs) and light/dark mode. Extensions stay off
   there (INC-004).
8. **Bridge.** `profiles.*` (`docs/bridge/profiles.md`) is handled by the core (`ProfileHub`), not by a
   feature, because the list is process-wide: the sidebar may call everything, `veyra://settings` every
   profiles command, `veyra://profiles` only list/create/open/setPickerAtStartup; all input is validated in
   the browser process. `profiles.changed` goes to every window of every profile and to the picker. The
   sidebar `state` carries the window's profile; the title gets " - <profile name>" when more than one
   profile exists.
9. **Delete (PRF-007).** The profile is removed from the list and its directory recorded as pending; its
   windows close (a Default window opens first if nothing else would remain), the profile unloads, and its
   directory is removed on a file thread, retried while Chromium still holds files, and otherwise at the
   next start. OS keychain items: none exist per profile yet.
10. **Windows taskbar (PRF-004, partial).** Windows of non-Default profiles get their own AppUserModelID
    (`Veyra.Browser.Profile.<dir>`), so the taskbar groups them separately. Icon badges and relaunch
    properties for pinning are not done.

## Data layout

```
<root>/                      CEF root_cache_path (%LOCALAPPDATA%\Veyra\User Data, or --veyra-user-data-dir)
  Local State                Chromium, shared
  veyra_debug.log
  Veyra/profiles.db          the profile list (process-wide)
  Default/                   Default profile = global request context (unchanged)
    Veyra/prefs.db, history.db, bookmarks.db, session.db, downloads.db, newtab.db, ...
  Profile-work/              another profile: its own request context
    Veyra/prefs.db, history.db, ...
```

## Validation

| # | Check | Method | Result |
|---|---|---|---|
| 1 | Profile list storage, names, directories, corruption recovery, prefs isolation | `tests/unit/profiles_*_test.cc` | pass |
| 2 | Cookie/history/prefs/search isolation, own directory and DBs, unload on last window, delete removes the directory | `veyra.exe --veyra-profile-test` (exit code 0) | pass (Windows 11, CEF 158) |
| 3 | Private windows still write nothing | `tests/privacy/private_disk_diff.ps1` | pass |

## Consequences

- Features must never keep process-wide state; a second profile runs a second instance in the same process.
  Each profile adds one set of DB threads while loaded. Deliberate process-wide exceptions: the Shields engine
  (`app/services/shields/ShieldsService`, lists cached in `<root>/Shields/`, shared by every profile; each
  profile's Shields feature keeps its own settings in its prefs and `shields.db` and hands its own request
  handler to its windows) and the OS connectivity monitor (the `network` feature's instances share one
  monitor and its last state; every instance broadcasts changes to its own profile's windows). Known gap:
  the GPC flag passed to new renderer processes (`ShieldsService::renderer_gpc`) is process-wide, so the
  profile that changed it last wins for renderers launched afterwards.
- Profiles that are not open cost nothing (not loaded).
- Private windows share one off-the-record context derived from Default whatever profile opened them; a
  per-profile off-the-record context would need a CEF change.
- Follow-ups: PRF-005 (open link in profile), PRF-006 (guest), PRF-008 (routing rules), taskbar icon badges
  and relaunch properties, macOS Dock menu entries.
