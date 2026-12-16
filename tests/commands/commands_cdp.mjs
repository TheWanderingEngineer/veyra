// Drives commands from the address bar (OMN-011) and custom keyboard shortcuts (KEY-002, KEY-005) of a Veyra test
// build over its test-only CDP port, for tests/commands/commands_e2e.ps1 (Windows) and commands_e2e_mac.sh:
//   node commands_cdp.mjs <port> <win|mac>
// Needs --veyra-commands-test (VEYRA_TEST_HOOKS): commands.testState (what the copy commands wrote, instead of the
// real clipboard; the native shortcut table) and commands.testKey (a key sent through CEF's own input path to the
// sidebar or the active tab, so OnPreKeyEvent sees it like a real key press). Pages come from a loopback server
// this script starts (no network). Typing goes into the sidebar's address bar as DevTools Input events. Covers:
//  - the "Actions" section: shown for a strong match, never for addresses or plain searches, below the top row or
//    first for a clear command name; a click and Enter run it; ">" mode (commands only, Enter runs the top one,
//    recent first); synonyms ("close dupes"); Settings deep links ("settings passwords"); shortcut hints;
//    page and site actions (copy clean link, copy link, duplicate, close duplicates); the time to the dropdown;
//  - Settings > Keyboard shortcuts: the list, recording a key (the recorder holds it: no command, no page sees it),
//    refusals (single key, reserved key), a conflict and "Use it here", reset one, reset all, Esc cancels;
//  - the new keys work at once in the window (native key handling, also over a page that swallows every key), the old
//    ones no longer do, the palette's list and the main menu's hints show them, the published table (Mac menu bar).
// Prints "PASS|FAIL <what>" and "INFO <what>" lines; exits 1 on any failure.
import { createServer } from 'node:http';

const [port, platform] = process.argv.slice(2);
const mac = platform === 'mac';
const MOD = mac ? 4 : 2; // CDP modifiers: Meta on macOS, Ctrl elsewhere.
const mod = mac ? 'Cmd' : 'Ctrl';
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const check = (ok, what, detail = '') => {
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}${detail ? ` (${detail})` : ''}`);
  if (!ok) failed++;
  return ok;
};
const info = (what) => console.log(`INFO  ${what}`);

// ---------------------------------------------------------------- pages
const server = createServer((req, res) => {
  const path = (req.url ?? '/').slice(1).split('?')[0];
  res.writeHead(200, { 'content-type': 'text/html; charset=utf-8', 'cache-control': 'no-store' });
  if (path === 'keys') {
    // A page that takes every key for itself (an editor, a game): custom shortcuts must still work over it.
    res.end(`<!doctype html><title>CMD KEYS</title><body><input id=f autofocus><script>
      window.seen = []; addEventListener('keydown', (e) => { seen.push(e.key); e.preventDefault(); e.stopPropagation(); }, true);
      </script></body>`);
    return;
  }
  res.end(`<!doctype html><title>CMD ${path.toUpperCase()}</title><body style="font:40px system-ui">${path}</body>`);
});
await new Promise((r) => server.listen(0, '127.0.0.1', r));
const origin = `http://127.0.0.1:${server.address().port}`;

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
  const call = (cmd, args = {}) =>
    js(`new Promise((res) => window.cefQuery({ request: JSON.stringify({ v: 1, cmd: ${JSON.stringify(cmd)}, args: ${JSON.stringify(args)} }),
      persistent: false, onSuccess: (r) => { try { res(JSON.parse(r)); } catch { res(r); } }, onFailure: (c, m) => res(c + ' ' + m) }))`);
  return { ws, send, js, call };
}
const until = async (fn, ms = 10000) => {
  for (let waited = 0; waited < ms; waited += 100) {
    try {
      if (await fn()) return true;
    } catch {
      /* Not yet. */
    }
    await sleep(100);
  }
  return false;
};
async function findTarget(prefix, ms = 15000) {
  let t;
  await until(async () => (t = (await targets()).find((x) => x.type === 'page' && x.url.startsWith(prefix))), ms);
  return t;
}

const sbTarget = await findTarget('veyra://ui/', 45000);
if (!sbTarget) {
  console.log('FAIL  sidebar target');
  process.exit(1);
}
const sb = await connect(sbTarget);
const { js, send, call } = sb;

