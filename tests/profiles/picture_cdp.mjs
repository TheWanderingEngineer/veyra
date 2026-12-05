// Drives the profile picture editor of a Veyra test build over its test-only CDP port (TST-003) for
// tests/profiles/picture_e2e.ps1:  node picture_cdp.mjs <port> <work dir> [shotsDir]
// PRF-003: Settings > Profiles > Customize > Picture opens the editor; files that are not images or have too many
// pixels are refused by their header; a PNG is chosen (DOM.setFileInputFiles, the path a file dialog would give),
// moved and zoomed with the pointer, the wheel and the keyboard, saved; the browser holds a 256 x 256 WebP data
// URL; the sidebar footer, the profile menu and Settings show it; a private window shows the letters; dropping a
// file on the editor works; Remove brings the letters back. Prints "PASS|FAIL <what>" lines, exits 1 on a failure.
// Nothing touches the desktop: input goes to the page through CDP.
import { mkdirSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { deflateSync } from 'node:zlib';

const [port, workDir, shotsDir = ''] = process.argv.slice(2);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const check = (ok, what, detail = '') => {
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}${detail ? ` (${detail})` : ''}`);
  if (!ok) failed++;
  return ok;
};
if (shotsDir) mkdirSync(shotsDir, { recursive: true });
mkdirSync(workDir, { recursive: true });

// ---------------------------------------------------------------- test images

const crcTable = Array.from({ length: 256 }, (_, n) => {
  let c = n;
  for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
  return c >>> 0;
});
const crc32 = (buf) => {
  let c = 0xffffffff;
  for (const b of buf) c = crcTable[(c ^ b) & 255] ^ (c >>> 8);
  return (c ^ 0xffffffff) >>> 0;
};
function chunk(type, data) {
  const out = Buffer.alloc(12 + data.length);
  out.writeUInt32BE(data.length, 0);
  out.write(type, 4, 'latin1');
  data.copy(out, 8);
  out.writeUInt32BE(crc32(out.subarray(4, 8 + data.length)), 8 + data.length);
  return out;
}
/** An RGB PNG of |w| x |h|; |pixel(x, y)| gives [r, g, b]. */
function png(w, h, pixel) {
  const raw = Buffer.alloc((w * 3 + 1) * h);
  for (let y = 0; y < h; y++) {
    raw[y * (w * 3 + 1)] = 0;
    for (let x = 0; x < w; x++) raw.set(pixel(x, y), y * (w * 3 + 1) + 1 + x * 3);
  }
  const ihdr = Buffer.alloc(13);
  ihdr.writeUInt32BE(w, 0);
  ihdr.writeUInt32BE(h, 4);
  ihdr[8] = 8; // bit depth
  ihdr[9] = 2; // RGB
  return Buffer.concat([Buffer.from([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a]), chunk('IHDR', ihdr), chunk('IDAT', deflateSync(raw)), chunk('IEND', Buffer.alloc(0))]);
}
// A landscape "photo": a warm sky gradient, a sun, and rolling hills, so the crop is easy to see.
const W = 1200;
const H = 800;
const photo = png(W, H, (x, y) => {
  const t = y / H;
  let c = [Math.round(255 - 70 * t), Math.round(170 + 40 * t), Math.round(120 + 110 * t)];
  const sun = Math.hypot(x - 760, y - 300);
  if (sun < 120) c = [255, 236, 180];
  else if (sun < 150) c = c.map((v, i) => Math.round(v + ([255, 236, 180][i] - v) * (1 - (sun - 120) / 30)));
  const hill = 560 + 60 * Math.sin(x / 140) + 30 * Math.sin(x / 47);
  if (y > hill) c = [Math.round(46 + 30 * Math.sin(x / 90)), Math.round(92 + (y - hill) / 6), 74];
  return c;
});
const photoPath = join(workDir, 'landscape.png');
writeFileSync(photoPath, photo);
// Portrait, for the drop test.
const portraitPath = join(workDir, 'portrait.png');
writeFileSync(portraitPath, png(300, 500, (x, y) => [40 + ((x * 3) % 200), 60 + ((y * 2) % 180), 200]));
// Not an image, though named like one.
const fakePath = join(workDir, 'notes.png');
writeFileSync(fakePath, 'These are my notes, not a picture.\n'.repeat(20));
// A PNG header announcing 20000 x 20000 pixels (400 megapixels): refused before decoding.
const hugeHeader = png(1, 1, () => [0, 0, 0]);
hugeHeader.writeUInt32BE(20000, 16);
hugeHeader.writeUInt32BE(20000, 20);
const hugePath = join(workDir, 'huge.png');
writeFileSync(hugePath, hugeHeader);

// ---------------------------------------------------------------- CDP

const targets = async () => (await fetch(`http://127.0.0.1:${port}/json/list`)).json();
class Page {
  static async open(find, ms = 20000) {
    for (let waited = 0; waited < ms; waited += 200) {
      try {
        const t = (await targets()).filter((x) => x.type === 'page').find(find);
        if (t) return await new Page(t).connect();
      } catch {
        /* Not up yet. */
      }
      await sleep(200);
    }
    throw new Error('target not found');
  }
  constructor(target) {
    this.target = target;
    this.seq = 0;
    this.pending = new Map();
  }
  async connect() {
    this.ws = new WebSocket(this.target.webSocketDebuggerUrl);
    await new Promise((res, rej) => ((this.ws.onopen = res), (this.ws.onerror = rej)));
    this.ws.onmessage = (m) => {
      const msg = JSON.parse(m.data);
      const p = msg.id && this.pending.get(msg.id);
      if (!p) return;
      this.pending.delete(msg.id);
      msg.error ? p.rej(new Error(JSON.stringify(msg.error))) : p.res(msg.result);
    };
    return this;
  }
  send(method, params = {}) {
    return new Promise((res, rej) => {
      const id = ++this.seq;
      this.pending.set(id, { res, rej });
      this.ws.send(JSON.stringify({ id, method, params }));
    });
  }
  async js(expression) {
    const r = await this.send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true, userGesture: true });
    if (r.exceptionDetails) throw new Error(JSON.stringify(r.exceptionDetails).slice(0, 400));
    return r.result.value;
  }
  async until(expr, ms = 8000) {
    for (let waited = 0; waited < ms; waited += 100) {
      try {
        if (await this.js(expr)) return true;
      } catch {
        /* Reloading. */
      }
      await sleep(100);
    }
    return false;
  }
  bridge(cmd, args = {}) {
    return this.js(`new Promise((res) => window.cefQuery({ request: JSON.stringify({ v: 1, cmd: ${JSON.stringify(cmd)}, args: ${JSON.stringify(args)} }),
      persistent: false, onSuccess: (r) => { try { res(JSON.parse(r)); } catch { res(r || true); } }, onFailure: (c, m) => res({ error: c + ' ' + m }) }))`);
  }
  rect(selector) {
    return this.js(`(() => { const e = document.querySelector(${JSON.stringify(selector)}); if (!e) return null;
      e.scrollIntoView({ block: 'nearest' }); const r = e.getBoundingClientRect(); return { x: r.left, y: r.top, width: r.width, height: r.height }; })()`);
  }
  async mouse(type, x, y, extra = {}) {
    await this.send('Input.dispatchMouseEvent', { type, x, y, button: 'left', ...extra });
  }
  async click(selector) {
    const r = await this.rect(selector);
    if (!r) return false;
    const x = r.x + r.width / 2;
    const y = r.y + r.height / 2;
    await this.mouse('mouseMoved', x, y, { button: 'none' });
    await this.mouse('mousePressed', x, y, { clickCount: 1, buttons: 1 });
    await this.mouse('mouseReleased', x, y, { clickCount: 1 });
    await sleep(300);
    return true;
  }
  async key(key, code, vk, text) {
    await this.send('Input.dispatchKeyEvent', { type: text ? 'keyDown' : 'rawKeyDown', key, code, windowsVirtualKeyCode: vk, text });
    await this.send('Input.dispatchKeyEvent', { type: 'keyUp', key, code, windowsVirtualKeyCode: vk });
    await sleep(60);
  }
  async setFile(selector, path) {
    const { root } = await this.send('DOM.getDocument', { depth: -1, pierce: true });
    const { nodeId } = await this.send('DOM.querySelector', { nodeId: root.nodeId, selector });
    if (!nodeId) return false;
    await this.send('DOM.setFileInputFiles', { nodeId, files: [path] });
    return true;
  }
  async shot(name, clip) {
    if (!shotsDir) return;
    const params = { format: 'png' };
    if (clip) params.clip = { ...clip, scale: clip.scale ?? 2 };
    const r = await this.send('Page.captureScreenshot', params);
    writeFileSync(join(shotsDir, `${name}.png`), Buffer.from(r.data, 'base64'));
    console.log(`shot  ${name}.png`);
  }
  close() {
    this.ws.close();
  }
}

