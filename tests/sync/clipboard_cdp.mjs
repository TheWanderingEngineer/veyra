// Universal clipboard phase of tests/sync/clipboard_e2e.ps1 (SYNC-019): two Veyra instances ("devices" A and B,
// separate user data, each with its own in-memory clipboard: --veyra-clipboard-test) and a Veyra Sync server.
// A registers, B signs in; text, a link and images copied on one device land on the other's clipboard (latency
// measured both ways); a large image is scaled down; copies from private windows, from the password manager, marked
// concealed, or from other apps (unless the profile allows it) are not shared; a local copy newer than a remote item
// wins; an item older than the lifetime (shortened with --veyra-clipboard-lifetime-test) is not applied; the
// per-type switch stops it; then the account is deleted.
//   node clipboard_cdp.mjs <portA> <portB> <serverUrl> <username> <lifetimeMs>
// Prints "PASS|FAIL <what>" lines (and "LATENCY ..." lines) and exits 1 on any failure. Drives the pages' own bridge
// (window.cefQuery) in the Settings tab and the sidebar of each window; no desktop input, the real clipboard is never
// touched.
import { deflateSync, inflateSync } from 'node:zlib';
import { randomBytes } from 'node:crypto';

const [portA, portB, server, username, lifetimeArg] = process.argv.slice(2);
const lifetimeMs = Number(lifetimeArg);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const check = (ok, what, detail = '') => {
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}${!ok && detail ? ` (${detail})` : ''}`);
  if (!ok) failed++;
  return ok;
};

async function target(port, name, pick) {
  let t;
  for (let i = 0; i < 150 && !t; i++) {
    try {
      const list = await (await fetch(`http://127.0.0.1:${port}/json/list`)).json();
      t = list.find((x) => x.type === 'page' && pick(x.url));
    } catch {
      /* Not up yet. */
    }
    if (!t) await sleep(300);
  }
  if (!t) throw new Error(`${name}: no matching page`);
  const ws = new WebSocket(t.webSocketDebuggerUrl);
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
    if (r.exceptionDetails) throw new Error(`${name}: ${JSON.stringify(r.exceptionDetails).slice(0, 300)}`);
    return r.result.value;
  };
  await send('Page.enable');
  const call = (cmd, args = {}) =>
    js(`new Promise((res) => window.cefQuery({ request: JSON.stringify({ v: 1, cmd: ${JSON.stringify(cmd)}, args: ${JSON.stringify(args)} }),
      persistent: false, onSuccess: (r) => res(JSON.parse(r)), onFailure: (c, m) => res({ error: c, message: m }) }))`);
  const until = async (fn, ms = 30000, step = 500) => {
    for (let waited = 0; waited < ms; waited += step) {
      try {
        if (await fn()) return true;
      } catch {
        /* Navigating. */
      }
      await sleep(step);
    }
    return false;
  };
  return { js, call, until, name };
}

const device = async (port, name) => ({
  page: await target(port, `${name} page`, (u) => u.startsWith('veyra://settings')),
  side: await target(port, `${name} sidebar`, (u) => u.startsWith('veyra://ui')),
  name,
});
const A = await device(portA, 'A');
const B = await device(portB, 'B');
const pw = 'copper paste 58 kites';