const titles = () => js(`[...document.querySelectorAll('.tabs .tab[data-key^="t"] .title')].map((e) => e.textContent.replace(', pinned', '').trim())`);
const count = async (title) => (await titles()).filter((t) => t === title).length;
const state = () => call('commands.testState');
const testKey = (key, target = 'tab') => call('commands.testKey', { key, target });
const recentFirst = async () => (await call('commands.list'))?.recent?.[0];
async function openTab(path) {
  await call('tabs.new', { url: `${origin}/${path}` });
  return until(async () => (await titles()).includes(`CMD ${path.split('?')[0].toUpperCase()}`));
}
async function activate(title) {
  await js(`(() => { const e = [...document.querySelectorAll('.tabs .tab[data-key^="t"]')].find((x) => x.querySelector('.title')?.textContent.trim() === ${JSON.stringify(title)}); e?.click(); return !!e; })()`);
  return until(() => js(`document.querySelector('.tabs .tab.active .title')?.textContent.trim() === ${JSON.stringify(title)}`), 5000);
}

// ---------------------------------------------------------------- the address bar
const ROWS = `#omnibox-suggestions > li`;
const dropdown = () =>
  js(`[...document.querySelectorAll(${JSON.stringify(ROWS)})].map((li) => ({ kind: li.dataset.kind, first: li.hasAttribute('data-first'),
    title: li.querySelector('.title')?.textContent.trim() ?? '', key: li.querySelector('.key')?.textContent.trim() ?? '',
    section: li.querySelector('.section')?.textContent.trim() ?? '' }))`);
const actions = async () => (await dropdown()).filter((r) => r.kind === 'action');
async function focusBar() {
  await js(`(() => { const i = document.querySelector('input[role="combobox"]'); i.focus(); i.select(); })()`);
  await sleep(150);
}
async function key(k, code, keyCode, modifiers = 0) {
  await send('Input.dispatchKeyEvent', { type: 'rawKeyDown', key: k, code, windowsVirtualKeyCode: keyCode, modifiers });
  await send('Input.dispatchKeyEvent', { type: 'keyUp', key: k, code, windowsVirtualKeyCode: keyCode, modifiers });
}
/** Types |text| into the focused field one character at a time; resolves to ms from the last key to the rows. */
async function type(text, wantRows = true) {
  await js(`(() => { const i = document.querySelector('input[role="combobox"]'); i.value = ''; i.dispatchEvent(new InputEvent('input', { inputType: 'deleteContentBackward' })); })()`);
  for (const ch of text) await send('Input.insertText', { text: ch });
  const t0 = Date.now();
  if (wantRows) await until(async () => (await actions()).length > 0, 3000);
  else await sleep(400);
  return Date.now() - t0;
}
const escape = () => key('Escape', 'Escape', 27);
async function clickRow(title) {
  const r = await js(`(() => { const li = [...document.querySelectorAll(${JSON.stringify(ROWS)})].find((x) => x.querySelector('.title')?.textContent.trim() === ${JSON.stringify(title)});
    if (!li) return null; const b = li.getBoundingClientRect(); return { x: b.left + b.width / 2, y: b.top + b.height / 2 }; })()`);
  if (!r) return false;
  await send('Input.dispatchMouseEvent', { type: 'mouseMoved', x: r.x, y: r.y });
  await send('Input.dispatchMouseEvent', { type: 'mousePressed', x: r.x, y: r.y, button: 'left', clickCount: 1, buttons: 1 });
  await send('Input.dispatchMouseEvent', { type: 'mouseReleased', x: r.x, y: r.y, button: 'left', clickCount: 1 });
  return true;
}

check(await until(async () => (await titles()).length >= 1, 15000), 'sidebar shows the first tab');
const listing = await call('commands.list');
check(Array.isArray(listing?.commands) && listing.commands.length > 50, 'commands.list: the registry', String(listing?.commands?.length));
for (const id of ['page.copyCleanLink', 'page.copyLink', 'page.openInPrivate', 'site.clearData', 'tab.closeDuplicates'])
  check(listing.commands.some((c) => c.id === id), `commands.list has ${id}`);
