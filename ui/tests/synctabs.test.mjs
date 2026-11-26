// Covers: SYNC-011 (tabs from other devices: reply validation, order, search, groups, "updated … ago"; the sidebar
// section: shown or not, folding per device, rows and the "Show N more" cap), SYNC-012
// (tabs sent to this device: reply validation, which window shows them; "Send to device…" in the tab menu)
//
// Run with `npm test` (the TypeScript source is transpiled in memory with the typescript package).
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { test } from 'node:test';
import ts from 'typescript';

const load = async (path) => {
  const source = readFileSync(new URL(path, import.meta.url), 'utf8');
  const js = ts.transpileModule(source, {
    compilerOptions: { module: ts.ModuleKind.ESNext, target: ts.ScriptTarget.ES2022 },
  }).outputText;
  return import(`data:text/javascript;base64,${Buffer.from(js).toString('base64')}`);
};

const m = await load('../src/components/synctabs/model.ts');
const { tabMenu } = await load('../src/components/tabMenuModel.ts');

const NOW = Date.UTC(2026, 10, 26, 12, 0, 0);
const tab = (url, title = '', more = {}) => ({ url, title, pinned: false, group: '', active: false, ...more });
const device = (id, more = {}) => ({
  id,
  name: `Device ${id}`,
  platform: 'windows-x64',
  updated: NOW - 60_000,
  lastSeen: NOW,
  stale: false,
  windows: [{ tabs: [tab('https://a.test/', 'A')], groups: [] }],
  ...more,
});

test('parseList drops malformed devices, windows and non-web tabs and orders newest first, inactive last', () => {
  const list = m.parseList({
    state: 'ok',
    devices: [
      device('old', { updated: NOW - 40 * 86400_000, stale: true }),
      device('b', { updated: NOW - 3600_000 }),
      device('gone', { removed: true }),
      device('a', { updated: NOW - 60_000 }),
      { id: '', name: 'no id' },
      'junk',
      device('empty', { windows: [{ tabs: [tab('file:///C:/x.txt'), tab('javascript:alert(1)')], groups: [] }] }),
      device('mixed', {
        updated: NOW - 120_000,
        windows: [{ tabs: [tab('chrome://settings'), tab('http://ok.test/x', 'OK'), { url: 5 }], groups: [{ id: '', title: 'bad' }, { id: '3', title: 'G', color: 'blue' }] }],
      }),
    ],
  });
  assert.equal(list.state, 'ok');
  assert.deepEqual(list.devices.map((d) => d.id), ['a', 'mixed', 'b', 'old']);
  const mixed = list.devices[1];
  assert.deepEqual(mixed.windows[0].tabs.map((t) => t.url), ['http://ok.test/x']);
  assert.deepEqual(mixed.windows[0].groups.map((g) => g.id), ['3']);
  assert.equal(m.parseList({ state: 'weird' }).state, 'signed_out');
  assert.equal(m.parseList(null).devices.length, 0);
  assert.equal(m.parseList({ state: 'tabs_off', devices: [] }).state, 'tabs_off');
});

test('blocksOf puts pinned tabs first and keeps groups as runs in tab order', () => {
  const w = {
    groups: [{ id: '1', title: 'Work', color: 'blue', collapsed: false }],
    tabs: [
      tab('https://p.test/', 'P', { pinned: true }),
      tab('https://u1.test/', 'U1'),
      tab('https://g1.test/', 'G1', { group: '1' }),
      tab('https://g2.test/', 'G2', { group: '1' }),
      tab('https://u2.test/', 'U2'),
      tab('https://x.test/', 'X', { group: 'missing' }),
    ],
  };
  const blocks = m.blocksOf(w);
  assert.deepEqual(
    blocks.map((b) => [b.pinned ? 'pinned' : b.group ? b.group.title : '-', b.tabs.map((t) => t.title).join(',')]),
    [
      ['pinned', 'P'],
      ['-', 'U1'],
      ['Work', 'G1,G2'],
      ['-', 'U2,X'],
    ],
  );
  assert.equal(new Set(blocks.map((b) => b.key)).size, blocks.length);
});

