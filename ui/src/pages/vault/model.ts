// Logic of veyra://vault/ for its lazy parts (VAULT_SPEC §12): search query syntax, sorting, the 2-D grid keyboard
// model, multi-selection, context menu entries, names (validation, "keep both", middle ellipsis), item presentation
// and the friendly text of every error (§13). Re-exports ./core.ts (the startup part). No DOM, no bridge:
// tests/vault.test.mjs drives all of it.
import type { Category, SortKey, StashItem, TransferError, VaultItem } from '../../lib/vault-types';
import { ago, bytes } from '../../components/stash/format';
import { reasonOf, type Selection } from './core';

export * from './core';

// ------------------------------------------------------------------ search (VAULT_SPEC §12.1)

/** The "#ta" being typed at the end of |q|, for tag suggestions (or null). */
export function tagPrefix(q: string): string | null {
  const m = /(?:^|\s)#([^\s#]*)$/.exec(q);
  return m ? m[1]! : null;
}

/** Replaces the "#ta" at the end of |q| with "#tag ". */
export const completeTag = (q: string, tag: string): string => q.replace(/#[^\s#]*$/, `#${tag} `);

/** Tags starting with |prefix| (folded), most used first, at most 8. */
export function suggestTags(prefix: string, tags: { tag: string; count: number }[]): string[] {
  const p = prefix.toLowerCase();
  return tags
    .filter((t) => t.tag.toLowerCase().startsWith(p) && t.tag.toLowerCase() !== p)
    .sort((a, b) => b.count - a.count)
    .slice(0, 8)
    .map((t) => t.tag);
}

/** Picking a sort key from the menu: dates and sizes start newest / largest first. */
export const defaultDesc = (sort: SortKey): boolean => sort === 'modified' || sort === 'added' || sort === 'size';

export interface Query {
  words: string[];
  phrases: string[];
  tags: string[];
  types: string[];
  exts: string[];
}
export const TYPE_WORDS = ['image', 'video', 'audio', 'document', 'archive', 'note', 'link', 'folder', 'code'] as const;

/** Words (prefix match), "quoted phrases", #tag, type:image, ext:pdf. The browser parses it the same way. */
export function parseQuery(q: string): Query {
  const out: Query = { words: [], phrases: [], tags: [], types: [], exts: [] };
  const re = /"([^"]*)"?|(\S+)/g;
  for (let m = re.exec(q); m; m = re.exec(q)) {
    if (m[1] !== undefined) {
      const p = m[1].trim().toLowerCase();
      if (p) out.phrases.push(p);
      continue;
    }
    const t = m[2]!;
    const lower = t.toLowerCase();
    if (t.startsWith('#') && t.length > 1) out.tags.push(t.slice(1));
    else if (lower.startsWith('type:') && (TYPE_WORDS as readonly string[]).includes(lower.slice(5))) out.types.push(lower.slice(5));
    else if (lower.startsWith('ext:') && /^[a-z0-9]{1,10}$/.test(lower.slice(4))) out.exts.push(lower.slice(4));
    else out.words.push(lower);
  }
  return out;
}

/** Whether an item matches a parsed query (the dev mock's search; the browser uses its FTS index). */
export function matchesQuery(item: VaultItem, q: Query): boolean {
  const hay = `${item.name} ${item.tags.join(' ')} ${item.notePreview ?? ''} ${item.url ?? ''}`.toLowerCase();
  const tokens = hay.split(/[^\p{L}\p{N}]+/u);
  if (!q.words.every((w) => tokens.some((t) => t.startsWith(w)) || hay.includes(w))) return false;
  if (!q.phrases.every((p) => hay.includes(p))) return false;
  const tags = item.tags.map((t) => t.toLowerCase());
  if (!q.tags.every((t) => tags.includes(t.toLowerCase()))) return false;
  if (q.types.length && !q.types.includes(item.category)) return false;
  if (q.exts.length && !q.exts.includes(item.ext)) return false;
  return true;
}