// ---------------------------------------------------------------------------------------------------- PNG helpers
const CRC = new Int32Array(256).map((_, n) => {
  let c = n;
  for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
  return c;
});
const crc32 = (buf) => {
  let c = -1;
  for (const b of buf) c = CRC[(c ^ b) & 0xff] ^ (c >>> 8);
  return (c ^ -1) >>> 0;
};
function chunk(type, data) {
  const out = Buffer.alloc(12 + data.length);
  out.writeUInt32BE(data.length, 0);
  out.write(type, 4, 'latin1');
  data.copy(out, 8);
  out.writeUInt32BE(crc32(out.subarray(4, 8 + data.length)), 8 + data.length);
  return out;
}
/** An opaque RGB PNG of |w| x |h| whose pixels come from |px(x, y)| -> [r, g, b]. */
function makePng(w, h, px) {
  const raw = Buffer.alloc((w * 3 + 1) * h);
  for (let y = 0; y < h; y++) {
    const row = y * (w * 3 + 1);
    for (let x = 0; x < w; x++) raw.set(px(x, y), row + 1 + x * 3);
  }
  const ihdr = Buffer.alloc(13);
  ihdr.writeUInt32BE(w, 0);
  ihdr.writeUInt32BE(h, 4);
  ihdr[8] = 8;
  ihdr[9] = 2;
  return Buffer.concat([
    Buffer.from([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a]),
    chunk('IHDR', ihdr),
    chunk('IDAT', deflateSync(raw)),
    chunk('IEND', Buffer.alloc(0)),
  ]);
}
/** {w, h, rgb(x, y)} of an 8-bit RGB or RGBA PNG (no interlace); null otherwise. */
function readPng(buf) {
  if (buf.length < 33 || buf.readUInt32BE(12) !== 0x49484452) return null;
  const w = buf.readUInt32BE(16);
  const h = buf.readUInt32BE(20);
  const depth = buf[24];
  const type = buf[25];
  if (depth !== 8 || (type !== 2 && type !== 6) || buf[28] !== 0) return { w, h, rgb: null };
  const bpp = type === 6 ? 4 : 3;
  const idat = [];
  for (let off = 8; off < buf.length; ) {
    const len = buf.readUInt32BE(off);
    if (buf.toString('latin1', off + 4, off + 8) === 'IDAT') idat.push(buf.subarray(off + 8, off + 8 + len));
    off += 12 + len;
  }
  const data = inflateSync(Buffer.concat(idat));
  const stride = w * bpp;
  const out = Buffer.alloc(stride * h);
  for (let y = 0; y < h; y++) {
    const f = data[y * (stride + 1)];
    for (let i = 0; i < stride; i++) {
      const x = data[y * (stride + 1) + 1 + i];
      const a = i >= bpp ? out[y * stride + i - bpp] : 0;
      const b = y ? out[(y - 1) * stride + i] : 0;
      const c = i >= bpp && y ? out[(y - 1) * stride + i - bpp] : 0;
      let v = x;
      if (f === 1) v += a;
      else if (f === 2) v += b;
      else if (f === 3) v += (a + b) >> 1;
      else if (f === 4) {
        const p = a + b - c;
        const pa = Math.abs(p - a), pb = Math.abs(p - b), pc = Math.abs(p - c);
        v += pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
      }
      out[y * stride + i] = v & 0xff;
    }
  }
  return { w, h, rgb: (x, y) => [...out.subarray(y * stride + x * bpp, y * stride + x * bpp + 3)] };
}

// ---------------------------------------------------------------------------------------------------- sync helpers
const status = (X) => X.page.call('sync.status');
async function flowDone(X, what, ms = 90000) {
  let last = null;
  const ok = await X.page.until(async () => {
    last = await status(X);
    return last.flow?.step === 'recovery_kit' || last.flow?.step === 'done' || last.flow?.step === 'error';
  }, ms);
  if (last?.flow?.step === 'recovery_kit') {
    await X.page.call('sync.confirmKit');
    last = await status(X);
  }
  check(ok && last?.flow?.step === 'done', what, JSON.stringify(last?.flow ?? last).slice(0, 300));
  await X.page.call('sync.dismissFlow');
}
async function idle(X, ms = 60000) {
  await X.page.call('sync.syncNow');
  return X.page.until(async () => {
    const s = await status(X);
    return s.state === 'ok' && s.pendingChanges === 0;
  }, ms);
}
async function diag(X) {
  const d = await X.page.call('sync.diagnostics');
  console.log(`      ${X.name} collections: ${d.collections?.map((c) => `${c.name}:${c.records}/${c.pending}@${c.lastSeq}`).join(' ')}`);
  console.log(`      ${X.name} log: ${JSON.stringify(d.log?.slice(0, 8))}`);
}
const clip = (X) => X.page.call('clipshare.status');
const read = (X) => X.page.call('clipshare.testRead');
const copy = (X, args) => X.page.call('clipshare.testCopy', { source: 'veyra', ...args });
const tag = () => randomBytes(4).toString('hex');

/** Copies on |from| and waits for |to|'s clipboard to change; the time it took (ms) or -1. */
/** Stages |png| on |X| in parts (one bridge request holds at most 64 KiB). */
async function stage(X, png) {
  const b64 = png.toString('base64');
  let r = await X.page.call('clipshare.testStagePng', { reset: true });
  for (let i = 0; i < b64.length; i += 40000) r = await X.page.call('clipshare.testStagePng', { data: b64.slice(i, i + 40000) });
  return r.bytes === png.length;
}
async function sendAndTime(from, to, args, ms = 30000) {
  const before = (await read(to)).writes;
  const t0 = performance.now();
  const r = await copy(from, args);
  if (r.error) return -1;
  let writes = before;
  const ok = await to.page.until(async () => (writes = (await read(to)).writes) > before, ms, 50);
  return ok ? Math.round(performance.now() - t0) : -1;
}
const median = (xs) => [...xs].sort((a, b) => a - b)[Math.floor(xs.length / 2)];