test('filterDevices matches titles, addresses, group names and device names', () => {
  const devices = [
    device('a', {
      name: 'Laptop',
      windows: [
        {
          groups: [{ id: '1', title: 'Recipes', color: 'green', collapsed: false }],
          tabs: [tab('https://soup.test/', 'Tomato soup', { group: '1' }), tab('https://news.test/', 'Morning news'), tab('https://mail.test/inbox', 'Inbox')],
        },
      ],
    }),
    device('b', { name: 'Desktop', windows: [{ groups: [], tabs: [tab('https://code.test/', 'Code review')] }] }),
  ];
  const titles = (ds) => ds.flatMap((d) => d.windows.flatMap((w) => w.tabs.map((t) => t.title)));
  assert.equal(m.filterDevices(devices, '').length, 2);
  assert.deepEqual(titles(m.filterDevices(devices, 'NEWS')), ['Morning news']);
  assert.deepEqual(titles(m.filterDevices(devices, 'mail.test')), ['Inbox']);
  assert.deepEqual(titles(m.filterDevices(devices, 'recipes')), ['Tomato soup']);
  assert.deepEqual(titles(m.filterDevices(devices, 'desktop')), ['Code review']);
  assert.deepEqual(m.filterDevices(devices, 'nothing like this'), []);
  assert.equal(m.urlsOfDevice(devices[0]).length, 3);
  assert.equal(m.tabCount(devices[0]), 3);
});

test('ago reads like a person would say it', () => {
  assert.equal(m.ago(NOW - 10_000, NOW), 'just now');
  assert.equal(m.ago(NOW - 3 * 60_000, NOW), '3 min ago');
  assert.equal(m.ago(NOW - 2 * 3600_000, NOW), '2 h ago');
  assert.equal(m.ago(NOW - 30 * 3600_000, NOW), 'yesterday');
  assert.equal(m.ago(NOW - 5 * 86400_000, NOW), '5 days ago');
  assert.match(m.ago(NOW - 40 * 86400_000, NOW), /^on \d+ [A-Z][a-z]{2}$/);
  assert.match(m.ago(Date.UTC(2025, 0, 15), NOW), /^on 1[45] Jan 2025$/);
  assert.equal(m.ago(0, NOW), 'a while ago');
  assert.equal(m.ago(NOW + 60_000, NOW), 'just now'); // a sender clock ahead
});

test('received tabs: validated, shown only in the window the browser names', () => {
  const r = m.parseReceived({
    windowId: 7,
    activeWindowId: 7,
    items: [
      { id: 'a'.repeat(32), url: 'https://read.test/later', title: 'Later', sent: NOW, from: 'Laptop', platform: 'macos-arm64' },
      { id: 'b'.repeat(32), url: 'file:///etc/passwd', title: 'x' },
      { id: '', url: 'https://no-id.test/' },
      null,
    ],
  });
  assert.equal(r.items.length, 1);
  assert.equal(r.items[0].from, 'Laptop');
  assert.equal(m.showsReceived(r), true);
  assert.equal(m.showsReceived({ ...r, activeWindowId: 8 }), false);
  assert.equal(m.showsReceived({ ...r, activeWindowId: 0 }), true); // no active window known: show it
  assert.equal(m.showsReceived({ ...r, items: [] }), false);
  assert.equal(m.platformKind('macos-arm64'), 'mac');
  assert.equal(m.platformKind('windows-x64'), 'windows');
  assert.equal(m.platformKind('android'), 'phone');
  assert.equal(m.platformKind(''), 'other');
  assert.equal(m.hostOf('https://www.Example.org:8080/a?b'), 'example.org');
  assert.equal(m.tabLabel({ title: '  ', url: 'https://x.test/' }), 'x.test');
});

test('send targets: validated', () => {
  const t = m.parseTargets({ signedIn: true, devices: [{ id: 'd1', name: 'Phone', platform: 'android', lastSeen: 5 }, { name: 'no id' }, 7] });
  assert.equal(t.signedIn, true);
  assert.deepEqual(t.devices.map((d) => d.id), ['d1']);
  assert.equal(m.parseTargets({}).signedIn, false);
});

