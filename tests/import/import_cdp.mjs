// Import from another browser (IMP-001..003) end to end, for tests/import/import_e2e.ps1 and import_e2e_mac.sh:
//   node import_cdp.mjs <port> <win|mac> <rootsDir> <sqlite3 path or ""> [shotsDir]
// Writes FIXTURE browser profiles under <rootsDir> (laid out like %LOCALAPPDATA% / ~/Library/Application Support;
// Veyra runs with --veyra-import-roots-test=<rootsDir>, so it never looks at the computer's real browsers), then
// drives Settings → Import over the test-only CDP port:
//   - detection: Chrome (two profiles, in Local State order), Edge; Brave without data and the Guest profile are not
//     offered;
//   - the panel lists them; Import (folder mode) brings bookmarks (unicode titles, a nested folder; javascript: and
//     chrome:// skipped), history (copied database, read while "Chrome" holds a WAL) and the user's own search engine;
//     the report says so in words;
//   - a second import adds nothing (duplicates counted); Undo puts the imported bookmarks in Recently deleted;
//   - merge mode puts Edge's bar items into the Bookmarks bar; history keeps one visit per (page, time);
//   - "Show me how" for passwords leads to the passwords CSV import.
// The History / Web Data fixtures need SQLite: node:sqlite (Node 22.5+) or a sqlite3 command line tool; without
// both, the history and engine checks are skipped (INFO). Prints "PASS|FAIL <what>"; exits 1 on any failure.
import { execFileSync } from 'node:child_process';
import { mkdirSync, rmSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';

const [port, platform, roots, sqliteCli = '', shotsDir] = process.argv.slice(2);
const mac = platform === 'mac';
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const check = (ok, what, detail = '') => {
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}${detail ? ` (${detail})` : ''}`);
  if (!ok) failed++;
  return ok;
};
const info = (what) => console.log(`INFO  ${what}`);

// ---------------------------------------------------------------- fixtures
const userData = (vendor, product) => (mac ? join(roots, vendor, product) : join(roots, vendor, product, 'User Data'));
const chrome = mac ? userData('Google', 'Chrome') : userData('Google', 'Chrome');
const edge = mac ? join(roots, 'Microsoft Edge') : userData('Microsoft', 'Edge');
const brave = userData('BraveSoftware', 'Brave-Browser');
const chromeTime = (ms) => String((BigInt(ms) + 11644473600000n) * 1000n);
const now = Date.now();
const bm = (name, url, ms = now - 86400000) => ({ type: 'url', name, url, date_added: chromeTime(ms), id: '0', guid: 'x' });
const folder = (name, children) => ({ type: 'folder', name, children, date_added: chromeTime(now), id: '0', guid: 'y' });
const bookmarksFile = (bar, other, synced = []) =>
  JSON.stringify({ checksum: '0', roots: { bookmark_bar: folder('Bookmarks bar', bar), other: folder('Other bookmarks', other), synced: folder('Mobile bookmarks', synced) }, version: 1 }, null, 1);

rmSync(roots, { recursive: true, force: true });
for (const dir of [join(chrome, 'Default'), join(chrome, 'Profile 1'), join(chrome, 'Guest Profile'), join(edge, 'Default'), join(brave, 'Default')]) {
  mkdirSync(dir, { recursive: true });
}
writeFileSync(
  join(chrome, 'Local State'),
  JSON.stringify({ profile: { info_cache: { 'Profile 1': { name: 'Work' }, Default: { name: 'Person 1' } }, profiles_order: ['Default', 'Profile 1'] } }),
);
writeFileSync(
  join(chrome, 'Default', 'Bookmarks'),
  bookmarksFile(
    [bm('Veyra fixture one', 'https://one.example/'), bm('Café ☕ – 日本語', 'https://two.example/a?b=1'), folder('News', [bm('Daily', 'https://news.example/'), folder('Deep', [bm('Deep link', 'https://deep.example/')])])],
    [bm('Other one', 'https://other.example/'), bm('Bookmarklet', 'javascript:alert(1)'), bm('Settings', 'chrome://settings/')],
    [bm('Phone', 'https://phone.example/')],
  ),
);
writeFileSync(join(chrome, 'Profile 1', 'Bookmarks'), bookmarksFile([bm('Work wiki', 'https://wiki.work.example/')], []));
writeFileSync(join(chrome, 'Guest Profile', 'Bookmarks'), bookmarksFile([bm('Guest', 'https://guest.example/')], []));
writeFileSync(join(edge, 'Default', 'Bookmarks'), bookmarksFile([bm('Edge bar link', 'https://edgebar.example/'), bm('Veyra fixture one', 'https://one.example/')], [bm('Edge other', 'https://edgeother.example/')]));
// Brave: a profile folder with nothing in it (not offered).

// History and Web Data (SQLite).
const historySql = `PRAGMA journal_mode=WAL;
CREATE TABLE urls(id INTEGER PRIMARY KEY AUTOINCREMENT, url LONGVARCHAR, title LONGVARCHAR, visit_count INTEGER DEFAULT 0 NOT NULL,
  typed_count INTEGER DEFAULT 0 NOT NULL, last_visit_time INTEGER NOT NULL DEFAULT 0, hidden INTEGER DEFAULT 0 NOT NULL);
CREATE TABLE visits(id INTEGER PRIMARY KEY AUTOINCREMENT, url INTEGER NOT NULL, visit_time INTEGER NOT NULL, from_visit INTEGER,
  transition INTEGER DEFAULT 0 NOT NULL);
INSERT INTO urls(id, url, title) VALUES (1, 'https://hist-one.example/', 'History one'), (2, 'https://hist-two.example/page', 'Zweite Seite – ü'),
  (3, 'chrome://newtab/', 'New Tab'), (4, 'https://hist-old.example/', 'Too old');
INSERT INTO visits(url, visit_time, transition) VALUES (1, ${chromeTime(now - 3600000)}, 805306369), (1, ${chromeTime(now - 7200000)}, 805306368),
  (2, ${chromeTime(now - 86400000)}, 805306368), (3, ${chromeTime(now - 60000)}, 805306374), (4, ${chromeTime(now - 400 * 86400000)}, 805306368);`;
const webDataSql = `CREATE TABLE keywords(id INTEGER PRIMARY KEY, short_name VARCHAR NOT NULL, keyword VARCHAR NOT NULL, url VARCHAR NOT NULL,
  prepopulate_id INTEGER DEFAULT 0, safe_for_autoreplace INTEGER);
INSERT INTO keywords VALUES (1, 'Google', 'google.com', '{google:baseURL}search?q={searchTerms}', 1, 1);
INSERT INTO keywords VALUES (2, 'Fixture wiki', 'fw', 'https://wiki.example/w/index.php?search={searchTerms}&ie={inputEncoding}', 0, 0);`;
let sqlite = null;
try {
  const { DatabaseSync } = await import('node:sqlite');
  sqlite = (file, sql) => {
    const db = new DatabaseSync(file);
    db.exec(sql);
    return db; // Left open: the WAL stays, like a running browser's.
  };
} catch {
  if (sqliteCli) sqlite = (file, sql) => execFileSync(sqliteCli, [file], { input: sql });
}
const haveSql = !!sqlite;
const keep = [];
if (haveSql) {
  keep.push(sqlite(join(chrome, 'Default', 'History'), historySql));
  keep.push(sqlite(join(chrome, 'Default', 'Web Data'), webDataSql));
  keep.push(sqlite(join(edge, 'Default', 'History'), historySql));
} else {
  info('no SQLite (node:sqlite or a sqlite3 tool): history and search engine checks skipped');
}

// ---------------------------------------------------------------- CDP
async function targets() {
  try {
    return await (await fetch(`http://127.0.0.1:${port}/json/list`)).json();
  } catch {
    return [];
  }
}
async function connect(target) {
  const ws = new WebSocket(target.webSocketDebuggerUrl);
  await new Promise((res, rej) => ((ws.onopen = res), (ws.onerror = rej)));
  let seq = 0;
  const pending = new Map();
  ws.onmessage = (m) => {
    const msg = JSON.parse(m.data);
    if (msg.id && pending.has(msg.id)) {
      const p = pending.get(msg.id);
      pending.delete(msg.id);
      msg.error ? p.rej(new Error(JSON.stringify(msg.error))) : p.res(msg.result);
    }
  };
  const send = (method, params = {}) =>
    new Promise((res, rej) => {
      const id = ++seq;
      pending.set(id, { res, rej });
      ws.send(JSON.stringify({ id, method, params }));
    });
  const js = async (expression) => {
    const r = await send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true });
    if (r.exceptionDetails) throw new Error(JSON.stringify(r.exceptionDetails).slice(0, 300));
    return r.result.value;
  };
  return { send, js, close: () => ws.close() };
}
const until = async (fn, ms = 8000, step = 60) => {
  for (let waited = 0; waited < ms; waited += step) {
    try {
      const v = await fn();
      if (v) return v;
    } catch {
      /* Not yet. */
    }
    await sleep(step);
  }
  return false;
};
const queryJs = (cmd, args) => `new Promise((res) => window.cefQuery({ request: JSON.stringify({ v: 1, cmd: ${JSON.stringify(cmd)}, args: ${JSON.stringify(args)} }),
    persistent: false, onSuccess: (r) => { try { res(JSON.parse(r)); } catch { res(r); } }, onFailure: (c, m) => res({ error: c, message: m }) }))`;

