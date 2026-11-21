# ADR-0010: Feature plug-ins, per-feature databases and internal pages

- Status: Decided (2026-11-21, start of Phase 2)
- Covers: ARC-005, ARC-020, SEC-006, NTP-001, HIS-002, BMK-003

## Context

Phase 2 adds many features at once (history, bookmarks, sessions, new tab page, settings, ...). Built the
Phase 1 way, every one of them would edit `veyra_window.cc`, `app/CMakeLists.txt`, the sidebar bridge types
and the Vite config, so features could not be built in parallel and the window class would keep growing.
Several features also need full pages inside normal tabs (`veyra://history`, `veyra://bookmarks`, ...).

## Decision

1. **Feature plug-ins** (`app/features/feature.h`). A feature subclasses `Feature`, registers itself with
   `VEYRA_REGISTER_FEATURE`, and gets: tab/window events, a bridge command prefix (`history.*`), keyboard
   shortcuts no core shortcut uses, startup/shutdown hooks and a `FeatureHost` (open URLs/windows, broadcast
   events, list tabs, its data folder). CMake globs `app/features/**` and `app/services/**`; the unit tests
   glob `tests/unit/*_test.cc` and every `app/features/*/core/`. Nothing shared is edited to add a feature.
2. **One SQLite database per feature** in `<profile>/Veyra/` (Chromium owns the rest of the profile and
   already has files named `History` and `Bookmarks`). Each database lives on its own `db::DbWorker` thread
   with forward-only migrations (`app/services/db/`). One thread per feature keeps features independent; they
   are idle almost always.
3. **Internal pages** are extra entries of the `ui/` bundle (`ui/<host>.html`), served at `veyra://<host>/`
   by the same scheme handler and CSP as the sidebar. Each host may load only its own HTML and the shared
   `assets/`. The renderer injects the bridge only into main frames of `veyra://ui/` and known page hosts.
4. **Trust boundary.** Web content can never reach an internal page: link clicks, form posts, script/meta
   redirects, server redirects, popups and subframes to `veyra://` are blocked in `OnBeforeBrowse` /
   `OnBeforePopup`; only Veyra-initiated loads (explicit/typed), reloads and back/forward are allowed
   (`IsTrustedInternalNavigation`, unit tested). On the bridge, the sidebar may call every command; a page
   only `events.subscribe`, `nav.go` / `tabs.new` (acting on its own tab) and the feature commands the
   feature allows for that host (`Feature::AllowCommandFromPage`).

## Consequences

- Features build and test in isolation (separate worktrees merge without conflicts in shared files).
- Feature replies are asynchronous JSON; each command and event is documented in `docs/bridge/<feature>.md`.
- Cross-feature data (e.g. the new tab page showing top sites from history) goes through bridge commands,
  never direct C++ calls between features, so features stay independent.
- Chrome-style tabs still run Chromium's own history/bookmarks services (ARC-021): to be measured and
  disabled where possible as a follow-up.
