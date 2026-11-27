// Driver of tests/vault/vault_e2e.ps1: two Veyra instances (devices A and B of one account) against a throwaway
// Veyra Sync 0.3.0 server with the Vault on. Calls the bridge (window.cefQuery) of each Settings page; with
// --veyra-vault-test the settings page may call every vault.* / stash.* command, plus vault.testUpload /
// vault.testDownload (paths, no dialogs). No desktop input.
//   node vault_cdp.mjs <portA> <portB> <serverUrl> <username> <filesDir> <downloadDirB>
import { createHash } from 'node:crypto';
import { createReadStream, readdirSync, statSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';

const [portA, portB, server, username, filesDir, dlB] = process.argv.slice(2);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const check = (ok, what, detail = '') => {
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}${!ok && detail ? ` (${detail})` : ''}`);
  if (!ok) failed++;
  return ok;
};
const sha = (path) =>
  new Promise((res, rej) => {
    const h = createHash('sha256');
    createReadStream(path).on('data', (d) => h.update(d)).on('end', () => res(h.digest('hex'))).on('error', rej);
  });

async function targets(port) {
  return (await (await fetch(`http://127.0.0.1:${port}/json/list`)).json()).filter((x) => x.type === 'page');
}

async function connect(port, name, pick, timeoutMs = 45000) {
  let t;
  for (let waited = 0; waited < timeoutMs && !t; waited += 300) {
    try {
      t = (await targets(port)).find((x) => pick(x.url));
    } catch {
      /* not up yet */
    }
    if (!t) await sleep(300);
  }
  if (!t) throw new Error(`${name}: no matching page`);
  const ws = new WebSocket(t.webSocketDebuggerUrl);
  await new Promise((res, rej) => ((ws.onopen = res), (ws.onerror = rej)));
  let seq = 0;
  const pending = new Map();
  const listeners = [];
  ws.onmessage = (m) => {
    const msg = JSON.parse(m.data);
    if (msg.id && pending.has(msg.id)) {
      const p = pending.get(msg.id);
      pending.delete(msg.id);
      msg.error ? p.rej(new Error(JSON.stringify(msg.error))) : p.res(msg.result);
    } else if (msg.method) {
      for (const l of listeners) l(msg);
    }
  };
  // Every call answers within 60 s (a tab replaced while it opens never answers on its old socket).
  const send = (method, params = {}) =>
    new Promise((res, rej) => {
      const id = ++seq;
      pending.set(id, { res, rej });
      ws.send(JSON.stringify({ id, method, params }));
      setTimeout(() => {
        if (pending.delete(id)) rej(new Error(`${name}: ${method} timed out`));
      }, 60000);
    });
  const js = async (expression) => {
    const r = await send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true });
    if (r.exceptionDetails) throw new Error(`${name}: ${JSON.stringify(r.exceptionDetails).slice(0, 300)}`);
    return r.result.value;
  };
  const call = (cmd, args = {}) =>
    js(`new Promise((res) => window.cefQuery({ request: JSON.stringify({ v: 1, cmd: ${JSON.stringify(cmd)}, args: ${JSON.stringify(args)} }),
      persistent: false, onSuccess: (r) => res(JSON.parse(r)), onFailure: (c, m) => res({ error: c, message: m }) }))`);
  const until = async (fn, ms = 30000, every = 500) => {
    for (let waited = 0; waited < ms; waited += every) {
      try {
        if (await fn()) return true;
      } catch {
        /* navigating */
      }
      await sleep(every);
    }
    return false;
  };
  return { js, call, until, send, on: (f) => listeners.push(f), close: () => ws.close(), name, url: t.url };
}

const A = await connect(portA, 'A', (u) => u.startsWith('veyra://settings'));
const B = await connect(portB, 'B', (u) => u.startsWith('veyra://settings'));
const pw = 'quiet harbor 74 glows';

async function flowDone(X, what, ms = 120000) {
  let last = null;
  const ok = await X.until(async () => {
    last = await X.call('sync.status');
    return ['recovery_kit', 'done', 'error'].includes(last.flow?.step);
  }, ms);
  if (last?.flow?.step === 'recovery_kit') {
    await X.call('sync.confirmKit');
    last = await X.call('sync.status');
  }
  check(ok && last?.flow?.step === 'done', what, JSON.stringify(last?.flow ?? last).slice(0, 300));
  await X.call('sync.dismissFlow');
}
const vstatus = (X) => X.call('vault.status');
const ready = (X, ms = 60000) => X.until(async () => (await vstatus(X)).state === 'ready', ms);
const list = async (X, folderId = '', extra = {}) => (await X.call('vault.list', { folderId, ...extra })).items ?? [];
const settle = async (X, ms = 60000) => {
  await X.call('vault.syncNow');
  return X.until(async () => {
    const s = await vstatus(X);
    return s.state === 'ready' && s.pendingOps === 0 && s.transfers.running === 0 && s.transfers.queued === 0;
  }, ms);
};