// The other helpers' commands (0.4.0) with their default keys, and no default key claimed twice.
const keyOf = (id) => listing.commands.find((c) => c.id === id)?.keys?.[0]?.spec ?? '';
const expected = {
  'screenshot.open': mac ? 'Shift+Cmd+X' : 'Ctrl+Shift+X',
  'split.toggle': mac ? 'Shift+Cmd+.' : 'Ctrl+Shift+.',
  'split.swap': '',
  'split.focusOther': '',
  'split.orientation': '',
  'space.next': 'Ctrl+Alt+Right',
  'space.previous': 'Ctrl+Alt+Left',
  'space.new': '',
  'taskmanager.open': mac ? '' : 'Shift+Esc',
};
for (const [id, k] of Object.entries(expected))
  check(listing.commands.some((c) => c.id === id) && keyOf(id) === k, `commands.list has ${id}${k ? ` on ${k}` : ''}`, keyOf(id));
const clashes = (await state())?.clashes;
check(Array.isArray(clashes) && clashes.length === 0, 'no default key is claimed by two commands', JSON.stringify(clashes));
const newTab = listing.commands.find((c) => c.id === 'tab.new');
check(newTab?.keys?.[0]?.spec === `${mod}+T` && newTab.keys[0].text === (mac ? '⌘T' : 'Ctrl+T'), 'commands.list: key strings and display', JSON.stringify(newTab?.keys));

check(await openTab('page?utm_source=news&utm_medium=x&id=5'), 'a page with tracking parameters');
// Shields may already have taken the tracking parameters off when the page loaded (SHD): "Copy page link" copies
// the address as it is now.
const pageUrl = (await findTarget(`${origin}/page`))?.url ?? '';
info(`the page's address: ${pageUrl}`);
await focusBar();

// Normal typing is never hijacked.
for (const q of ['example.com', 'github.com/veyra', 'weather tomorrow']) {
  await type(q, false);
  check((await actions()).length === 0, `no Actions for "${q}"`, JSON.stringify(await actions()));
}

// A strong match: the section, its label, the icon, the hint.
let ms = await type('copy clean');
let rows = await actions();
check(rows[0]?.title === 'Copy clean link', 'typing "copy clean" offers "Copy clean link"', JSON.stringify(rows));
check(rows[0]?.section === 'Actions', 'the rows sit under a quiet "Actions" label');
info(`dropdown with Actions ${ms} ms after the last key (includes the history reply and the CDP round trips)`);
check(await clickRow('Copy clean link'), 'click the row');
check(await until(async () => (await state())?.clipboard === `${origin}/page?id=5`, 5000), 'Copy clean link: the URL without tracking parameters', (await state())?.clipboard);
check(await until(() => js(`document.activeElement?.getAttribute('role') !== 'combobox'`), 3000), 'the address bar lets go after running a command');

// The pointer away from the list (it would select the row under it, as a real one does).
await send('Input.dispatchMouseEvent', { type: 'mouseMoved', x: 1, y: 1 });
await focusBar();
await type('copy link');
rows = await actions();
check(rows.some((r) => r.title === 'Copy page link'), '"copy link" offers "Copy page link"', JSON.stringify(rows));
// Down to the row, Enter runs it.
const all = await dropdown();
const at = all.findIndex((r) => r.title === 'Copy page link');
for (let i = 0; i <= at; i++) await key('ArrowDown', 'ArrowDown', 40);
const chosen = await js(`document.getElementById(document.querySelector('input[role="combobox"]').getAttribute('aria-activedescendant') ?? '')?.querySelector('.title')?.textContent.trim() ?? ''`);
check(chosen === 'Copy page link', 'Down selects the row', `${chosen}; rows ${JSON.stringify(all.map((r) => r.title))}`);
await key('Enter', 'Enter', 13);
check(await until(async () => (await state())?.clipboard === pageUrl && (await recentFirst()) === 'page.copyLink', 5000), 'Down + Enter runs the selected row (Copy page link)', `${(await state())?.clipboard} ${await recentFirst()}`);

// Duplicate tab, then ">" mode: close duplicates with Enter on the top row.
await focusBar();
await type('duplicate tab');
rows = await dropdown();
check(rows[0]?.kind === 'action' && rows[0].title === 'Duplicate tab', '"duplicate tab" clearly names a command: the Actions go first', JSON.stringify(rows.slice(0, 3)));
await clickRow('Duplicate tab');
check(await until(async () => (await count('CMD PAGE')) === 2), 'Duplicate tab ran');
await focusBar();
await type('>close dupes');
rows = await dropdown();
check(rows.length > 0 && rows.every((r) => r.kind === 'action'), '">": commands only', JSON.stringify(rows));
check(rows[0]?.title === 'Close duplicate tabs', '">close dupes": the synonym finds "Close duplicate tabs"');
await key('Enter', 'Enter', 13);
check(await until(async () => (await count('CMD PAGE')) === 1), '">" + Enter runs the top command (the duplicate closed)');
const recent = (await call('commands.list'))?.recent ?? [];
check(recent[0] === 'tab.closeDuplicates' && recent.includes('page.copyLink'), 'commands run from the address bar become recent commands', recent.join(', '));
await focusBar();
await type('>');
rows = await actions();
check(rows[0]?.title === 'Close duplicate tabs', '">" alone: recent commands first', rows.map((r) => r.title).join(', '));
await escape();

