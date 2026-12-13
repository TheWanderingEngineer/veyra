// Drives a Veyra test build over its test-only CDP port (TST-003) for tests/downloads/dlrisk_e2e.ps1 (Windows) and
// tests/downloads/dlrisk_e2e_mac.sh: risky downloads (DL-010, security audit 2026-12-12 S7).
//   node dlrisk_cdp.mjs <cdpPort> <win|mac> <phase> <downloadDir> [pagesPort]
// Pages and files come from a loopback server this script starts (no network). Downloads are started either by a
// click (DevTools Input events into the tab: trusted input with a user activation, never OS input) or by the page's
// own script without any input (Runtime.evaluate without userGesture). Each case runs in its own tab (Chromium
// keeps its "multiple downloads" state per tab).
// Phases:
//   probe  facts only (Step 1 of the task): for every type, script-started and clicked: saved? Mark-of-the-Web /
//          com.apple.quarantine? state in the downloads list? Prints INFO lines, never fails.
//   e2e    the checks (see the PASS/FAIL lines).
//   heldquit  one download held when Veyra quits through app.quit (also the end of e2e): no temporary file may stay.
//   eicar  Windows: the EICAR test file is shown as blocked by the antivirus (needs a download folder Defender
//          scans: not under %TEMP% on the owner's PC).
// Prints "PASS|FAIL <what>" and "INFO <what>" lines; exits 1 on any failure.
import { createServer } from 'node:http';
import { execFileSync } from 'node:child_process';
import { existsSync, readdirSync, readFileSync, statSync } from 'node:fs';
import { join } from 'node:path';