const sbT = await until(async () => (await targets()).find((x) => x.type === 'page' && x.url.startsWith('veyra://ui/')), 45000, 300);
const stT = await until(async () => (await targets()).find((x) => x.type === 'page' && x.url.startsWith('veyra://settings/')), 45000, 300);
if (!sbT || !stT) {
  console.log('FAIL  sidebar / settings targets');
  process.exit(1);
}
const sb = await connect(sbT);
const page = await connect(stT);
const sbCall = (cmd, args = {}) => sb.js(queryJs(cmd, args));
const call = (cmd, args = {}) => page.js(queryJs(cmd, args));
await until(async () => typeof (await sbCall('settings.getTheme')) === 'object', 15000, 200);
// The settings page opened before the fixtures were written: load it again so the panel sees them.
await page.send('Page.reload', {});
await sleep(500);
await until(async () => typeof (await call('settings.getTheme')) === 'object', 15000, 200);

// ---- Detection.
const det = await call('import.detect');
const ids = (det.profiles ?? []).map((p) => p.id);
check(JSON.stringify(ids) === JSON.stringify(['chrome/Default', 'chrome/Profile 1', 'edge/Default']), 'Chrome (2 profiles, in order) and Edge found; Brave without data and Guest not', JSON.stringify(ids));
const cd = det.profiles?.[0];
check(cd?.name === 'Person 1' && cd.bookmarks && (!haveSql || (cd.history && cd.engines)), 'the profile says what it has', JSON.stringify(cd));
check((await sbCall('import.detect')).error === 403, 'the sidebar cannot run imports (settings and welcome pages only)');