export const isEmptyQuery = (q: Query): boolean =>
  !q.words.length && !q.phrases.length && !q.tags.length && !q.types.length && !q.exts.length;

// ------------------------------------------------------------------ sorting (folders first, VAULT_SPEC §12.1)

const collator = new Intl.Collator(undefined, { numeric: true, sensitivity: 'base' });
export function compareItems(a: VaultItem, b: VaultItem, sort: SortKey, desc: boolean): number {
  if ((a.kind === 'folder') !== (b.kind === 'folder')) return a.kind === 'folder' ? -1 : 1;
  let c = 0;
  if (sort === 'modified') c = a.modifiedMs - b.modifiedMs;
  else if (sort === 'added') c = a.createdMs - b.createdMs;
  else if (sort === 'size') c = a.size - b.size;
  else if (sort === 'kind') c = collator.compare(`${a.category} ${a.ext}`, `${b.category} ${b.ext}`);
  if (c === 0) c = collator.compare(a.name, b.name);
  return desc ? -c : c;
}
export const sortItems = (items: VaultItem[], sort: SortKey, desc: boolean): VaultItem[] =>
  [...items].sort((a, b) => compareItems(a, b, sort, desc));

// ------------------------------------------------------------------ grid / list keyboard (VAULT_SPEC §12.6)

/**
 * The index focus moves to for |key| in a grid of |cols| columns and |count| items (a list is cols = 1).
 * PageUp/PageDown move by |pageRows| rows. Returns |index| for keys it does not handle, -1 for an empty view.
 */
export function gridMove(index: number, key: string, cols: number, count: number, pageRows = 5): number {
  if (count <= 0) return -1;
  const c = Math.max(1, cols);
  const i = Math.min(Math.max(index, 0), count - 1);
  switch (key) {
    case 'ArrowRight':
      return Math.min(count - 1, i + 1);
    case 'ArrowLeft':
      return Math.max(0, i - 1);
    case 'ArrowDown':
      return i + c < count ? i + c : i;
    case 'ArrowUp':
      return i - c >= 0 ? i - c : i;
    case 'Home':
      return 0;
    case 'End':
      return count - 1;
    case 'PageDown':
      return Math.min(count - 1, i + c * Math.max(1, pageRows));
    case 'PageUp':
      return Math.max(0, i - c * Math.max(1, pageRows));
    default:
      return index;
  }
}

/** Columns that fit |width| with cards of at least |min| px and |gap| between them. */
export const gridColumns = (width: number, min = 168, gap = 16): number => Math.max(1, Math.floor((width + gap) / (min + gap)));

/** The rows [first, last) of a virtualized view to render for a scroll position (with |overscan| rows each side). */
export function visibleRows(scrollTop: number, viewport: number, rowH: number, rows: number, overscan = 3): [number, number] {
  if (rows <= 0 || rowH <= 0) return [0, 0];
  const first = Math.max(0, Math.floor(scrollTop / rowH) - overscan);
  const last = Math.min(rows, Math.ceil((scrollTop + viewport) / rowH) + overscan);
  return [first, Math.max(first, last)];
}

// ------------------------------------------------------------------ selection (Ctrl/Cmd toggles, Shift ranges)

/** A press on item |index| of |order| (item IDs in view order). */
export function clickSelect(sel: Selection, order: readonly string[], index: number, mods: { toggle?: boolean; range?: boolean }): Selection {
  const id = order[index];
  if (id === undefined) return sel;
  if (mods.range && sel.anchor >= 0) {
    const [a, b] = sel.anchor <= index ? [sel.anchor, index] : [index, sel.anchor];
    const ids = new Set(mods.toggle ? sel.ids : []);
    for (let i = a; i <= b; i++) ids.add(order[i]!);
    return { ids, anchor: sel.anchor };
  }
  if (mods.toggle) {
    const ids = new Set(sel.ids);
    if (ids.has(id)) ids.delete(id);
    else ids.add(id);
    return { ids, anchor: index };
  }
  return { ids: new Set([id]), anchor: index };
}

