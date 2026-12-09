// Covers: VLT-* UI (VAULT_SPEC §12, docs/bridge/vault.md): reply validators (items, status, usage, home, list, bulk,
// transfers, notices), the search query syntax and #tag completion, filter chips, sorting (folders first), the 2-D
// grid keyboard model and virtualization window, multi-selection, context menu entries (normal, empty space, trash,
// damaged items), names (validation, "keep both" per §4.9 group 7, conflict copies, middle ellipsis), the storage
// meter (usable space, D-1) and connection line, error reasons and friendly text (§13 + the server notes of §17a),
// routes, and the dev mock answering in shapes the validators accept. Budgets and the per-page CSP: vite.config.ts.
//
// Run with `npm test` (TypeScript transpiled in memory, tests/vault-load.mjs).
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { test } from 'node:test';
import { load } from './vault-load.mjs';

const parse = await load('../src/pages/vault/parse.ts');
const parse2 = await load('../src/pages/vault/parse2.ts');
const m = await load('../src/pages/vault/model.ts');
const types = await load('../src/lib/vault-types.ts');

const ID = (n) => `id${String(n).padStart(20, '0')}`;
const dev = { id: 'd1', name: 'Mac', thisDevice: false };
const item = (n, more = {}) => ({
  id: ID(n),
  parentId: '',
  kind: 'file',
  name: `file ${n}.txt`,
  ext: 'txt',
  mime: 'text/plain',
  category: 'document',
  size: 1000,
  childCount: 0,
  createdMs: 1000,
  modifiedMs: 2000,
  tags: [],
  pinned: false,
  thumb: null,
  fileUrl: null,
  viewable: true,
  state: 'synced',
  addedBy: dev,
  changedBy: dev,
  version: 1,
  versions: 0,
  ...more,
});

// ------------------------------------------------------------------ validators

test('parseItem keeps valid items, drops malformed ones and only trusts veyra://vault-file URLs', () => {
  assert.equal(parse.parseItem(item(1)).name, 'file 1.txt');
  assert.equal(parse.parseItem({ ...item(1), id: 'short' }), null);
  assert.equal(parse.parseItem({ ...item(1), kind: 'weird' }), null);
  assert.equal(parse.parseItem('x'), null);
  const it = parse.parseItem(item(2, { thumb: 'https://evil.test/a.png', fileUrl: 'veyra://vault-file/n/x/1/a.txt', name: 'a'.repeat(400), parentId: 'bad' }));
  assert.equal(it.thumb, null);
  assert.equal(it.fileUrl, 'veyra://vault-file/n/x/1/a.txt');
  assert.equal(it.name.length, 255);
  assert.equal(it.parentId, '');
  // Kinds decide the category of folders, notes and links whatever the reply says.
  assert.equal(parse.parseItem(item(3, { kind: 'note', category: 'image' })).category, 'note');
  assert.equal(parse.parseItem(item(4, { kind: 'link', category: 'other', url: 'javascript:alert(1)' })).url, undefined);
  assert.equal(parse.parseItem(item(5, { kind: 'link', url: 'https://ok.test/' })).url, 'https://ok.test/');
  // Tags: strings only, de-duplicated, at most 32.
  assert.deepEqual(parse.parseItem(item(6, { tags: ['a', 'a', 5, '', 'b'] })).tags, ['a', 'b']);
  assert.equal(parse.parseItem(item(7, { state: 'exploded' })).state, 'synced');
  assert.equal(parse.parseItem(item(8, { state: 'damaged' })).state, 'damaged');
});

test('parseStatus and parseUsage validate every field and fall back safely', () => {
  const s = parse.parseStatus({ state: 'ready', serverHost: 'mini', connected: true, transfers: { running: 2 }, usage: { usedBytes: 5, capacityBytes: 10 }, ttlSeconds: 3600 });
  assert.equal(s.state, 'ready');
  assert.deepEqual(s.transfers, { running: 2, queued: 0, failed: 0 });
  assert.equal(s.usage.capacityBytes, 10);
  assert.equal(s.ttlSeconds, 3600);
  assert.equal(parse.parseStatus({ state: 'nonsense' }).state, 'error');
  assert.equal(parse.parseStatus({}).ttlSeconds, 86400);
  assert.equal(parse.parseStatus({ usage: 'x' }).usage, null);
  assert.throws(() => parse.parseStatus(null));
});

