# Veyra

**The web, quietly.**

Veyra is a calm, private Chromium-based browser for Windows and macOS, with built-in blocking, end-to-end encrypted sync to your own server, and an AI assistant that works on the pages you choose. It is a personal project built on [CEF](https://bitbucket.org/chromiumembedded/cef).

> **Status: version 0.2.1 (2026-11-26)** — used by the owner on Windows and macOS. Start with [`CLAUDE.md`](CLAUDE.md), [`docs/HANDBOOK.md`](docs/HANDBOOK.md) and [`docs/ROADMAP.md`](docs/ROADMAP.md). See [`docs/STATUS.md`](docs/STATUS.md) for what is Planned, Implemented, Tested, or Experimental.

## Documents

| Document | Purpose |
|---|---|
| [`requirements.md`](requirements.md) | Single source of truth for scope, priorities and decisions |
| [`CLAUDE.md`](CLAUDE.md) | Rules and orientation for Claude sessions |
| [`docs/HANDBOOK.md`](docs/HANDBOOK.md) | Operations: machines, servers, build/test/release, sync, workflow, history |
| [`docs/ROADMAP.md`](docs/ROADMAP.md) | What comes next |
| [`docs/`](docs/) | ADRs, status tracker, threat model, performance reference, known gaps |
| [`branding/BRAND.md`](branding/BRAND.md) | Brand guide (Fold mark, palette, slogan) |
| [`ui/`](ui/) | Internal WebUI (browser sidebar) — TypeScript + Svelte |

## Targets

- Windows 11 x64
- macOS Apple Silicon (arm64)

## Building (Windows)

Requirements: Visual Studio 2022+ or Build Tools with the C++ workload (provides MSVC, CMake and Ninja), Node.js 20+, ~5 GB free disk for the CEF distribution and build output.

```powershell
# Builds the UI bundle and the browser (Release). Downloads and hash-verifies the pinned CEF on first run.
./tools/build.ps1 -Config Release

# Run
./out/win-x64-release/app/Release/veyra.exe
```

Optional: put the CEF download cache on another drive by creating `CMakeUserPresets.json` (git-ignored) or setting the environment variable `VEYRA_CEF_CACHE_DIR`.

## Building (macOS)

```bash
./tools/build.sh Release
open out/mac-arm64-release/app/Release/Veyra.app
```

## Principles

Security first (Chromium's sandbox and site isolation are never weakened), private by default (no telemetry), reuse Chromium instead of reinventing it, lean on memory, and honest about what works.
