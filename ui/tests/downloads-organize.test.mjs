// Covers: DL-008, DL-009, DL-010 (held downloads and antivirus blocks: the held/error fields of model.ts) (Smart Downloads: categories, sections, search; src/pages/downloads/organize.ts and the
// kind fields of src/components/downloads/model.ts), EXT-011 (extension menu model, src/components/extensions/model.ts)
//
// Run with `npm test` (the TypeScript sources are transpiled in memory with the typescript package).
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { test } from 'node:test';
import ts from 'typescript';

const url = (path, replace = {}) => {
  let source = readFileSync(new URL(path, import.meta.url), 'utf8');
  for (const [from, to] of Object.entries(replace)) source = source.replaceAll(from, to);
  const js = ts.transpileModule(source, {
    compilerOptions: { module: ts.ModuleKind.ESNext, target: ts.ScriptTarget.ES2022 },
  }).outputText;
  return `data:text/javascript;base64,${Buffer.from(js).toString('base64')}`;
};
const modelUrl = url('../src/components/downloads/model.ts');
const model = await import(modelUrl);
const textUrl = url('../src/lib/intent/text.ts');
const org = await import(
  url('../src/pages/downloads/organize.ts', {
    "'../../components/downloads/model'": `'${modelUrl}'`,
    "'../../lib/intent/text'": `'${textUrl}'`,
  }),
);
const ext = await import(url('../src/components/extensions/model.ts'));

const DAY = 86_400_000;
const NOW = new Date(2026, 11, 7, 15, 0).getTime(); // A Monday afternoon.
let nextId = 100;
const dl = (fileName, extra = {}) =>
  model.parseDownload({
    id: nextId--,
    url: `https://www.example.com/files/${encodeURIComponent(fileName)}`,
    fileName,
    path: `C:\\Downloads\\${fileName}`,
    state: 'complete',
    danger: 'safe',
    startTime: NOW - 60_000,
    receivedBytes: 10,
    totalBytes: 10,
    kind: 'other',
    ...extra,
  });

test('parseDownload keeps kind, fileKind and mime; unknown kinds become other', () => {
  const d = dl('a.pdf', { kind: 'documents', fileKind: 'images', mime: 'application/pdf' });
  assert.equal(d.kind, 'documents');
  assert.equal(d.fileKind, 'images');
  assert.equal(d.mime, 'application/pdf');
  assert.equal(org.kindOf(d), 'images', 'the file signature wins');
  const odd = dl('b.bin', { kind: 'evil', fileKind: '<script>' });
  assert.equal(odd.kind, 'other');
  assert.equal(odd.fileKind, undefined);
  assert.equal(org.kindOf(odd), 'other');
});

test('merge keeps fileKind (events do not carry it) unless the file changed', () => {
  const listed = dl('c.png', { id: 1, kind: 'images', fileKind: 'images', fileExists: true });
  const event = dl('c.png', { id: 1, kind: 'images' });
  const merged = model.merge([listed], { items: [event], removed: [], privateChanged: false });
  assert.equal(merged[0].fileKind, 'images');
  assert.equal(merged[0].fileExists, true);
  const moved = dl('c.png', { id: 1, kind: 'images', path: 'D:\\other\\c.png' });
  const merged2 = model.merge([listed], { items: [moved], removed: [], privateChanged: false });
  assert.equal(merged2[0].fileKind, undefined);
  const same = dl('d.txt', { id: 2 });
  assert.equal(model.merge([], { items: [same], removed: [], privateChanged: false })[0], same, 'unchanged objects pass through');
});

test('categories: labels for all eight, counts and filter', () => {
  assert.deepEqual(org.KINDS, ['documents', 'images', 'video', 'audio', 'archives', 'apps', 'code', 'other']);
  assert.equal(org.KIND_LABEL.apps, 'Apps & installers');
  assert.equal(org.KIND_LABEL.code, 'Code & data');
  const items = [dl('a.pdf', { kind: 'documents' }), dl('b.docx', { kind: 'documents' }), dl('c.mp4', { kind: 'video' }), dl('x', { kind: 'other', fileKind: 'archives' })];
  const c = org.countKinds(items);
  assert.equal(c.all, 4);
  assert.equal(c.documents, 2);
  assert.equal(c.video, 1);
  assert.equal(c.archives, 1);
  assert.equal(c.other, 0);
  assert.deepEqual(org.ofKind(items, 'documents').map((d) => d.fileName), ['a.pdf', 'b.docx']);
  assert.equal(org.ofKind(items, 'all'), items);
});

