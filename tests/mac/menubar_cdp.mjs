// The macOS menu bar (UI-051, OSM-001) end to end, for tests/mac/menubar_e2e_mac.sh:
//   node menubar_cdp.mjs <port> <alloy|chrome>
// Drives a Veyra test build over its test-only CDP port. The menu is read and used inside Veyra through
// menubar.test (app/features/menubar/menubar_test_mac.mm: NSApp.mainMenu as AppKit sees it, performActionForItemAtIndex:
// as a click, key events posted to Veyra's own queue; never AppleScript or system-wide input). Checks:
//   - the menus, their order, Services / Window / Help wired to AppKit;
//   - every command item's key is the one the commands registry binds (palette.list), no key used twice;
//   - validation from state (Back without history, Zoom on a web page, Hide / Show Sidebar);
//   - items run in the Veyra window, also while the command palette has the keys;
//   - a Cmd shortcut runs once (Cmd+T: one tab, Cmd+W: one tab closed), page or palette in front;
//   - the dynamic sections: recent pages, recently closed (and reopening), bookmarks, the window's tabs, Share.
// Prints "PASS|FAIL <what>" / "INFO" lines; exits 1 on any failure.
import { createServer } from 'node:http';

const [port, mode = 'alloy'] = process.argv.slice(2);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const check = (ok, what, detail = '') => {
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}${detail ? ` (${detail})` : ''}`);
  if (!ok) failed++;
  return ok;
};
const info = (what) => console.log(`INFO  ${what}`);
info(`tab style: ${mode}`);

const server = createServer((req, res) => {
  res.writeHead(200, { 'content-type': 'text/html; charset=utf-8' });
  const name = decodeURIComponent(req.url.slice(1)) || 'home';
  res.end(`<!doctype html><title>MB ${name}</title><body style="font:18px system-ui"><h1>Page ${name}</h1><input id="f"></body>`);
});
await new Promise((r) => server.listen(0, '127.0.0.1', r));
const base = `http://127.0.0.1:${server.address().port}`;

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
  return { ws, send, js, close: () => ws.close() };
}
const until = async (fn, ms = 6000, step = 100) => {
  for (let waited = 0; waited < ms; waited += step) {
    try {
      const v = await fn();
      if (v) return v;
    } catch {
      /* Navigating. */
    }
    await sleep(step);
  }
  return false;
};
const queryJs = (cmd, args) => `new Promise((res) => window.cefQuery({ request: JSON.stringify({ v: 1, cmd: ${JSON.stringify(cmd)}, args: ${JSON.stringify(args)} }),
    persistent: false, onSuccess: (r) => { try { res(JSON.parse(r)); } catch { res(r); } }, onFailure: (c, m) => res({ error: c, message: m }) }))`;

let sidebarTarget;
for (let i = 0; i < 150 && !sidebarTarget; i++) {
  sidebarTarget = (await targets()).find((x) => x.type === 'page' && x.url.startsWith('veyra://ui/'));
  if (!sidebarTarget) await sleep(300);
}
if (!check(!!sidebarTarget, 'sidebar target')) process.exit(1);
const sb = await connect(sidebarTarget);
const call = (cmd, args = {}) => sb.js(queryJs(cmd, args));
await until(async () => typeof (await call('settings.getTheme')) === 'object', 15000, 200);

const mb = (args) => call('menubar.test', args);
const state = async () => (await call('window.stateTest'))?.state ?? {};
const tabs = async () => (await state()).tabs ?? [];
const tabCount = async () => (await tabs()).length;
const items = async (...path) => (await mb({ action: 'dump', path }))?.items ?? [];
const find = (list, title) => list.find((i) => i.title === title);
const invoke = (...path) => mb({ action: 'invoke', path });
const go = async (name) => {
  await call('nav.go', { text: `${base}/${name}` });
  return until(async () => (await tabs()).some((t) => t.title === `MB ${name}`), 10000);
};

// ---------------------------------------------------------------- structure
const dump = await mb({ action: 'dump' });
const titles = (dump?.menus ?? []).map((m) => m.title);
info(`menus: ${titles.join(' | ')}`);
check(
  JSON.stringify(titles.slice(1)) === JSON.stringify(['File', 'Edit', 'View', 'History', 'Bookmarks', 'Profiles', 'Tab', 'Window', 'Help']),
  'the menus and their order',
);
check(dump?.servicesMenu === true && dump?.windowsMenu === 'Window' && dump?.helpMenu === 'Help', 'Services, Window and Help menus are wired to AppKit', JSON.stringify({ s: dump?.servicesMenu, w: dump?.windowsMenu, h: dump?.helpMenu }));
const app = dump.menus[0].items;
for (const t of ['About Veyra', 'Settings…', 'Services', 'Hide Veyra', 'Hide Others', 'Show All', 'Quit Veyra']) check(!!find(app, t), `application menu has "${t}"`);
const edit = dump.menus.find((m) => m.title === 'Edit').items;
for (const [t, sel] of [['Undo', 'undo:'], ['Redo', 'redo:'], ['Cut', 'cut:'], ['Copy', 'copy:'], ['Paste', 'paste:'], ['Paste and Match Style', 'pasteAndMatchStyle:'], ['Select All', 'selectAll:']]) {
  check(find(edit, t)?.selector === sel, `Edit › ${t} goes down the responder chain (${sel})`);
}
const editTitles = edit.filter((i) => i.title && !i.alternate && !i.hidden).map((i) => i.title);
info(`Edit: ${editTitles.join(' | ')}`);
check(editTitles.length === new Set(editTitles).size, 'no item appears twice in Edit (AppKit adds AutoFill, Emoji & Symbols)', editTitles.join(', '));
check(find(edit, 'Saved Passwords…')?.selector === 'openPasswords:' && editTitles.includes('Emoji & Symbols'), 'Edit has Saved Passwords… and Emoji & Symbols');

