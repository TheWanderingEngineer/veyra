// Covers: RL-001 (the sidebar reading list: reply validation, unread / read sections, newest first, search; "Add to
// reading list" in the tab menu; the reader chip's tab states), RL-002 (the Settings → Sync type), PG-006 (the reader
// view: replies, settings, themes, reading time, text direction and Arabic script, progress, the article allowlist,
// link dispositions, the reader page's CSP) and the vendored Readability (pinned, unmodified).
//
// Run with `npm test` (the TypeScript source is transpiled in memory with the typescript package).
import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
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

const list = await load('../src/components/readinglist/model.ts');
const reader = await load('../src/pages/reader/model.ts');
const { tabMenu } = await load('../src/components/tabMenuModel.ts');

const ID = (n) => n.toString(16).padStart(32, '0');
const item = (n, more = {}) => ({
  id: ID(n),
  url: `https://example.com/${n}`,
  title: `Article ${n}`,
  site: 'Example',
  excerpt: '',
  minutes: 4,
  lang: 'en',
  dir: '',
  read: false,
  permille: 0,
  addedMs: 1000 + n,
  readMs: 0,
  offline: true,
  ...more,
});

test('readinglist.list replies are validated; bad items are dropped', () => {
  const items = list.parseList({
    items: [
      item(1),
      item(2, { id: 'nothex' }),
      item(3, { url: 'javascript:alert(1)' }),
      item(4, { url: 'veyra://settings/' }),
      item(5, { permille: 5000, minutes: -3, dir: 'sideways', title: 'x'.repeat(2000) }),
      null,
    ],
  });
  assert.deepEqual(
    items.map((i) => i.id),
    [ID(1), ID(5)],
  );
  assert.equal(items[1].permille, 1000);
  assert.equal(items[1].minutes, 0);
  assert.equal(items[1].dir, '');
  assert.equal(items[1].title.length, 512);
  assert.throws(() => list.parseList({}));
  assert.throws(() => list.parseList(null));
});

test('sections: unread newest first, read by when they were finished; search matches every word', () => {
  const items = [
    item(1),
    item(2, { read: true, readMs: 50 }),
    item(3),
    item(4, { read: true, readMs: 90, title: 'Slow reading guide', site: 'Journal' }),
    item(5, { title: 'Fast cars' }),
  ];
  const all = list.sections(items, '');
  assert.deepEqual(
    all.unread.map((i) => i.id),
    [ID(5), ID(3), ID(1)],
  );
  assert.deepEqual(
    all.read.map((i) => i.id),
    [ID(4), ID(2)],
  );
  const q = list.sections(items, '  slow  JOURNAL ');
  assert.deepEqual(q.unread, []);
  assert.deepEqual(
    q.read.map((i) => i.id),
    [ID(4)],
  );
  assert.equal(list.sections(items, 'example.com/3').unread[0].id, ID(3));
});

test('item labels: title or address, site · minutes · progress', () => {
  assert.equal(list.itemTitle(item(1, { title: '  ' })), 'example.com/1');
  assert.equal(list.itemMeta(item(1)), 'Example · 4 min');
  assert.equal(list.itemMeta(item(1, { permille: 420 })), 'Example · 4 min · 42% read');
  assert.equal(list.itemMeta(item(1, { permille: 420, read: true })), 'Example · 4 min');
  assert.equal(list.itemMeta(item(1, { site: '', minutes: 0, url: 'https://www.news.example/a' })), 'news.example');
  const now = Date.UTC(2026, 11, 6, 12);
  assert.equal(list.ago(now - 30_000, now), 'just now');
  assert.equal(list.ago(now - 5 * 60_000, now), '5 min ago');
  assert.equal(list.ago(now - 3 * 3600_000, now), '3 h ago');
  assert.equal(list.ago(now - 30 * 3600_000, now), 'yesterday');
  assert.equal(list.ago(now - 4 * 86400_000, now), '4 days ago');
  assert.equal(list.ago(0, now), '');
  assert.equal(list.dispositionOf({ button: 1 }), 'background');
  assert.equal(list.dispositionOf({ ctrlKey: true }), 'background');
  assert.equal(list.dispositionOf({ button: 0 }), 'tab');
});