test('parseHome caps recent at 12 and the Stash at 5; parseList and parseSearch keep total ≥ items', () => {
  const h = parse.parseHome({ pinned: [{ kind: 'folder', id: ID(1), title: 'P', count: 2 }, { kind: 'folder', id: 'bad' }, { kind: 'tag', tag: 'work' }], recent: Array.from({ length: 20 }, (_, i) => item(i)), tags: [{ tag: 'a', count: 3 }, { count: 2 }], stash: [], status: { state: 'ready' } });
  assert.equal(h.recent.length, 12);
  assert.deepEqual(h.pinned.map((c) => c.kind), ['folder', 'tag']);
  assert.equal(h.pinned[1].title, '#work');
  assert.deepEqual(h.tags, [{ tag: 'a', count: 3 }]);
  const l = parse.parseList({ items: [item(1), { id: 'x' }], total: 0, folder: null, path: [{ id: '', name: '' }, { id: ID(9), name: 'Projects' }, { id: 'bad' }] });
  assert.equal(l.items.length, 1);
  assert.equal(l.total, 1);
  assert.deepEqual(l.path.map((c) => c.name), ['Vault', 'Projects']);
  assert.throws(() => parse.parseList({}));
  assert.equal(parse.parseSearch({ items: [item(1)], total: 50, stash: [] }).total, 50);
});

test('parseBulk, parseTransfer, parseNotice, parseVersions and parseDeviceSettings', () => {
  const b = parse2.parseBulk({ done: 2, renamed: [ID(1), 'bad'], movedToRoot: [], failed: [{ id: ID(2), reason: 'cycle' }, { id: 'x' }] });
  assert.deepEqual(b, { done: 2, renamed: [ID(1)], movedToRoot: [], failed: [{ id: ID(2), reason: 'cycle' }] });
  const t = parse2.parseTransfer({ id: 't1', direction: 'down', state: 'zooming', error: 'nope', size: 10, done: 4, itemId: ID(3) });
  assert.equal(t.state, 'queued');
  assert.equal(t.error, '');
  assert.equal(t.direction, 'down');
  assert.equal(t.itemId, ID(3));
  assert.equal(parse2.parseTransfer({ id: '' }), null);
  assert.equal(parse2.parseNotice({ kind: 'conflict', message: 'Both kept', ids: [ID(1), 'x'] }).ids.length, 1);
  assert.equal(parse2.parseNotice({ kind: 'conflict' }), null);
  assert.equal(parse2.parseNotice({ kind: '??', message: 'hi' }).kind, 'info');
  assert.deepEqual(parse2.parseVersions({ versions: [{ version: 2, by: dev, size: 5 }, { version: 0 }] }).map((v) => v.version), [2]);
  assert.equal(parse2.parseDeviceSettings({ cacheLimit: 12345, meteredLarge: 'allow' }).cacheLimit, 536870912);
  assert.equal(parse2.parseDeviceSettings({ cacheLimit: 8589934592 }).meteredLarge, 'wait');
});

// ------------------------------------------------------------------ search, chips, sorting

test('parseQuery: words, phrases, #tags, type:, ext:', () => {
  const q = m.parseQuery('Brand "q1 plan" #work type:image ext:PDF type:spaceship');
  assert.deepEqual(q.words, ['brand', 'type:spaceship']);
  assert.deepEqual(q.phrases, ['q1 plan']);
  assert.deepEqual(q.tags, ['work']);
  assert.deepEqual(q.types, ['image']);
  assert.deepEqual(q.exts, ['pdf']);
  assert.ok(m.isEmptyQuery(m.parseQuery('   ')));
});

test('tag completion in the search field', () => {
  assert.equal(m.tagPrefix('report #wo'), 'wo');
  assert.equal(m.tagPrefix('#'), '');
  assert.equal(m.tagPrefix('report'), null);
  assert.equal(m.completeTag('report #wo', 'work'), 'report #work ');
  assert.deepEqual(m.suggestTags('w', [{ tag: 'work', count: 3 }, { tag: 'web', count: 9 }, { tag: 'home', count: 50 }, { tag: 'w', count: 1 }]), ['web', 'work']);
});