// ---------------------------------------------------------------- keys against the registry
const keys = await mb({ action: 'keys' });
const mismatches = [];
for (const [id, key] of Object.entries(keys?.menu ?? {})) {
  const reg = keys.registry?.[id];
  if (reg === undefined) {
    mismatches.push(`${id}: not in the registry`);
    continue;
  }
  if (key ? !reg.includes(key) : false) mismatches.push(`${id}: menu ${key}, registry ${reg.join(' ') || '-'}`);
}
check(Object.keys(keys?.menu ?? {}).length > 40 && mismatches.length === 0, 'every menu key is one the commands registry binds', mismatches.join('; ') || `${Object.keys(keys.menu).length} command items`);
const used = new Map();
const walk = (list, path) => {
  for (const i of list) {
    if (i.items) walk(i.items, `${path} › ${i.title}`);
    if (!i.keyEquivalent || i.dynamic || i.alternate) continue;
    const k = `${i.keyMask}:${i.keyEquivalent}`;
    used.set(k, [...(used.get(k) ?? []), `${path} › ${i.title}`]);
  }
};
for (const m of dump.menus) walk(m.items, m.title);
const dupes = [...used.values()].filter((v) => v.length > 1);
check(dupes.length === 0, 'no key equivalent is used twice', dupes.map((d) => d.join(' & ')).join('; '));

// ---------------------------------------------------------------- validation from state
// A new tab opened on a page has no history (a page opened from the new tab page can go back to it).
await call('tabs.new', { url: `${base}/one` });
await until(async () => (await tabs()).some((t) => t.title === 'MB one'), 10000);
let history = await items('History');
check(find(history, 'Back')?.enabled === false && find(history, 'Forward')?.enabled === false, 'Back / Forward disabled without history');
await go('two');
history = await items('History');
check(find(history, 'Back')?.enabled === true, 'Back enabled after a navigation');
const view = await items('View');
check(find(view, 'Zoom In')?.enabled === true && find(view, 'Actual Size') !== undefined, 'Zoom In enabled on a web page');
check(!!find(view, 'Hide Sidebar') || !!find(view, 'Show Sidebar'), 'the sidebar item says what it will do', (find(view, 'Hide Sidebar') || find(view, 'Show Sidebar'))?.title);

// ---------------------------------------------------------------- items run in the window
const act = await call('window.macInputTest', { activate: true });
info(`activate: ${JSON.stringify(act)}`);
let n0 = await tabCount();
await invoke('File', 'New Tab');
check(!!(await until(async () => (await tabCount()) === n0 + 1, 3000)), 'File › New Tab opens one tab');
await sleep(800);
check((await tabCount()) === n0 + 1, 'File › New Tab: exactly one tab', `${(await tabCount()) - n0}`);

// Cmd+T fires once (the window's own shortcut handling; the menu does not run it a second time).
await go('three');
await call('window.macInputTest', { activate: true });
n0 = await tabCount();
const k1 = await mb({ action: 'key', key: 't', mods: ['cmd'] });
info(`Cmd+T: ${k1?.how} to ${k1?.keyWindow}`);
await until(async () => (await tabCount()) > n0, 3000);
await sleep(1000);
check((await tabCount()) === n0 + 1, 'Cmd+T with the page in front opens exactly one tab', `${(await tabCount()) - n0}`);
n0 = await tabCount();
await mb({ action: 'key', key: 'w', mods: ['cmd'] });
await until(async () => (await tabCount()) < n0, 3000);
await sleep(1000);
check((await tabCount()) === n0 - 1, 'Cmd+W closes exactly one tab', `${n0 - (await tabCount())}`);

// The palette in front: the menu still acts on the Veyra window, keys once.
await call('palette.open', {});
const paletteUp = await until(async () => (await targets()).find((x) => x.url.startsWith('veyra://palette')), 4000);
info(`palette open: ${!!paletteUp}`);
n0 = await tabCount();
await invoke('File', 'New Tab');
await until(async () => (await tabCount()) > n0, 3000);
await sleep(800);
check((await tabCount()) === n0 + 1, 'File › New Tab with the palette open: one tab in the Veyra window', `${(await tabCount()) - n0}`);
await call('palette.open', {});
await until(async () => (await targets()).find((x) => x.url.startsWith('veyra://palette')), 4000);
n0 = await tabCount();
const k2 = await mb({ action: 'key', key: 't', mods: ['cmd'] });
info(`Cmd+T: ${k2?.how} to ${k2?.keyWindow}`);
await until(async () => (await tabCount()) > n0, 3000);
await sleep(1000);
check((await tabCount()) === n0 + 1, 'Cmd+T with the palette in front opens exactly one tab', `${(await tabCount()) - n0}`);