// ---- The panel.
const labels = await until(async () => {
  const l = await page.js("[...document.querySelectorAll('#import-browsers .src .name')].map((e) => e.textContent.trim())");
  return l.length ? l : false;
}, 10000);
check(JSON.stringify(labels) === JSON.stringify(['Chrome · Person 1', 'Chrome · Work', 'Edge']), 'Settings → Import lists them', JSON.stringify(labels));
if (shotsDir) {
  mkdirSync(shotsDir, { recursive: true });
  writeFileSync(join(shotsDir, `import_${platform}.png`), Buffer.from((await page.send('Page.captureScreenshot', { format: 'png' })).data, 'base64'));
}

// ---- Import through the panel (Chrome / Person 1, folder mode).
const t0 = Date.now();
await page.js("[...document.querySelectorAll('#import-browsers button')].find((b) => b.textContent.trim() === 'Import').click()");
const report = await until(async () => {
  const t = await page.js("[...document.querySelectorAll('#import-browsers .result p')].map((p) => p.textContent.trim())");
  return t.length ? t : false;
}, 20000);
info(`import took ${Date.now() - t0} ms: ${JSON.stringify(report)}`);
const wantAdded = haveSql ? 'Imported 6 bookmarks, 3 history entries and 1 search engine.' : 'Imported 6 bookmarks.';
check(report?.[0] === wantAdded, 'the report says what was imported', report?.[0]);
check(!!report?.[1] && report[1].includes('unsupported item'), 'the report says what was skipped', report?.[1]);
const tree = JSON.stringify(await sbCall('bookmarks.tree'));
check(tree.includes('Imported from Chrome') && tree.includes('Café ☕ – 日本語') && tree.includes('Deep link'), 'bookmarks are in "Imported from Chrome", unicode and nested folders kept');
check(!tree.includes('javascript:alert') && !tree.includes('chrome://settings'), 'javascript: and chrome:// bookmarks skipped');
if (haveSql) {
  const hist = JSON.stringify(await sbCall('history.search', { query: 'hist' }));
  check(hist.includes('hist-one.example') && hist.includes('hist-two.example'), 'history entries imported');
  check(!hist.includes('hist-old.example'), 'history older than the retention period is not imported');
  const engines = JSON.stringify(await sbCall('search.getEngines'));
  check(engines.includes('Fixture wiki') && engines.includes('https://wiki.example/w/index.php?search=%s'), 'the user\'s own search engine is added (not the prepopulated ones)');
}

