# Veyra: notes for Claude (read first)

Veyra is the owner's personal privacy browser on CEF 158 (Chrome runtime): C++20 + CMake/Ninja, Svelte 5 UI
(`ui/`), SQLite, Rust (Shields), Go (sync server). Windows 11 x64 is primary; macOS (Apple Silicon) works.
Current version: **0.2.1** (shipped 2026-11-26). Everything an agent needs to work here is in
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
2. **Never touch the update signing key** `D:\VeyraKeys\update-signing.key`: don't read it, don't list the folder,
   don't run anything that uses it. The owner runs `tools/release/ship.ps1` personally.
3. **No desktop input**: no keystrokes, clicks or cursor moves on the owner's Windows desktop or Mac (no
   CGEventPost/AppleScript keystrokes). Tests drive Veyra through its own test hooks, CDP on a test-only port,
   or events posted to Veyra's own queue.
4. **Git**: commit to `main` locally (merge helper branches with `--no-ff`); **pushing is blocked**. The owner
   pushes: `git -C "C:\Users\HDtog\Desktop\Veyra Browser" push -u origin main`. Never commit secrets.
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
- The owner batches fixes: changes land on `main`, then a version bump + `tools/release/notes/<version>.txt`, then the owner
  runs `ship.ps1` once (Windows auto-updates from the mini PC). The Mac has no updater yet: after a release,
  build `mac-arm64-release` on the Mac, install to `/Applications`, refresh the `.dmg` on the Mac's Desktop.
- Helpers: up to **5 subagents, Opus 5.5 only (not Fable)**, effort medium or high set explicitly, one task each, in git worktrees with non-overlapping
  scopes; give each a full brief with the rules above; review every report and diff before merging; verify
  claims yourself (builds, tests, live server) before telling the owner something works.
- Be honest about what was not tested by a human (Windows Hello prompt, Mac Keychain in a real run, live sites).