// ---------------------------------------------------------------- dynamic sections
await go('four');
await mb({ action: 'open', path: ['History'] });
const recent = await until(async () => {
  const list = await items('History');
  return list.some((i) => i.dynamic && i.title === 'MB two') ? list : null;
}, 4000);
check(!!recent, 'History lists recent pages when it opens', recent ? recent.filter((i) => i.dynamic).map((i) => i.title).slice(0, 5).join(', ') : '');

// Recently closed: close a tab, the submenu lists it, picking it reopens it.
await call('tabs.new', { url: `${base}/closed` });
await until(async () => (await tabs()).some((t) => t.title === 'MB closed'), 8000);
const closing = (await tabs()).find((t) => t.title === 'MB closed');
await call('tabs.close', { id: closing.id });
await until(async () => !(await tabs()).some((t) => t.title === 'MB closed'), 4000);
await mb({ action: 'open', path: ['History', 'Recently Closed'] });
const closedItem = await until(async () => find(await items('History', 'Recently Closed'), 'MB closed'), 4000);
check(!!closedItem && closedItem.enabled, 'History › Recently Closed lists the closed tab');
if (closedItem) {
  await invoke('History', 'Recently Closed', 'MB closed');
  check(!!(await until(async () => (await tabs()).some((t) => t.title === 'MB closed'), 6000)), 'picking it reopens the tab');
}

// Bookmarks: the bookmarks bar's contents when the menu opens.
await go('marked');
const roots = (await call('bookmarks.tree', { depth: 1 }))?.roots ?? [];
const bar = roots.find((r) => r.root === 'bar');
const added = await call('bookmarks.add', { parentId: bar?.id, title: 'MB marked', url: `${base}/marked` });
check(!!added?.id, 'a bookmark was added to the bookmarks bar', JSON.stringify(added));
await mb({ action: 'open', path: ['Bookmarks'] });
const bm = await until(async () => find(await items('Bookmarks'), 'MB marked') ?? (await items('Bookmarks')).find((i) => i.items?.some?.((c) => c.title === 'MB marked')), 4000);
check(!!bm, 'Bookmarks lists the new bookmark when it opens', bm?.title);

// Window: the window's tabs, the active one checked, Cmd+1.. on the first eight.
await mb({ action: 'open', path: ['Window'] });
const win = await items('Window');
const tabItems = win.filter((i) => i.dynamic && i.title);
const active = (await state()).activeId;
const stateTabs = await tabs();
check(tabItems.length === stateTabs.length, 'Window lists the tabs of the window', `${tabItems.length} items, ${stateTabs.length} tabs`);
check(tabItems.filter((i) => i.checked).length === 1 && tabItems.find((i) => i.checked)?.title === stateTabs.find((t) => t.id === active)?.title, 'the active tab is checked');
check(tabItems[0]?.key === '⌘1' && tabItems[0]?.command === 'tab.select1', 'the first tab item is Cmd+1 (tab.select1)', `${tabItems[0]?.key} ${tabItems[0]?.command}`);
if (tabItems.length > 1) {
  await invoke('Window', tabItems[0].title);
  check(!!(await until(async () => (await state()).activeId === stateTabs[0].id, 3000)), 'picking a tab item activates that tab');
}
check(!!find(win, 'Task Manager') && find(win, 'Minimize')?.selector === 'performMiniaturize:', 'Window has Minimize and Task Manager');

// Share (macOS 13+): the standard share menu for the active web page.
await go('share');
await mb({ action: 'open', path: ['File'] });
const file = await items('File');
const share = file.find((i) => /^Share/.test(i.title || ''));
check(!!share && share.enabled, 'File has Share for the web page', share ? `${share.title}: enabled ${share.enabled}, submenu ${share.submenuTitle ?? '-'}` : file.map((i) => i.title).join(', '));

// Edit › AutoFill › Passwords opens the password settings.
await invoke('Edit', 'Saved Passwords…');
check(!!(await until(async () => (await tabs()).some((t) => (t.url || '').startsWith('veyra://settings')), 4000)), 'Edit › Saved Passwords… opens the passwords settings');

// Window › Task Manager opens veyra://task-manager.
await invoke('Window', 'Task Manager');
check(!!(await until(async () => (await tabs()).some((t) => (t.url || '').startsWith('veyra://task-manager')), 4000)), 'Window › Task Manager opens the task manager');

sb.close();
server.close();
console.log(failed ? `RESULT FAIL (${failed})` : 'RESULT PASS');
process.exit(failed ? 1 : 0);