test('the tab menu offers "Send to device…" only with another device, enabled for web pages', () => {
  const t = { id: 1, url: 'https://t1.test/', pinned: false, muted: false, sleeping: false, group: null };
  const labels = (menu) => menu.filter(Boolean).map((e) => e.label);
  assert.ok(!labels(tabMenu(t, [t], 0, null)).includes('Send to device…'));
  const menu = tabMenu(t, [t], 0, null, true);
  const i = labels(menu).indexOf('Send to device…');
  assert.equal(labels(menu)[i - 1], 'Copy link');
  assert.equal(menu.filter(Boolean)[i].disabled, false);
  const local = { ...t, url: 'veyra://settings/' };
  assert.equal(tabMenu(local, [local], 0, null, true).find((e) => e?.action === 'sendToDevice').disabled, true);
  const pinned = { ...t, pinned: true };
  assert.ok(labels(tabMenu(pinned, [pinned], 0, null, true)).includes('Send to device…'));
});

test('the sidebar section: shown only when synced with "Open tabs" on and switched on; folding per device', () => {
  const ok = m.parseList({
    state: 'ok',
    sidebar: true,
    folded: { a: true, old: false, 'bad id': true, b: 'yes', constructor: true },
    devices: [device('a'), device('old', { stale: true, updated: NOW - 40 * 86400_000 }), device('b', { updated: NOW - 120_000 })],
  });
  assert.equal(ok.sidebar, true);
  assert.deepEqual([...ok.folded], [['a', true], ['old', false], ['constructor', true]]);
  assert.equal(m.sidebarDevices(ok).length, 3);
  const [a, b, old] = ok.devices;
  assert.equal(old.id, 'old');
  assert.equal(m.isFoldedIn(ok.folded, a), true);
  assert.equal(m.isFoldedIn(ok.folded, b), false);
  assert.equal(m.isFoldedIn(ok.folded, old), false, 'unfolded by the user although inactive');
  assert.equal(m.isFoldedIn(new Map(), old), true, 'inactive devices are folded by default');
  // An older browser without the field: shown.
  assert.equal(m.parseList({ state: 'ok', devices: [] }).sidebar, true);
  assert.deepEqual(m.sidebarDevices(m.parseList({ state: 'ok', sidebar: false, devices: [device('a')] })), []);
  for (const state of ['signed_out', 'not_synced', 'tabs_off']) {
    assert.deepEqual(m.sidebarDevices(m.parseList({ state, sidebar: true, devices: [device('a')] })), []);
  }
  assert.deepEqual(m.sidebarDevices(null), []);
  // Removed devices are never listed.
  assert.deepEqual(m.sidebarDevices(m.parseList({ state: 'ok', devices: [device('x', { removed: true })] })), []);
});

test('sidebarRows: every window in order, group labels with their first tab, at most N tabs', () => {
  const d = device('mac', {
    windows: [
      {
        tabs: [
          tab('https://p.test/', 'Pinned', { pinned: true }),
          tab('https://g1.test/', 'G1', { group: 'g' }),
          tab('https://g2.test/', 'G2', { group: 'g' }),
          tab('https://u.test/', 'U'),
        ],
        groups: [{ id: 'g', title: 'Research', color: 'blue', collapsed: true }],
      },
      { tabs: [tab('https://w2a.test/', 'W2 A'), tab('https://w2b.test/', 'W2 B')], groups: [] },
    ],
  });
  const all = m.sidebarRows(d, Infinity);
  assert.equal(all.hidden, 0);
  assert.deepEqual(
    all.rows.map((r) => (r.kind === 'group' ? `[${r.group.title} ${r.count}]` : r.tab.title)),
    ['Pinned', '[Research 2]', 'G1', 'G2', 'U', 'W2 A', 'W2 B'],
  );
  assert.equal(new Set(all.rows.map((r) => r.key)).size, all.rows.length, 'row keys are unique across windows');
  assert.equal(all.rows.find((r) => r.kind === 'tab' && r.tab.title === 'G2').group.id, 'g');
  const capped = m.sidebarRows(d, 2);
  assert.deepEqual(
    capped.rows.map((r) => (r.kind === 'group' ? 'group' : r.tab.title)),
    ['Pinned', 'group', 'G1'],
  );
  assert.equal(capped.hidden, 4);
  assert.equal(m.SIDEBAR_TABS, 8);
  // Many tabs: only the cap is built.
  const many = device('big', { windows: [{ tabs: Array.from({ length: 500 }, (_, i) => tab(`https://t${i}.test/`, `T${i}`)), groups: [] }] });
  const r = m.sidebarRows(many, m.SIDEBAR_TABS);
  assert.equal(r.rows.length, 8);
  assert.equal(r.hidden, 492);
});
