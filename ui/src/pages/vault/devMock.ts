// Development stand-in for the vault.* and stash.* commands and events (docs/bridge/vault.md), used by
// veyra://vault/ (./api.ts), the sidebar's mock bridge (lib/mock.ts: the Stash button and popover) and the settings
// section (settings/vaultApi.ts). `npm run dev` only: lazily imported, never loaded inside CEF.
//
// An in-memory Vault of three devices with folders, photos (a "Camera roll" of 2,400 for the virtualized grid),
// documents, notes, links, tags, pins, a Trash and a Stash; uploads, downloads and moves progress like the real
// thing and send vault.changed / vault.transfers / vault.notice / stash.changed. Thumbnails are generated SVG
// pictures (data: URLs stand in for veyra://vault-file/).
//
// Presets: `?vault=` signed_out | unavailable | loading | empty | offline | full | private | error | down (503
// vault_unavailable),
// `&drop=accept` (drops answer accepted: true instead of the slice-upload fallback),
// `&theme=dark|light&finish=glossy|frosted|…` (previews a finish without the browser: the page links finish.css).
import type { StashItem, Transfer, VaultItem, VaultStatus } from '../../lib/vault-types';
import { freeName, isEmptyQuery, matchesQuery, nameProblem, noteTitleOf, parseQuery, sortItems, splitExt } from './model';

type Args = Record<string, unknown>;
type Listener = (event: string, data: Record<string, unknown>) => void;

const params = new URLSearchParams(location.search);
const preset = params.get('vault') ?? '';
const MIN = 60_000;
const HOUR = 60 * MIN;
const DAY = 24 * HOUR;
const NOW0 = Date.now();

const fail = (code: number, message: string) => Object.assign(new Error(message), { code });

// ------------------------------------------------------------------ devices, pictures

const DEV = {
  pc: { id: 'dev-pc', name: 'This PC', thisDevice: true },
  mac: { id: 'dev-mac', name: 'MacBook Air', thisDevice: false },
  phone: { id: 'dev-phone', name: 'Pixel 9', thisDevice: false },
};
const devices = [DEV.pc, DEV.mac, DEV.phone];

const PALETTES = [
  ['#ffb88c', '#de6262', '#3b2b5b', '#1d1530'],
  ['#a1c4fd', '#c2e9fb', '#3a6186', '#1c3a52'],
  ['#fbd786', '#f7797d', '#6a3093', '#2c1640'],
  ['#d4fc79', '#96e6a1', '#2f7a5b', '#173d2e'],
  ['#84fab0', '#8fd3f4', '#2b5876', '#152a3a'],
  ['#fccb90', '#d57eeb', '#4e4376', '#241f3a'],
  ['#e0c3fc', '#8ec5fc', '#4b6cb7', '#182848'],
  ['#f6d365', '#fda085', '#b24592', '#3c1f3c'],
];

/** A small landscape "photo" (SVG data URL): sky gradient, sun, two ridges. Deterministic per seed. */
function art(seed: number, w = 320, h = 240): string {
  const p = PALETTES[seed % PALETTES.length]!;
  const r = (n: number) => ((Math.sin(seed * 9301 + n * 49297) + 1) / 2) % 1;
  const sx = 40 + r(1) * (w - 80);
  const sy = 40 + r(2) * 60;
  const y1 = h * (0.55 + r(3) * 0.1);
  const y2 = h * (0.7 + r(4) * 0.1);
  const ridge = (y: number, k: number) => {
    let d = `M0 ${h}L0 ${y.toFixed(0)}`;
    for (let x = 0; x <= w; x += 40) d += `L${x} ${(y + Math.sin(x / (30 + k * 10) + seed) * (12 + k * 6)).toFixed(0)}`;
    return `${d}L${w} ${h}Z`;
  };
  const svg = `<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 ${w} ${h}" width="${w}" height="${h}"><defs><linearGradient id="s" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="${p[0]}"/><stop offset="1" stop-color="${p[1]}"/></linearGradient></defs><rect width="${w}" height="${h}" fill="url(#s)"/><circle cx="${sx.toFixed(0)}" cy="${sy.toFixed(0)}" r="${(18 + r(5) * 14).toFixed(0)}" fill="#fff" fill-opacity="0.75"/><path d="${ridge(y1, 1)}" fill="${p[2]}"/><path d="${ridge(y2, 2)}" fill="${p[3]}"/></svg>`;
  return `data:image/svg+xml;charset=utf-8,${encodeURIComponent(svg)}`;
}

// ------------------------------------------------------------------ the tree

interface MockNode extends VaultItem {
  text?: string;
  monospace?: boolean;
  fileMtime: number;
  stored: number;
  hash: string;
}

let counter = 0;
const newId = () => `mock${String(++counter).padStart(18, '0')}`;
const nodes = new Map<string, MockNode>();
let seq = 100;
const pins: ({ kind: 'folder'; id: string } | { kind: 'tag'; tag: string })[] = [];
const viewPrefs = { view: 'grid' as 'grid' | 'list', sort: 'name' as string, desc: false, details: false };
const deviceSettings = { cacheLimit: 536870912, cacheBytes: 183_500_800, meteredLarge: 'wait' as 'wait' | 'allow', downloadsDir: 'C:\\Users\\you\\Downloads' };

const CAT_BY_EXT: Record<string, VaultItem['category']> = {
  jpg: 'image', jpeg: 'image', png: 'image', webp: 'image', gif: 'image', heic: 'image', avif: 'image',
  mp4: 'video', mov: 'video', webm: 'video', mkv: 'video',
  mp3: 'audio', flac: 'audio', wav: 'audio', m4a: 'audio',
  pdf: 'document', docx: 'document', doc: 'document', xlsx: 'document', pptx: 'document', txt: 'document', md: 'document', csv: 'document',
  zip: 'archive', '7z': 'archive', tar: 'archive', gz: 'archive', rar: 'archive',
  ts: 'code', js: 'code', json: 'code', go: 'code', cc: 'code', py: 'code', rs: 'code', svelte: 'code', html: 'code',
};
const MIME: Record<string, string> = { image: 'image/jpeg', video: 'video/mp4', audio: 'audio/mpeg', document: 'application/pdf', archive: 'application/zip', code: 'text/plain', other: 'application/octet-stream' };

function base(kind: VaultItem['kind'], name: string, parentId: string, dev = DEV.pc, ageMs = DAY): MockNode {
  const t = NOW0 - ageMs;
  return {
    id: newId(),
    parentId,
    kind,
    name,
    ext: '',
    mime: '',
    category: kind === 'folder' ? 'folder' : kind === 'note' ? 'note' : kind === 'link' ? 'link' : 'other',
    size: 0,
    childCount: 0,
    createdMs: t,
    modifiedMs: t,
    tags: [],
    pinned: false,
    thumb: null,
    fileUrl: null,
    viewable: false,
    state: 'synced',
    addedBy: dev,
    changedBy: dev,
    version: 1,
    versions: 0,
    fileMtime: t - 3 * DAY,
    stored: 0,
    hash: '',
  };
}