/** Width and height of a WebP, PNG or JPEG from its header. */
function dims(buf) {
  if (buf.subarray(0, 4).toString('latin1') === 'RIFF') {
    const kind = buf.subarray(12, 16).toString('latin1');
    if (kind === 'VP8 ') return [buf.readUInt16LE(26) & 0x3fff, buf.readUInt16LE(28) & 0x3fff];
    if (kind === 'VP8L') {
      const v = buf.readUInt32LE(21);
      return [(v & 0x3fff) + 1, ((v >>> 14) & 0x3fff) + 1];
    }
    if (kind === 'VP8X') return [1 + buf.readUIntLE(24, 3), 1 + buf.readUIntLE(27, 3)];
  }
  if (buf[0] === 0x89) return [buf.readUInt32BE(16), buf.readUInt32BE(20)];
  return null;
}

// ---------------------------------------------------------------- run

const sidebar = await Page.open((t) => t.url.startsWith('veyra://ui/'));
check(await sidebar.until(`!!document.querySelector('.footer .profile .avatar')`), 'footer avatar shown');
check(await sidebar.js(`!document.querySelector('.footer .profile img')`), 'no picture at first (letters)');
const setTheme = async (theme) => {
  await sidebar.bridge('settings.set', { key: 'appearance.theme', value: theme });
  await sleep(600);
};
await setTheme('light');