const [port, platform, phase, downloadDir, pagesPort = '0'] = process.argv.slice(2);
const mac = platform === 'mac';
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const check = (ok, what, detail = '') => {
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}${detail ? ` (${detail})` : ''}`);
  if (!ok) failed++;
  return ok;
};
const info = (what) => console.log(`INFO  ${what}`);

// ---------------------------------------------------------------- files
// Harmless contents; only names and types matter. The EICAR anti-virus test string (harmless by design) is put
// together at run time so this script itself is not a detection.
const eicar = ['X5O!P%@AP[4\\PZX54(P^)7CC)7}$', 'EICAR-STANDARD-ANTIVIRUS-TEST-FILE!$H+H*'].join('');
const zipWithApp = Buffer.from(
  // A stored (uncompressed) zip holding "Probe.app/Contents/MacOS/probe" (a shell script), made by hand.
  makeZip([['Probe.app/Contents/MacOS/probe', '#!/bin/sh\necho probe\n']]),
);
const FILES = {
  'probe.exe': ['application/x-msdownload', 'MZ-not-a-real-program'],
  'probe.msi': ['application/x-msi', 'not-a-real-installer'],
  'probe.bat': ['application/octet-stream', '@echo probe\r\n'],
  'probe.ps1': ['application/octet-stream', 'Write-Output probe\r\n'],
  'probe.hta': ['application/hta', '<html><body>probe</body></html>'],
  'probe.library-ms': ['application/octet-stream',
    '<?xml version="1.0" encoding="UTF-8"?><libraryDescription xmlns="http://schemas.microsoft.com/windows/2009/library"></libraryDescription>'],
  'probe.searchConnector-ms': ['application/octet-stream', '<?xml version="1.0"?><searchConnectorDescription/>'],
  'probe.scf': ['application/octet-stream', '[Shell]\r\nCommand=2\r\n'],
  'probe.url': ['application/octet-stream', '[InternetShortcut]\r\nURL=https://example.invalid/\r\n'],
  'probe.lnk': ['application/octet-stream', 'L\0\0\0not-a-real-shortcut'],
  'probe.zip': ['application/zip', zipWithApp],
  'probe.pdf': ['application/pdf', '%PDF-1.4\n%probe\n'],
  'probe.dmg': ['application/x-apple-diskimage', 'not-a-real-disk-image'],
  'probe.pkg': ['application/octet-stream', 'not-a-real-package'],
  'probe.command': ['application/octet-stream', '#!/bin/sh\necho probe\n'],
  'probe.txt': ['text/plain', 'control file'],
  'invoice.pdf.exe': ['application/octet-stream', 'MZ-not-a-real-program'],
  'eicar.com': ['application/octet-stream', eicar],
};

function crc32(buf) {
  let c, crc = 0xffffffff;
  for (let n = 0; n < buf.length; n++) {
    c = (crc ^ buf[n]) & 0xff;
    for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
    crc = (crc >>> 8) ^ c;
  }
  return (crc ^ 0xffffffff) >>> 0;
}
function makeZip(entries) {
  const parts = [], central = [];
  let offset = 0;
  for (const [name, text] of entries) {
    const data = Buffer.from(text), fname = Buffer.from(name), crc = crc32(data);
    const local = Buffer.alloc(30);
    local.writeUInt32LE(0x04034b50, 0); local.writeUInt16LE(10, 4); local.writeUInt32LE(crc, 14);
    local.writeUInt32LE(data.length, 18); local.writeUInt32LE(data.length, 22); local.writeUInt16LE(fname.length, 26);
    const cen = Buffer.alloc(46);
    cen.writeUInt32LE(0x02014b50, 0); cen.writeUInt16LE(0x031e, 4); cen.writeUInt16LE(10, 6); cen.writeUInt32LE(crc, 16);
    cen.writeUInt32LE(data.length, 20); cen.writeUInt32LE(data.length, 24); cen.writeUInt16LE(fname.length, 28);
    cen.writeUInt32LE((0o100755 << 16) >>> 0, 38); cen.writeUInt32LE(offset, 42);
    parts.push(local, fname, data);
    central.push(cen, fname);
    offset += 30 + fname.length + data.length;
  }
  const cdir = Buffer.concat(central), end = Buffer.alloc(22);
  end.writeUInt32LE(0x06054b50, 0); end.writeUInt16LE(entries.length, 8); end.writeUInt16LE(entries.length, 10);
  end.writeUInt32LE(cdir.length, 12); end.writeUInt32LE(offset, 16);
  return Buffer.concat([...parts, cdir, end]);
}

// ---------------------------------------------------------------- pages
// /page?f=<name>&auto=1&dl=1  a page with one big link per file (id "l0", "l1", ...); auto=1 makes the page
// click them itself on load, 600 ms apart, without any user input; dl=1 gives the links a download attribute
// (no navigation: Chromium's DownloadURL path).
// /hop?to=<url>  sends the tab on to <url> by script, without any user action (so the page behind it was not
// opened by the user: Veyra's "page you just opened" allowance does not apply).
const server = createServer((req, res) => {
  const u = new URL(req.url ?? '/', 'http://x');
  const m = /^\/f\/(.+)$/.exec(u.pathname);
  if (m) {
    const name = decodeURIComponent(m[1]).replace(/\d+~/, '');
    const f = FILES[name];
    if (!f) return res.writeHead(404).end();
    res.writeHead(200, { 'content-type': f[0], 'content-disposition': `attachment; filename="${encodeURIComponent(decodeURIComponent(m[1]).replace(/^\d+~/, ''))}"`, 'cache-control': 'no-store' });
    return res.end(f[1]);
  }
  if (u.pathname === '/hop') {
    res.writeHead(200, { 'content-type': 'text/html; charset=utf-8', 'cache-control': 'no-store' });
    return res.end(`<!doctype html><title>hop</title><script>setTimeout(() => { location.href = ${JSON.stringify(u.searchParams.get('to') ?? '/')}; }, 150);</script>`);
  }
  const names = u.searchParams.getAll('f');
  const auto = u.searchParams.get('auto') === '1';
  const dlAttr = u.searchParams.get('dl') === '1' ? ' download' : '';
  const links = names.map((n, i) => `<a id="l${i}"${dlAttr} href="/f/${encodeURIComponent(n)}" style="display:block;font:40px system-ui;margin:10px">${n}</a>`).join('');
  res.writeHead(200, { 'content-type': 'text/html; charset=utf-8', 'cache-control': 'no-store' });
  res.end(`<!doctype html><meta charset="utf-8"><title>DLRISK ${u.searchParams.get('t') ?? ''}</title><body>${links}