function add(n: MockNode): MockNode {
  nodes.set(n.id, n);
  return n;
}
const folder = (name: string, parentId = '', dev = DEV.pc, age = 30 * DAY) => add(base('folder', name, parentId, dev, age));
function file(name: string, parentId: string, size: number, opts: { dev?: typeof DEV.pc; age?: number; tags?: string[]; art?: number; versions?: number } = {}): MockNode {
  const n = base('file', name, parentId, opts.dev, opts.age ?? 2 * DAY);
  const ext = splitExt(name)[1].slice(1).toLowerCase();
  n.ext = ext;
  n.category = CAT_BY_EXT[ext] ?? 'other';
  n.mime = ext === 'png' ? 'image/png' : MIME[n.category] ?? MIME.other!;
  n.size = size;
  n.stored = Math.ceil((size + 41) / 65536) * 65536;
  n.tags = opts.tags ?? [];
  n.versions = opts.versions ?? 0;
  n.hash = (Math.abs(Math.sin(counter) * 1e17)).toString(16).padStart(16, '0').slice(0, 16);
  if (n.category === 'image') {
    n.thumb = art(opts.art ?? counter);
    n.fileUrl = art(opts.art ?? counter, 1600, 1200);
  }
  n.viewable = ['image', 'video', 'audio', 'document', 'code'].includes(n.category) && ext !== 'docx' && ext !== 'xlsx' && ext !== 'pptx';
  if (n.category === 'video') n.thumb = art((opts.art ?? counter) + 3);
  return add(n);
}
function note(title: string, parentId: string, text: string, opts: { dev?: typeof DEV.pc; age?: number; tags?: string[] } = {}): MockNode {
  const n = base('note', title, parentId, opts.dev, opts.age ?? DAY);
  n.text = text;
  n.notePreview = text.slice(0, 200);
  n.size = new TextEncoder().encode(text).length;
  n.mime = 'text/plain';
  n.tags = opts.tags ?? [];
  return add(n);
}
function link(title: string, url: string, parentId: string, opts: { dev?: typeof DEV.pc; age?: number; tags?: string[] } = {}): MockNode {
  const n = base('link', title, parentId, opts.dev, opts.age ?? 3 * DAY);
  n.url = url;
  n.tags = opts.tags ?? [];
  n.viewable = true;
  return add(n);
}

function seed(): void {
  if (preset === 'empty' || preset === 'signed_out' || preset === 'unavailable' || preset === 'private') return;
  const projects = folder('Projects', '', DEV.pc, 90 * DAY);
  const y2026 = folder('2026', projects.id, DEV.pc, 60 * DAY);
  const veyra = folder('Veyra', y2026.id, DEV.mac, 40 * DAY);
  folder('Archive', projects.id, DEV.pc, 200 * DAY);
  const photos = folder('Photos', '', DEV.phone, 120 * DAY);
  const roll = folder('Camera roll', photos.id, DEV.phone, 120 * DAY);
  const trips = folder('Lisbon trip', photos.id, DEV.phone, 20 * DAY);
  const docs = folder('Documents', '', DEV.pc, 150 * DAY);
  const receipts = folder('Receipts', docs.id, DEV.pc, 100 * DAY);
  folder('Music', '', DEV.mac, 300 * DAY);

  file('Brand guidelines v3.pdf', veyra.id, 4_812_330, { dev: DEV.mac, age: 2 * HOUR, tags: ['work', 'design'], versions: 3 });
  file('sidebar-footer.png', veyra.id, 286_112, { dev: DEV.pc, age: 3 * HOUR, tags: ['work'], art: 2 });
  file('Roadmap Q1.xlsx', y2026.id, 98_304, { age: 5 * DAY, tags: ['work'] });
  file('demo-recording.mp4', veyra.id, 248_000_000, { dev: DEV.mac, age: 9 * HOUR, tags: ['work'], art: 5 });
  file('vault_spec_review.md', veyra.id, 18_400, { age: 26 * HOUR, tags: ['work', 'ideas'] });
  file('engine.cc', veyra.id, 52_100, { dev: DEV.mac, age: 4 * DAY });
  file('Logo pack.zip', projects.id, 12_400_000, { age: 12 * DAY, tags: ['design'] });
  note('Meeting notes', projects.id, 'Meeting notes\n\nVault: chunked uploads, keep both on conflict.\nStash lifetime default 24 hours.\n- check the footer at 200 px\n- thumbnails as WebP', { dev: DEV.mac, age: 40 * MIN, tags: ['work'] });
  link('Svelte 5 docs', 'https://svelte.dev/docs/svelte/overview', projects.id, { age: 6 * DAY, tags: ['work', 'reading'] });

  for (let i = 0; i < 2400; i++) {
    const day = Math.floor(i / 12);
    file(`IMG_${String(4000 + i).padStart(4, '0')}.jpg`, roll.id, 1_800_000 + ((i * 7919) % 3_000_000), { dev: DEV.phone, age: (day + 1) * DAY + i * MIN, art: i });
  }
  for (let i = 0; i < 14; i++) file(`Lisbon ${i + 1}.jpg`, trips.id, 3_200_000 + i * 51_000, { dev: DEV.phone, age: 20 * DAY - i * HOUR, tags: ['travel'], art: 100 + i });
  file('Tram 28 at dusk.heic', trips.id, 4_100_000, { dev: DEV.phone, age: 19 * DAY, tags: ['travel', 'family'], art: 7 });
  file('Alfama walk.mov', trips.id, 412_000_000, { dev: DEV.phone, age: 19 * DAY, tags: ['travel'], art: 9 });
  file('Passport scan.pdf', docs.id, 1_204_000, { age: 80 * DAY, tags: ['important'] });
  file('Lease 2026.pdf', docs.id, 2_330_000, { age: 45 * DAY, tags: ['important', 'home'] });
  file('Tax return 2025.pdf', docs.id, 812_000, { age: 30 * DAY, tags: ['receipts', 'important'], versions: 1 });
  for (let i = 0; i < 9; i++) file(`Receipt ${String(i + 1).padStart(2, '0')}.pdf`, receipts.id, 140_000 + i * 9000, { age: (i + 2) * 7 * DAY, tags: ['receipts'] });
  file('Weekend playlist.mp3', '', 8_120_000, { dev: DEV.mac, age: 2 * DAY, tags: ['family'] });
  file('Screenshot 2026-11-27 093012.png', '', 640_000, { age: 25 * MIN, art: 11 });
  file('Router backup.json', '', 4_100, { age: 9 * DAY });
  note('Shopping list', '', 'Shopping list\nOat milk\nCoffee beans\nBasil\nLemons', { dev: DEV.phone, age: 2 * HOUR, tags: ['family'] });
  note('Ideas for the new tab page', '', 'Ideas for the new tab page\n\nA calm clock, the weather in one line, three pinned notes from the Vault.', { age: 4 * DAY, tags: ['ideas'] });
  note('Wi-Fi at the cabin', '', 'Wi-Fi at the cabin\nNetwork: Pinecone\nThe password is on the fridge.', { dev: DEV.mac, age: 11 * DAY, tags: ['family'] });
  link('CEF forum: drag and drop', 'https://magpcss.org/ceforum/viewforum.php?f=6', '', { dev: DEV.mac, age: 5 * HOUR, tags: ['reading'] });
  link('Tailscale ACLs', 'https://tailscale.com/kb/1018/acls', '', { age: 14 * DAY, tags: ['reading', 'work'] });
  const c = file('notes (conflict from MacBook Air 2026-11-26 14-02).txt', projects.id, 1_200, { dev: DEV.mac, age: 20 * HOUR });
  c.state = 'conflict';
  file('Old scan.tiff', docs.id, 9_400_000, { age: 200 * DAY }).state = 'damaged';

  // Trash: two roots, one a folder.
  const old = folder('Old drafts', '', DEV.pc, 70 * DAY);
  file('draft 1.docx', old.id, 44_000, { age: 70 * DAY });
  file('draft 2.docx', old.id, 51_000, { age: 69 * DAY });
  trashNode(old, 4 * DAY);
  trashNode(file('blurry.jpg', photos.id, 2_100_000, { dev: DEV.phone, age: 8 * DAY, art: 33 }), 26 * DAY);
  trashNode(note('Untitled note', '', 'Untitled note\n…'), 2 * HOUR);

  projects.pinned = photos.pinned = true;
  pins.push({ kind: 'folder', id: projects.id }, { kind: 'folder', id: photos.id }, { kind: 'tag', tag: 'work' }, { kind: 'tag', tag: 'travel' });
}

