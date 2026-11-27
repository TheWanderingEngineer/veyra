# vault and stash bridge

Veyra Vault and Stash (VLT-*, STH-*; design and protocol: [`docs/VAULT_SPEC.md`](../VAULT_SPEC.md)). Features:
`app/features/vault/vault_feature.cc` (`vault.*`) and `stash_feature.cc` (`stash.*`), one instance per profile, both
on the process-wide `VaultService` (one Vault per sync account, so every profile's windows see the same Vault and
Stash). Status: **implemented on Windows 2026-11-27** (client `app/features/vault`, server veyra-sync 0.3.0; Mac builds, not run end to end). TypeScript shapes: [`ui/src/lib/vault-types.ts`](../../ui/src/lib/vault-types.ts)
(the source of truth for field names; this page explains them).

## Callers

| Caller | May call |
|---|---|
| `veyra://vault/` | every `vault.*` and `stash.*` command |
| sidebar (`veyra://ui/`) | every `stash.*` command; `vault.status`, `vault.uploadBegin` / `uploadChunk` / `uploadEnd` / `uploadCancel` (stash targets only), `vault.cancelTransfer`, `vault.retryTransfer`, `vault.transfers`, `vault.openSettings`. "Open Vault" is the existing `tabs.new {url: "veyra://vault/"}` |
| `veyra://settings/` | `vault.status`, `vault.settings`, `vault.setSettings`, `vault.clearCache`, `vault.emptyTrash`, `vault.syncNow`, `stash.status`, `stash.previewTtl`, `stash.setTtl`, `stash.clear` |
| other pages | nothing (403) |
| **private windows** (any caller with `is_private`) | **403 for everything**, except `vault.status` and `stash.status`, which answer `{state: "private", …}`; the sidebar of a private window shows no Stash button |

Nothing about items (names, URLs, text, paths) is logged.

## Conventions

- IDs (`id`, `folderId`, `parentId`): node / stash item IDs, 22 characters `[A-Za-z0-9_-]`; `""` = the Vault root.
  Validate: string, `""` or exactly 22 of those characters, else 400.
- `ids`: 1..1000 IDs. Names: string ≤ 1024 bytes (the browser applies VAULT_SPEC §3.1 and answers 400
  `invalid_name` with the reason as the failure message). Text: notes ≤ 4 MiB, stash text ≤ 4 MiB (longer than 60 KiB
  becomes a `.txt` file item), URLs ≤ 8 KiB. Booleans/numbers checked as usual; anything else 400.
- Times are ms since the Unix epoch in **server time** for server facts (`createdMs`, `expiresMs`, …); replies that
  matter for countdowns carry `nowMs` (server-clock corrected), so the UI never mixes clocks.
- **URLs for images and viewing** (`thumb`, `fileUrl`) are built by the browser (`veyra://vault-file/…`); the UI only
  uses them as `src` (with `crossorigin="anonymous"` when drawing into a canvas). Never build or parse them in the UI.
- **Bytes never travel through the bridge**, except the fallback slice upload and thumbnails (below). Drops, pastes and
  file pickers are handled by the browser, which reads the files itself.

## Errors

Router failure `(code, message)`; `message` is one user-visible sentence; the reason word is the start of the
message before `: ` (e.g. `"name_taken: A file named “a.txt” already exists here."`), so pages can branch on it.

| Code | Reasons |
|---|---|
| 400 | `bad_args`, `invalid_name`, `invalid_url`, `too_large` |
| 403 | `forbidden` (caller not allowed, private window) |
| 404 | `not_found` (unknown or purged item, unknown transfer) |
| 409 | `name_taken`, `not_viewable`, `in_trash`, `conflict`, `signed_out`, `unavailable` (server has no Vault), `no_drop` (nothing to match a drop), `busy` |
| 410 | `gone` (a downloaded file was moved or deleted: `vault.showInFolder`) |
| 503 | `offline` (needs the server right now: versions, opening an uncached file) |
| 507 | `storage_full` (server disk or quota), `stash_full` |
| 500 | `internal` |

Writes **never** fail for being offline: they are queued (item `state: "pending"`) and applied later (VAULT_SPEC §7.3).

## vault.* commands