const before = new Set((await targets()).map((t) => t.id));
await sidebar.bridge('tabs.new', { url: 'veyra://settings/#profiles' });
const page = await Page.open((t) => !before.has(t.id) && t.url.startsWith('veyra://settings'));
await page.send('DOM.enable');
check(await page.until(`!!document.querySelector('#profile-list')`, 10000), 'settings: profiles section');
await page.click('button[aria-label="Customize Default"]');
check(await page.until(`!!document.getElementById('picture-choose-1')`), 'customize: picture row');
check(await page.js(`document.getElementById('picture-choose-1').textContent.trim() === 'Add picture…'`), 'button says "Add picture…"');
await page.click('#picture-choose-1');
check(await page.until(`!!document.querySelector('dialog.picture-dialog[open]')`), 'editor opens');
check(await page.until(`document.activeElement?.classList.contains('drop')`, 2000), 'focus on "Choose an image"');
await sleep(400);
const dialogClip = async () => {
  const r = await page.rect('dialog.picture-dialog');
  return r && { x: r.x - 24, y: r.y - 24, width: r.width + 48, height: r.height + 48 };
};
await page.shot('editor-empty-light', await dialogClip());

// Refused files: not an image, too many pixels. The dialog stays empty and says why.
await page.setFile('#picture-file', fakePath);
check(await page.until(`/not a PNG, JPEG, WebP or GIF/.test(document.querySelector('.picture-dialog .error')?.textContent ?? '')`), 'a text file named .png is refused');
await page.setFile('#picture-file', hugePath);
check(await page.until(`/megapixels/.test(document.querySelector('.picture-dialog .error')?.textContent ?? '')`), 'a 400-megapixel header is refused before decoding');
check(await page.js(`!document.getElementById('picture-crop')`), 'still no image in the editor');

// The landscape.
await page.setFile('#picture-file', photoPath);
check(await page.until(`!!document.getElementById('picture-crop')`, 8000), 'image loaded into the crop area');
check(await page.until(`document.activeElement?.id === 'picture-crop'`, 2000), 'focus moves to the crop area');
check(await page.js(`(document.querySelector('.picture-dialog .error')?.textContent ?? '') === ''`), 'error cleared');
const zoomText = () => page.js(`document.getElementById('picture-zoom').getAttribute('aria-valuetext')`);
check((await zoomText()) === '100 %', 'zoom starts at 100 %', await zoomText());
const crop = await page.rect('#picture-crop');
const cx = crop.x + crop.width / 2;
const cy = crop.y + crop.height / 2;
const previewPixels = () =>
  page.js(`(() => { const c = document.querySelector('.preview[data-size="56"] canvas'); const d = c.getContext('2d').getImageData(0, 0, c.width, c.height).data;
    let s = 0; for (let i = 0; i < d.length; i += 97) s = (s * 31 + d[i]) >>> 0; return s; })()`);