export const selectAll = (order: readonly string[]): Selection => ({ ids: new Set(order), anchor: order.length ? 0 : -1 });

// ------------------------------------------------------------------ context menu (VAULT_SPEC §12.1)

export type MenuId =
  | 'open'
  | 'openTab'
  | 'download'
  | 'saveAs'
  | 'rename'
  | 'move'
  | 'copyTo'
  | 'tags'
  | 'pin'
  | 'unpin'
  | 'copyText'
  | 'copyLink'
  | 'copyImage'
  | 'properties'
  | 'trash'
  | 'restore'
  | 'purge'
  | 'newFolder'
  | 'newNote'
  | 'newLink'
  | 'upload'
  | 'uploadFolder'
  | 'paste'
  | 'selectAll'
  | 'emptyTrash';
export interface MenuEntry {
  id: MenuId;
  label: string;
  /** Shortcut hint shown on the right. */
  key?: string;
  danger?: boolean;
  disabled?: boolean;
}
export type MenuRow = MenuEntry | 'sep';

/** The menu for |items| (the selection under the press; empty: the empty space of the view). */
export function menuFor(items: readonly VaultItem[], where: 'normal' | 'trash' | 'trashFolder', opts: { mac?: boolean; canPaste?: boolean; offline?: boolean } = {}): MenuRow[] {
  const mod = opts.mac ? '⌘' : 'Ctrl+';
  if (where !== 'normal') {
    if (!items.length) return where === 'trash' ? [{ id: 'emptyTrash', label: 'Empty Trash…', danger: true }] : [];
    if (where === 'trashFolder') return [{ id: 'open', label: 'Open', key: 'Enter' }, { id: 'properties', label: 'Properties', key: opts.mac ? '⌥↵' : 'Alt+Enter' }];
    return [
      { id: 'restore', label: 'Restore' },
      'sep',
      { id: 'properties', label: 'Properties', key: opts.mac ? '⌥↵' : 'Alt+Enter' },
      'sep',
      { id: 'purge', label: 'Delete forever…', key: 'Del', danger: true },
    ];
  }
  if (!items.length) {
    return [
      { id: 'newFolder', label: 'New folder' },
      { id: 'newNote', label: 'New note' },
      { id: 'newLink', label: 'New link…' },
      { id: 'upload', label: 'Upload files…' },
      'sep',
      { id: 'paste', label: 'Paste', key: `${mod}V`, disabled: opts.canPaste === false },
      { id: 'selectAll', label: 'Select all', key: `${mod}A` },
    ];
  }
  const one = items.length === 1 ? items[0]! : null;
  const files = items.filter((i) => i.kind === 'file');
  // Damaged on the server (VAULT_SPEC §17a): nothing to open or download, the rest still works.
  const damaged = !!one && one.state === 'damaged';
  const rows: MenuRow[] = [{ id: 'open', label: 'Open', key: 'Enter', disabled: damaged && one!.kind !== 'folder' }];
  if (one && !damaged && one.kind !== 'folder' && (one.viewable || one.kind === 'link')) rows.push({ id: 'openTab', label: 'Open in new tab' });
  if (files.some((f) => f.state !== 'damaged')) {
    const ok = files.filter((f) => f.state !== 'damaged').length;
    rows.push({ id: 'download', label: ok > 1 ? `Download ${ok} files` : 'Download' });
    if (one?.kind === 'file') rows.push({ id: 'saveAs', label: 'Save as…' });
  }
  rows.push('sep');
  if (one) rows.push({ id: 'rename', label: 'Rename', key: 'F2' });
  rows.push({ id: 'move', label: 'Move to…' }, { id: 'copyTo', label: 'Copy to…' }, { id: 'tags', label: 'Tags…' });
  if (one?.kind === 'folder') rows.push(one.pinned ? { id: 'unpin', label: 'Unpin from Home' } : { id: 'pin', label: 'Pin to Home' });
  if (one?.kind === 'note') rows.push({ id: 'copyText', label: 'Copy text' });
  if (one?.kind === 'link') rows.push({ id: 'copyLink', label: 'Copy link' });
  if (one?.kind === 'file' && one.category === 'image') rows.push({ id: 'copyImage', label: 'Copy image' });
  rows.push('sep');
  if (one) rows.push({ id: 'properties', label: 'Properties', key: opts.mac ? '⌥↵' : 'Alt+Enter' });
  rows.push({ id: 'trash', label: 'Move to Trash', key: 'Del', danger: true });
  // No separator at the end or twice in a row.
  return rows.filter((r, i, all) => r !== 'sep' || (i > 0 && i < all.length - 1 && all[i - 1] !== 'sep'));
}