| Command | Args | Reply |
|---|---|---|
| `vault.status` | `{}` | `VaultStatus` |
| `vault.home` | `{}` | `{pinned: Collection[], recent: VaultItem[] (≤ 12), tags: TagCount[] (≤ 20), stash: StashItem[] (≤ 5), status: VaultStatus, nowMs}` |
| `vault.list` | `{folderId, trash?: bool, sort?: SortKey, desc?: bool, offset?: int ≥ 0, limit?: 1..1000}` | `{items: VaultItem[], total, folder: VaultItem \| null (null = root or trash), path: Crumb[]}` (folders first, then `sort`) (`{folderId: <a folder inside the Trash>, trash: true}` lists its contents, read-only) |
| `vault.search` | `{query: string ≤ 512, categories?: Category[], tags?: string[] ≤ 10, folderId?: string, includeTrash?: bool, includeStash?: bool, limit?: 1..500}` | `{items: VaultItem[], total, stash: StashItem[]}` (`stash` empty unless `includeStash`). `query` syntax: VAULT_SPEC §12.1 (words, `#tag`, `type:`, `ext:`, quotes); parsed by the browser (an empty `query` with `categories` or `tags` returns every item matching them) |
| `vault.recent` | `{limit?: 1..200, categories?: Category[]}` | `{items: VaultItem[]}` (newest added or changed first, every device) |
| `vault.collections` | `{}` | `{pinned: Collection[], tags: TagCount[]}` (all tags by count) |
| `vault.folders` | `{parentId}` | `{folders: VaultItem[]}` (child folders, for the Move/Copy dialog tree; not in trash) |
| `vault.get` | `{id}` | `{item: VaultItem, path: Crumb[], properties: Properties}`; 404 |
| `vault.versions` | `{id}` | `{versions: VersionInfo[]}` newest first; 503 offline |
| `vault.note` | `{id}` | `{title, text, version, monospace}` (long notes fetched from the server: 503 offline if not cached) |
| `vault.createFolder` | `{parentId, name}` | `{item}`; 409 `name_taken`; 400 `invalid_name` |
| `vault.createNote` | `{parentId, title, text, monospace?: bool}` | `{item}` (title `""` → from the first line; a taken title gets "(2)") |
| `vault.updateNote` | `{id, baseVersion, title?, text, monospace?}` | `{item}` (autosave; on a concurrent edit both versions are kept and `vault.notice {kind: "conflict"}` follows) |
| `vault.createLink` | `{parentId, url (http/https), title?}` | `{item}`; 400 `invalid_url` |
| `vault.rename` | `{id, name}` | `{item}`; 409 `name_taken`, 400 `invalid_name`, 409 `in_trash` |
| `vault.move` | `{ids, folderId}` | `BulkResult` (name clashes get "keep both" names, listed in `renamed`; moving a folder into itself → in `failed` with `cycle`) |
| `vault.copy` | `{ids, folderId}` | `BulkResult` (no upload: copies share the stored content) |
| `vault.trash` | `{ids}` | `BulkResult` |
| `vault.restore` | `{ids}` (trash roots) | `BulkResult` (`renamed`, `movedToRoot`) |
| `vault.purge` | `{ids}` (trash roots) | `BulkResult` (delete forever; the UI confirms first) |
| `vault.emptyTrash` | `{}` | `BulkResult` |
| `vault.setTags` | `{ids, add?: string[] ≤ 32, remove?: string[] ≤ 32}` (at least one non-empty) | `BulkResult` |
| `vault.pin` | `{kind: "folder", id, pinned: bool}` or `{kind: "tag", tag, pinned: bool}` | `{ok: true}` (account-wide, every device) |
| `vault.reorderPins` | `{pins: PinRef[] ≤ 64}` | `{ok: true}` |
| `vault.pick` | `{folderId, folders?: bool}` | `{queued: int}` (native "Open files" / "Choose folder" dialog; 0 if cancelled) |
| `vault.drop` | `{folderId, files: {name, size}[] ≤ 1000, hasLink?: bool, hasText?: bool}` | `{accepted: bool, queued: int, transferIds?: string[]}`: `accepted: false` = the browser has no matching drag data: use the slice path for `files` (links and text: `vault.createLink` / `vault.createNote`) |
| `vault.paste` | `{folderId}` | `{queued: int, kind: "files" \| "image" \| "link" \| "text" \| "none"}` (the browser reads the OS clipboard; text becomes a note) |
| `vault.uploadBegin` | `{target: {area: "vault", folderId} \| {area: "stash"}, name, size: 0..2 GiB, mime?: string, lastModified?: ms}` | `{transferId}` (fallback slice path) |
| `vault.uploadChunk` | `{transferId, offset, data: base64 ≤ 1 MiB decoded}` | `{ok: true}` (in order; offset must equal bytes received) |
| `vault.uploadEnd` | `{transferId}` | `{ok: true}` (the item appears when the upload commits) |
| `vault.uploadCancel` | `{transferId}` | `{ok: true}` |
| `vault.replace` | `{id, baseVersion}` | `{queued: int}` (picker; the chosen file becomes the new version; a concurrent change keeps both) |
| `vault.open` | `{id, version?: int, background?: bool}` | `{ok: true}` (viewer tab `veyra://vault-file/…`); 409 `not_viewable` (UI offers Download); links open their URL (http/https) |
| `vault.download` | `{ids ≤ 100, saveAs?: bool}` | `{started: int}` (files only in v1; folders listed in a 409 `not_viewable` failure if all are folders) |
| `vault.downloadVersion` | `{id, version}` | `{started: 1}` |
| `vault.restoreVersion` | `{id, version}` | `{item}` (the old content becomes current; the replaced one becomes a version) |
| `vault.copyToClipboard` | `{id}` | `{kind: "text" \| "link" \| "image"}`; 409 `not_viewable` for other files |
| `vault.setThumbnail` | `{id, version, data: base64 WebP ≤ 64 KiB, width ≤ 320, height ≤ 320}` | `{ok: true}` (ignored with `{ok: true}` if the item changed meanwhile) |
| `vault.transfers` | `{}` | `{items: Transfer[]}` |
| `vault.cancelTransfer` | `{id}` | `{ok: true}` |
| `vault.retryTransfer` | `{id}` | `{ok: true}` |
| `vault.showInFolder` | `{id}` (the transfer id of a finished download) | `{ok: true}`; 410 if the file is gone |
| `vault.openPage` | `{}` | `{ok: true}`: opens or focuses `veyra://vault/` in the caller's window (callers: settings, sidebar; pages cannot navigate to `veyra://` themselves) |
| `vault.viewPrefs` | `{}` | `ViewPrefs` (this profile) |
| `vault.setViewPrefs` | `Partial<ViewPrefs>` | `{ok: true}` |
| `vault.settings` | `{}` | `DeviceSettings` |
| `vault.setSettings` | `{cacheLimit?: 268435456 \| 536870912 \| 2147483648 \| 8589934592, meteredLarge?: "wait" \| "allow"}` | `{ok: true}` |
| `vault.clearCache` | `{}` | `{ok: true}` |
| `vault.syncNow` | `{}` | `{ok: true}` |
| `vault.openSettings` | `{}` | `{ok: true}` (opens or focuses `veyra://settings/#vault`) |
| `vault.diagnostics` | `{}` | `{nodes, folders, files, notes, links, trash, stash, pendingOps, transfers, integrityErrors, cacheBytes, vaultSeq, stashSeq, keyringGen, rollbackWarning}` (counts only; e2e scripts and the sync-internals Vault block) |