const p0 = await previewPixels();
// Wheel zoom around the centre.
await page.send('Input.dispatchMouseEvent', { type: 'mouseWheel', x: cx, y: cy, deltaX: 0, deltaY: -400 });
await sleep(300);
const zoomed = await zoomText();
check(parseInt(zoomed, 10) > 100, 'the wheel zooms in', zoomed);
// Drag to the left: the image moves.
await page.mouse('mouseMoved', cx, cy, { button: 'none' });
await page.mouse('mousePressed', cx, cy, { clickCount: 1, buttons: 1 });
for (let i = 1; i <= 8; i++) await page.mouse('mouseMoved', cx - i * 10, cy + i * 3, { buttons: 1 });
await page.mouse('mouseReleased', cx - 80, cy + 24, { clickCount: 1 });
await sleep(250);
const p1 = await previewPixels();
check(p1 !== p0, 'dragging moves the picture (the preview changed)');
// Keyboard: + zooms, arrows move, 0 resets.
await page.js(`document.getElementById('picture-crop').focus()`);
await page.key('+', 'Equal', 187, '+');
await page.key('+', 'Equal', 187, '+');
const zk = await zoomText();
check(parseInt(zk, 10) > parseInt(zoomed, 10), '+ zooms in', zk);
await page.key('ArrowRight', 'ArrowRight', 39);
await page.key('0', 'Digit0', 48, '0');
check((await zoomText()) === '100 %', '0 resets', await zoomText());
check(await page.js(`[...document.querySelectorAll('.picture-dialog button')].find((b) => b.textContent.trim() === 'Reset').disabled`), 'Reset is off when nothing to reset');
// Slider: set it by keyboard (End = most zoom), then back a little.
await page.js(`document.getElementById('picture-zoom').focus()`);
await page.key('End', 'End', 35);
check(parseInt(await zoomText(), 10) >= 790, 'slider End: 800 %', await zoomText());
await page.key('Home', 'Home', 36);
for (let i = 0; i < 3; i++) await page.key('PageUp', 'PageUp', 33);
const zs = await zoomText();
check(parseInt(zs, 10) > 100 && parseInt(zs, 10) < 800, 'slider steps', zs);
// A final placement: from the start, zoom 1.2x and move towards the sun.
await page.js(`document.getElementById('picture-crop').focus()`);
await page.key('0', 'Digit0', 48, '0');
check((await zoomText()) === '100 %', 'reset before the final placement', await zoomText());
for (let i = 0; i < 2; i++) await page.key('+', 'Equal', 187, '+');
for (let i = 0; i < 3; i++) await page.send('Input.dispatchKeyEvent', { type: 'rawKeyDown', key: 'ArrowLeft', code: 'ArrowLeft', windowsVirtualKeyCode: 37, modifiers: 8 });
await page.send('Input.dispatchKeyEvent', { type: 'keyUp', key: 'ArrowLeft', code: 'ArrowLeft', windowsVirtualKeyCode: 37, modifiers: 8 });
await page.mouse('mouseMoved', 1, 1, { button: 'none' });
await page.js('document.activeElement?.blur()');
await sleep(300);
await page.shot('editor-crop-light', await dialogClip());
await setTheme('dark');
await sleep(300);
await page.shot('editor-crop-dark', await dialogClip());
await setTheme('light');

// Save.
await page.click('.picture-dialog button.primary');
check(await page.until(`!document.querySelector('dialog.picture-dialog')`, 8000), 'Save closes the editor');
check(await page.until(`document.querySelector('#profile-list .big img')?.src.startsWith('data:image/webp;base64,')`, 4000), 'settings row shows the picture');
check(await page.until(`document.getElementById('picture-choose-1')?.textContent.trim() === 'Change…'`), 'button says "Change…"');
check(await page.until(`document.activeElement?.id === 'picture-choose-1'`, 2000), 'focus back on the button');
const list = await page.bridge('profiles.list');
const pic = list?.profiles?.find((p) => p.id === 1)?.picture ?? '';
check(pic.startsWith('data:image/webp;base64,'), 'stored as a WebP data URL', pic.slice(0, 30));
const bytes = Buffer.from(pic.slice(pic.indexOf(',') + 1), 'base64');
const d = dims(bytes);
check(d && d[0] === 256 && d[1] === 256, 'stored picture is 256 x 256', JSON.stringify(d));
check(bytes.length <= 24 * 1024, 'stored picture is at most 24 KiB', `${bytes.length} bytes, data URL ${pic.length} chars`);
check(!bytes.includes(Buffer.from('Exif')) && !bytes.includes(Buffer.from('XMP ')), 'no metadata chunks');
console.log(`INFO  picture: ${bytes.length} bytes WebP, data URL ${pic.length} characters`);