// ---------------------------------------------------------------- accounts
const reg = await A.call('sync.register', { server, username, password: pw, password2: pw });
check(!reg.error, 'A: register accepted', reg.message);
await flowDone(A, 'A: account registered');
const sin = await B.call('sync.signIn', { server, username, password: pw });
check(!sin.error, 'B: sign-in accepted', sin.message);
await flowDone(B, 'B: signed in');
check(await ready(A), 'A: Vault ready', JSON.stringify(await vstatus(A)).slice(0, 300));
check(await ready(B), 'B: Vault ready', JSON.stringify(await vstatus(B)).slice(0, 300));

// ---------------------------------------------------------------- uploads, other device, downloads
const folder = await A.call('vault.createFolder', { parentId: '', name: 'E2E uploads' });
check(folder.item?.id, 'A: folder created', JSON.stringify(folder).slice(0, 200));
const fid = folder.item?.id;
const names = ['empty.bin', 'one.bin', 'four-mib.bin', 'nine-mib.bin', 'big.bin'];
const sizes = Object.fromEntries(names.map((n) => [n, statSync(join(filesDir, n)).size]));
const t0 = Date.now();
const up = await A.call('vault.testUpload', { paths: names.map((n) => join(filesDir, n)), folderId: fid });
check(up.queued === names.length, 'A: uploads queued', JSON.stringify(up));
const uploaded = await A.until(async () => {
  const items = await list(A, fid);
  return items.length === names.length && items.every((i) => i.state === 'synced');
}, 900000, 1000);
const upSecs = (Date.now() - t0) / 1000;
const total = Object.values(sizes).reduce((x, y) => x + y, 0);
check(uploaded, 'A: every file uploaded and committed', JSON.stringify((await list(A, fid)).map((i) => [i.name, i.state])));
console.log(`      upload: ${(total / 1048576).toFixed(0)} MB in ${upSecs.toFixed(1)} s = ${(total / 1048576 / upSecs).toFixed(1)} MB/s`);
check(await settle(A), 'A: settled');
const seen = await B.until(async () => {
  await B.call('vault.syncNow');
  return (await list(B, fid)).length === names.length;
}, 60000, 1000);
check(seen, 'B: sees the five files');
const onB = await list(B, fid);
for (const n of names) {
  const it = onB.find((i) => i.name === n);
  check(it && it.size === sizes[n], `B: ${n} has its size`, JSON.stringify(it ?? null).slice(0, 200));
}
const t1 = Date.now();
const dl = await B.call('vault.testDownload', { ids: onB.map((i) => i.id), dir: dlB });
check(dl.started === names.length, 'B: downloads started', JSON.stringify(dl));
const downloaded = await B.until(async () => {
  const t = (await B.call('vault.transfers')).items ?? [];
  const downs = t.filter((x) => x.direction === 'down');
  return downs.length >= names.length && downs.every((x) => x.state === 'done' || x.state === 'failed');
}, 900000, 1000);
const dlSecs = (Date.now() - t1) / 1000;
check(downloaded, 'B: downloads finished');
console.log(`      download: ${(total / 1048576).toFixed(0)} MB in ${dlSecs.toFixed(1)} s = ${(total / 1048576 / dlSecs).toFixed(1)} MB/s`);
for (const n of names) {
  let same = false;
  try {
    same = (await sha(join(dlB, n))) === (await sha(join(filesDir, n)));
  } catch {
    /* missing */
  }
  check(same, `B: ${n} downloaded byte-exact (SHA-256)`);
}
check(!readdirSync(dlB).some((f) => f.endsWith('.vaultpart')), 'B: no temporary files left');
const props = await B.call('vault.get', { id: onB.find((i) => i.name === 'big.bin')?.id });
check(props.properties?.verified === true, 'B: properties say verified after the download', JSON.stringify(props.properties ?? props).slice(0, 200));