## stash.* commands

| Command | Args | Reply |
|---|---|---|
| `stash.status` | `{}` | `{state: VaultState, count, ttlSeconds, nextExpiryMs, nowMs}` |
| `stash.list` | `{}` | `{items: StashItem[], ttlSeconds, nowMs}` (newest first; uploading placeholders of this device included) |
| `stash.addText` | `{text}` | `{item: StashItem}` (a single http(s) URL becomes a link item) |
| `stash.pick` | `{}` | `{queued: int}` |
| `stash.drop` | `{files: {name, size}[] ≤ 100, hasLink?: bool, hasText?: bool}` | `{accepted: bool, queued: int, transferIds?: string[]}` (as `vault.drop`; links and text are taken from the drag data too) |
| `stash.paste` | `{}` | `{queued: int, kind: "files" \| "image" \| "link" \| "text" \| "none"}` |
| `stash.copy` | `{id}` | `{kind: "text" \| "link" \| "image"}`; 409 `not_viewable` for other files |
| `stash.open` | `{id, background?: bool}` | `{ok: true}` (link: its URL in a new tab; viewable file: viewer tab); 409 `not_viewable` |
| `stash.download` | `{id, saveAs?: bool}` | `{started: 1}` |
| `stash.toVault` | `{id, folderId?: string}` (absent = the last "Move to Vault" folder) | `{item: VaultItem}` (no upload; the stash item disappears on every device) |
| `stash.delete` | `{id}` | `{ok: true}` |
| `stash.clear` | `{}` | `{deleted: int}` |
| `stash.previewTtl` | `{seconds}` | `{wouldDelete: int}` |
| `stash.setTtl` | `{seconds: 600..2592000}` | `{ttlSeconds}` (account-wide; applies to every item at once: the UI asks first when `wouldDelete > 0`) |
| `stash.setThumbnail` | `{id, data: base64 WebP ≤ 64 KiB, width, height}` | `{ok: true}` |

