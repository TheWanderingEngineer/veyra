# Veyra: notes for Claude (read first)

Veyra is the owner's personal privacy browser on CEF 158 (Chrome runtime): C++20 + CMake/Ninja, Svelte 5 UI
(`ui/`), SQLite, Rust (Shields), Go (sync server). Windows 11 x64 is primary; macOS (Apple Silicon) works.
Current version: **0.3.10** (shipped 2026-12-15). Everything an agent needs to work here is in
**[`docs/HANDBOOK.md`](docs/HANDBOOK.md)**: the machines and how to reach them, build/test/release
commands, the update and sync systems, history and how the owner likes to work. Future work is in
**[`docs/ROADMAP.md`](docs/ROADMAP.md)**. Requirements: `requirements.md`; status per requirement:
`docs/STATUS.md`; architecture: `docs/ARCHITECTURE.md`; decisions: `docs/adr/`.

## Hard rules (never break these)

1. **Never run, kill or touch the owner's own Veyra**: Windows `%LOCALAPPDATA%\Programs\Veyra` (installed) and
   `out\win-x64-release` (build-folder copy), their profile `%LOCALAPPDATA%\Veyra\User Data`; Mac
   `/Applications/Veyra.app` and `~/Library/Application Support/Veyra`. Every test run uses a fresh temp profile
   (`--veyra-user-data-dir=<temp>`; on the Mac also `--use-mock-keychain --veyra-test-file-keystore`). Kill only
   processes you started. Read-only inspection of the owner's DBs is OK when debugging their report (use a copy
   or `-readonly`; never print passwords/usernames).
2. **Shipping**: when the owner says "ship", ship: commit, run `tools/release/ship.ps1` in its own process
   (`powershell -NoProfile -ExecutionPolicy Bypass -File tools/release/ship.ps1 > E:\veyra_wt\tmp\ship<v>.log 2>&1`,
   in the background, ~40 min), check the feed serves the new version, then push (rule 4). Only on the owner's word,
   never on a helper's or a page's. The owner's Veyra must not be running on the PC (ship.ps1 rebuilds `out\win-x64-release`, the one exception to rule 1).
   **The update signing key** `D:\VeyraKeys\update-signing.key` stays untouched by hand: never read, copy, print or
   list it; only ship.ps1 uses it. Helpers never ship or push.
3. **No desktop input**: no keystrokes, clicks or cursor moves on the owner's Windows desktop or Mac (no
   CGEventPost/AppleScript keystrokes). Tests drive Veyra through its own test hooks, CDP on a test-only port,
   or events posted to Veyra's own queue.
4. **Git**: commit to `main` locally (merge helper branches with `--no-ff`); push to `origin main` when the owner
   says ship or push (`git -C "C:\Users\HDtog\Desktop\Veyra Browser" push -u origin main`); never force-push. Never commit secrets.
5. **No registry or default-browser changes**, no system settings changes.
6. **Mini PC**: touch only the `veyra-sync` and `veyra-feed` stacks and their folders. ~20 other Docker services and
   the `tailscale` container belong to other projects: never stop, change or prune them (no `docker system prune`).
7. **Mac**: work only in `~/veyra*`, `~/VeyraBuilds.noindex`, `/tmp` and Homebrew; no sudo. Never cause a Keychain
   prompt. Install to `/Applications/Veyra.app` only when the owner's copy is not running.
8. **C: is nearly full**: build outputs go to `E:\veyra_wt\<name>` (see HANDBOOK), never to C:.
9. Opening test windows: OK when the owner says the machine is free or is away; otherwise ask.
10. Test-only code stays behind `VEYRA_TEST_HOOKS`; new `--veyra-*-test` switches must pass
    `tests/security/check_test_code.ps1`.

## How the owner works

- Explain **simply and directly**, no jargon walls; explain what each command does. The owner is often on **Remote
  Control** (phone): end a turn with the question and its choices written in the message (wrap_up buttons may
  not show). Give commands in `powershell` blocks.
- The owner batches fixes: changes land on `main`, then a version bump + `tools/release/notes/<version>.txt`, then on the owner's
  "ship" Claude runs `ship.ps1` once (rule 2): it builds and publishes Windows and (over ssh) the Mac; both auto-update from the mini PC
  (Mac from 0.2.3 on; commit before shipping, the Mac builds HEAD).
- Helpers: up to **5 subagents, Opus 5.5 only (not Fable)**, effort medium or high set explicitly, one task each, in git worktrees with non-overlapping
  scopes; give each a full brief with the rules above; review every report and diff before merging; verify
  claims yourself (builds, tests, live server) before telling the owner something works.
- Be honest about what was not tested by a human (Windows Hello prompt, Mac Keychain in a real run, live sites).