function trashNode(n: MockNode, ago: number): void {
  n.trashedMs = NOW0 - ago;
  n.purgeMs = n.trashedMs + 30 * DAY;
}

// ------------------------------------------------------------------ the stash

let ttlSeconds = 86400;
const stash: StashItem[] = [];
function stashSeed(): void {
  if (preset === 'empty' || preset === 'signed_out' || preset === 'unavailable' || preset === 'private') return;
  const mk = (kind: StashItem['kind'], title: string, ageMs: number, dev: typeof DEV.pc, more: Partial<StashItem> = {}): StashItem => ({
    id: newId(),
    kind,
    title,
    size: 0,
    createdMs: NOW0 - ageMs,
    expiresMs: NOW0 - ageMs + ttlSeconds * 1000,
    device: dev,
    thumb: null,
    fileUrl: null,
    viewable: false,
    state: 'ready',
    ...more,
  });
  stash.push(
    mk('image', 'IMG_2041.jpg', 23 * HOUR + 8 * MIN, DEV.mac, { name: 'IMG_2041.jpg', mime: 'image/jpeg', size: 2_516_582, thumb: art(42), fileUrl: art(42, 1600, 1200), viewable: true }),
    mk('text', 'meeting notes for Friday: bring the drive', 3 * HOUR, DEV.phone, { text: 'meeting notes for Friday: bring the drive\nand the HDMI adapter' }),
    mk('link', 'container-type - CSS | MDN', 40 * MIN, DEV.pc, { url: 'https://developer.mozilla.org/en-US/docs/Web/CSS/container-type' }),
    mk('file', 'report.pdf', 0, DEV.pc, { name: 'report.pdf', mime: 'application/pdf', size: 3_400_000, state: 'uploading', progress: 0.61, transferId: 'tx-report', expiresMs: 0 }),
  );
}

// ------------------------------------------------------------------ events

const listeners = new Set<Listener>();
/** Mock events (the page bridge's mock has none of its own). Returns the unsubscribe function. */
export function onVaultMockEvent(fn: Listener): () => void {
  listeners.add(fn);
  return () => listeners.delete(fn);
}
const emit = (event: string, data: Record<string, unknown>) => setTimeout(() => listeners.forEach((l) => l(event, data)), 0);
function changed(ids?: string[], remote = false): void {
  seq++;
  emit('vault.changed', ids ? { seq, ids, remote } : { seq, remote });
  emit('vault.status', status() as unknown as Record<string, unknown>);
}
export function stashChanged(): void {
  const live = liveStash();
  const next = live.filter((s) => s.expiresMs > 0).reduce((m, s) => Math.min(m, s.expiresMs), Infinity);
  emit('stash.changed', { count: live.length, nextExpiryMs: Number.isFinite(next) ? next : 0, ttlSeconds });
}
const notice = (kind: string, message: string, ids?: string[]) => emit('vault.notice', ids ? { kind, message, ids } : { kind, message });

// ------------------------------------------------------------------ helpers

const now = () => Date.now();
const live = (n: MockNode) => !inTrash(n);
function inTrash(n: MockNode): boolean {
  for (let cur: MockNode | undefined = n, i = 0; cur && i < 70; cur = nodes.get(cur.parentId), i++) if (cur.trashedMs) return true;
  return false;
}
const childrenOf = (id: string) => [...nodes.values()].filter((n) => n.parentId === id);
function subtreeSize(id: string): number {
  let s = 0;
  for (const c of childrenOf(id)) s += c.kind === 'folder' ? subtreeSize(c.id) : c.size;
  return s;
}
function view(n: MockNode): VaultItem {
  // Strip the mock-only fields; folders carry live counts.
  const { text: _t, monospace: _m, fileMtime: _f, stored: _s, hash: _h, ...item } = n;
  void _t, _m, _f, _s, _h;
  if (n.kind === 'folder') {
    item.childCount = childrenOf(n.id).filter((c) => !c.trashedMs).length;
    item.size = subtreeSize(n.id);
  }
  return item;
}
function pathOf(id: string): { id: string; name: string }[] {
  const out: { id: string; name: string }[] = [];
  for (let cur = nodes.get(id), i = 0; cur && i < 70; cur = nodes.get(cur.parentId), i++) out.unshift({ id: cur.id, name: cur.name });
  return [{ id: '', name: 'Vault' }, ...out];
}
function need(id: unknown): MockNode {
  const n = typeof id === 'string' ? nodes.get(id) : undefined;
  if (!n) throw fail(404, 'not_found: That item no longer exists.');
  return n;
}
function ids(v: unknown): string[] {
  if (!Array.isArray(v) || !v.length || v.length > 1000 || !v.every((x) => typeof x === 'string')) throw fail(400, 'bad_args: ids');
  return v as string[];
}
const folderArg = (v: unknown): string => {
  if (v === '' || v === undefined) return '';
  const f = need(v);
  if (f.kind !== 'folder') throw fail(400, 'bad_args: not a folder');
  return f.id;
};
function checkName(name: unknown): string {
  if (typeof name !== 'string') throw fail(400, 'bad_args: name');
  const problem = nameProblem(name);
  if (problem) throw fail(400, `invalid_name: ${problem}`);
  return name.normalize('NFC');
}
const siblingsOf = (parentId: string, except = '') => childrenOf(parentId).filter((c) => c.id !== except && !c.trashedMs);
function taken(parentId: string, name: string, except = ''): MockNode | undefined {
  return siblingsOf(parentId, except).find((c) => c.name.toLowerCase() === name.toLowerCase());
}
function touch(n: MockNode): void {
  n.version++;
  n.modifiedMs = now();
  n.changedBy = DEV.pc;
  if (preset === 'offline') n.state = 'pending';
}
function bulk(list: string[], fn: (n: MockNode) => string | void) {
  const out = { done: 0, renamed: [] as string[], movedToRoot: [] as string[], failed: [] as { id: string; reason: string }[] };
  for (const id of list) {
    const n = nodes.get(id);
    if (!n) {
      out.failed.push({ id, reason: 'not_found' });
      continue;
    }
    const r = fn(n);
    if (r === 'renamed') out.renamed.push(id);
    else if (r === 'root') out.movedToRoot.push(id);
    else if (r) {
      out.failed.push({ id, reason: r });
      continue;
    }
    out.done++;
  }
  return out;
}
function usage() {
  let vault = 0;
  let trash = 0;
  for (const n of nodes.values()) if (n.kind !== 'folder') (inTrash(n) ? (trash += n.stored || n.size) : (vault += n.stored || n.size));
  vault += 23_400_000_000; // Pretend the account holds more than the seeded items.
  const stashBytes = stash.reduce((s, x) => s + x.size, 0);
  const versions = 1_200_000_000;
  const used = vault + trash + versions + stashBytes;
  const reserve = 50 * 1024 ** 3;
  const diskTotal = 837 * 1024 ** 3;
  const free = preset === 'full' ? reserve + 2 * 1024 ** 2 : 612 * 1024 ** 3;
  const available = Math.max(0, free - reserve);
  return { usedBytes: used, vaultBytes: vault, trashBytes: trash, versionsBytes: versions, stashBytes, capacityBytes: used + available, availableBytes: available, quotaBytes: 0, diskTotalBytes: diskTotal, diskFreeBytes: free, reserveBytes: reserve };
}
let loadingUntil = preset === 'loading' ? NOW0 + 4000 : 0;
function status(): VaultStatus {
  const state: VaultStatus['state'] =
    preset === 'signed_out' || preset === 'unavailable' || preset === 'private' || preset === 'offline' || preset === 'error'
      ? (preset as VaultStatus['state'])
      : preset === 'down'
        ? 'error'
      : loadingUntil > now()
        ? 'loading'
        : transfers.some((t) => t.state === 'running')
          ? 'syncing'
          : 'ready';
  const running = transfers.filter((t) => t.state === 'running').length;
  return {
    state,
    message: preset === 'down' ? "The Vault isn't available on the server right now." : preset === 'error' ? "The Vault couldn't open its local index." : preset === 'unavailable' ? "Your server doesn't have the Vault yet." : '',
    serverHost: 'thelostminipc',
    connected: state === 'ready' || state === 'syncing',
    lastSyncMs: now() - 40_000,
    pendingOps: preset === 'offline' ? 2 : 0,
    transfers: { running, queued: transfers.filter((t) => t.state === 'queued').length, failed: transfers.filter((t) => t.state === 'failed').length },
    usage: state === 'signed_out' || state === 'private' || state === 'unavailable' ? null : usage(),
    trashCount: [...nodes.values()].filter((n) => n.trashedMs).length,
    stashCount: liveStash().length,
    ttlSeconds,
    storageFull: preset === 'full',
    rollbackWarning: false,
    integrityErrors: preset === 'full' ? 1 : 0,
  };
}
const liveStash = () => stash.filter((s) => s.state !== 'ready' || s.expiresMs > now());
function gate(cmd: string): void {
  if (preset === 'down' && !/^(vault|stash).status$/.test(cmd)) throw fail(503, "vault_unavailable: The Vault isn't available on the server right now.");
  if (preset === 'private' && cmd !== 'vault.status' && cmd !== 'stash.status') throw fail(403, "forbidden: The Vault isn't available in private windows.");
  if (preset === 'signed_out' && !/^(vault|stash)\.status$|^vault\.(openSettings|settings|viewPrefs)$/.test(cmd)) throw fail(409, 'signed_out: Sign in to Veyra Sync to use the Vault.');
  if (preset === 'unavailable' && !/^(vault|stash)\.status$|^vault\.(openSettings|settings|viewPrefs)$/.test(cmd)) throw fail(409, "unavailable: Your server doesn't have the Vault yet.");
}