// The other helpers' commands are Actions too (their keys as hints).
const textOf = (id) => listing.commands.find((c) => c.id === id)?.keys?.[0]?.text ?? '';
for (const [q, title, hint] of [
  ['take screenshot', 'Take screenshot', textOf('screenshot.open')],
  ['>next space', 'Next space', textOf('space.next')],
  ['>task manager', 'Task manager', textOf('taskmanager.open')],
  ['split view', 'Split view', textOf('split.toggle')],
  ['>swap panes', 'Swap split view panes', ''],
]) {
  await focusBar();
  await type(q);
  const r = (await actions()).find((x) => x.title === title);
  info(`"${q}": ${title} ${r?.key ?? '(none)'}`);
  check(!!r, `"${q}" offers ${title}`, JSON.stringify(await actions()));
  if (hint) check(r?.key === hint, `${title} shows its key ${hint}`, r?.key);
  await escape();
}

// Hints and Settings rows.
await focusBar();
await type('new tab');
rows = await actions();
check(rows.find((r) => r.title === 'New tab')?.key === (mac ? '⌘T' : 'Ctrl+T'), 'the shortcut hint on the row', JSON.stringify(rows));
await type('settings keyboard');
rows = await actions();
check(rows[0]?.title === 'Keyboard shortcuts' && rows[0].kind === 'action', '"settings keyboard" offers the Keyboard shortcuts settings', JSON.stringify(rows));
await clickRow('Keyboard shortcuts');
const stTarget = await findTarget('veyra://settings/');
check(!!stTarget && stTarget.url.endsWith('#shortcut-list'), 'the Settings row opens veyra://settings/#shortcut-list', stTarget?.url);

// The main menu's hints: the defaults now (and its key cache starts: it must follow the changes below live).
const menuKey = async (label) => {
  await js(`document.querySelector('.main-menu .icon-button')?.click()`);
  await until(() => js(`!!document.getElementById('main-menu')`), 3000);
  await sleep(300);
  const k = await js(`[...document.querySelectorAll('#main-menu [role="menuitem"]')].find((b) => b.textContent.startsWith(${JSON.stringify(label)}))?.querySelector('kbd')?.textContent ?? ''`);
  await js(`document.querySelector('.main-menu .icon-button')?.click()`);
  await until(() => js(`!document.getElementById('main-menu')`), 3000);
  return k;
};
check((await menuKey('New tab')) === (mac ? '⌘T' : 'Ctrl+T'), 'the main menu shows New tab with its key');

// ---------------------------------------------------------------- Settings > Keyboard shortcuts
const st = await connect(stTarget);
check(await until(() => st.js(`document.querySelectorAll('.row.shortcut').length > 50`), 15000), 'Settings > Keyboard shortcuts lists the commands');
const keysOf = (id) => st.js(`[...document.querySelectorAll('.row.shortcut[data-command="${id}"] .cap kbd')].map((k) => k.textContent)`);
check(JSON.stringify(await keysOf('tab.new')) === JSON.stringify([mac ? '⌘T' : 'Ctrl+T']), 'New tab shows its key', JSON.stringify(await keysOf('tab.new')));
async function stClick(sel) {
  const r = await st.js(`(() => { const e = document.querySelector(${JSON.stringify(sel)}); if (!e) return null; e.scrollIntoView({ block: 'center' });
    const b = e.getBoundingClientRect(); return { x: b.left + b.width / 2, y: b.top + b.height / 2 }; })()`);
  if (!r) return false;
  await st.send('Input.dispatchMouseEvent', { type: 'mouseMoved', x: r.x, y: r.y });
  await st.send('Input.dispatchMouseEvent', { type: 'mousePressed', x: r.x, y: r.y, button: 'left', clickCount: 1, buttons: 1 });
  await st.send('Input.dispatchMouseEvent', { type: 'mouseReleased', x: r.x, y: r.y, button: 'left', clickCount: 1 });
  return true;
}
const recording = async () => (await state())?.recording === true;
const settingsTabs = () => count('Settings');