test('readinglist.tab states are validated', () => {
  assert.deepEqual(list.parseTabState({ tabId: 7, windowId: 2, reader: false, readerable: true, minutes: 6, canSave: true, saved: false }), {
    tabId: 7,
    windowId: 2,
    reader: false,
    readerable: true,
    minutes: 6,
    canSave: true,
    saved: false,
  });
  assert.equal(list.parseTabState({ tabId: 'x' }), null);
  assert.equal(list.parseTabState({ tabId: 1.5 }), null);
  assert.equal(list.parseTabState({ tabId: 3, readerable: 'yes' }).readerable, false);
});

test('tab menu: "Add to reading list" after "Copy link" outside private windows, disabled for non-web pages', () => {
  const t = { id: 2, url: 'https://example.com/', pinned: false, muted: false, sleeping: false, group: null };
  const tabs = [t, { ...t, id: 3 }];
  const without = tabMenu(t, tabs, 0, null, false).filter(Boolean).map((e) => e.action);
  assert.ok(!without.includes('readingList'));
  const menu = tabMenu(t, tabs, 0, null, true, true).filter(Boolean);
  const actions = menu.map((e) => e.action);
  assert.equal(actions[actions.indexOf('sendToDevice') + 1], 'readingList');
  assert.equal(menu.find((e) => e.action === 'readingList').label, 'Add to reading list');
  const pinned = tabMenu({ ...t, pinned: true }, tabs, 0, null, false, true).filter(Boolean).map((e) => e.action);
  assert.equal(pinned[pinned.indexOf('copyLink') + 1], 'readingList');
  const local = tabMenu({ ...t, url: 'veyra://settings/' }, tabs, 0, null, false, true).filter(Boolean);
  assert.equal(local.find((e) => e.action === 'readingList').disabled, true);
});

test('Settings → Sync lists the reading list type', () => {
  const src = readFileSync(new URL('../src/pages/settings/syncApi.ts', import.meta.url), 'utf8');
  assert.match(src, /\{ id: 'readinglist', label: 'Reading list' \}/);
});

// ------------------------------------------------------------------ reader view

test('readinglist.article replies are validated', () => {
  const ok = reader.parseArticle({
    url: 'https://example.com/a',
    html: '<p>x</p>',
    title: 'T',
    site: 'S',
    lang: 'ar-EG',
    dir: 'RTL',
    private: false,
    offline: true,
    saved: true,
    savedMs: 5,
    item: { id: ID(9), read: true, permille: 1400, minutes: 7, title: 'T' },
  });
  assert.equal(ok.dir, 'rtl');
  assert.equal(ok.lang, 'ar-EG');
  assert.equal(ok.item.permille, 1000);
  assert.equal(ok.item.read, true);
  assert.equal(reader.parseArticle({ url: 'https://e.com/', html: '', lang: 'x"><script>', item: { id: 'bad' } }).lang, '');
  assert.equal(reader.parseArticle({ url: 'https://e.com/', html: '' }).item, null);
  assert.throws(() => reader.parseArticle({ url: 'file:///c:/x', html: '' }));
  assert.throws(() => reader.parseArticle({ url: 'https://e.com/' }));
});

test('reader settings: defaults, limits, unknown values ignored; theme cycling and System', () => {
  assert.deepEqual(reader.parsePrefs(null), reader.DEFAULT_PREFS);
  const p = reader.parsePrefs({ theme: 'sepia', font: 'sans', size: 99, width: -4, spacing: 1.6, align: 'center' });
  assert.deepEqual(p, { theme: 'sepia', font: 'sans', size: reader.MAX_SIZE, width: 0, spacing: 2, align: 'start' });
  assert.equal(reader.parsePrefs({ theme: 'neon' }).theme, 'system');
  assert.deepEqual(
    ['system', 'light', 'sepia', 'dark'].map(reader.nextTheme),
    ['light', 'sepia', 'dark', 'system'],
  );
  assert.equal(reader.effectiveTheme('system', true), 'dark');
  assert.equal(reader.effectiveTheme('system', false), 'light');
  assert.equal(reader.effectiveTheme('sepia', true), 'sepia');
  assert.equal(reader.WIDTHS.length, 3);
  assert.equal(reader.LEADINGS.length, 3);
});