// ---------------------------------------------------------------- concurrent rename
const doc = await A.call('vault.createFolder', { parentId: '', name: 'Draft' });
await settle(A);
await B.until(async () => {
  await B.call('vault.syncNow');
  return (await list(B)).some((i) => i.id === doc.item?.id);
}, 30000);
const [ra, rb] = await Promise.all([
  A.call('vault.rename', { id: doc.item?.id, name: 'Draft from A' }),
  B.call('vault.rename', { id: doc.item?.id, name: 'Draft from B' }),
]);
check(!ra.error && !rb.error, 'both renames accepted', JSON.stringify([ra, rb]).slice(0, 200));
await settle(A);
await settle(B);
await settle(A);
const nameOn = async (X) => (await list(X)).filter((i) => i.id === doc.item?.id).map((i) => i.name);
const na = await nameOn(A), nb = await nameOn(B);
check(na.length === 1 && nb.length === 1 && na[0] === nb[0] && na[0].startsWith('Draft from'), 'concurrent renames: one name on both devices', JSON.stringify([na, nb]));
check((await list(A)).filter((i) => i.name.startsWith('Draft')).length === 1, 'concurrent renames: no duplicate');

// ---------------------------------------------------------------- concurrent note edit
const note = await A.call('vault.createNote', { parentId: '', title: 'Plan', text: 'first' });
await settle(A);
await B.until(async () => {
  await B.call('vault.syncNow');
  return (await list(B)).some((i) => i.id === note.item?.id);
}, 30000);
await Promise.all([
  A.call('vault.updateNote', { id: note.item?.id, baseVersion: 1, title: 'Plan', text: 'text from A' }),
  B.call('vault.updateNote', { id: note.item?.id, baseVersion: 1, title: 'Plan', text: 'text from B' }),
]);
await settle(A);
await settle(B);
await settle(A);
const notes = (await list(A)).filter((i) => i.kind === 'note');
const texts = await Promise.all(notes.map(async (n) => (await A.call('vault.note', { id: n.id })).text));
check(notes.length === 2 && texts.includes('text from A') && texts.includes('text from B'), 'concurrent note edit: both versions kept', JSON.stringify(notes.map((n, i) => [n.name, texts[i]])));
check(notes.some((n) => n.name.includes('conflict from')), 'concurrent note edit: the copy is named "conflict from …"');

// ---------------------------------------------------------------- trash / restore
const tr = await A.call('vault.trash', { ids: [fid] });
check(tr.done === 1, 'A: folder to the Trash');
await settle(A);
const trashed = await B.until(async () => {
  await B.call('vault.syncNow');
  return !(await list(B)).some((i) => i.id === fid) && (await list(B, '', { trash: true })).some((i) => i.id === fid);
}, 30000);
check(trashed, 'B: the folder is in the Trash');
check((await list(B, fid, { trash: true })).length === names.length, 'B: the trashed folder lists its files (read-only)');
const rs = await B.call('vault.restore', { ids: [fid] });
check(rs.done === 1, 'B: restored');
await settle(B);
check(await A.until(async () => {
  await A.call('vault.syncNow');
  return (await list(A)).some((i) => i.id === fid);
}, 30000), 'A: the restore arrives');