test('date sections: Today, Yesterday, This week, Earlier', () => {
  const at = (h) => NOW - h * 3_600_000;
  const items = [
    dl('today.txt', { startTime: at(1) }),
    dl('yesterday.txt', { startTime: at(20) }),
    dl('three-days.txt', { startTime: NOW - 3 * DAY }),
    dl('six-days.txt', { startTime: NOW - 6 * DAY }),
    dl('old.txt', { startTime: NOW - 9 * DAY }),
  ];
  const s = org.byDate(items, NOW);
  assert.deepEqual(s.map((x) => x.label), ['Today', 'Yesterday', 'This week', 'Earlier']);
  assert.deepEqual(s.map((x) => x.items.map((d) => d.fileName)), [['today.txt'], ['yesterday.txt'], ['three-days.txt', 'six-days.txt'], ['old.txt']]);
  assert.deepEqual(org.byDate([dl('x', { startTime: NOW - 30 * DAY })], NOW).map((x) => x.label), ['Earlier']);
  assert.deepEqual(org.byDate([], NOW), []);
});

test('group by site: newest site first, www. dropped, no-website files last', () => {
  const items = [
    dl('a', { url: 'https://www.github.com/x' }),
    dl('b', { url: 'blob:https://x/1' }),
    dl('c', { url: 'https://cdn.example.org/c' }),
    dl('d', { url: 'https://github.com/y' }),
  ];
  const s = org.bySite(items);
  assert.deepEqual(s.map((x) => x.label), ['github.com', 'cdn.example.org', 'Other sources']);
  assert.deepEqual(s[0].items.map((d) => d.fileName), ['a', 'd']);
});

test('search: name, site, address, type, extension, category (English and Arabic)', () => {
  const items = [
    dl('Quarterly Report.pdf', { kind: 'documents', mime: 'application/pdf', url: 'https://reports.acme.test/q3' }),
    dl('holiday.JPG', { kind: 'images', url: 'https://photos.example.net/1' }),
    dl('setup-tool.exe', { kind: 'apps', url: 'https://downloads.vendor.test/setup' }),
    dl('التقرير السنوي.docx', { kind: 'documents', url: 'https://gov.example.sa/doc' }),
    dl('أغنية.mp3', { kind: 'audio' }),
    dl('data.csv', { kind: 'code', mime: 'text/csv' }),
  ];
  const names = (q) => org.search(items, q).map((d) => d.fileName);
  assert.equal(org.search(items, '  '), items);
  assert.deepEqual(names('report'), ['Quarterly Report.pdf']);
  assert.deepEqual(names('REPORT q3'), ['Quarterly Report.pdf'], 'all words, any field');
  assert.deepEqual(names('acme'), ['Quarterly Report.pdf'], 'site');
  assert.deepEqual(names('jpg'), ['holiday.JPG'], 'extension, any case');
  assert.deepEqual(names('pdf'), ['Quarterly Report.pdf'], 'a file type finds that type only, not every document');
  assert.deepEqual(names('image'), ['holiday.JPG'], 'images only (no "disk image" archives)');
  assert.deepEqual(names('photo'), ['holiday.JPG'], 'category synonym');
  assert.deepEqual(names('installer'), ['setup-tool.exe']);
  assert.deepEqual(names('apps'), ['setup-tool.exe'], 'category label');
  assert.deepEqual(names('text/csv'), ['data.csv'], 'MIME type');
  assert.deepEqual(names('تقرير'), ['التقرير السنوي.docx'], 'Arabic name');
  assert.deepEqual(names('التقرير'), ['التقرير السنوي.docx'], 'Arabic with the article');
  assert.deepEqual(names('اغنية'), ['أغنية.mp3'], 'alef and teh marbuta folded');
  assert.deepEqual(names('موسيقى'), ['أغنية.mp3'], 'Arabic category word');
  assert.deepEqual(names('صور'), ['holiday.JPG'], 'Arabic: images');
  assert.deepEqual(names('مستندات'), ['Quarterly Report.pdf', 'التقرير السنوي.docx'], 'Arabic: documents');
  assert.deepEqual(names('nothing-like-this'), []);
});