test('reading time matches the browser (Firefox speeds; Arabic, Persian, Urdu read at 612 cpm)', () => {
  assert.equal(reader.estimateMinutes(0, 'en'), 1);
  assert.equal(reader.estimateMinutes(9870, 'en'), 10);
  assert.equal(reader.estimateMinutes(9870, 'en-GB'), 10);
  assert.equal(reader.estimateMinutes(6120, 'ar'), 10);
  assert.equal(reader.estimateMinutes(6120, 'fa_IR'), 10);
  assert.equal(reader.estimateMinutes(9870, 'xx'), 10);
  assert.equal(reader.estimateMinutes(2550, 'zh'), 10);
  // The C++ table (page_snapshot.cc) has the same speeds.
  const cc = readFileSync(new URL('../../app/features/readinglist/core/page_snapshot.cc', import.meta.url), 'utf8');
  for (const [lang, cpm] of [['ar', 612], ['en', 987], ['de', 920], ['fa', 612], ['zh', 255]]) {
    assert.match(cc, new RegExp(`\\{"${lang}", ${cpm}\\}`));
    assert.equal(reader.estimateMinutes(cpm * 3, lang), 3);
  }
});

test('text direction and Arabic script', () => {
  const ar = 'القراءة البطيئة فن هادئ، تمنح الجملة وقتها وتترك للفكرة أن تستقر قبل الانتقال إلى ما بعدها.';
  assert.equal(reader.detectDir(ar), 'rtl');
  assert.equal(reader.detectDir('Plain English text with a word في العربية.'), 'ltr');
  assert.equal(reader.detectDir('שלום עולם, זהו טקסט בעברית'), 'rtl');
  assert.equal(reader.detectDir('12345 !!!'), 'ltr');
  assert.equal(reader.isArabicScript(ar, ''), true);
  assert.equal(reader.isArabicScript('English', 'ar'), true);
  assert.equal(reader.isArabicScript('English', 'fa-IR'), true);
  assert.equal(reader.isArabicScript('שלום עולם, זהו טקסט בעברית', 'he'), false);
});

test('progress: permille of the scrollable height; resume and read thresholds', () => {
  assert.equal(reader.progressOf(0, 5000, 1000), 0);
  assert.equal(reader.progressOf(2000, 5000, 1000), 500);
  assert.equal(reader.progressOf(4000, 5000, 1000), 1000);
  assert.equal(reader.progressOf(9999, 5000, 1000), 1000);
  assert.equal(reader.progressOf(0, 900, 1000), 1000);
  assert.equal(reader.resumes(10), false);
  assert.equal(reader.resumes(400), true);
  assert.equal(reader.resumes(reader.READ_AT), false);
});

test('article allowlist: elements kept, unwrapped or dropped', () => {
  for (const t of ['p', 'h2', 'a', 'img', 'pre', 'code', 'blockquote', 'table', 'figure', 'figcaption', 'ul', 'li']) {
    assert.equal(reader.tagRule(t), 'keep', t);
  }
  for (const t of ['script', 'STYLE', 'iframe', 'object', 'embed', 'form', 'input', 'svg', 'math', 'video', 'audio', 'link', 'meta', 'base', 'template', 'noscript', 'button']) {
    assert.equal(reader.tagRule(t), 'drop', t);
  }
  for (const t of ['custom-element', 'picture', 'x-foo', 'center2']) assert.equal(reader.tagRule(t), 'unwrap', t);
});

test('article allowlist: attributes and URLs', () => {
  const a = reader.attrValue;
  assert.equal(a('a', 'href', 'https://example.com/x'), 'https://example.com/x');
  assert.equal(a('a', 'href', 'javascript:alert(1)'), null);
  assert.equal(a('a', 'href', 'veyra://settings/'), null);
  assert.equal(a('a', 'href', 'data:text/html,hi'), null);
  assert.equal(a('a', 'onclick', 'x()'), null);
  assert.equal(a('p', 'style', 'color:red'), null);
  assert.equal(a('p', 'class', 'x'), null);
  assert.equal(a('p', 'id', 'x'), null);
  assert.equal(a('div', 'dir', 'RTL'), 'rtl');
  assert.equal(a('div', 'dir', 'auto'), null);
  assert.equal(a('p', 'lang', 'ar'), 'ar');
  assert.equal(a('p', 'lang', 'a b'), null);
  assert.equal(a('img', 'src', 'https://cdn.example/i.jpg'), 'https://cdn.example/i.jpg');
  assert.equal(a('img', 'src', 'http://cdn.example/i.jpg'), null);
  assert.equal(a('img', 'src', 'data:image/png;base64,iVBORw0KGgo='), 'data:image/png;base64,iVBORw0KGgo=');
  assert.equal(a('img', 'src', 'data:image/svg+xml;base64,PHN2Zz4='), null);
  assert.equal(a('img', 'width', '640'), '640');
  assert.equal(a('img', 'width', '100%'), null);
  assert.equal(a('img', 'srcset', 'x 1x'), null);
  assert.equal(a('td', 'colspan', '2'), '2');
  assert.equal(a('ol', 'type', 'a'), 'a');
  assert.equal(a('ol', 'type', 'disc'), null);
  assert.equal(reader.bestFromSrcset('https://e.com/a.jpg 320w, https://e.com/b.jpg 1024w, https://e.com/c.jpg 640w'), 'https://e.com/b.jpg');
  assert.equal(reader.bestFromSrcset('http://e.com/a.jpg 2x'), null);
  assert.equal(reader.bestFromSrcset(''), null);
  // Relative candidates resolve against the page address (still https only).
  assert.equal(reader.bestFromSrcset('/img/a.jpg 1x, /img/b.jpg 2x', 'https://e.com/post/1'), 'https://e.com/img/b.jpg');
  assert.equal(reader.bestFromSrcset('/img/a.jpg 1x', 'http://e.com/post'), null);
});