// ---------------------------------------------------------------------------------------------------- accounts
const reg = await A.page.call('sync.register', { server, username, password: pw, password2: pw });
check(!reg.error, 'A: register accepted', reg.message);
await flowDone(A, 'A: account registered');
check(await idle(A, 90000), 'A: first sync finished');
const aTypes = (await status(A)).profiles?.find((p) => p.current)?.types ?? [];
check(aTypes.includes('clipboard'), '"Universal clipboard" is on for the profile by default', JSON.stringify(aTypes));
const sin = await B.page.call('sync.signIn', { server, username, password: pw });
check(!sin.error, 'B: sign-in accepted', sin.message);
await flowDone(B, 'B: signed in');
check(await idle(B, 90000), 'B: first sync finished');
const sa = await clip(A);
const sb = await clip(B);
check(sa.syncing && sa.watching && sb.syncing && sb.watching, 'both devices watch the clipboard', JSON.stringify([sa, sb]));
check(sa.otherApps === false, '"Also share copies from other apps" is off by default');

// ---------------------------------------------------------------------------------------------------- text and links
const t1 = `hello from A ${tag()} مرحبا 👋`;
let ms = await sendAndTime(A, B, { text: t1 });
check(ms >= 0 && (await read(B)).text === t1, 'text copied on A lands on B\'s clipboard (UTF-8 intact)', `ms=${ms} text=${(await read(B)).text}`);
if (ms < 0) {
  await diag(A);
  await diag(B);
}
const bs = await clip(B);
// Both instances run on this machine: the sender's name is this platform's ("PC" on Windows, "Mac" on macOS).
const here = process.platform === 'darwin' ? 'Mac' : 'PC';
check(bs.lastApply === 'apply' && bs.lastFrom === here, `B: applied, from "${here}"`, JSON.stringify(bs));
check(await B.side.until(async () => B.side.js(`document.body.innerText.includes('Copied on your ${here}')`), 8000, 250), 'B: the first-time hint shows in the sidebar');
const link = `https://example.com/path?q=${tag()}`;
ms = await sendAndTime(B, A, { text: link });
check(ms >= 0 && (await read(A)).text === link, 'a link copied on B lands on A', `ms=${ms}`);
check((await clip(A)).lastFrom === here, `A: from "${here}"`);

// Latency, five copies each way.
const ab = [];
const ba = [];
for (let i = 0; i < 5; i++) {
  ab.push(await sendAndTime(A, B, { text: `A->B ${i} ${tag()}` }));
  await sleep(400);
  ba.push(await sendAndTime(B, A, { text: `B->A ${i} ${tag()}` }));
  await sleep(400);
}
console.log(`LATENCY A->B ms: ${ab.join(' ')} (median ${median(ab)})`);
console.log(`LATENCY B->A ms: ${ba.join(' ')} (median ${median(ba)})`);
check(ab.every((x) => x >= 0 && x < 5000) && ba.every((x) => x >= 0 && x < 5000), 'every copy arrived within 5 s');

// ---------------------------------------------------------------------------------------------------- images
// 640 x 400 noise: about 750 KB as PNG (chunked records), exact pixels expected.
const noise = randomBytes(640 * 400 * 3);
const png = makePng(640, 400, (x, y) => noise.subarray((y * 640 + x) * 3, (y * 640 + x) * 3 + 3));
check(await stage(A, png), 'A: image staged');
ms = await sendAndTime(A, B, { stagedPng: true }, 60000);
if (ms < 0) console.log('      ' + JSON.stringify([await clip(A), await clip(B)]));
let got = await read(B);
let img = got.png ? readPng(Buffer.from(got.png, 'base64')) : null;
check(ms >= 0 && img?.w === 640 && img?.h === 400, `an image (${Math.round(png.length / 1024)} KB, chunked) copied on A lands on B`, `ms=${ms} bytes=${got.pngBytes} ${img?.w}x${img?.h}`);
if (img?.rgb) {
  let same = true;
  for (const [x, y] of [[0, 0], [639, 399], [320, 200], [17, 311], [600, 3]]) {
    const want = [...noise.subarray((y * 640 + x) * 3, (y * 640 + x) * 3 + 3)];
    if (img.rgb(x, y).join() !== want.join()) same = false;
  }
  check(same, 'B: the image\'s pixels are exact');
}
console.log(`LATENCY image ${Math.round(png.length / 1024)} KB A->B ms: ${ms}`);
// 5000 x 1200 gradient: wider than 4096 px, scaled down by the sender.
const wide = makePng(5000, 1200, (x, y) => [x % 256, y % 256, (x + y) % 256]);
check(await stage(B, wide), 'B: image staged');
ms = await sendAndTime(B, A, { stagedPng: true }, 60000);
if (ms < 0) console.log('      ' + JSON.stringify([await clip(B), await clip(A)]));
got = await read(A);
img = got.png ? readPng(Buffer.from(got.png, 'base64')) : null;
check(ms >= 0 && img?.w === 4096 && Math.abs(img?.h - 983) <= 1, 'a 5000 x 1200 image arrives scaled to 4096 px wide', `ms=${ms} ${img?.w}x${img?.h} bytes=${got.pngBytes}`);