## Events

| Event | Data | When / who |
|---|---|---|
| `vault.status` | `VaultStatus` | state, connection, usage, counts changed (≤ 2/s); every window's sidebar and every vault/settings page |
| `vault.changed` | `{seq, ids?: string[] (≤ 200), remote: bool}` | the index changed (local intent or server change); without `ids` reload the current view |
| `vault.transfers` | `{items: Transfer[], removed?: string[]}` | progress (≤ 4/s per transfer, last update guaranteed), state changes |
| `vault.notice` | `{kind: NoticeKind, message, ids?: string[]}` | something the user should know (conflict kept both, renamed, moved to root, dropped intent, storage full, integrity error, file changed during upload) → toast |
| `stash.changed` | `{count, nextExpiryMs, ttlSeconds}` | item added / removed / expired / moved, lifetime changed. **Also sent once to each sidebar right after its `ui.ready`** (the footer badge needs no startup call) |
| `stash.show` | `{windowId}` | command `stash.open` (Ctrl/Cmd+Shift+S, palette): sent only to that window's sidebar, which opens or closes the popover |

## Types

See `ui/src/lib/vault-types.ts` for the exact TypeScript. Summary:

```ts
type VaultState = 'private' | 'signed_out' | 'unavailable' | 'loading' | 'ready' | 'syncing' | 'offline' | 'error';
type Category = 'folder' | 'image' | 'video' | 'audio' | 'document' | 'archive' | 'code' | 'note' | 'link' | 'other';
type SortKey = 'name' | 'modified' | 'added' | 'size' | 'kind';
type ItemState = 'synced' | 'pending' | 'uploading' | 'failed' | 'conflict' | 'damaged';

VaultItem = { id, parentId, kind: 'folder'|'file'|'note'|'link', name, ext, mime, category, size, childCount,
  createdMs, modifiedMs, tags: string[], pinned, thumb: string|null, fileUrl: string|null, viewable,
  url?: string, notePreview?: string, state: ItemState, progress?: number (0..1), trashedMs?, purgeMs?,
  addedBy: DeviceRef, changedBy: DeviceRef, version, versions }
Crumb = { id, name }                         // root first; id '' = Vault
Properties = { addedMs, modifiedMs, fileModifiedMs, serverModifiedMs, addedBy, changedBy, storedBytes,
  contentHash: string, verified: boolean, location: Crumb[] }
VersionInfo = { version, replacedMs, expiresMs, by: DeviceRef, size, fileUrl: string|null }
Collection = { kind: 'folder'|'tag', id?: string, tag?: string, title, count, size, covers: string[] (≤ 4 thumbs), missing }
TagCount = { tag, count }
PinRef = { kind: 'folder', id } | { kind: 'tag', tag }
DeviceRef = { id, name, thisDevice: boolean }
StashItem = { id, kind: 'text'|'link'|'image'|'file', title, text?, url?, name?, mime?, size, createdMs, expiresMs,
  device: DeviceRef, thumb: string|null, fileUrl: string|null, viewable, state: 'ready'|'pending'|'uploading'|'failed',
  progress?, transferId? }
Transfer = { id, direction: 'up'|'down', area: 'vault'|'stash', name, size, done, speed, state, error, target,
  itemId?, savedPath?, startedMs, endedMs }
Usage = { usedBytes, vaultBytes, trashBytes, versionsBytes, stashBytes, capacityBytes, availableBytes, quotaBytes,
  diskTotalBytes, diskFreeBytes, reserveBytes }
VaultStatus = { state, message, serverHost, connected, lastSyncMs, pendingOps, transfers: {running, queued, failed},
  usage: Usage|null, trashCount, stashCount, ttlSeconds, storageFull, rollbackWarning, integrityErrors }
BulkResult = { done, renamed: string[], movedToRoot: string[], failed: {id, reason}[] }
ViewPrefs = { view: 'grid'|'list', sort: SortKey, desc: boolean, details: boolean }
DeviceSettings = { cacheLimit, cacheBytes, meteredLarge: 'wait'|'allow', downloadsDir: string }
NoticeKind = 'conflict'|'renamed'|'moved_to_root'|'dropped'|'quota'|'disk_full'|'integrity'|'source_changed'|'error'|'info'
```