test('titles lose the site name sites append or prepend', () => {
  assert.equal(reader.stripSiteName('The story | Example News', 'Example News', 'https://n.example/a'), 'The story');
  assert.equal(reader.stripSiteName('example news — The story', 'Example News', 'https://n.example/a'), 'The story');
  assert.equal(reader.stripSiteName('فن الفنجان | مجلة الاختبار', 'مجلة الاختبار', 'https://n.example/a'), 'فن الفنجان');
  assert.equal(reader.stripSiteName('The story - e.com', '', 'https://www.e.com/a'), 'The story');
  assert.equal(reader.stripSiteName('Part one | Part two', 'Example News', 'https://n.example/a'), 'Part one | Part two');
  assert.equal(reader.stripSiteName('Example News', 'Example News', 'https://n.example/a'), 'Example News');
});

test('links open here, in the background (Ctrl/Cmd/middle), a tab (Ctrl+Shift) or a window (Shift)', () => {
  const e = (more) => ({ button: 0, ctrlKey: false, metaKey: false, shiftKey: false, ...more });
  assert.equal(reader.linkDisposition(e({})), 'current');
  assert.equal(reader.linkDisposition(e({ button: 1 })), 'background');
  assert.equal(reader.linkDisposition(e({ ctrlKey: true })), 'background');
  assert.equal(reader.linkDisposition(e({ metaKey: true, shiftKey: true })), 'tab');
  assert.equal(reader.linkDisposition(e({ shiftKey: true })), 'window');
  assert.equal(reader.minutesLabel(0), '1 min read');
  assert.equal(reader.siteOf('https://www.example.com/a'), 'example.com');
});

test('the reader page allows https images and nothing else remote; the browser sends the same policy', async () => {
  const src = readFileSync(new URL('../vite.config.ts', import.meta.url), 'utf8');
  const csp = src.slice(src.indexOf('export const CSP'), src.indexOf('/** Size budgets'));
  const js = ts.transpileModule(csp, { compilerOptions: { module: ts.ModuleKind.ESNext, target: ts.ScriptTarget.ES2022 } }).outputText;
  const { cspFor } = await import(`data:text/javascript;base64,${Buffer.from(js).toString('base64')}`);
  const policy = cspFor('reader');
  assert.match(policy, /img-src 'self' data: https:;/);
  assert.match(policy, /script-src 'self';/);
  assert.match(policy, /style-src 'self';/);
  assert.match(policy, /connect-src 'none'/);
  assert.doesNotMatch(cspFor('history'), /https:/);
  const cc = readFileSync(new URL('../../app/core/ui_scheme.cc', import.meta.url), 'utf8');
  assert.match(cc, /kReaderCsp\[\] =\s*"default-src 'self'; script-src 'self'; style-src 'self'; "\s*"img-src 'self' data: https:; connect-src 'none'; "/);
});

test('Readability is the pinned 0.6.0 release, unmodified but for its ES export', () => {
  const js = readFileSync(new URL('../src/vendor/readability/Readability.js', import.meta.url));
  const tail = Buffer.from('\nexport default Readability;\n');
  assert.ok(js.subarray(js.length - tail.length).equals(tail));
  const original = js.subarray(0, js.length - tail.length);
  assert.equal(createHash('sha256').update(original).digest('hex'), '34dcab3d0832d0019f02990eed6b6124e029e8c32b9f0c6f2550544ff8dff174');
});