// The footer and the profile menu.
check(await sidebar.until(`document.querySelector('.footer .profile img')?.getAttribute('src') === ${JSON.stringify(pic)}`, 5000), 'footer shows the picture');
const footerShot = async (name) => {
  const r = await sidebar.rect('.footer');
  if (r) await sidebar.shot(name, { x: r.x, y: r.y - 8, width: r.width, height: r.height + 16, scale: 3 });
};
await sidebar.js('document.activeElement?.blur()');
await footerShot('footer-light');
await setTheme('dark');
await footerShot('footer-dark');
await page.shot('settings-profiles-dark');
await setTheme('light');
await page.shot('settings-profiles-light');
await sidebar.click('.footer .profile');
check(await sidebar.until(`!!document.querySelector('#profiles-menu img')`, 3000), 'profile menu shows the picture');
const menu = await sidebar.rect('#profiles-menu');
if (menu) await sidebar.shot('menu-light', { x: menu.x - 8, y: menu.y - 8, width: menu.width + 16, height: menu.height + 16, scale: 2 });
await sidebar.key('Escape', 'Escape', 27);

// A private window shows the letters (as before pictures).
const beforePrivate = new Set((await targets()).map((t) => t.id));
await sidebar.bridge('window.newPrivate');
let priv = null;
try {
  priv = await Page.open((t) => !beforePrivate.has(t.id) && t.url.startsWith('veyra://ui/'), 10000);
} catch {
  /* Checked below. */
}
if (check(!!priv, 'private window opened')) {
  check(await priv.until(`document.documentElement.hasAttribute('data-private') && !!document.querySelector('.footer .profile .avatar')`, 8000), 'private sidebar ready');
  check(await priv.js(`!document.querySelector('.footer .profile img')`), 'private window: letters, no picture');
  await priv.bridge('window.close').catch(() => {});
  priv.close();
}

// Drag and drop onto the editor (CDP drag events with a file, as from the file manager).
await page.click('#picture-choose-1');
check(await page.until(`!!document.querySelector('dialog.picture-dialog[open]')`), 'editor opens again');
const dz = await page.rect('dialog.picture-dialog .stage');
const at = { x: dz.x + dz.width / 2, y: dz.y + dz.height / 2 };
const data = { items: [], files: [portraitPath], dragOperationsMask: 1 };
try {
  for (const type of ['dragEnter', 'dragOver']) await page.send('Input.dispatchDragEvent', { type, ...at, data });
  check(await page.until(`document.querySelector('dialog.picture-dialog')?.classList.contains('over')`, 1500), 'drag over: the dialog shows the drop ring');
  await sleep(200);
  await page.shot('editor-dragover-light', await dialogClip());
  await page.send('Input.dispatchDragEvent', { type: 'drop', ...at, data });
  check(await page.until(`!!document.getElementById('picture-crop')`, 8000), 'dropped file loads into the editor');
} catch (e) {
  check(false, 'drag and drop', String(e).slice(0, 200));
}
// Cancel keeps the saved picture.
await page.key('Escape', 'Escape', 27);
check(await page.until(`!document.querySelector('dialog.picture-dialog')`, 3000), 'Escape closes the editor');
const still = (await page.bridge('profiles.list'))?.profiles?.find((p) => p.id === 1)?.picture;
check(still === pic, 'cancel keeps the saved picture');

// Remove.
await page.click('#picture-remove-1');
check(await page.until(`!document.querySelector('#profile-list .big img')`, 4000), 'remove: settings shows the letters');
check(await sidebar.until(`!document.querySelector('.footer .profile img') && /\\S/.test(document.querySelector('.footer .profile .avatar').textContent)`, 4000), 'remove: footer shows the letters');
const after = (await page.bridge('profiles.list'))?.profiles?.find((p) => p.id === 1)?.picture;
check(after === '', 'remove: stored picture is empty');
check(await page.until(`document.activeElement?.id === 'picture-choose-1'`, 2000), 'remove: focus on "Add picture…"');
// The browser refuses a forged picture (wrong signature) from the page.
const forged = await page.bridge('profiles.setPicture', { id: 1, picture: 'data:image/webp;base64,' + Buffer.from('not a webp at all').toString('base64') });
check(typeof forged?.error === 'string' && forged.error.startsWith('400'), 'browser refuses a forged picture', JSON.stringify(forged).slice(0, 120));

page.close();
sidebar.close();
console.log(failed ? `FAILED ${failed}` : 'ALL PASSED');
process.exit(failed ? 1 : 0);