// ------------------------------------------------------------------ names (VAULT_SPEC §3.1, §3.3)

const RESERVED = /^(con|prn|aux|nul|com[1-9]|lpt[1-9])(\..*)?$/i;
const utf8Length = (s: string) => new TextEncoder().encode(s).length;

/** Why |name| is not a valid Vault name ('' when it is). The browser checks again and has the last word. */
export function nameProblem(raw: string): string {
  const name = raw.normalize('NFC');
  if (!name.trim()) return 'Enter a name.';
  if (utf8Length(name) > 255) return 'That name is too long.';
  // eslint-disable-next-line no-control-regex
  if (/[\u0000-\u001f\u007f]/.test(name)) return "Names can't contain control characters.";
  if (/[/\\:*?"<>|]/.test(name)) return 'Names can\'t contain / \\ : * ? " < > |';
  if (name === '.' || name === '..') return 'Choose another name.';
  if (name !== name.trim()) return "Names can't start or end with a space.";
  if (name.endsWith('.')) return "Names can't end with a period.";
  if (RESERVED.test(name)) return 'That name is reserved by Windows.';
  return '';
}

/** [stem, ".ext"]: the extension is the part after the last "." when it has 1–10 characters and the name does not
 *  start with it (".bashrc" has none). */
export function splitExt(name: string): [string, string] {
  const dot = name.lastIndexOf('.');
  if (dot <= 0 || name.length - dot - 1 < 1 || name.length - dot - 1 > 10) return [name, ''];
  return [name.slice(0, dot), name.slice(dot)];
}

/** "a.txt" → "a (2).txt" (n = 2). */
export function keepBothName(name: string, n: number): string {
  const [stem, ext] = splitExt(name);
  return `${stem} (${n})${ext}`;
}

/** The first free "keep both" name in |taken| (folded), up to 99. */
export function freeName(name: string, taken: Iterable<string>): string {
  const set = new Set([...taken].map((t) => t.toLowerCase()));
  if (!set.has(name.toLowerCase())) return name;
  for (let n = 2; n <= 99; n++) {
    const candidate = keepBothName(name, n);
    if (!set.has(candidate.toLowerCase())) return candidate;
  }
  return keepBothName(name, Date.now() % 100000);
}

/** "notes (conflict from Mac 2026-11-26 14-02).txt" */
export const isConflictCopy = (name: string): boolean => /\(conflict from .+ \d{4}-\d{2}-\d{2} \d{2}-\d{2}\)/.test(name);

/** Shortens |name| to about |max| characters, cutting the middle so the end and the extension stay visible. */
export function middleEllipsis(name: string, max: number): string {
  const chars = [...name];
  if (chars.length <= max) return name;
  const [, ext] = splitExt(name);
  const tail = Math.min(Math.max(ext.length + 4, Math.floor(max / 3)), max - 2);
  const head = max - tail - 1;
  return `${chars.slice(0, head).join('')}…${chars.slice(chars.length - tail).join('')}`;
}

// ------------------------------------------------------------------ item presentation

export type KindIcon = 'folder' | 'image' | 'video' | 'audio' | 'document' | 'archive' | 'code' | 'note' | 'link' | 'file';
export const iconOf = (item: Pick<VaultItem, 'category'>): KindIcon => (item.category === 'other' ? 'file' : item.category);

/** Letter tile for items without a thumbnail: the extension (or first letter) and one of the --mono-* tints. */
export function tileOf(item: Pick<VaultItem, 'name' | 'ext' | 'category'>): { text: string; tone: number } {
  const tones: Partial<Record<Category, number>> = { document: 1, archive: 3, code: 2, audio: 4, video: 0, image: 2, note: 3, link: 1, folder: 0 };
  return { text: (item.ext || [...item.name][0] || '?').slice(0, 4).toUpperCase(), tone: tones[item.category] ?? 5 };
}

/** "2.4 MB · 3 h ago · PC" (folders: "214 items · 3 GB"). */
export function metaOf(item: VaultItem, nowMs: number): string {
  if (item.kind === 'folder') {
    const n = item.childCount;
    return `${n === 1 ? '1 item' : `${n.toLocaleString()} items`}${item.size ? ` · ${bytes(item.size)}` : ''}`;
  }
  const parts: string[] = [];
  if (item.kind === 'file') parts.push(bytes(item.size));
  else if (item.kind === 'link' && item.url) parts.push(hostOf(item.url));
  parts.push(ago(item.modifiedMs || item.createdMs, nowMs));
  const dev = item.changedBy.name || item.addedBy.name;
  if (dev) parts.push(item.changedBy.thisDevice ? 'This device' : dev);
  return parts.join(' · ');
}

export const hostOf = (url: string): string => {
  try {
    return new URL(url).host.replace(/^www\./, '');
  } catch {
    return '';
  }
};

/** Kind column of the list view: "PDF document", "JPEG image", "Folder", "Note", "Link". */
export function kindLabel(item: Pick<VaultItem, 'kind' | 'category' | 'ext'>): string {
  if (item.kind === 'folder') return 'Folder';
  if (item.kind === 'note') return 'Note';
  if (item.kind === 'link') return 'Link';
  const word: Partial<Record<Category, string>> = { image: 'image', video: 'video', audio: 'audio', document: 'document', archive: 'archive', code: 'code' };
  const ext = item.ext ? item.ext.toUpperCase() : '';
  const w = word[item.category] ?? 'file';
  return ext ? `${ext} ${w}` : w[0]!.toUpperCase() + w.slice(1);
}

/** The state badge of a card ('' = none). */
export function stateBadge(item: VaultItem): string {
  switch (item.state) {
    case 'uploading':
      return `Uploading ${Math.round((item.progress ?? 0) * 100)} %`;
    case 'pending':
      return 'Waiting to sync';
    case 'failed':
      return 'Upload failed';
    case 'conflict':
      return 'Conflict copy';
    case 'damaged':
      return 'Damaged on server';
    default:
      return '';
  }
}

// ------------------------------------------------------------------ errors (VAULT_SPEC §13, bridge "Errors")

/** The browser's own sentence after the reason word (it is written for people), else ''. */
function detailOf(e: unknown): string {
  const msg = String((e as { message?: string } | null)?.message ?? '');
  const inner = /failed \(-?\d+\): (.*)$/s.exec(msg)?.[1] ?? msg;
  const m = /^[a-z_]+: (.+)$/s.exec(inner);
  return m ? m[1]!.trim() : '';
}

const FRIENDLY: Record<string, string> = {
  bad_args: 'Something about that request was wrong. Please try again.',
  invalid_name: "That name can't be used.",
  invalid_url: 'Enter a web address that starts with http:// or https://.',
  too_large: 'That is too large for the Vault.',
  request_too_large: 'This file is too large for the Vault or the Stash.',
  item_exists: 'That is already in the Stash.',
  vault_unavailable: "The Vault isn't available on the server right now. Try again in a moment.",
  damaged: "This item's data is damaged on the server, so it can't be opened or downloaded.",
  forbidden: "The Vault isn't available here.",
  not_found: 'That item no longer exists.',
  name_taken: 'An item with that name already exists here.',
  not_viewable: "This file can't be shown in a tab. Download it instead.",
  in_trash: 'That item is in the Trash. Restore it first.',
  conflict: 'Another device changed it at the same time. Both versions were kept.',
  signed_out: 'Sign in to Veyra Sync to use the Vault.',
  unavailable: "Your server doesn't have the Vault yet.",
  no_drop: "Couldn't read what was dropped. Try again or use Upload.",
  busy: 'The Vault is busy. Try again in a moment.',
  gone: 'The file was moved or deleted.',
  offline: 'This needs the server, which is not reachable right now.',
  storage_full: 'Server storage is full. Empty the Trash or raise the limit.',
  stash_full: 'The Stash is full. Delete some items first.',
  cycle: "A folder can't be moved into itself.",
  internal: 'Something went wrong. Please try again.',
};

/** One sentence for a failed command, never a stack trace (VAULT_SPEC §12.2 "Error (other)"). */
export function errorText(e: unknown): string {
  const reason = reasonOf(e);
  const detail = detailOf(e);
  // The browser's own sentence is the best one for names and conflicts ("A file named “a.txt” already exists here.").
  if (detail && (reason === 'name_taken' || reason === 'invalid_name' || reason === 'invalid_url' || reason === 'too_large' || reason === 'request_too_large')) return detail;
  return FRIENDLY[reason] ?? FRIENDLY.internal!;
}

/** A transfer's failure in words (bridge Transfer.error). */
export function transferErrorText(error: TransferError): string {
  switch (error) {
    case 'network':
      return 'Waiting for the network';
    case 'server':
      return 'The server had a problem';
    case 'quota':
      return 'Your Vault storage is full';
    case 'disk_full':
      return 'Server disk is full';
    case 'local_disk':
      return 'Not enough space on this device';
    case 'integrity':
      return 'Failed its integrity check';
    case 'source_changed':
      return 'The file changed while uploading';
    case 'source_missing':
      return 'The file is gone from this device';
    case 'cancelled':
      return 'Cancelled';
    case 'name':
      return 'Invalid file name';
    default:
      return '';
  }
}

/** "Uploading 3 of 7 · 1.2 GB left · 34 MB/s" for the transfers tray. */
export function transfersSummary(list: readonly { direction: 'up' | 'down'; size: number; done: number; speed: number; state: string }[]): string {
  const active = list.filter((t) => t.state !== 'done' && t.state !== 'cancelled' && t.state !== 'failed');
  if (!active.length) {
    const failed = list.filter((t) => t.state === 'failed').length;
    return failed ? `${failed} transfer${failed === 1 ? '' : 's'} failed` : 'All transfers done';
  }
  const ups = list.filter((t) => t.direction === 'up');
  const verb = active.every((t) => t.direction === 'down') ? 'Downloading' : 'Uploading';
  const pool = verb === 'Uploading' ? ups : list;
  const done = pool.filter((t) => t.state === 'done').length;
  const left = active.reduce((n, t) => n + Math.max(0, t.size - t.done), 0);
  const speed = active.reduce((n, t) => n + t.speed, 0);
  return `${verb} ${Math.min(pool.length, done + 1)} of ${pool.length} · ${bytes(left)} left${speed ? ` · ${bytes(speed)}/s` : ''}`;
}

// ------------------------------------------------------------------ stash → vault, misc

/** Title of a stash item as a Vault note (first line, at most 60 characters, VAULT_SPEC §9). */
export const noteTitleOf = (s: Pick<StashItem, 'text' | 'title'>): string => (s.text ?? s.title).split('\n')[0]!.trim().slice(0, 60) || 'Note';

/** A live-region sentence after a bulk command ("3 items moved to Trash"). */
export function bulkSentence(verb: string, done: number, failed: number): string {
  const what = done === 1 ? '1 item' : `${done} items`;
  return failed ? `${what} ${verb}, ${failed} couldn't be` : `${what} ${verb}`;
}