// ---- Again: nothing new.
const again = await call('import.run', { id: 'chrome/Default', mode: 'folder' });
check(again.bookmarks?.added === 0 && again.bookmarks?.duplicates === 6, 'a second import adds no bookmarks (all duplicates)', JSON.stringify(again.bookmarks));
if (haveSql) {
  check(again.history?.added === 0 && again.history?.duplicates === 3, 'a second import adds no history', JSON.stringify(again.history));
  check(again.engines?.added === 0 && again.engines?.duplicates === 1, 'a second import adds no search engine', JSON.stringify(again.engines));
}

// ---- Undo (the panel's button).
const undoBtn = await until(() => page.js("!![...document.querySelectorAll('#import-browsers button')].find((b) => b.textContent.trim() === 'Undo bookmarks')"), 3000);
check(!!undoBtn, 'Undo is offered after an import with new bookmarks');
await page.js("[...document.querySelectorAll('#import-browsers button')].find((b) => b.textContent.trim() === 'Undo bookmarks').click()");
await until(() => page.js("document.querySelector('#import-browsers .result').textContent.includes('Recently deleted')"), 5000);
const tree2 = JSON.stringify(await sbCall('bookmarks.tree'));
check(!tree2.includes('Imported from Chrome') && !tree2.includes('Deep link'), 'Undo removes the imported bookmarks');
check(JSON.stringify(await sbCall('bookmarks.deleted')).includes('Imported from Chrome'), 'they are in Recently deleted');

// ---- Merge mode (Edge): bar to bar, existing duplicates skipped.
await sbCall('bookmarks.add', { parentId: 1, title: 'Already here', url: 'https://one.example/' });
const merged = await call('import.run', { id: 'edge/Default', mode: 'merge', history: false, engines: false });
check(merged.bookmarks?.added === 2 && merged.bookmarks?.duplicates === 1, 'merge mode adds what is new, skips what exists', JSON.stringify(merged.bookmarks));
const bar = JSON.stringify(await sbCall('bookmarks.children', { id: 1 }));
check(bar.includes('Edge bar link') && !bar.includes('Imported from'), 'merge mode puts bar items into the Bookmarks bar');
const bad = await call('import.run', { id: '../../etc', mode: 'folder' });
check(typeof bad.error === 'number', 'an unknown profile id is refused', JSON.stringify(bad));

// ---- Passwords guide.
await page.js("[...document.querySelectorAll('#import-browsers button')].find((b) => b.textContent.trim() === 'Show me how').click()");
check(!!(await until(() => page.js("location.hash === '#passwords-import'"), 3000)), '"Show me how" leads to the passwords CSV import');

for (const db of keep) db?.close?.();
page.close();
sb.close();
console.log(failed ? `FAILED ${failed}` : 'ALL PASSED');
process.exit(failed ? 1 : 0);