// ---------------------------------------------------------------------------------------------------- exclusions
async function notShared(args, decision, what) {
  const before = (await read(B)).writes;
  const r = await copy(A, { text: `secret ${tag()}`, ...args });
  await sleep(3000);
  await idle(A, 20000);
  await sleep(1500);
  check(r.lastShare === decision && (await read(B)).writes === before, what, `${JSON.stringify(r).slice(0, 200)} writes ${before}->${(await read(B)).writes}`);
}
await notShared({ privateWindow: true }, 'private', 'a copy in a private window is not shared');
await notShared({ excluded: true }, 'excluded', 'a copy by the password manager is not shared');
await notShared({ source: 'concealed' }, 'concealed', 'a copy marked concealed (password field) is not shared');
await notShared({ source: 'other' }, 'other_app', 'a copy from another app is not shared by default');
const on = await A.page.call('clipshare.setOtherApps', { on: true });
check(on.otherApps === true, 'A: "Also share copies from other apps" on');
const other = `from another app ${tag()}`;
ms = await sendAndTime(A, B, { source: 'other', text: other });
check(ms >= 0 && (await read(B)).text === other, 'with the option on, a copy from another app is shared');
await A.page.call('clipshare.setOtherApps', { on: false });
await notShared({ source: 'concealed' }, 'concealed', 'with the option on or off, concealed copies never go');

// ---------------------------------------------------------------------------------------------------- local copy wins
// A copies; B copies something itself (from another app: not shared) before A's item arrives.
const local = `B's own ${tag()}`;
const appliedBefore = (await clip(B)).applied;
await copy(A, { text: `older remote ${tag()}` });
await copy(B, { source: 'other', text: local });
await B.page.until(async () => (await clip(B)).lastApply === 'local_newer', 20000, 200);
const bl = await clip(B);
check(bl.lastApply === 'local_newer' && bl.applied === appliedBefore && (await read(B)).text === local, 'a remote item older than a local copy does not overwrite it', JSON.stringify(bl));

// ---------------------------------------------------------------------------------------------------- expiry and the switch
const bProfile = (await status(B)).profiles?.find((p) => p.current);
const off = await B.page.call('sync.setProfileSync', { dir: bProfile.dir, enabled: true, types: bProfile.types.filter((t) => t !== 'clipboard') });
check(!off.error && !(off.profiles?.find((p) => p.current)?.types ?? []).includes('clipboard'), 'B: "Universal clipboard" switched off', JSON.stringify(off).slice(0, 200));
check((await clip(B)).syncing === false, 'B: not syncing the clipboard');
const late = `late ${tag()}`;
const wBefore = (await read(B)).writes;
await copy(A, { text: late });
check(await idle(A, 30000), 'A: uploaded');
await sleep(4000);
check((await read(B)).writes === wBefore, 'B: with the switch off nothing arrives');
// Wait past the (shortened) lifetime, then switch on again: the item is still on the server but too old.
await sleep(lifetimeMs + 1000);
const back = await B.page.call('sync.setProfileSync', { dir: bProfile.dir, enabled: true, types: bProfile.types });
check(!back.error, 'B: switched on again');
await B.page.until(async () => (await clip(B)).lastApply === 'expired', 30000);
check((await clip(B)).lastApply === 'expired' && (await read(B)).writes === wBefore, 'B: an item older than its lifetime is not applied', JSON.stringify(await clip(B)));
const fresh = `fresh ${tag()}`;
ms = await sendAndTime(A, B, { text: fresh });
check(ms >= 0 && (await read(B)).text === fresh, 'B: a new copy arrives again', `ms=${ms}`);

// ---------------------------------------------------------------------------------------------------- clean up
const del = await A.page.call('sync.deleteAccount', { password: pw });
check(!del.error, 'A: delete accepted', del.message);
await flowDone(A, 'A: account deleted');
check(await B.page.until(async () => (await status(B)).state === 'removed', 60000), 'B: removed after the account was deleted');
check((await clip(B)).syncing === false, 'B: the clipboard is no longer shared');
process.exit(failed ? 1 : 0);