// ------------------------------------------------------------------ transfers (simulated progress)

const transfers: Transfer[] = [];
let ticker: ReturnType<typeof setInterval> | undefined;
interface Pending {
  t: Transfer;
  make?: () => MockNode | StashItem | null;
  placeholder?: MockNode;
  stashItem?: StashItem;
}
const pending = new Map<string, Pending>();
let tcount = 0;

function startTransfer(p: Omit<Transfer, 'id' | 'done' | 'speed' | 'state' | 'error' | 'startedMs' | 'endedMs'>, make?: Pending['make'], placeholder?: MockNode, stashItem?: StashItem, id?: string): Transfer {
  const t: Transfer = { id: id ?? `tx${++tcount}`, done: 0, speed: 0, state: 'queued', error: '', startedMs: now(), endedMs: 0, ...p };
  transfers.push(t);
  pending.set(t.id, { t, make, placeholder, stashItem });
  if (placeholder) t.itemId = placeholder.id;
  ticker ??= setInterval(tick, 250);
  emit('vault.transfers', { items: [t] });
  return t;
}
function tick(): void {
  const changedList: Transfer[] = [];
  const running = transfers.filter((t) => t.state === 'running').length;
  let slots = 3 - running;
  for (const t of transfers) {
    if (t.state === 'queued' && slots > 0 && preset !== 'offline' && preset !== 'full') {
      t.state = 'running';
      slots--;
      changedList.push(t);
    } else if (t.state === 'queued' && (preset === 'offline' || preset === 'full') && t.error === '') {
      t.state = preset === 'offline' ? 'waiting_network' : 'paused';
      t.error = preset === 'offline' ? 'network' : 'disk_full';
      changedList.push(t);
    }
    if (t.state !== 'running') continue;
    const rate = t.direction === 'up' ? 34 * 1024 * 1024 : 61 * 1024 * 1024;
    t.speed = rate;
    t.done = Math.min(t.size, t.done + Math.max(rate / 4, t.size / 6));
    const p = pending.get(t.id);
    if (p?.placeholder) {
      p.placeholder.progress = t.size ? t.done / t.size : 1;
      changed([p.placeholder.id]);
    }
    if (p?.stashItem) {
      p.stashItem.progress = t.size ? t.done / t.size : 1;
      stashChanged();
    }
    if (t.done >= t.size) finish(t);
    changedList.push(t);
  }
  if (changedList.length) emit('vault.transfers', { items: changedList });
  if (!transfers.some((t) => t.state === 'running' || t.state === 'queued')) {
    clearInterval(ticker);
    ticker = undefined;
  }
}
function finish(t: Transfer): void {
  t.state = 'done';
  t.speed = 0;
  t.endedMs = now();
  const p = pending.get(t.id);
  pending.delete(t.id);
  setTimeout(() => emit('vault.status', status() as unknown as Record<string, unknown>), 0);
  if (t.direction === 'down') {
    t.savedPath = `${deviceSettings.downloadsDir}\\${t.name}`;
    emit('vault.notice', { kind: 'info', message: `Saved to Downloads: ${t.name}` });
    return;
  }
  if (p?.placeholder) {
    p.placeholder.state = 'synced';
    delete p.placeholder.progress;
    p.placeholder.version = 1;
    t.itemId = p.placeholder.id;
    changed([p.placeholder.id]);
  } else if (p?.stashItem) {
    p.stashItem.state = 'ready';
    delete p.stashItem.progress;
    p.stashItem.createdMs = now();
    p.stashItem.expiresMs = now() + ttlSeconds * 1000;
    t.itemId = p.stashItem.id;
    stashChanged();
  } else {
    const made = p?.make?.();
    if (made) t.itemId = made.id;
  }
}