<script>${auto ? `window.addEventListener('load', () => { let i = 0; const next = () => { const a = document.getElementById('l' + i++); if (!a) { document.title += ' DONE'; return; } a.click(); setTimeout(next, 600); }; setTimeout(next, 300); });` : ''}</script>`);
});
await new Promise((r) => server.listen(Number(pagesPort), '127.0.0.1', r));
const origin = `http://127.0.0.1:${server.address().port}`;
const pageUrl = (tag, names, auto, dl = false) =>
  `${origin}/page?t=${encodeURIComponent(tag)}&${names.map((n) => `f=${encodeURIComponent(n)}`).join('&')}${auto ? '&auto=1' : ''}${dl ? '&dl=1' : ''}`;
const hopUrl = (to) => `${origin}/hop?to=${encodeURIComponent(to)}`;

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
  ws.onclose = () => {
    for (const p of pending.values()) p.rej(new Error('closed'));
    pending.clear();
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
      persistent: false, onSuccess: (r) => { try { res(JSON.parse(r)); } catch { res(r); } }, onFailure: (c, m) => res({ errorCode: c, error: m }) }))`);
  const close = () => { try { ws.close(); } catch { /* gone */ } };
  return { ws, send, js, call, close, target };
}
const untilFn = async (fn, ms = 10000) => {
  for (let waited = 0; waited < ms; waited += 150) {
    try {
      if (await fn()) return true;
    } catch {
      /* Not yet. */
    }
    await sleep(150);
  }
  return false;
};

let ui = null;
await untilFn(async () => {
  const t = (await targets()).find((x) => x.type === 'page' && x.url.startsWith('veyra://ui/'));
  if (!t) return false;
  const c = await connect(t);
  if (await untilFn(() => c.js("typeof window.cefQuery === 'function'"), 5000)) ui = c;
  return !!ui;
}, 30000);
if (!ui) {
  check(false, 'sidebar page reachable over the test CDP port');
  process.exit(1);
}

/** Opens |url| in a new foreground tab and connects to it once it shows |expect| (a /hop goes on by itself). */
async function openTab(url, expect = url) {
  await ui.call('tabs.new', { url });
  let tab = null;
  await untilFn(async () => {
    const t = (await targets()).find((x) => x.type === 'page' && x.url === expect);
    if (!t) return false;
    tab = await connect(t);
    return untilFn(() => tab.js("document.readyState === 'complete' && !!document.body"), 5000);
  }, 15000);
  return tab;
}
/** Clicks element #id in |tab| with DevTools mouse input (a user activation). */
async function clickIn(tab, id) {
  const at = await tab.js(`(() => { const e = document.getElementById(${JSON.stringify(id)}); if (!e) return null;
    const r = e.getBoundingClientRect(); return { x: r.left + 10, y: r.top + r.height / 2 }; })()`);
  if (!at) return false;
  const m = (type, extra = {}) => tab.send('Input.dispatchMouseEvent', { type, x: at.x, y: at.y, ...extra });
  await m('mouseMoved');
  await m('mousePressed', { button: 'left', buttons: 1, clickCount: 1 });
  await m('mouseReleased', { button: 'left', buttons: 0, clickCount: 1 });
  return true;
}
const list = async () => ((await ui.call('downloads.list')).items ?? []);
const files = () => (existsSync(downloadDir) ? readdirSync(downloadDir) : []);

function quarantineOf(path) {
  try {
    if (mac) return execFileSync('/usr/bin/xattr', ['-p', 'com.apple.quarantine', path], { encoding: 'utf8' }).trim();
    return readFileSync(`${path}:Zone.Identifier`, 'utf8').replace(/\r?\n/g, ' | ').trim();
  } catch {
    return '';
  }
}

// ---------------------------------------------------------------- probe
async function probe() {
  const names = Object.keys(FILES);
  for (const how of ['script', 'click']) {
    for (const name of names) {
      const tag = `${how}-${name}`;
      const before = new Set(files());
      const startCount = (await list()).length;
      const tab = await openTab(pageUrl(tag, [name], how === 'script'));
      if (!tab) {
        info(`${tag}: tab did not open`);
        continue;
      }
      if (how === 'click') await clickIn(tab, 'l0');
      // Wait for an entry in the list that finished (or 6 s).
      let item = null;
      await untilFn(async () => {
        const items = await list();
        item = items.length > startCount ? items[0] : null;
        return item && item.state !== 'in_progress';
      }, 6000);
      await sleep(400);
      const added = files().filter((f) => !before.has(f));
      const saved = added.map((f) => {
        const p = join(downloadDir, f);
        return `${f} (${statSync(p).size} B${quarantineOf(p) ? `; ${mac ? 'quarantine' : 'zone'}: ${quarantineOf(p)}` : '; NO quarantine'})`;
      });
      info(`${tag}: list=${item ? `${item.state}${item.error ? '/' + item.error : ''} danger=${item.danger} name=${item.fileName}` : 'none'}; disk=${saved.join(', ') || 'nothing'}`);
      await tab.send('Page.close').catch(() => {});
      tab.close();
    }
  }
  // Many downloads in a row without input: three files from one page.
  const before = new Set(files());
  const tab = await openTab(pageUrl('multi', ['1~probe.txt', '2~probe.txt', '3~probe.txt'], true));
  await untilFn(async () => (await tab.js('document.title')).endsWith('DONE'), 8000);
  await sleep(2000);
  info(`multi (3 automatic downloads): disk=${files().filter((f) => !before.has(f)).join(', ') || 'nothing'}`);
}

// ---------------------------------------------------------------- e2e (DL-010)
const PROGRAM = mac ? 'probe.pkg' : 'probe.exe'; // An installer of this platform.
/** |fileName| is |name| or a numbered copy of it ("probe (1).exe"). */
const sameFile = (fileName, name) => {
  const dot = name.lastIndexOf('.');
  return fileName === name || (fileName.startsWith(`${name.slice(0, dot)} (`) && fileName.endsWith(name.slice(dot)));
};
const byName = async (name, since) => (await list()).find((d) => sameFile(d.fileName, name) && d.id > since);
const newestId = async () => Math.max(0, ...(await list()).map((d) => d.id));
const notice = async () => ui.call('window.noticeTest');
/** Waits for a new list entry named |name| that is held or finished; returns it (or null). */
async function waitItem(name, since, ms = 10000) {
  let item = null;
  await untilFn(async () => {
    item = await byName(name, since);
    return item && (item.held || item.state !== 'in_progress');
  }, ms);
  return item;
}
const onDisk = (name) => existsSync(join(downloadDir, name));
const newFiles = (before) => files().filter((f) => !before.has(f));
/** Clicks link l0 of |tab| like a user (DevTools mouse input: a trusted click with a user activation). */
const userClick = async (tab) => {
  let ok = false;
  await untilFn(async () => (ok = await clickIn(tab, 'l0')), 5000);
  return ok;
};

async function e2e() {
  // 1. A user clicks an installer link on a page reached without any user action (so only the click counts):
  //    saved without a prompt, marked as downloaded from the internet.
  {
    const since = await newestId();
    const page = pageUrl('click-installer', [PROGRAM], false, true);
    const tab = await openTab(hopUrl(page), page);
    check(!!tab && (await userClick(tab)), 'click-installer: page opened and link clicked');
    const d = await waitItem(PROGRAM, since);
    check(d && !d.held && d.state === 'complete', 'click-installer: saved without asking', d ? `${d.state} held=${d.held}` : 'no entry');
    const n = await notice();
    check(n.id !== 'downloads.held', 'click-installer: no held notice', n.id);
    const path = d?.path ?? '';
    check(!!path && existsSync(path), 'click-installer: file on disk');
    const q = path ? quarantineOf(path) : '';
    check(mac ? q.length > 0 : /ZoneId=3/.test(q), `click-installer: ${mac ? 'com.apple.quarantine' : 'Mark-of-the-Web (ZoneId=3)'}`, q.slice(0, 120));
  }
  // 1b. The same with a plain link (Windows: Veyra opens it in a new tab, which closes itself as it shows no page):
  //     the download still ends as complete in the list.
  {
    const since = await newestId();
    const name = `9~${PROGRAM}`;
    const page = pageUrl('click-plain', [name], false, false);
    const tab = await openTab(page);
    check(!!tab && (await userClick(tab)), 'click-plain-link: link clicked');
    const d = await waitItem(PROGRAM, since, 15000);
    check(d && !d.held && d.state === 'complete', 'click-plain-link: saved without asking and shown complete', d ? `${d.state} held=${d.held}` : 'no entry');
  }
  // 2. The page starts a program download by script, without any user action: held, not saved; Discard leaves
  //    nothing on disk (no temporary file either).
  {
    const since = await newestId();
    const before = new Set(files());
    const page = pageUrl('script-exe', [PROGRAM], true);
    await openTab(hopUrl(page), page);
    const d = await waitItem(PROGRAM, since);
    check(d && d.held === 'no-gesture', 'script-program: held (no click)', d ? `${d.state} held=${d.held}` : 'no entry');
    check(newFiles(before).filter((f) => sameFile(f, PROGRAM)).length === 0, 'script-program: not saved under its name while held', newFiles(before).join(', '));
    info(`script-program: while held, new files in the download folder: ${newFiles(before).join(', ') || 'none'}`);
    let n = null;
    await untilFn(async () => (n = await notice()).id === 'downloads.held', 3000);
    check(n?.id === 'downloads.held' && /without a click/.test(n.text), 'script-program: notice says why', n?.text);
    check(JSON.stringify(n?.actions) === JSON.stringify(['Discard', 'Keep']), 'script-program: notice offers Discard / Keep', JSON.stringify(n?.actions));
    if (d) {
      const r = await ui.call('downloads.discard', { id: d.id });
      check(!r.errorCode, 'script-program: Discard', JSON.stringify(r));
      await untilFn(async () => !(await byName(PROGRAM, since)), 4000);
      check(!(await byName(PROGRAM, since)), 'script-program: gone from the list after Discard');
      await sleep(1500);
      check(newFiles(before).length === 0, 'script-program: nothing left on disk after Discard', newFiles(before).join(', '));
      check((await notice()).id !== 'downloads.held', 'script-program: notice gone after Discard');
    }
  }
  // 3. A folder-view credential leak file (.library-ms), even clicked: held; Keep saves it normally.
  {
    const since = await newestId();
    const name = 'probe.library-ms';
    const page = pageUrl('library-ms', [name], false, true);
    const tab = await openTab(page);
    check(!!tab && (await userClick(tab)), 'library-ms: link clicked');
    const d = await waitItem(name, since);
    check(d && d.held === 'shell-file', 'library-ms: held even after a click', d ? `${d.state} held=${d.held}` : 'no entry');
    check(!onDisk(name), 'library-ms: not saved while held');
    if (d) {
      // Keep through the notice, as the user would.
      let n = null;
      await untilFn(async () => (n = await notice()).id === 'downloads.held', 3000);
      if (n?.id === 'downloads.held') await ui.call('window.noticeTest', { click: 1 });
      else await ui.call('downloads.keep', { id: d.id });
      let kept = null;
      await untilFn(async () => (kept = await byName(name, since))?.state === 'complete', 10000);
      check(kept?.state === 'complete' && !kept.held, 'library-ms: Keep saves it', kept ? `${kept.state} held=${kept.held}` : 'gone');
      check(onDisk(name), 'library-ms: on disk after Keep');
      const q = quarantineOf(join(downloadDir, name));
      check(mac ? q.length > 0 : /ZoneId=3/.test(q), 'library-ms: marked as from the internet after Keep', q.slice(0, 80));
    }
  }
  // 4. Disguised name (Windows): held even after a click.
  if (!mac) {
    const since = await newestId();
    const name = 'invoice.pdf.exe';
    const page = pageUrl('disguised', [name], false, true);
    const tab = await openTab(page);
    check(!!tab && (await userClick(tab)), 'disguised: link clicked');
    const d = await waitItem(name, since);
    check(d && d.held === 'disguised', 'disguised: held', d ? `${d.state} held=${d.held}` : 'no entry');
    if (d) await ui.call('downloads.discard', { id: d.id });
  }
  // 5. Ordinary files started by script never ask (one per page: a second automatic download is case 6).
  for (const name of ['probe.zip', 'probe.pdf', mac ? 'probe.exe' : 'probe.dmg']) {
    {
      const since = await newestId();
      const page = pageUrl(`script-ordinary-${name}`, [name], true);
      await openTab(hopUrl(page), page);
      const d = await waitItem(name, since);
      check(d && !d.held && d.state === 'complete', `script-ordinary: ${name} saved without asking`, d ? `${d.state} held=${d.held}` : 'no entry');
    }
  }
  // 6. Three automatic downloads from one page: the first goes, then the site must ask; Allow lets the rest through.
  {
    const since = await newestId();
    const names = ['1~probe.txt', '2~probe.txt', '3~probe.txt'];
    const page = pageUrl('multi', names, true);
    await openTab(hopUrl(page), page);
    let n = null;
    // The notice appears once the page tries its second download.
    const asked = await untilFn(async () => (n = await notice()).id === 'downloads.multiple', 8000);
    await sleep(500);
    const saved = (await list()).filter((d) => d.id > since && d.fileName.startsWith('probe') && d.fileName.endsWith('.txt'));
    check(asked && /several files/.test(n.text), 'multi: asks after the first automatic download', n?.text);
    check(saved.length === 1, 'multi: only the first saved before the answer', String(saved.length));
    check(JSON.stringify(n?.actions) === JSON.stringify(['Block', 'Allow']), 'multi: notice offers Block / Allow', JSON.stringify(n?.actions));
    if (asked) await ui.call('window.noticeTest', { click: 1 });
    let count = 0;
    await untilFn(async () => {
      count = (await list()).filter((d) => d.id > since && d.state === 'complete' && /^probe( \(\d\))?\.txt$/.test(d.fileName)).length;
      return count >= 3;
    }, 8000);
    check(count === 3, 'multi: Allow lets the other downloads through', String(count));
    // The answer lasts for the session: the same site in a new tab does not ask again.
    const since2 = await newestId();
    const page2 = pageUrl('multi-again', ['4~probe.txt', '5~probe.txt'], true);
    await openTab(hopUrl(page2), page2);
    let again = 0;
    await untilFn(async () => {
      again = (await list()).filter((d) => d.id > since2 && d.state === 'complete').length;
      return again >= 2;
    }, 8000);
    check(again === 2 && (await notice()).id !== 'downloads.multiple', 'multi: remembered for this site (session)', String(again));
  }
  // 7. The switch in Settings > Downloads turns the holds off.
  {
    const set = await ui.call('settings.set', { key: 'downloads.warnRisky', value: false });
    if (set.errorCode) {
      info(`settings.set from the sidebar refused (${set.error}): warnRisky=off not checked here`);
    } else {
      const since = await newestId();
      const name = `8~${PROGRAM}`;
      const page = pageUrl('switch-off', [name], true);
      await openTab(hopUrl(page), page);
      const d = await waitItem(PROGRAM, since);
      check(d && !d.held && d.state === 'complete', 'switch off: script-started program saved without asking', d ? `${d.state} held=${d.held}` : 'no entry');
      await ui.call('settings.set', { key: 'downloads.warnRisky', value: true });
    }
  }
}

// EICAR (Windows): the antivirus removes it; the list says so (not "done").
async function eicarCase() {
  const since = await newestId();
  const page = pageUrl('eicar', ['eicar.com'], false, true);
  const tab = await openTab(page);
  if (!tab) info(`eicar: tabs: ${(await targets()).map((t) => t.type + " " + t.url).join(" ; ")}`);
  check(!!tab && (await userClick(tab)), 'eicar: link clicked');
  let d = null;
  await untilFn(async () => {
    d = await byName('eicar.com', since);
    return d && d.state !== 'in_progress';
  }, 20000);
  check(d && d.state === 'interrupted' && (d.error === 'virus' || d.error === 'removed'), 'eicar: shown as blocked by the antivirus', d ? `${d.state} error=${d.error}` : 'no entry');
  check(!onDisk('eicar.com'), 'eicar: not left on disk');
}

// One case, its list state every second for 15 s (debugging): phase "one:<script|click>:<file>".
async function one(how, name) {
  const tab = await openTab(pageUrl(`${how}-${name}`, [name], how === 'script'));
  if (how === "click") info(`clicked: ${await clickIn(tab, "l0")}`);
  if (how === "gesture") await tab.send("Runtime.evaluate", { expression: "document.getElementById('l0').click()", userGesture: true });
  if (how === "detach") { await tab.js("setTimeout(() => document.getElementById('l0').click(), 3000)"); tab.close(); }
  for (let i = 0; i < 40; i++) {
    await sleep(1000);
    const d = (await list())[0];
    if (how === "click" && i === 5) { await tab.send("Input.dispatchMouseEvent", { type: "mouseMoved", x: 400, y: 500 }); info("moved mouse away"); }
    if (how === "click" && i === 10) { await tab.send("Input.dispatchKeyEvent", { type: "keyDown", key: "Shift", code: "ShiftLeft", windowsVirtualKeyCode: 16 }); await tab.send("Input.dispatchKeyEvent", { type: "keyUp", key: "Shift", code: "ShiftLeft", windowsVirtualKeyCode: 16 }); info("key"); }
    if (how === "click" && i === 15) { await ui.call("tabs.new", { url: "about:blank" }); info("other tab"); }
    info(`${i + 1}s: ${d ? `${d.state} ${d.receivedBytes}/${d.totalBytes} ${d.fileName} ${d.path}` : 'none'}; disk=${files().join(', ')}`);
  }
}

try {
  if (phase === 'probe') await probe();
  if (phase === 'e2e') await e2e();
  if (phase === 'eicar') await eicarCase();
  if (phase === 'e2e' || phase === 'heldquit') {
    // Leave one download held: quitting Veyra must not leave its temporary file behind (the script checks the
    // download folder after the quit).
    const since = await newestId();
    const page = pageUrl('held-at-quit', [`7~${PROGRAM}`], true);
    await openTab(hopUrl(page), page);
    const d = await waitItem(PROGRAM, since);
    check(d && d.held === 'no-gesture', 'held-at-quit: held', d ? `${d.state} held=${d.held}` : 'no entry');
    info(`held-at-quit: received ${d?.receivedBytes} B; files while held: ${files().join(', ')}`);
    // Quit the way the user does (File > Exit / Cmd+Q: app.quit), with the download still held.
    void ui.call('app.quit').catch(() => {});
    await sleep(1000);
  }
  if (phase.startsWith('one:')) await one(phase.split(':')[1], phase.split(':').slice(2).join(':'));
} catch (e) {
  check(false, 'no exception', String(e?.stack ?? e).slice(0, 400));
}
server.close();
ui.close();
process.exit(failed ? 1 : 0);