## Behaviour notes

- **Drops** (VAULT_SPEC §11.6): the page calls `preventDefault()` on `dragover`/`drop` (so Chromium never navigates),
  then sends `vault.drop` / `stash.drop` with what `DataTransfer` showed. The browser matches it with the drag data it
  recorded for that browser in `OnDragEnter` (≤ 2 minutes, same count) and uploads from the real paths (folders
  recursively). `accepted: false` → the page streams each `File` with `vault.uploadBegin` / `uploadChunk` (1 MiB) /
  `uploadEnd`, at most 2 at a time. Dropping Vault items inside the page is a move (`vault.move`), not an upload.
- **Paste**: Ctrl/Cmd+V outside text fields (and the Paste buttons) → `vault.paste` / `stash.paste`; the page never
  reads the clipboard itself.
- **Thumbnails**: right after a drop the page may make a WebP thumbnail from the dropped `File` (images:
  `createImageBitmap` + `OffscreenCanvas`; videos in the vault page: a frame at 1 s) and send it with
  `vault.setThumbnail` / `stash.setThumbnail` once the item exists (match by `transferId` → `itemId` in
  `vault.transfers`). Items shown without `thumb` but `category: "image"` and `size ≤ 8 MiB` may use `fileUrl` directly;
  the vault page may also generate missing thumbnails lazily from `fileUrl` (`<img crossorigin="anonymous">` → canvas).
- **Footer badge**: `stash.changed.count` (0 hides it).
- **Countdowns** ("Deletes in 52m"): `expiresMs − nowMs` from the last reply, advanced with the page's own monotonic
  clock; refreshed every 30 s only while visible.
- Every reply is validated by the page (`src/pages/vault/api.ts`, `src/components/stash/model.ts`), like `syncModel.ts`.

## Implementation facts (client, 2026-11-27)

- **Drops on the vault page (Windows)**: tabs are Chrome style, and CEF calls `CefDragHandler::OnDragEnter` only for
  Alloy-style browsers (`include/cef_drag_handler.h`), so `vault.drop` from a tab answers `{accepted: false}` there:
  the page uploads with the slice path. The sidebar (Alloy) records drags, so `stash.drop` in the sidebar uploads by
  path (folders are skipped with a notice for the Stash). macOS tabs are Alloy style: drops by path there.
- **`transferIds`** of a drop: file entries get the upload's transfer ID before the upload starts; a dropped folder's
  entry is an ID that never appears in `vault.transfers` (its files get their own IDs).
- **Stash lifetime**: `stash.setTtl` accepts the server's range (`VaultInfo` limits; 600 s…30 days by default, lower on
  test servers started with `VEYRA_STASH_MIN_TTL`).
- **Long notes**: notes are stored inline in the node meta (the 64 KiB padded envelope after zstd: about 48 KB of
  ordinary text or more); longer text is refused with 400 `too_large` in v1 (long notes other clients wrote as a
  content are read).
- **`vault.download {saveAs: true}`** opens a folder chooser; the file keeps its Vault name (a free name if taken).
- **Test hooks** (test builds started with `--veyra-vault-test`): the settings page and the sidebar may call every
  `vault.*` / `stash.*` command, plus `vault.testUpload {paths, folderId?, stash?}` and `vault.testDownload {ids, dir,
  stash?}` (tests/vault/vault_e2e.ps1).