test('fold: accents, Arabic diacritics, tatweel and digits', () => {
  assert.equal(org.fold('Résumé'), 'resume');
  assert.equal(org.fold('مُسْتَنَد'), 'مستند');
  assert.equal(org.fold('كتـــاب'), 'كتاب');
  assert.equal(org.fold('ملف ٢٠٢٦'), 'ملف 2026');
  assert.equal(org.fold('إآأٱ'), 'اااا');
});

test('extension menu: site access reply parsing and choices', () => {
  assert.equal(ext.parseSiteAccess(null), null);
  assert.equal(ext.parseSiteAccess({ access: 'weird' }), null);
  const s = ext.parseSiteAccess({ access: 'click', host: 'example.com', canSite: true, onSite: true, canRemove: true });
  assert.deepEqual(ext.siteChoices(s), { rows: ['click', 'site', 'all'], checked: 'site' });
  assert.deepEqual(ext.siteChoices(ext.parseSiteAccess({ access: 'all', host: 'example.com', canSite: true, onSite: true })), {
    rows: ['click', 'site', 'all'],
    checked: 'all',
  });
  // Not asking for this site, or no website: no "On <host>" row.
  assert.deepEqual(ext.siteChoices(ext.parseSiteAccess({ access: 'specific', host: 'other.org', canSite: false })), {
    rows: ['click', 'all'],
    checked: 'click',
  });
  assert.deepEqual(ext.siteChoices(ext.parseSiteAccess({ access: 'click', host: '', canSite: true, onSite: true })).rows, ['click', 'all']);
  assert.equal(ext.siteChoices(ext.parseSiteAccess({ access: 'none', host: 'a.b' })), null);
  assert.equal(ext.parseSiteAccess({ access: 'click', canRemove: false }).canRemove, false);
  assert.equal(ext.parseSiteAccess({ access: 'click' }).canRemove, true);
  assert.equal(ext.choiceLabel('site', 'example.com'), 'On example.com');
  assert.equal(ext.choiceLabel('click', ''), 'When you click it');
});

test('DL-010: held downloads and antivirus blocks', () => {
  const base = { id: 1, url: 'http://example.com/setup.exe', fileName: 'setup.exe', state: 'in_progress', danger: 'dangerous' };
  const held = model.parseDownload({ ...base, held: 'insecure' });
  assert.equal(held.held, 'insecure');
  assert.equal(model.statusText(held), 'Waiting for you: keep or discard?');
  assert.match(model.heldMessage(held), /unsecured connection \(http\)/);
  // A reason this UI does not know still shows as held; a missing or wrong-typed one is not held.
  assert.equal(model.parseDownload({ ...base, held: 'future-reason' }).held, 'risky');
  assert.equal(model.parseDownload({ ...base, held: 7 }).held, '');
  assert.equal(model.parseDownload(base).held, '');
  for (const reason of ['shell-file', 'disguised', 'data-url', 'foreign-blob', 'no-gesture']) {
    assert.ok(model.heldMessage(model.parseDownload({ ...base, held: reason })).includes('setup.exe'), reason);
  }
  const virus = model.parseDownload({ ...base, state: 'interrupted', error: 'virus' });
  assert.ok(model.isBlocked(virus));
  assert.equal(model.statusText(virus), 'Failed · Blocked: your antivirus found a threat and removed it');
  assert.ok(!model.isBlocked(model.parseDownload({ ...base, state: 'interrupted', error: 'network' })));
  const removed = model.parseDownload({ ...base, state: 'interrupted', error: 'removed' });
  assert.ok(model.isBlocked(removed));
  assert.match(model.statusText(removed), /antivirus/);
  assert.ok(!model.isBlocked(model.parseDownload({ ...base, state: 'complete', error: 'virus' })));
});