// ---------------------------------------------------------------- stash
const st = await A.call('stash.addText', { text: 'e2e stash text' });
check(st.item?.kind === 'text', 'A: stash text', JSON.stringify(st).slice(0, 200));
// The real sidebar UI: the footer's Stash button shows a count (stash.changed, no startup call) and opens the popover,
// also from the collapsed rail.
const side = await connect(portA, 'A sidebar', (u) => u.startsWith('veyra://ui/'));
const badge = await side.until(async () => /Stash, 1 item/.test(await side.js(`document.querySelector('[data-stash]')?.getAttribute('aria-label') ?? ''`)), 15000);
check(badge, 'sidebar: the Stash button counts the item', await side.js(`document.querySelector('[data-stash]')?.getAttribute('aria-label') ?? 'no button'`));
await side.js(`document.querySelector('[data-stash]').click()`);
check(await side.until(async () => side.js(`!!document.querySelector('.stash-pop') && document.querySelector('.stash-pop').innerText.includes('e2e stash text')`), 15000), 'sidebar: the popover opens and lists the item');
await side.js(`document.querySelector('[data-stash]').click()`);
await side.call('sidebar.setCollapsed', { collapsed: true });
await sleep(1500);
const railBtn = await side.until(async () => side.js(`(() => { const b = [...document.querySelectorAll('[data-stash]')].find((x) => x.offsetParent); return !!b; })()`), 10000);
check(railBtn, 'collapsed rail: a Stash button is shown');
if (railBtn) {
  await side.js(`[...document.querySelectorAll('[data-stash]')].find((x) => x.offsetParent).click()`);
  check(await side.until(async () => side.js(`!!document.querySelector('.stash-pop')`), 10000), 'collapsed rail: the popover opens');
  await side.js(`document.dispatchEvent(new KeyboardEvent('keydown', { key: 'Escape', bubbles: true }))`);
}
await side.call('sidebar.setCollapsed', { collapsed: false });
side.close();
const sf = await A.call('vault.testUpload', { paths: [join(filesDir, 'nine-mib.bin')], stash: true });
check(sf.queued === 1, 'A: stash file queued');
await settle(A, 120000);
let sl = null;
const stashSeen = await B.until(async () => {
  await B.call('vault.syncNow');
  sl = await B.call('stash.list');
  return (sl.items ?? []).length === 2;
}, 60000, 1000);
check(stashSeen, 'B: sees both stash items', JSON.stringify(sl).slice(0, 300));
const fileItem = sl?.items?.find((i) => i.kind === 'file');
check(fileItem?.device?.thisDevice === false && fileItem?.expiresMs > sl?.nowMs, 'B: the item is from A and has its expiry');
const tv = await B.call('stash.toVault', { id: fileItem?.id, folderId: '' });
check(tv.item?.name === 'nine-mib.bin', 'B: Move to Vault', JSON.stringify(tv).slice(0, 200));
await settle(B);
check((await list(B)).some((i) => i.name === 'nine-mib.bin' && i.state === 'synced'), 'B: the moved file is in the Vault (no upload)');
check(!((await B.call('vault.transfers')).items ?? []).some((t) => t.direction === 'up'), 'B: nothing was uploaded for it');
check(await A.until(async () => {
  await A.call('vault.syncNow');
  return (await A.call('stash.list')).items?.length === 1;
}, 30000), 'A: the moved item left the Stash');

// Lifetime: seconds on the throwaway server (VEYRA_STASH_MIN_TTL=5): every item goes on both devices.
const prev = await A.call('stash.previewTtl', { seconds: 3600 });
check(prev.wouldDelete === 0, 'A: preview of a shorter lifetime', JSON.stringify(prev));
const ttl = await A.call('stash.setTtl', { seconds: 5 });
check(ttl.ttlSeconds === 5, 'A: lifetime set to 5 s', JSON.stringify(ttl));
await A.call('stash.addText', { text: 'short-lived' });
await settle(A);
const expired = await B.until(async () => {
  await B.call('vault.syncNow');
  return (await B.call('stash.list')).items?.length === 0;
}, 120000, 2000);
check(expired, 'B: items expire (server lifetime)');
check(await A.until(async () => (await A.call('stash.list')).items?.length === 0, 60000), 'A: items expire');
await A.call('stash.setTtl', { seconds: 86400 });

// ---------------------------------------------------------------- the vault page, viewer, Range, PDF
const png = Buffer.from(
  'iVBORw0KGgoAAAANSUhEUgAAAAQAAAAECAYAAACp8Z5+AAAAFUlEQVR4nGP8z8DwnwEJMDGgAcICAQB0CAQBKc5ZqQAAAABJRU5ErkJggg==',
  'base64');
writeFileSync(join(filesDir, 'dot.png'), png);
writeFileSync(join(filesDir, 'doc.pdf'), Buffer.from(
  '%PDF-1.4\n1 0 obj<</Type/Catalog/Pages 2 0 R>>endobj 2 0 obj<</Type/Pages/Kids[3 0 R]/Count 1>>endobj ' +
  '3 0 obj<</Type/Page/Parent 2 0 R/MediaBox[0 0 200 200]>>endobj\ntrailer<</Root 1 0 R>>\n%%EOF\n'));