/** A local placeholder (state uploading) that becomes the real item when its upload commits. */
function uploadInto(folderId: string, name: string, size: number, mime: string, srcLastModified = now()): Transfer {
  const parent = folderId ? nodes.get(folderId) : null;
  const safe = freeName(name.replace(/[/\\:*?"<>|]/g, '_').trim() || 'File', siblingsOf(folderId).map((s) => s.name));
  const n = file(safe, folderId, size, { dev: DEV.pc, age: 0, art: counter });
  if (mime) n.mime = mime;
  n.state = 'uploading';
  n.progress = 0;
  n.fileMtime = srcLastModified;
  n.version = 0;
  changed([n.id]);
  return startTransfer({ direction: 'up', area: 'vault', name: safe, size, target: parent?.name ?? 'Vault' }, undefined, n);
}
function stashUpload(name: string, size: number, mime: string): Transfer {
  const kind: StashItem['kind'] = mime.startsWith('image/') ? 'image' : 'file';
  const item: StashItem = {
    id: newId(),
    kind,
    title: name,
    name,
    mime,
    size,
    createdMs: now(),
    expiresMs: 0,
    device: DEV.pc,
    thumb: kind === 'image' ? art(counter) : null,
    fileUrl: kind === 'image' ? art(counter, 1600, 1200) : null,
    viewable: kind === 'image' || mime === 'application/pdf',
    state: 'uploading',
    progress: 0,
  };
  stash.unshift(item);
  const t = startTransfer({ direction: 'up', area: 'stash', name, size, target: 'Stash' }, undefined, undefined, item);
  item.transferId = t.id;
  stashChanged();
  return t;
}

// Slice uploads (vault.uploadBegin/Chunk/End): the data is counted, not kept.
const slices = new Map<string, { target: { area: string; folderId?: string }; name: string; size: number; mime: string; got: number; lastModified: number }>();

// ------------------------------------------------------------------ the command handler

let seeded = false;
function ensureSeeded(): void {
  if (seeded) return;
  seeded = true;
  seed();
  stashSeed();
  // The seeded uploading stash item progresses like a real one.
  const report = stash.find((s) => s.transferId === 'tx-report');
  if (report) {
    const t = startTransfer({ direction: 'up', area: 'stash', name: 'report.pdf', size: 3_400_000, target: 'Stash' }, undefined, undefined, report, 'tx-report');
    t.done = 0.61 * t.size;
    t.state = 'running';
  }
}

/** Answers one vault.* / stash.* command like the browser would (or throws an Error with a bridge `code`). */
export async function vaultDevMock(cmd: string, args: Args): Promise<unknown> {
  ensureSeeded();
  await new Promise((r) => setTimeout(r, cmd === 'vault.search' ? 60 : 25));
  gate(cmd);
  const n = now();
  switch (cmd) {
    // ---- status, home, browsing
    case 'vault.status':
      return status();
    case 'vault.home': {
      const all = [...nodes.values()].filter(live);
      const recent = all.filter((x) => x.kind !== 'folder' && x.state !== 'uploading').sort((a, b) => Math.max(b.createdMs, b.modifiedMs) - Math.max(a.createdMs, a.modifiedMs)).slice(0, 12);
      return { pinned: collections(), recent: recent.map(view), tags: tagCounts().slice(0, 20), stash: liveStash().slice(0, 5), status: status(), nowMs: n };
    }
    case 'vault.list': {
      const folderId = typeof args.folderId === 'string' ? args.folderId : '';
      const trash = args.trash === true;
      let list: MockNode[];
      if (trash && !folderId) list = [...nodes.values()].filter((x) => x.trashedMs);
      else {
        if (folderId) need(folderId);
        list = childrenOf(folderId).filter((x) => (trash ? true : !x.trashedMs));
      }
      const sorted = sortItems(list.map(view), (args.sort as never) ?? 'name', args.desc === true);
      const offset = typeof args.offset === 'number' ? args.offset : 0;
      const limit = typeof args.limit === 'number' ? args.limit : 1000;
      const f = folderId ? view(need(folderId)) : null;
      return { items: sorted.slice(offset, offset + limit), total: sorted.length, folder: f, path: trash && !folderId ? [] : pathOf(folderId) };
    }
    case 'vault.search': {
      const q = parseQuery(String(args.query ?? ''));
      const cats = Array.isArray(args.categories) ? (args.categories as string[]) : [];
      const tags = Array.isArray(args.tags) ? (args.tags as string[]).map((t) => t.toLowerCase()) : [];
      const within = typeof args.folderId === 'string' && args.folderId ? args.folderId : '';
      const inside = (x: MockNode) => {
        for (let cur: MockNode | undefined = x, i = 0; cur && i < 70; cur = nodes.get(cur.parentId), i++) if (cur.parentId === within) return true;
        return false;
      };
      const hits = [...nodes.values()].filter(
        (x) =>
          (args.includeTrash === true || live(x)) &&
          x.state !== 'uploading' &&
          (!cats.length || cats.includes(x.category)) &&
          tags.every((t) => x.tags.some((y) => y.toLowerCase() === t)) &&
          (!within || inside(x)) &&
          (isEmptyQuery(q) ? cats.length > 0 || tags.length > 0 : matchesQuery(view(x), q)),
      );
      const limit = typeof args.limit === 'number' ? args.limit : 200;
      const words = q.words.concat(q.phrases);
      const st = args.includeStash === true ? liveStash().filter((s) => words.every((w) => `${s.title} ${s.text ?? ''} ${s.url ?? ''}`.toLowerCase().includes(w))) : [];
      const ranked = hits.map(view).sort((a, b) => b.modifiedMs - a.modifiedMs);
      return { items: ranked.slice(0, limit), total: ranked.length, stash: st };
    }
    case 'vault.recent': {
      const cats = Array.isArray(args.categories) ? (args.categories as string[]) : [];
      const limit = typeof args.limit === 'number' ? args.limit : 50;
      const list = [...nodes.values()].filter((x) => live(x) && x.kind !== 'folder' && x.state !== 'uploading' && (!cats.length || cats.includes(x.category)));
      return { items: list.sort((a, b) => Math.max(b.createdMs, b.modifiedMs) - Math.max(a.createdMs, a.modifiedMs)).slice(0, limit).map(view) };
    }
    case 'vault.collections':
      return { pinned: collections(), tags: tagCounts() };
    case 'vault.folders': {
      const parentId = typeof args.parentId === 'string' ? args.parentId : '';
      return { folders: childrenOf(parentId).filter((x) => x.kind === 'folder' && !x.trashedMs).sort((a, b) => a.name.localeCompare(b.name)).map(view) };
    }
    case 'vault.get': {
      const x = need(args.id);
      return {
        item: view(x),
        path: pathOf(x.parentId),
        properties: {
          addedMs: x.createdMs,
          modifiedMs: x.modifiedMs,
          fileModifiedMs: x.kind === 'file' ? x.fileMtime : 0,
          serverModifiedMs: x.modifiedMs + 800,
          addedBy: x.addedBy,
          changedBy: x.changedBy,
          storedBytes: x.kind === 'folder' ? 0 : x.stored || Math.max(256, x.size),
          contentHash: x.kind === 'file' ? x.hash : '',
          verified: x.kind === 'file' && x.size < 5_000_000,
          location: pathOf(x.parentId),
        },
      };
    }
    case 'vault.versions': {
      if (preset === 'offline') throw fail(503, 'offline: Versions need the server.');
      const x = need(args.id);
      return {
        versions: Array.from({ length: x.versions }, (_, i) => ({
          version: x.version - 1 - i,
          replacedMs: x.modifiedMs - (i + 1) * 2 * DAY,
          expiresMs: x.modifiedMs - (i + 1) * 2 * DAY + 30 * DAY,
          by: i % 2 ? DEV.pc : DEV.mac,
          size: Math.round(x.size * (0.92 - i * 0.05)),
          fileUrl: x.fileUrl,
        })).filter((v) => v.version > 0),
      };
    }
    case 'vault.note': {
      const x = need(args.id);
      if (x.kind !== 'note') throw fail(400, 'bad_args: not a note');
      return { title: x.name, text: x.text ?? '', version: x.version, monospace: x.monospace === true };
    }

    // ---- writes
    case 'vault.createFolder': {
      const parentId = folderArg(args.parentId);
      const name = checkName(args.name);
      if (taken(parentId, name)) throw fail(409, `name_taken: An item named “${name}” already exists here.`);
      const f = folder(name, parentId, DEV.pc, 0);
      if (preset === 'offline') f.state = 'pending';
      changed([f.id]);
      return { item: view(f) };
    }
    case 'vault.createNote': {
      const parentId = folderArg(args.parentId);
      const text = String(args.text ?? '');
      let title = String(args.title ?? '').trim() || text.split('\n')[0]!.trim().slice(0, 60) || 'Untitled note';
      if (nameProblem(title)) title = title.replace(/[/\\:*?"<>|]/g, '_').replace(/\.+$/, '') || 'Untitled note';
      title = freeName(title, siblingsOf(parentId).map((s) => s.name));
      const x = note(title, parentId, text, { age: 0 });
      x.monospace = args.monospace === true;
      if (preset === 'offline') x.state = 'pending';
      changed([x.id]);
      return { item: view(x) };
    }
    case 'vault.updateNote': {
      const x = need(args.id);
      if (typeof args.text !== 'string') throw fail(400, 'bad_args: text');
      if (typeof args.title === 'string' && args.title.trim() && args.title !== x.name) {
        const t = checkName(args.title.trim());
        x.name = taken(x.parentId, t, x.id) ? freeName(t, siblingsOf(x.parentId, x.id).map((s) => s.name)) : t;
      }
      x.text = args.text;
      x.notePreview = args.text.slice(0, 200);
      x.size = new TextEncoder().encode(args.text).length;
      if (typeof args.monospace === 'boolean') x.monospace = args.monospace;
      touch(x);
      changed([x.id]);
      return { item: view(x) };
    }
    case 'vault.createLink': {
      const parentId = folderArg(args.parentId);
      const url = String(args.url ?? '');
      if (!/^https?:\/\/\S+$/i.test(url)) throw fail(400, 'invalid_url: Enter a web address that starts with http:// or https://.');
      let title = String(args.title ?? '').trim();
      if (!title) {
        try {
          title = new URL(url).host.replace(/^www\./, '');
        } catch {
          title = 'Link';
        }
      }
      title = freeName(title.replace(/[/\\:*?"<>|]/g, '_'), siblingsOf(parentId).map((s) => s.name));
      const x = link(title, url, parentId, { age: 0 });
      changed([x.id]);
      return { item: view(x) };
    }
    case 'vault.rename': {
      const x = need(args.id);
      if (inTrash(x)) throw fail(409, 'in_trash: That item is in the Trash. Restore it first.');
      const name = checkName(args.name);
      const other = taken(x.parentId, name, x.id);
      if (other) throw fail(409, `name_taken: An item named “${other.name}” already exists here.`);
      x.name = name;
      if (x.kind === 'file') x.ext = splitExt(name)[1].slice(1).toLowerCase();
      touch(x);
      changed([x.id]);
      return { item: view(x) };
    }
    case 'vault.move':
    case 'vault.copy': {
      const list = ids(args.ids);
      const target = folderArg(args.folderId);
      const r = bulk(list, (x) => {
        if (cmd === 'vault.move') {
          for (let cur = nodes.get(target), i = 0; cur && i < 70; cur = nodes.get(cur.parentId), i++) if (cur.id === x.id) return 'cycle';
          if (x.parentId === target) return;
          const clash = taken(target, x.name, x.id);
          x.parentId = target;
          let r: string | void = undefined;
          if (clash) {
            x.name = freeName(x.name, siblingsOf(target, x.id).map((s) => s.name));
            r = 'renamed';
          }
          touch(x);
          return r;
        }
        copyTree(x, target);
      });
      changed();
      return r;
    }
    case 'vault.trash': {
      const r = bulk(ids(args.ids), (x) => {
        if (inTrash(x)) return;
        x.trashedMs = n;
        x.purgeMs = n + 30 * DAY;
        touch(x);
      });
      changed();
      return r;
    }
    case 'vault.restore': {
      const r = bulk(ids(args.ids), (x) => {
        if (!x.trashedMs) return 'not_trashed';
        delete x.trashedMs;
        delete x.purgeMs;
        let out: string | void = undefined;
        if (x.parentId && (!nodes.get(x.parentId) || inTrash(nodes.get(x.parentId)!))) {
          x.parentId = '';
          out = 'root';
        }
        if (taken(x.parentId, x.name, x.id)) {
          x.name = freeName(x.name, siblingsOf(x.parentId, x.id).map((s) => s.name));
          out ??= 'renamed';
        }
        touch(x);
        return out;
      });
      changed();
      return r;
    }
    case 'vault.purge': {
      const r = bulk(ids(args.ids), (x) => {
        if (!x.trashedMs) return 'not_trashed';
        purgeTree(x.id);
      });
      changed();
      return r;
    }
    case 'vault.emptyTrash': {
      const roots = [...nodes.values()].filter((x) => x.trashedMs);
      for (const x of roots) purgeTree(x.id);
      changed();
      return { done: roots.length, renamed: [], movedToRoot: [], failed: [] };
    }
    case 'vault.setTags': {
      const addT = Array.isArray(args.add) ? (args.add as string[]).map((t) => t.trim().slice(0, 64)).filter(Boolean) : [];
      const rem = Array.isArray(args.remove) ? (args.remove as string[]).map((t) => t.toLowerCase()) : [];
      if (!addT.length && !rem.length) throw fail(400, 'bad_args: add or remove');
      const r = bulk(ids(args.ids), (x) => {
        const kept = x.tags.filter((t) => !rem.includes(t.toLowerCase()));
        for (const t of addT) if (!kept.some((k) => k.toLowerCase() === t.toLowerCase())) kept.push(t);
        x.tags = kept.slice(0, 32);
        touch(x);
      });
      changed();
      return r;
    }
    case 'vault.pin': {
      if (args.kind === 'folder') {
        const x = need(args.id);
        x.pinned = args.pinned === true;
        const i = pins.findIndex((p) => p.kind === 'folder' && p.id === x.id);
        if (x.pinned && i < 0) pins.push({ kind: 'folder', id: x.id });
        if (!x.pinned && i >= 0) pins.splice(i, 1);
      } else if (args.kind === 'tag' && typeof args.tag === 'string') {
        const i = pins.findIndex((p) => p.kind === 'tag' && p.tag.toLowerCase() === String(args.tag).toLowerCase());
        if (args.pinned === true && i < 0) pins.push({ kind: 'tag', tag: args.tag });
        if (args.pinned !== true && i >= 0) pins.splice(i, 1);
      } else throw fail(400, 'bad_args: kind');
      changed();
      return { ok: true };
    }
    case 'vault.reorderPins': {
      if (!Array.isArray(args.pins)) throw fail(400, 'bad_args: pins');
      const order = (args.pins as Args[]).map((p) => (p.kind === 'folder' ? `f:${p.id}` : `t:${String(p.tag).toLowerCase()}`));
      const key = (p: (typeof pins)[number]) => (p.kind === 'folder' ? `f:${p.id}` : `t:${p.tag.toLowerCase()}`);
      pins.sort((a, b) => order.indexOf(key(a)) - order.indexOf(key(b)));
      changed();
      return { ok: true };
    }

    // ---- bytes in
    case 'vault.pick': {
      const folderId = folderArg(args.folderId);
      const picks = args.folders === true ? [['Scans', 0]] : [['Holiday plan.pdf', 2_400_000], ['IMG_5120.jpg', 3_100_000]];
      if (args.folders === true) {
        const f = folder(freeName('Scans', siblingsOf(folderId).map((s) => s.name)), folderId, DEV.pc, 0);
        changed([f.id]);
        for (let i = 1; i <= 3; i++) uploadInto(f.id, `Scan ${i}.pdf`, 900_000 + i * 1000, 'application/pdf');
        return { queued: 3 };
      }
      for (const [name, size] of picks) uploadInto(folderId, String(name), Number(size), String(name).endsWith('.jpg') ? 'image/jpeg' : 'application/pdf');
      return { queued: picks.length };
    }
    case 'vault.drop': {
      const folderId = folderArg(args.folderId);
      const files = Array.isArray(args.files) ? (args.files as { name: string; size: number }[]) : [];
      if (params.get('drop') !== 'accept') return { accepted: false, queued: 0 };
      for (const f of files) uploadInto(folderId, f.name, f.size, '');
      return { accepted: true, queued: files.length };
    }
    case 'vault.paste': {
      const folderId = folderArg(args.folderId);
      const t = uploadInto(folderId, `Pasted image ${new Date().toISOString().slice(0, 16).replace('T', ' ').replace(':', '-')}.png`, 420_000, 'image/png');
      void t;
      return { queued: 1, kind: 'image' };
    }
    case 'vault.uploadBegin': {
      const target = (args.target ?? {}) as { area?: string; folderId?: string };
      if (target.area !== 'vault' && target.area !== 'stash') throw fail(400, 'bad_args: target');
      const name = String(args.name ?? '');
      const size = typeof args.size === 'number' ? args.size : -1;
      if (!name || size < 0 || size > 2 * 1024 ** 3) throw fail(400, 'too_large: Files up to 2 GB can be uploaded this way.');
      const id = `sl${++tcount}`;
      slices.set(id, { target: { area: target.area, folderId: target.folderId }, name, size, mime: String(args.mime ?? ''), got: 0, lastModified: Number(args.lastModified) || now() });
      return { transferId: id };
    }
    case 'vault.uploadChunk': {
      const s = slices.get(String(args.transferId));
      if (!s) throw fail(404, 'not_found: unknown transfer');
      if (args.offset !== s.got) throw fail(400, `bad_args: offset must be ${s.got}`);
      s.got += Math.floor((String(args.data ?? '').length * 3) / 4);
      return { ok: true };
    }
    case 'vault.uploadEnd': {
      const s = slices.get(String(args.transferId));
      if (!s) throw fail(404, 'not_found: unknown transfer');
      slices.delete(String(args.transferId));
      if (s.target.area === 'stash') stashUpload(s.name, s.size, s.mime);
      else uploadInto(s.target.folderId ?? '', s.name, s.size, s.mime, s.lastModified);
      return { ok: true };
    }
    case 'vault.uploadCancel':
      slices.delete(String(args.transferId));
      return { ok: true };
    case 'vault.replace': {
      const x = need(args.id);
      if (args.baseVersion !== x.version) notice('conflict', `“${x.name}” was changed on another device at the same time: both versions kept.`, [x.id]);
      x.versions = Math.min(20, x.versions + 1);
      touch(x);
      changed([x.id]);
      return { queued: 1 };
    }

    // ---- bytes out
    case 'vault.open': {
      const x = need(args.id);
      if (x.kind === 'folder' || (x.kind === 'file' && !x.viewable)) throw fail(409, "not_viewable: This file can't be shown in a tab. Download it instead.");
      if (preset === 'offline' && x.kind === 'file' && x.size > 5_000_000) throw fail(503, 'offline: This file needs the server, which is not reachable right now.');
      console.info('[vault mock] open in a tab:', x.kind === 'link' ? x.url : x.name);
      return { ok: true };
    }
    case 'vault.download': {
      const list = ids(args.ids).map(need).filter((x) => x.kind === 'file');
      if (!list.length) throw fail(409, 'not_viewable: Folders can’t be downloaded yet. Download the files inside.');
      for (const x of list) startTransfer({ direction: 'down', area: 'vault', name: x.name, size: x.size, target: 'Downloads', itemId: x.id });
      return { started: list.length };
    }
    case 'vault.downloadVersion': {
      const x = need(args.id);
      startTransfer({ direction: 'down', area: 'vault', name: `${splitExt(x.name)[0]} (version ${args.version})${splitExt(x.name)[1]}`, size: x.size, target: 'Downloads', itemId: x.id });
      return { started: 1 };
    }
    case 'vault.restoreVersion': {
      const x = need(args.id);
      touch(x);
      changed([x.id]);
      return { item: view(x) };
    }
    case 'vault.copyToClipboard': {
      const x = need(args.id);
      if (x.kind === 'note') return { kind: 'text' };
      if (x.kind === 'link') return { kind: 'link' };
      if (x.category === 'image') return { kind: 'image' };
      throw fail(409, "not_viewable: Only text, links and images can be copied. Download the file instead.");
    }
    case 'vault.setThumbnail': {
      const x = need(args.id);
      if (typeof args.data === 'string' && args.data.length < 90_000) x.thumb = `data:image/webp;base64,${args.data}`;
      changed([x.id]);
      return { ok: true };
    }
    case 'vault.transfers':
      return { items: transfers.slice(-200) };
    case 'vault.cancelTransfer': {
      const t = transfers.find((x) => x.id === args.id);
      if (!t) throw fail(404, 'not_found: unknown transfer');
      if (t.state !== 'done') {
        t.state = 'cancelled';
        t.error = 'cancelled';
        t.endedMs = now();
        const p = pending.get(t.id);
        if (p?.placeholder) {
          nodes.delete(p.placeholder.id);
          changed([p.placeholder.id]);
        }
        if (p?.stashItem) {
          stash.splice(stash.indexOf(p.stashItem), 1);
          stashChanged();
        }
        pending.delete(t.id);
      }
      emit('vault.transfers', { items: [t] });
      return { ok: true };
    }
    case 'vault.retryTransfer': {
      const t = transfers.find((x) => x.id === args.id);
      if (!t) throw fail(404, 'not_found: unknown transfer');
      t.state = 'queued';
      t.error = '';
      ticker ??= setInterval(tick, 250);
      emit('vault.transfers', { items: [t] });
      return { ok: true };
    }
    case 'vault.showInFolder':
      console.info('[vault mock] show in folder', args.id);
      return { ok: true };

    // ---- prefs and settings
    case 'vault.viewPrefs':
      return { ...viewPrefs };
    case 'vault.setViewPrefs':
      Object.assign(viewPrefs, args);
      return { ok: true };
    case 'vault.settings':
      return { ...deviceSettings };
    case 'vault.setSettings':
      if (args.cacheLimit !== undefined) {
        if (![268435456, 536870912, 2147483648, 8589934592].includes(Number(args.cacheLimit))) throw fail(400, 'bad_args: cacheLimit');
        deviceSettings.cacheLimit = Number(args.cacheLimit);
        deviceSettings.cacheBytes = Math.min(deviceSettings.cacheBytes, deviceSettings.cacheLimit);
      }
      if (args.meteredLarge === 'wait' || args.meteredLarge === 'allow') deviceSettings.meteredLarge = args.meteredLarge;
      return { ok: true };
    case 'vault.clearCache':
      deviceSettings.cacheBytes = 0;
      return { ok: true };
    case 'vault.syncNow':
      emit('vault.status', status() as unknown as Record<string, unknown>);
      return { ok: true };
    case 'vault.openSettings':
      console.info('[vault mock] open veyra://settings/#vault');
      return { ok: true };
    case 'vault.openPage':
      console.info('[vault mock] open veyra://vault/');
      return { ok: true };
    case 'vault.diagnostics': {
      const all = [...nodes.values()];
      return { nodes: all.length, folders: all.filter((x) => x.kind === 'folder').length, files: all.filter((x) => x.kind === 'file').length, notes: all.filter((x) => x.kind === 'note').length, links: all.filter((x) => x.kind === 'link').length, trash: all.filter((x) => x.trashedMs).length, stash: stash.length, pendingOps: 0, transfers: transfers.length, integrityErrors: 0, cacheBytes: deviceSettings.cacheBytes, vaultSeq: seq, stashSeq: 40, keyringGen: 1, rollbackWarning: false };
    }

    // ---- stash
    case 'stash.status': {
      const l = liveStash();
      const next = l.filter((s) => s.expiresMs > 0).reduce((m, s) => Math.min(m, s.expiresMs), Infinity);
      return { state: status().state, count: l.length, ttlSeconds, nextExpiryMs: Number.isFinite(next) ? next : 0, nowMs: n };
    }
    case 'stash.list':
      return { items: liveStash(), ttlSeconds, nowMs: n };
    case 'stash.addText': {
      const text = String(args.text ?? '').trim();
      if (!text) throw fail(400, 'bad_args: text');
      const isUrl = /^https?:\/\/\S+$/i.test(text);
      // Longer than 60 KiB: a .txt file item (VAULT_SPEC §4.4, §9).
      if (!isUrl && new TextEncoder().encode(text).length > 60 * 1024) {
        stashUpload(`Pasted text ${new Date().toISOString().slice(0, 16).replace('T', ' ').replace(':', '-')}.txt`, new TextEncoder().encode(text).length, 'text/plain');
        return { item: stash[0] };
      }
      let host = '';
      try {
        host = isUrl ? new URL(text).host.replace(/^www\./, '') : '';
      } catch {
        /* not a URL */
      }
      const item: StashItem = {
        id: newId(),
        kind: isUrl ? 'link' : 'text',
        title: isUrl ? host : text.split('\n')[0]!.slice(0, 120),
        size: new TextEncoder().encode(text).length,
        createdMs: n,
        expiresMs: n + ttlSeconds * 1000,
        device: DEV.pc,
        thumb: null,
        fileUrl: null,
        viewable: false,
        state: preset === 'offline' ? 'pending' : 'ready',
        ...(isUrl ? { url: text } : { text }),
      };
      stash.unshift(item);
      stashChanged();
      return { item };
    }
    case 'stash.pick':
      stashUpload('Boarding pass.pdf', 640_000, 'application/pdf');
      return { queued: 1 };
    case 'stash.drop': {
      if (params.get('drop') !== 'accept') return { accepted: false, queued: 0 };
      const files = Array.isArray(args.files) ? (args.files as { name: string; size: number }[]) : [];
      for (const f of files) stashUpload(f.name, f.size, /\.(png|jpe?g|webp|gif)$/i.test(f.name) ? 'image/png' : '');
      return { accepted: true, queued: files.length };
    }
    case 'stash.paste': {
      stashUpload(`Pasted image ${new Date().toISOString().slice(11, 16).replace(':', '-')}.png`, 380_000, 'image/png');
      return { queued: 1, kind: 'image' };
    }
    case 'stash.copy': {
      const s = stash.find((x) => x.id === args.id);
      if (!s) throw fail(404, 'not_found: That item no longer exists.');
      if (s.kind === 'file') throw fail(409, 'not_viewable: Only text, links and images can be copied.');
      return { kind: s.kind === 'image' ? 'image' : s.kind };
    }
    case 'stash.open': {
      const s = stash.find((x) => x.id === args.id);
      if (!s) throw fail(404, 'not_found: That item no longer exists.');
      if (s.kind === 'text' || (s.kind === 'file' && !s.viewable)) throw fail(409, "not_viewable: This item can't be shown in a tab.");
      console.info('[vault mock] open', s.url ?? s.name);
      return { ok: true };
    }
    case 'stash.download': {
      const s = stash.find((x) => x.id === args.id);
      if (!s) throw fail(404, 'not_found: That item no longer exists.');
      startTransfer({ direction: 'down', area: 'stash', name: s.name ?? 'download', size: s.size, target: 'Downloads' });
      return { started: 1 };
    }
    case 'stash.toVault': {
      const i = stash.findIndex((x) => x.id === args.id);
      if (i < 0) throw fail(404, 'not_found: That item no longer exists.');
      const s = stash[i]!;
      if (s.state === 'uploading') throw fail(409, 'busy: Wait until the upload is done.');
      const folderId = typeof args.folderId === 'string' ? folderArg(args.folderId) : '';
      let made: MockNode;
      const names = siblingsOf(folderId).map((x) => x.name);
      if (s.kind === 'text') made = note(freeName(noteTitleOf(s), names), folderId, s.text ?? '', { age: 0 });
      else if (s.kind === 'link') made = link(freeName(s.title || 'Link', names), s.url!, folderId, { age: 0 });
      else {
        made = file(freeName(s.name ?? s.title, names), folderId, s.size, { age: 0, art: 42 });
        if (s.thumb) made.thumb = s.thumb;
      }
      made.addedBy = s.device;
      stash.splice(i, 1);
      stashChanged();
      changed([made.id]);
      return { item: view(made) };
    }
    case 'stash.delete': {
      const i = stash.findIndex((x) => x.id === args.id);
      if (i >= 0) stash.splice(i, 1);
      stashChanged();
      return { ok: true };
    }
    case 'stash.clear': {
      const k = stash.filter((s) => s.state === 'ready').length;
      for (let i = stash.length - 1; i >= 0; i--) if (stash[i]!.state === 'ready') stash.splice(i, 1);
      stashChanged();
      return { deleted: k };
    }
    case 'stash.previewTtl': {
      const sec = Number(args.seconds);
      return { wouldDelete: liveStash().filter((s) => s.state === 'ready' && s.createdMs + sec * 1000 <= n).length };
    }
    case 'stash.setTtl': {
      const sec = Number(args.seconds);
      if (!Number.isInteger(sec) || sec < 600 || sec > 2592000) throw fail(400, 'bad_args: seconds must be 600..2592000');
      ttlSeconds = sec;
      for (const s of stash) if (s.state === 'ready') s.expiresMs = s.createdMs + sec * 1000;
      for (let i = stash.length - 1; i >= 0; i--) if (stash[i]!.state === 'ready' && stash[i]!.expiresMs <= n) stash.splice(i, 1);
      stashChanged();
      emit('vault.status', status() as unknown as Record<string, unknown>);
      return { ttlSeconds };
    }
    case 'stash.setThumbnail': {
      const s = stash.find((x) => x.id === args.id);
      if (s && typeof args.data === 'string') s.thumb = `data:image/webp;base64,${args.data}`;
      stashChanged();
      return { ok: true };
    }
    default:
      throw fail(404, `dev mock: unknown command ${cmd}`);
  }
}

function collections() {
  const out: Record<string, unknown>[] = [];
  for (const p of pins) {
    if (p.kind === 'folder') {
      const f = nodes.get(p.id);
      if (!f) {
        out.push({ kind: 'folder', id: p.id, title: 'Missing folder', count: 0, size: 0, covers: [], missing: true });
        continue;
      }
      const covers: string[] = [];
      const walk = (id: string) => {
        for (const c of childrenOf(id)) {
          if (covers.length >= 4) return;
          if (c.kind === 'folder') walk(c.id);
          else if (c.thumb && !c.trashedMs) covers.push(c.thumb);
        }
      };
      walk(f.id);
      out.push({ kind: 'folder', id: f.id, title: f.name, count: childrenOf(f.id).filter((c) => !c.trashedMs).length, size: subtreeSize(f.id), covers, missing: false });
    } else {
      const items = [...nodes.values()].filter((x) => live(x) && x.tags.some((t) => t.toLowerCase() === p.tag.toLowerCase()));
      out.push({ kind: 'tag', tag: p.tag, title: `#${p.tag}`, count: items.length, size: items.reduce((s, x) => s + x.size, 0), covers: items.filter((x) => x.thumb).slice(0, 4).map((x) => x.thumb), missing: false });
    }
  }
  return out;
}
function tagCounts() {
  const m = new Map<string, number>();
  for (const x of nodes.values()) if (live(x)) for (const t of x.tags) m.set(t, (m.get(t) ?? 0) + 1);
  return [...m].map(([tag, count]) => ({ tag, count })).sort((a, b) => b.count - a.count || a.tag.localeCompare(b.tag));
}
function copyTree(x: MockNode, target: string): void {
  const copy = { ...x, id: newId(), parentId: target, version: 1, versions: 0, createdMs: now(), modifiedMs: now(), addedBy: DEV.pc, changedBy: DEV.pc, tags: [...x.tags], pinned: false };
  copy.name = freeName(x.name, siblingsOf(target).map((s) => s.name));
  add(copy);
  if (x.kind === 'folder') for (const c of childrenOf(x.id)) if (!c.trashedMs) copyTree(c, copy.id);
}
function purgeTree(id: string): void {
  for (const c of childrenOf(id)) purgeTree(c.id);
  nodes.delete(id);
}

/** Dev only: ?theme= / ?finish= preview a theme and finish without the browser (see the header comment). */
export function devAppearance(): void {
  const theme = params.get('theme');
  const finish = params.get('finish');
  if (theme === 'dark' || theme === 'light') document.documentElement.dataset.theme = theme;
  if (finish) {
    document.documentElement.dataset.finish = finish;
    if (!document.getElementById('veyra-finish')) {
      const l = document.createElement('link');
      l.id = 'veyra-finish';
      l.rel = 'stylesheet';
      l.href = '/finish.css';
      document.head.append(l);
    }
  }
}

/** Dev only: the device names the mock knows (for the settings section's preview). */
export const mockDevices = devices;
