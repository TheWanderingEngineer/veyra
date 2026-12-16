# Import bridge (IMP-001, IMP-002, IMP-003)

Bookmarks, history and the user's own search engines from **Chrome, Edge and Brave** on this computer (Windows
`%LOCALAPPDATA%\<vendor>\<browser>\User Data`, macOS `~/Library/Application Support/<vendor>/<browser>`), from
Settings → Import and the welcome page. Passwords are **never** read from those browsers (their stores are encrypted
with the user's OS keys; Veyra does not decrypt them): the pages guide the user to the browser's CSV export and
Veyra's CSV import (PWD-005, Settings → Passwords).

Code: `app/features/import/` (feature `import_feature.cc`; readers `core/chromium_import.{h,cc}` and a strict JSON
parser `core/import_json.{h,cc}`; writing `core/import_apply.{h,cc}`), UI `ui/src/components/import/` (shared panel and
model), `ui/src/pages/settings/ImportSection.svelte`.

## Behaviour

- **Detection**: profiles in the order of the browser's `Local State` (names from `info_cache`), then other
  `Default` / `Profile N` folders; Guest / System profiles and profiles without bookmarks or history are not
  offered; at most 50 per browser.
- **Reading** (file thread): `Bookmarks` (JSON, ≤ 256 MB, ≤ 100 000 bookmarks, folders deeper than Veyra's limit
  flattened); `History` and `Web Data` are copied (with their `-wal`) to `<profile>/import-tmp/` and the copy is
  opened read-only (the browser may be running), then deleted. History: the visits within Veyra's retention period
  (≤ 200 000), typed visits kept as typed. Engines: only the user's own (`prepopulate_id = 0`, not auto-added),
  http(s) templates with `{searchTerms}` → `%s`, other `{…}` parameters removed, ≤ 50.
- **Writing**: nothing existing is changed. Bookmarks: *folder* mode (default) puts everything into
  "Imported from Chrome" under Other bookmarks (bar items at its top, "Other bookmarks" / "Mobile bookmarks" as
  subfolders); *merge* mode puts bar items into the Bookmarks bar and the rest into Other bookmarks. A URL Veyra
  already has (anywhere) or that the import already added is skipped and counted; javascript:, chrome:// and other
  non-bookmarkable URLs are skipped. History: one transaction; a visit at the same time of the same page is a
  duplicate; excluded hosts and pages Veyra does not record are skipped. Engines go through `search.addEngine`
  (a keyword or template already there is a duplicate). Changes sync like the user's own.
- **Undo**: the bookmarks of the last runs (folders and items the import created) move to Recently deleted, as long
  as Veyra runs (a token per run).

## Commands (pages `veyra://settings` and `veyra://welcome` only; not from private windows)

| Command | Args | Reply |
|---|---|---|
| `import.detect` | `{}` | `{profiles: [{id, browser, browserName, name, dirName, bookmarks, history, engines}]}` |
| `import.run` | `{id, bookmarks?: bool, history?: bool, engines?: bool, mode?: "folder"\|"merge"}` | `{bookmarks: {found, skipped, added, folders, duplicates, failed, error?}, history: {found, added, pages, duplicates, skipped, error?}, engines: {found, added, duplicates, error?}, undo}` |
| `import.undo` | `{undo}` | `{removed}` |

Parts not asked for are absent from the reply. Errors: 400 bad arguments / unknown profile, 403 private window or
another caller, 409 an import is running.

## Test hooks (`VEYRA_TEST_HOOKS`)

`--veyra-import-roots-test=<folder>`: browsers are looked for only under that folder (laid out like
`%LOCALAPPDATA%` / `~/Library/Application Support`). A test build without it finds no browsers at all: tests never
read the computer's real browsers. E2e: `tests/import/` (fixture profiles written by the test).