// Search.
await st.js(`(() => { const i = document.querySelector('input[aria-label="Search keyboard shortcuts"]'); i.value = 'duplicate'; i.dispatchEvent(new Event('input')); })()`);
check(await until(() => st.js(`document.querySelectorAll('.row.shortcut').length >= 2 && document.querySelectorAll('.row.shortcut').length < 10`), 3000), 'search narrows the list');
await st.js(`(() => { const i = document.querySelector('input[aria-label="Search keyboard shortcuts"]'); i.value = ''; i.dispatchEvent(new Event('input')); })()`);

// Record a new key for "Duplicate tab" (it has none): the recorder holds it, nothing else acts on it.
const DUP = `${mod}+Alt+K`;
const before = await titles();
check(await stClick('.row.shortcut[data-command="tab.duplicate"] .add-key'), 'click "Add shortcut" on Duplicate tab');
check(await until(recording, 3000), 'the browser is recording');
check(await until(() => st.js(`!!document.querySelector('.row.shortcut[data-command="tab.duplicate"] .press')`), 2000), 'the row says "Press keys…"');
await testKey(DUP);
check(await until(async () => JSON.stringify(await keysOf('tab.duplicate')) === JSON.stringify([mac ? '⌥⌘K' : 'Ctrl+Alt+K'])), 'the recorded key is saved and shown', JSON.stringify(await keysOf('tab.duplicate')));
check(!(await recording()), 'recording ended');
check(JSON.stringify(await titles()) === JSON.stringify(before), 'the recorded key did nothing else (no command ran)');
// It works at once, in the window, over a page that swallows every key.
check(await openTab('keys'), 'a page that takes every key for itself');
const pg = await connect(await findTarget(`${origin}/keys`));
await testKey(DUP);
check(await until(async () => (await count('CMD KEYS')) === 2), `the new key ${DUP} duplicates the tab at once, over that page`);
check(JSON.stringify(await pg.js('window.seen')) === '[]', 'the page never saw the custom key', JSON.stringify(await pg.js('window.seen')));
pg.ws.close();
// The native table (Mac menu bar) follows.
let pub = (await state())?.published ?? [];
check(pub.find((p) => p.id === 'tab.duplicate')?.text === (mac ? '⌥⌘K' : 'Ctrl+Alt+K'), 'commands::ShortcutFor has the new key', JSON.stringify(pub));

// Refusals: a single key, a reserved key, Esc cancels.
await activate('Settings');
async function recordInto(id, k) {
  await stClick(`.row.shortcut[data-command="${id}"] .add-key`);
  await until(recording, 3000);
  await testKey(k);
  await until(async () => !(await recording()), 3000);
  await sleep(200);
  return st.js(`document.querySelector('.row.shortcut[data-command="${id}"] .note')?.textContent ?? ''`);
}
let note = await recordInto('tab.duplicate', 'K');
check(/would type into text fields/.test(note), 'a single letter is refused (it would type into text fields)', note);
note = await recordInto('tab.duplicate', `${mod}+C`);
check(/is reserved/.test(note), `${mod}+C is refused as reserved`, note);
await stClick('.row.shortcut[data-command="tab.duplicate"] .add-key');
await until(recording, 3000);
await testKey('Esc');
check(await until(async () => !(await recording()), 3000), 'Esc cancels the recording');
check((await keysOf('tab.duplicate')).length === 1, '…and changes nothing');