test('matchesQuery (the dev mock search) uses prefixes, tags, types and extensions', () => {
  const it = parse.parseItem(item(1, { name: 'Brand guidelines v3.pdf', ext: 'pdf', tags: ['Work'] }));
  assert.ok(m.matchesQuery(it, m.parseQuery('bran guide')));
  assert.ok(m.matchesQuery(it, m.parseQuery('#work ext:pdf type:document')));
  assert.ok(!m.matchesQuery(it, m.parseQuery('#home')));
  assert.ok(!m.matchesQuery(it, m.parseQuery('type:image')));
});

test('filter chips match the contract and keep folders while browsing', () => {
  assert.deepEqual(m.CHIP_CATEGORIES, types.FILTER_CATEGORIES);
  assert.deepEqual(m.CHIPS.map(([c]) => c), ['all', 'files', 'images', 'videos', 'documents', 'links', 'notes']);
  const folder = parse.parseItem(item(1, { kind: 'folder', category: 'folder' }));
  const img = parse.parseItem(item(2, { category: 'image' }));
  assert.ok(m.chipMatches(folder, 'images'));
  assert.ok(!m.chipMatches(folder, 'images', false));
  assert.ok(m.chipMatches(img, 'files'));
  assert.ok(!m.chipMatches(img, 'notes'));
});

test('sortItems: folders first, natural name order, reverse, dates and sizes', () => {
  const list = [
    item(1, { name: 'file 10.txt', size: 5, modifiedMs: 3 }),
    item(2, { name: 'File 9.txt', size: 50, modifiedMs: 1 }),
    item(3, { name: 'zeta', kind: 'folder', category: 'folder', size: 1 }),
  ].map(parse.parseItem);
  assert.deepEqual(m.sortItems(list, 'name', false).map((i) => i.name), ['zeta', 'File 9.txt', 'file 10.txt']);
  assert.deepEqual(m.sortItems(list, 'name', true).map((i) => i.name), ['zeta', 'file 10.txt', 'File 9.txt']);
  assert.deepEqual(m.sortItems(list, 'size', true).map((i) => i.name), ['zeta', 'File 9.txt', 'file 10.txt']);
  assert.deepEqual(m.sortItems(list, 'modified', true).map((i) => i.name), ['zeta', 'file 10.txt', 'File 9.txt']);
  assert.equal(m.defaultDesc('modified'), true);
  assert.equal(m.defaultDesc('name'), false);
});

// ------------------------------------------------------------------ keyboard, virtualization, selection

test('gridMove: arrows in 2-D, edges, Home/End, PageUp/PageDown', () => {
  // 10 items in 4 columns: rows [0..3] [4..7] [8,9]
  assert.equal(m.gridMove(0, 'ArrowRight', 4, 10), 1);
  assert.equal(m.gridMove(0, 'ArrowLeft', 4, 10), 0);
  assert.equal(m.gridMove(1, 'ArrowDown', 4, 10), 5);
  assert.equal(m.gridMove(6, 'ArrowDown', 4, 10), 6); // no item below
  assert.equal(m.gridMove(5, 'ArrowUp', 4, 10), 1);
  assert.equal(m.gridMove(1, 'ArrowUp', 4, 10), 1);
  assert.equal(m.gridMove(9, 'ArrowRight', 4, 10), 9);
  assert.equal(m.gridMove(5, 'Home', 4, 10), 0);
  assert.equal(m.gridMove(5, 'End', 4, 10), 9);
  assert.equal(m.gridMove(0, 'PageDown', 4, 10, 2), 8);
  assert.equal(m.gridMove(9, 'PageUp', 4, 10, 2), 1);
  assert.equal(m.gridMove(3, 'x', 4, 10), 3);
  assert.equal(m.gridMove(0, 'ArrowDown', 1, 0), -1);
});