await A.call('vault.testUpload', { paths: ['dot.png', 'doc.pdf', 'clip.mp4'].map((n) => join(filesDir, n)), folderId: '' });
await settle(A, 120000);
const root = await list(A);
const img = root.find((i) => i.name === 'dot.png');
const vid = root.find((i) => i.name === 'clip.mp4');
const pdf = root.find((i) => i.name === 'doc.pdf');
check(img?.fileUrl?.startsWith('veyra://vault-file/n/'), 'A: an image has a viewer URL', JSON.stringify(img ?? null).slice(0, 200));
const op = await A.call('vault.openPage');
check(op.ok === true, 'A: vault.openPage');
const page = await connect(portA, 'A vault page', (u) => u.startsWith('veyra://vault/'), 20000).catch(() => null);
check(page, 'A: veyra://vault/ opened');
if (page) {
  await page.send('Runtime.enable');
  const cspErrors = [];
  page.on((m) => {
    if (m.method === 'Runtime.consoleAPICalled' || m.method === 'Runtime.exceptionThrown') {
      const text = JSON.stringify(m.params).slice(0, 300);
      if (/Content Security Policy|Refused/i.test(text)) cspErrors.push(text);
    }
  });
  check(await page.until(async () => (await page.js('document.body.innerText.length')) > 20, 20000), 'vault page renders');
  const drawn = await page.js(`new Promise((res) => { const i = new Image(); i.crossOrigin = 'anonymous';
    i.onload = () => { try { const c = document.createElement('canvas'); c.width = i.width; c.height = i.height;
      const g = c.getContext('2d'); g.drawImage(i, 0, 0); g.getImageData(0, 0, 1, 1); res('ok ' + i.width); } catch (e) { res('tainted ' + e); } };
    i.onerror = () => res('error'); i.src = ${JSON.stringify(img?.fileUrl ?? '')}; })`);
  check(drawn === 'ok 4', 'vault page: a vault-file image loads and draws into a canvas (CORS)', drawn);
  check(cspErrors.length === 0, 'vault page: no CSP errors', cspErrors.join(' | '));
  page.close();
}
// Video: open in a tab; the player asks with Range and gets 206.
const before = new Set((await targets(portA)).map((t) => t.id));
await A.call('vault.open', { id: vid?.id });
await sleep(3000);  // the new tab settles before we look
// A fresh connection per look (the tab's renderer may change while it opens), simple expressions only.
async function look(port, prefix, expression) {
  for (let i = 0; i < 10; i++) {
    try {
      const t = (await targets(port)).find((x) => x.url.startsWith(prefix));
      if (t) {
        const ws = new WebSocket(t.webSocketDebuggerUrl);
        await new Promise((res, rej) => ((ws.onopen = res), (ws.onerror = rej)));
        const r = await new Promise((res) => {
          ws.onmessage = (m) => res(JSON.parse(m.data));
          ws.send(JSON.stringify({ id: 1, method: 'Runtime.evaluate', params: { expression, returnByValue: true } }));
          setTimeout(() => res(null), 5000);
        });
        ws.close();
        if (r?.result?.result) return r.result.result.value;
      }
    } catch {
      /* not there yet */
    }
    await sleep(1000);
  }
  return null;
}
const vinfo = await look(portA, 'veyra://vault-file/', `(() => { const v = document.querySelector('video');
  return v ? 'video ' + document.contentType + ' ' + (v.querySelector('source')?.src ?? v.src) : 'no video: ' + document.contentType; })()`);
console.log(`      video tab: ${vinfo}`);
check(typeof vinfo === 'string' && vinfo.startsWith('video video/mp4'), 'A: video opens in a tab as a media document', String(vinfo));
// PDF (D-8): which document does the tab show?
await A.call('vault.open', { id: pdf?.id });
await sleep(4000);
const all = await (await fetch(`http://127.0.0.1:${portA}/json/list`)).json();
const pdfTab = all.find((t) => t.url.includes('/doc.pdf'));
const viewer = all.some((t) => t.url.startsWith('chrome-extension://mhjfbmdgcfjbbpaeojofohoefgiehjai'));
console.log(`      PDF tab: ${pdfTab ? pdfTab.url.slice(0, 80) : 'none'}; Chromium PDF viewer frame: ${viewer}`);
void before;

// ---------------------------------------------------------------- diagnostics and clean up
const diag = await B.call('vault.diagnostics');
check(diag.integrityErrors === 0 && !diag.rollbackWarning, 'B: no integrity errors, no rollback warning', JSON.stringify(diag));
const del = await A.call('sync.deleteAccount', { password: pw });
check(!del.error, 'A: delete accepted', del.message);
await flowDone(A, 'A: account deleted');
check(await B.until(async () => (await B.call('sync.status')).state === 'removed', 90000), 'B: removed');
check(await B.until(async () => (await vstatus(B)).state === 'signed_out', 30000), 'B: the Vault is signed out');
check((await list(B)).length === 0 || (await B.call('vault.list', { folderId: '' })).error, 'B: local Vault data wiped');
process.exit(failed ? 1 : 0);