// A conflict: Ctrl/Cmd+T for "Duplicate tab" belongs to "New tab": "Use it here" moves it.
await stClick('.row.shortcut[data-command="tab.duplicate"] .cap');
await until(recording, 3000);
await testKey(`${mod}+T`);
check(await until(() => st.js(`/New tab/.test(document.querySelector('.conflict')?.textContent ?? '')`), 3000), 'a key of another command: the conflict is shown with its name');
check(await st.js(`document.activeElement?.textContent.trim() === 'Use it here'`), '"Use it here" has the focus (keyboard)');
await stClick('.conflict .button.primary');
check(await until(async () => JSON.stringify(await keysOf('tab.duplicate')) === JSON.stringify([mac ? '⌘T' : 'Ctrl+T'])), `${mod}+T now duplicates`);
check((await keysOf('tab.new')).length === 0, 'and New tab has no key now', JSON.stringify(await keysOf('tab.new')));
const pl = await call('commands.list');
check(pl.commands.find((c) => c.id === 'tab.duplicate')?.keys?.[0]?.spec === `${mod}+T`, 'the sidebar sees the change (commands.list)');
pub = (await state())?.published ?? [];
check(pub.find((p) => p.id === 'tab.new')?.text === '', 'ShortcutFor("tab.new") is empty now', JSON.stringify(pub));
// The address bar hint follows.
await focusBar();
await type('duplicate tab');
check((await actions()).find((r) => r.title === 'Duplicate tab')?.key === (mac ? '⌘T' : 'Ctrl+T'), 'the address bar shows the new key');
await escape();
// The main menu's hints follow.
const menuNewTab = await menuKey('New tab');
check(menuNewTab === '', 'the main menu shows no key for New tab any more', menuNewTab);
// The old key does something else now.
await activate('CMD KEYS');
info(`active before ${mod}+T: ${await js("document.querySelector('.tabs .tab.active .title')?.textContent.trim()")}`);
const keysBefore = await count('CMD KEYS');
if (mac) { const mk = (await call('menubar.test', { action: 'keys' }))?.menu ?? {}; info(`menu bar keys: tab.new ${mk['tab.new'] ?? "-"}, tab.duplicate ${mk['tab.duplicate'] ?? "-"}, session.reopenClosed ${mk['session.reopenClosed'] ?? "-"}`); }
const allBeforeList = await titles();
const allBefore = allBeforeList.length;
await testKey(`${mod}+T`);
check(await until(async () => (await count('CMD KEYS')) === keysBefore + 1), `${mod}+T duplicates now`);
check((await titles()).length === allBefore + 1, `${mod}+T opens no new tab any more`, (await titles()).join(', '));
if (mac) { await sleep(2000); info(`tabs before: ${allBeforeList.join(", ")}; 2 s after: ${(await titles()).join(", ")}; active ${await js("document.querySelector('.tabs .tab.active .title')?.textContent.trim()")}`); }

// Reset one, reset all.
await activate('Settings');
await stClick('.row.shortcut[data-command="tab.duplicate"] .reset');
check(await until(async () => (await keysOf('tab.duplicate')).length === 0), 'Reset: Duplicate tab is back to no key');
check(JSON.stringify(await keysOf('tab.new')) === JSON.stringify([]), 'reset one does not touch New tab');
await st.call('shortcuts.set', { id: 'tab.duplicate', keys: [DUP] });
await until(() => st.js(`[...document.querySelectorAll('button')].some((b) => b.textContent.trim() === 'Reset all…' && !b.disabled)`), 3000);
await st.js(`[...document.querySelectorAll('button')].find((b) => b.textContent.trim() === 'Reset all…')?.setAttribute('data-test', 'reset-all')`);
await stClick('[data-test="reset-all"]');
await until(() => st.js(`!!document.querySelector('.confirm .button.danger')`), 2000);
await stClick('.confirm .button.danger');
check(await until(async () => JSON.stringify(await keysOf('tab.new')) === JSON.stringify([mac ? '⌘T' : 'Ctrl+T']) && (await keysOf('tab.duplicate')).length === 0), 'Reset all: every default is back');
await activate('CMD KEYS');
const n = (await titles()).length;
await testKey(`${mod}+T`);
check(await until(async () => (await titles()).length === n + 1), `${mod}+T opens a new tab again`, (await titles()).join(', '));

// Bridge rules.
const r409 = await st.call('shortcuts.set', { id: 'tab.duplicate', keys: [`${mod}+W`] });
check(typeof r409 === 'string' && r409.startsWith('409'), 'a key of another command without resolve: 409', String(r409));
const r422 = await st.call('shortcuts.set', { id: 'tab.duplicate', keys: ['K'] });
check(typeof r422 === 'string' && r422.startsWith('422'), 'a single key: 422', String(r422));
const fromSidebar = await call('shortcuts.resetAll');
check(typeof fromSidebar === 'string' && /^40[34]/.test(fromSidebar), 'shortcuts.* only from the settings page', String(fromSidebar));
const palette = (await call('commands.list'))?.commands?.find((c) => c.id === 'palette.open');
check(palette?.keys?.[0]?.spec === (mac ? 'Shift+Cmd+P' : 'Ctrl+Shift+P'), 'palette.open keeps its key', JSON.stringify(palette?.keys));

st.ws.close();
server.close();
sb.ws.close();
process.exit(failed ? 1 : 0);