test('virtualization: columns that fit and the rows to render', () => {
  assert.equal(m.gridColumns(1000, 168, 16), 5);
  assert.equal(m.gridColumns(100, 168, 16), 1);
  assert.deepEqual(m.visibleRows(0, 600, 250, 400, 2), [0, 5]);
  assert.deepEqual(m.visibleRows(10_000, 600, 250, 400, 2), [38, 45]);
  assert.deepEqual(m.visibleRows(0, 600, 250, 0), [0, 0]);
  // 2,400 items in 6 columns at 270 px rows: a few dozen cells in the DOM, never thousands.
  const [a, b] = m.visibleRows(50_000, 900, 270, 400, 2);
  assert.ok((b - a) * 6 < 60);
});

test('selection: click, Ctrl/Cmd toggles, Shift ranges, select all, prune', () => {
  const order = ['a', 'b', 'c', 'd', 'e'];
  let s = m.clickSelect(m.emptySelection(), order, 1, {});
  assert.deepEqual([...s.ids], ['b']);
  s = m.clickSelect(s, order, 3, { toggle: true });
  assert.deepEqual([...s.ids].sort(), ['b', 'd']);
  s = m.clickSelect(s, order, 3, { toggle: true });
  assert.deepEqual([...s.ids], ['b']);
  s = m.clickSelect({ ids: new Set(['b']), anchor: 1 }, order, 3, { range: true });
  assert.deepEqual([...s.ids], ['b', 'c', 'd']);
  s = m.clickSelect({ ids: new Set(['e']), anchor: 1 }, order, 0, { range: true, toggle: true });
  assert.deepEqual([...s.ids].sort(), ['a', 'b', 'e']);
  assert.equal(m.selectAll(order).ids.size, 5);
  const p = m.pruneSelection({ ids: new Set(['a', 'z']), anchor: 9 }, order);
  assert.deepEqual([...p.ids], ['a']);
});

// ------------------------------------------------------------------ menus

test('context menu entries for items, the empty space and the Trash', () => {
  const ids = (rows) => rows.filter((r) => r !== 'sep').map((r) => r.id);
  const folder = parse.parseItem(item(1, { kind: 'folder', category: 'folder' }));
  assert.deepEqual(ids(m.menuFor([folder], 'normal')), ['open', 'rename', 'move', 'copyTo', 'tags', 'pin', 'properties', 'trash']);
  assert.ok(ids(m.menuFor([{ ...folder, pinned: true }], 'normal')).includes('unpin'));
  const note = parse.parseItem(item(2, { kind: 'note', category: 'note' }));
  assert.ok(ids(m.menuFor([note], 'normal')).includes('copyText'));
  const img = parse.parseItem(item(3, { category: 'image', viewable: true }));
  const two = m.menuFor([img, parse.parseItem(item(4))], 'normal');
  assert.ok(!ids(two).includes('rename') && !ids(two).includes('properties'));
  assert.equal(two.find((r) => r.id === 'download').label, 'Download 2 files');
  assert.ok(ids(m.menuFor([img], 'normal')).includes('copyImage'));
  assert.deepEqual(ids(m.menuFor([], 'normal')), ['newFolder', 'newNote', 'newLink', 'upload', 'paste', 'selectAll']);
  assert.deepEqual(ids(m.menuFor([img], 'trash')), ['restore', 'properties', 'purge']);
  assert.deepEqual(ids(m.menuFor([], 'trash')), ['emptyTrash']);
  assert.equal(m.menuFor([img], 'normal', { mac: true }).find((r) => r.id === 'properties').key, '⌥↵');
  // Never a separator first, last or twice.
  for (const rows of [m.menuFor([folder], 'normal'), m.menuFor([img], 'trash'), two]) {
    assert.notEqual(rows[0], 'sep');
    assert.notEqual(rows.at(-1), 'sep');
    assert.ok(!rows.some((r, i) => r === 'sep' && rows[i + 1] === 'sep'));
  }
});

test('damaged items (server notes, VAULT_SPEC §17a): nothing to open or download', () => {
  const bad = parse.parseItem(item(1, { state: 'damaged', viewable: true }));
  const rows = m.menuFor([bad], 'normal');
  assert.equal(rows.find((r) => r.id === 'open').disabled, true);
  assert.ok(!rows.some((r) => r !== 'sep' && (r.id === 'download' || r.id === 'openTab')));
  assert.ok(rows.some((r) => r !== 'sep' && r.id === 'trash'));
  assert.equal(m.stateBadge(bad), 'Damaged on server');
});

// ------------------------------------------------------------------ names

test('names: validation (§3.1), extensions, keep both (§4.9 group 7), conflict copies, middle ellipsis', () => {
  assert.equal(m.nameProblem('report.pdf'), '');
  assert.match(m.nameProblem(''), /Enter a name/);
  assert.match(m.nameProblem('a/b'), /can't contain/);
  assert.match(m.nameProblem(' x'), /space/);
  assert.match(m.nameProblem('x.'), /period/);
  assert.match(m.nameProblem('CON.txt'), /reserved/);
  assert.match(m.nameProblem('é'.repeat(200)), /too long/);
  assert.deepEqual(m.splitExt('archive.tar.gz'), ['archive.tar', '.gz']);
  assert.deepEqual(m.splitExt('.bashrc'), ['.bashrc', '']);
  assert.equal(m.keepBothName('a.txt', 2), 'a (2).txt');
  assert.equal(m.keepBothName('.bashrc', 2), '.bashrc (2)');
  assert.equal(m.keepBothName('archive.tar.gz', 2), 'archive.tar (2).gz');
  assert.equal(m.keepBothName('noext', 2), 'noext (2)');
  assert.equal(m.freeName('a.txt', ['A.TXT', 'a (2).txt']), 'a (3).txt');
  assert.equal(m.freeName('b.txt', ['a.txt']), 'b.txt');
  assert.ok(m.isConflictCopy('notes (conflict from MacBook Air 2026-11-26 14-02).txt'));
  assert.ok(!m.isConflictCopy('notes (2).txt'));
  const short = m.middleEllipsis('A very long holiday photo name from the beach.jpeg', 24);
  assert.ok(short.endsWith('.jpeg') && short.includes('…') && [...short].length === 24);
  assert.equal(m.middleEllipsis('short.txt', 24), 'short.txt');
});

test('item presentation: kind labels, letter tiles, meta lines, state badges', () => {
  assert.equal(m.kindLabel({ kind: 'file', category: 'document', ext: 'pdf' }), 'PDF document');
  assert.equal(m.kindLabel({ kind: 'folder', category: 'folder', ext: '' }), 'Folder');
  assert.equal(m.tileOf({ name: 'x', ext: 'docx', category: 'document' }).text, 'DOCX');
  const now = 10 * 3600_000;
  assert.equal(m.metaOf(parse.parseItem(item(1, { size: 2.4 * 1024 * 1024, modifiedMs: now - 3 * 3600_000 })), now), '2.4 MB · 3 h ago · Mac');
  assert.equal(m.metaOf(parse.parseItem(item(2, { kind: 'folder', category: 'folder', childCount: 214, size: 3 * 1024 ** 3 })), now), '214 items · 3 GB');
  assert.equal(m.stateBadge(parse.parseItem(item(3, { state: 'uploading', progress: 0.42 }))), 'Uploading 42 %');
  assert.equal(m.stateBadge(parse.parseItem(item(4))), '');
});

// ------------------------------------------------------------------ status, errors, routes

test('storage meter shows used of usable capacity (D-1) and warns above 90 %', () => {
  const GB = 1024 ** 3;
  const s = m.storageLine({ usedBytes: 24 * GB, capacityBytes: 586 * GB, availableBytes: 562 * GB, reserveBytes: 50 * GB, quotaBytes: 0 });
  assert.equal(s.text, '24 GB of 586 GB');
  assert.ok(!s.warn);
  assert.match(s.hint, /586 GB is what is free for the Vault.*50 GB/);
  assert.ok(m.storageLine({ usedBytes: 95, capacityBytes: 100, availableBytes: 5, reserveBytes: 0, quotaBytes: 0 }).warn);
  assert.equal(m.storageLine(null).text, 'Storage unknown');
});

test('connection line', () => {
  const base = { state: 'ready', serverHost: 'thelostminipc', connected: true, transfers: { running: 0, queued: 0, failed: 0 }, pendingOps: 0, storageFull: false, message: '' };
  assert.deepEqual(m.connectionLine(base), { text: 'Connected · thelostminipc', tone: 'ok' });
  assert.equal(m.connectionLine({ ...base, transfers: { running: 2, queued: 1, failed: 0 } }).text, 'Syncing 3 items…');
  assert.equal(m.connectionLine({ ...base, state: 'offline' }).text, 'Offline — changes wait');
  assert.equal(m.connectionLine({ ...base, storageFull: true }).tone, 'warn');
  assert.equal(m.connectionLine({ ...base, state: 'signed_out' }).tone, 'off');
});

test('error reasons and friendly sentences (§13, bridge "Errors", server notes)', () => {
  const err = (cmd, code, message) => Object.assign(new Error(`${cmd} failed (${code}): ${message}`), { code });
  assert.equal(m.reasonOf(err('vault.rename', 409, 'name_taken: A file named “a.txt” already exists here.')), 'name_taken');
  assert.equal(m.errorText(err('vault.rename', 409, 'name_taken: A file named “a.txt” already exists here.')), 'A file named “a.txt” already exists here.');
  assert.equal(m.reasonOf(err('vault.versions', 503, 'needs the server')), 'offline');
  assert.match(m.errorText(err('vault.open', 409, 'not_viewable: x')), /Download it instead/);
  assert.match(m.errorText(err('stash.addText', 409, 'item_exists: x')), /already in the Stash/);
  assert.match(m.errorText(err('vault.uploadBegin', 413, 'request_too_large: This file is too large for the Stash (max 2 GB).')), /max 2 GB/);
  assert.match(m.errorText(err('vault.list', 503, 'vault_unavailable: x')), /isn't available on the server right now/);
  assert.equal(m.errorText(new Error('boom')), 'Something went wrong. Please try again.');
  assert.equal(m.transferErrorText('source_changed'), 'The file changed while uploading');
  assert.equal(m.transfersSummary([{ direction: 'up', size: 100, done: 100, speed: 0, state: 'done' }, { direction: 'up', size: 1024 ** 3, done: 0, speed: 2 * 1024 ** 2, state: 'running' }]), 'Uploading 2 of 2 · 1 GB left · 2 MB/s');
  assert.equal(m.bulkSentence('moved', 3, 1), "3 items moved, 1 couldn't be");
});

test('routes round-trip and ignore malformed folder IDs', () => {
  assert.deepEqual(m.routeOf('#/files/' + ID(5)), { view: 'files', folderId: ID(5) });
  assert.deepEqual(m.routeOf('#/files/../../x'), { view: 'files', folderId: '' });
  assert.deepEqual(m.routeOf('#/nope'), { view: 'home', folderId: '' });
  assert.deepEqual(m.routeOf(''), { view: 'home', folderId: '' });
  assert.equal(m.hashOf({ view: 'trash', folderId: ID(1) }), `#/trash/${ID(1)}`);
  assert.equal(m.hashOf({ view: 'home', folderId: '' }), '#/');
  assert.equal(m.noteTitleOf({ text: '  Shopping list\nmilk', title: '' }), 'Shopping list');
});

// ------------------------------------------------------------------ the dev mock speaks the contract

test('the dev mock answers in shapes the validators accept (vault.home, list, search, get, bulk)', async () => {
  globalThis.location ??= { search: '' };
  const mock = await load('../src/pages/vault/devMock.ts');
  const home = parse.parseHome(await mock.vaultDevMock('vault.home', {}));
  assert.equal(home.recent.length, 12);
  assert.ok(home.pinned.length >= 2 && home.stash.length >= 1);
  const root = parse.parseList(await mock.vaultDevMock('vault.list', { folderId: '' }));
  const firstFile = root.items.findIndex((i) => i.kind !== 'folder');
  assert.ok(root.items.slice(0, firstFile).every((i) => i.kind === 'folder'), 'folders first');
  const roll = root.items.find((i) => i.name === 'Photos');
  const photos = parse.parseList(await mock.vaultDevMock('vault.list', { folderId: roll.id }));
  const camera = photos.items.find((i) => i.name === 'Camera roll');
  const page = parse.parseList(await mock.vaultDevMock('vault.list', { folderId: camera.id, limit: 1000 }));
  assert.equal(page.items.length, 1000);
  assert.equal(page.total, 2400);
  const found = parse.parseSearch(await mock.vaultDevMock('vault.search', { query: '#receipts' }));
  assert.ok(found.items.length >= 9 && found.items.every((i) => i.tags.includes('receipts')));
  const g = parse2.parseGet(await mock.vaultDevMock('vault.get', { id: root.items[0].id }));
  assert.equal(g.item.id, root.items[0].id);
  await assert.rejects(mock.vaultDevMock('vault.rename', { id: root.items[0].id, name: root.items[1].name }), /name_taken/);
  await assert.rejects(mock.vaultDevMock('vault.rename', { id: root.items[0].id, name: 'a/b' }), /invalid_name/);
  const bulk = parse2.parseBulk(await mock.vaultDevMock('vault.move', { ids: [roll.id], folderId: camera.id }));
  assert.deepEqual(bulk.failed.map((f) => f.reason), ['cycle']);
});

// ------------------------------------------------------------------ build: budgets, own build, per-page CSP

test('vite.config.ts: the vault page has its own build, its CSP adds veyra://vault-file, budgets unchanged', async () => {
  const config = readFileSync(new URL('../vite.config.ts', import.meta.url), 'utf8');
  assert.match(config, /OWN_BUILD: Record<string, string> = \{ sidebar: 'index', vault: 'vault'(, [a-z]+: '[a-z]+')* \}/);
  assert.match(config, /page === 'index'\s*\?\s*\{ js: 96 \* 1024, css: 22 \* 1024 \}/);
  assert.match(config, /const BUDGET = \{ js: 70 \* 1024, css: 25 \* 1024 \}/);
  // cspFor, evaluated from the source (vite.config.ts imports vite itself).
  const start = config.indexOf('export const CSP');
  const end = config.indexOf('/** Size budgets');
  const ts = (await import('typescript')).default;
  const js = ts.transpileModule(config.slice(start, end), { compilerOptions: { module: ts.ModuleKind.ESNext, target: ts.ScriptTarget.ES2022 } }).outputText;
  const { cspFor } = await import(`data:text/javascript;base64,${Buffer.from(js).toString('base64')}`);
  assert.match(cspFor('vault'), /img-src 'self' data: veyra:\/\/vault-file; media-src veyra:\/\/vault-file;/);
  assert.match(cspFor('index'), /img-src 'self' data: veyra:\/\/vault-file;/);
  assert.doesNotMatch(cspFor('index'), /media-src/);
  assert.doesNotMatch(cspFor('history'), /vault-file/);
  assert.match(cspFor('vault'), /script-src 'self'/);
});

test('page code layout: the heavy parts stay lazy chunks (VAULT_SPEC §12.7)', () => {
  const read = (p) => readFileSync(new URL(p, import.meta.url), 'utf8');
  const frame = read('../src/pages/vault/Vault.svelte');
  for (const lazy of ['./Views.svelte', './Details.svelte', './frame']) assert.match(frame, new RegExp(`import\\('${lazy.replace('.', '\\.')}'\\)`));
  const views = read('../src/pages/vault/Views.svelte');
  for (const lazy of ['./Menu.svelte', './NoteEditor.svelte', './QuickLook.svelte', './Transfers.svelte', './Collections.svelte', '../../components/stash/StashPanel.svelte', './actions'])
    assert.ok(views.includes(`import('${lazy}')`), lazy);
  // The startup modules never import the lazy-only ones statically.
  for (const eager of ['Vault.svelte', 'Nav.svelte', 'store.svelte.ts', 'api.ts', 'parse.ts', 'core.ts']) {
    const src = read(`../src/pages/vault/${eager}`);
    assert.doesNotMatch(src, /from '\.\/(model|parse2|api2|ops|actions|Items\.svelte|Home\.svelte)'/, eager);
  }
});
