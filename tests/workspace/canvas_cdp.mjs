// Drives the Canvas page (WRK-003) of a Veyra test build over its test-only CDP port (TST-003), for
// tests/workspace/canvas_e2e.ps1 (Windows) and canvas_e2e_mac.sh:
//   node canvas_cdp.mjs <port> <win|mac> <main|restart>
// Input is DevTools Input events into the page (mouse, wheel, keys) and bridge commands from the sidebar, never OS
// input. Covers:
//  - a new canvas opens from workspace.open (title, tab icon), shapes, an arrow bound to two shapes, a sticky note
//    and text boxes made with the tools by mouse;
//  - rich text: typing, Ctrl/Cmd+B, heading (Ctrl/Cmd+Alt+1), "- " starts a list, the format bar's color, all
//    stored as the JSON model (never HTML);
//  - a connector follows a moved shape (stored binding and the drawn line);
//  - undo / redo of a delete (the binding comes back);
//  - pan (wheel, middle button, Space-drag) and zoom (Ctrl+wheel, zoom to fit), the view kept across a reload;
//  - the document title from the page's title field;
//  - persistence across a reload and (phase "restart") a browser restart;
//  - two tabs on one document stay in step both ways;
//  - bad stored data never breaks the page (damaged objects left out, a newer version opens read-only);
//  - 1,200 objects: culling keeps the DOM small, panning stays smooth;
//  - export: PNG and SVG files are made (the download itself is intercepted, nothing is written to disk);
//  - list shortcuts ("- ", "* ", "• ", "1. ", "1) ", "1- "), Enter continuing and ending a list, Enter after "1- milk",
//    one undo taking a shortcut back; a text box resized by its side handle (rewraps), also while editing; a note by its corner.
// Prints "PASS|FAIL <what>" and "INFO <what>" lines; exits 1 on any failure.
const [port, platform, phase = 'main'] = process.argv.slice(2);
const mac = platform === 'mac';
const MOD = mac ? 4 : 2;
const ALT = 1;
const SHIFT = 8;
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const check = (ok, what, detail = '') => {
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}${!ok && detail ? ` (${detail})` : ''}`);
  if (!ok) failed++;
  return ok;
};
const info = (what) => console.log(`INFO  ${what}`);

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
  const errors = [];
  ws.onmessage = (m) => {
    const msg = JSON.parse(m.data);
    if (msg.id && pending.has(msg.id)) {
      const p = pending.get(msg.id);
      pending.delete(msg.id);
      msg.error ? p.rej(new Error(JSON.stringify(msg.error))) : p.res(msg.result);
    } else if (msg.method === 'Runtime.exceptionThrown') {
      errors.push(msg.params.exceptionDetails?.exception?.description ?? msg.params.exceptionDetails?.text);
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
  const close = () => ws.close();
  return { ws, send, js, call, close, errors };
}
const until = async (fn, ms = 10000) => {
  for (let waited = 0; waited < ms; waited += 100) {
    try {
      const v = await fn();
      if (v) return v;
    } catch {
      /* Not yet / reloading. */
    }
    await sleep(100);
  }
  return false;
};
const pageTargets = async (prefix) => (await targets()).filter((x) => x.type === 'page' && x.url.startsWith(prefix));

let sidebarTarget;
await until(async () => (sidebarTarget = (await pageTargets('veyra://ui/'))[0]), 20000);
if (!sidebarTarget) {
  console.log('FAIL  sidebar target');
  process.exit(1);
}
const sb = await connect(sidebarTarget);
await until(() => sb.js(`!!document.querySelector('.tabs .new-tab')`), 20000);
const activeTab = () =>
  sb.js(`(() => { const r = document.querySelector('.tabs .tab.active[data-key^="t"]'); return r ? Number(r.dataset.key.slice(1)) : 0; })()`);

/** A canvas page: its CDP connection plus input helpers. */
async function page(id, skip = new Set()) {
  const url = `veyra://canvas/?id=${id}`;
  const t = await until(async () => (await pageTargets(url)).find((x) => !skip.has(x.id)), 15000);
  if (!t) return null;
  const c = await connect(t);
  c.targetId = t.id;
  await c.send('Runtime.enable');
  const ok = await until(() => c.js(`!!document.querySelector('.vp') && !!document.querySelector('.bar.tools')`), 15000);
  if (!ok) return null;
  const mouse = (type, x, y, extra = {}) => c.send('Input.dispatchMouseEvent', { type, x, y, ...extra });
  const BTN = { left: 1, right: 2, middle: 4 };
  c.click = async (x, y, mods = 0) => {
    await mouse('mouseMoved', x, y, { modifiers: mods });
    await mouse('mousePressed', x, y, { button: 'left', buttons: 1, clickCount: 1, modifiers: mods });
    await mouse('mouseReleased', x, y, { button: 'left', buttons: 0, clickCount: 1, modifiers: mods });
    await sleep(60);
  };
  c.drag = async (x1, y1, x2, y2, button = 'left', mods = 0) => {
    await mouse('mouseMoved', x1, y1, { modifiers: mods });
    await mouse('mousePressed', x1, y1, { button, buttons: BTN[button], clickCount: 1, modifiers: mods });
    const steps = 12;
    for (let i = 1; i <= steps; i++) {
      await mouse('mouseMoved', x1 + ((x2 - x1) * i) / steps, y1 + ((y2 - y1) * i) / steps, { button, buttons: BTN[button], modifiers: mods });
      await sleep(16);
    }
    await mouse('mouseReleased', x2, y2, { button, buttons: 0, clickCount: 1, modifiers: mods });
    await sleep(80);
  };
  c.wheel = (x, y, deltaX, deltaY, mods = 0) => mouse('mouseWheel', x, y, { deltaX, deltaY, modifiers: mods });
  /** A key without text (shortcuts, tools); |commands| for editing commands the Mac browser would run. */
  c.key = async (k, code, vk, mods = 0, commands) => {
    await c.send('Input.dispatchKeyEvent', { type: 'rawKeyDown', key: k, code, windowsVirtualKeyCode: vk, modifiers: mods, ...(commands ? { commands } : {}) });
    await c.send('Input.dispatchKeyEvent', { type: 'keyUp', key: k, code, windowsVirtualKeyCode: vk, modifiers: mods });
    await sleep(40);
  };
  c.letter = (ch, mods = 0) => c.key(ch, `Key${ch.toUpperCase()}`, ch.toUpperCase().charCodeAt(0), mods);
  c.type = async (text) => {
    for (const ch of text) {
      const code = ch === ' ' ? 'Space' : ch === '-' ? 'Minus' : /[a-z]/i.test(ch) ? `Key${ch.toUpperCase()}` : '';
      const vk = ch === ' ' ? 32 : ch === '-' ? 189 : ch === '.' ? 190 : /[a-z0-9]/i.test(ch) ? ch.toUpperCase().charCodeAt(0) : 0;
      await c.send('Input.dispatchKeyEvent', { type: 'keyDown', key: ch, code, windowsVirtualKeyCode: vk, text: ch, unmodifiedText: ch });
      await c.send('Input.dispatchKeyEvent', { type: 'keyUp', key: ch, code, windowsVirtualKeyCode: vk });
    }
    await sleep(60);
  };
  c.escape = () => c.key('Escape', 'Escape', 27);
  c.enter = () => c.send('Input.dispatchKeyEvent', { type: 'keyDown', key: 'Enter', code: 'Enter', windowsVirtualKeyCode: 13, text: '\r' }).then(() =>
    c.send('Input.dispatchKeyEvent', { type: 'keyUp', key: 'Enter', code: 'Enter', windowsVirtualKeyCode: 13 }));
  c.selectAll = () => c.key('a', 'KeyA', 65, MOD, ['selectAll']);
  c.rect = (sel) =>
    c.js(`(() => { const e = document.querySelector(${JSON.stringify(sel)}); if (!e) return null; const r = e.getBoundingClientRect();
      return { x: r.left + r.width / 2, y: r.top + r.height / 2, left: r.left, top: r.top, right: r.right, bottom: r.bottom, width: r.width, height: r.height }; })()`);
  c.clickSel = async (sel) => {
    const r = await c.rect(sel);
    if (!r) return false;
    await c.click(r.x, r.y);
    return true;
  };
  /** The stored document's objects (workspace.get from the page). */
  c.doc = async () => {
    const d = await c.call('workspace.get', { id });
    return typeof d === 'object' && d ? d : null;
  };
  c.objects = async () => (await c.doc())?.data?.objects ?? [];
  /** Waits until the stored objects pass |pred|; returns them (or false). */
  c.stored = (pred, ms = 6000) => until(async () => {
    const o = await c.objects();
    return pred(o) ? o : false;
  }, ms);
  c.view = () =>
    c.js(`(() => { const m = /translate\\(([-\\d.e]+)px, ?([-\\d.e]+)px\\) scale\\(([-\\d.e]+)\\)/.exec(document.querySelector('.world').style.transform);
      return m ? { tx: +m[1], ty: +m[2], z: +m[3] } : null; })()`);
  c.count = (sel = '.world .o') => c.js(`document.querySelectorAll(${JSON.stringify(sel)}).length`);
  c.size = () => c.js(`({ w: innerWidth, h: innerHeight })`);
  return c;
}
const plain = (rich) => (rich ?? []).map((b) => b.r.map((r) => r.t).join('')).join('\n');
const byType = (objs, t) => objs.filter((o) => o.type === t);

// ================================================================ phase main
if (phase === 'main') {
  const opened = await sb.call('workspace.open', { kind: 'canvas' });
  check(typeof opened?.id === 'string' && /^[0-9a-f]{16}$/.test(opened.id), 'workspace.open makes a canvas document', JSON.stringify(opened));
  const id = opened?.id;
  const tab1 = await until(activeTab, 5000);
  const p = id ? await page(id) : null;
  if (!check(!!p, 'the canvas page loads')) process.exit(1);
  check((await p.js('document.title')) === 'Canvas', 'the page title is the document title');
  check(await until(() => p.js(`(document.querySelector('link[rel="icon"]')?.href ?? '').startsWith('data:image/png')`), 3000), 'the tab icon is the canvas icon (PNG data URL)');
  check(await until(() => p.js(`document.querySelector('.vp')?.getAttribute('role') === 'application' && !!document.querySelector('.sr[aria-live]')`), 2000), 'the canvas has a role and a live region');

  const { w, h } = await p.size();
  const cx = Math.round(w / 2);
  const cy = Math.round(h / 2);
  info(`viewport ${w}x${h}`);
  await p.click(cx, cy); // focus the canvas
  // --- shapes and a connector
  await p.letter('r');
  await p.drag(cx - 320, cy - 120, cx - 180, cy - 20);
  let objs = await p.stored((o) => byType(o, 'rect').length === 1);
  check(!!objs, 'R + drag draws a rectangle', JSON.stringify(objs));
  await p.letter('o');
  await p.drag(cx + 160, cy - 120, cx + 300, cy - 20);
  objs = await p.stored((o) => byType(o, 'ellipse').length === 1);
  check(!!objs, 'O + drag draws an ellipse');
  await p.letter('a');
  await p.drag(cx - 250, cy - 70, cx + 230, cy - 70);
  objs = await p.stored((o) => byType(o, 'line').length === 1);
  const rect0 = objs && byType(objs, 'rect')[0];
  const ell = objs && byType(objs, 'ellipse')[0];
  const line0 = objs && byType(objs, 'line')[0];
  check(!!line0 && line0.a.id === rect0?.id && line0.b.id === ell?.id, 'A + drag from shape to shape: an arrow bound to both', JSON.stringify(line0));
  check(line0?.hb === 'arrow', 'the arrow has a head at its end');
  const lineBox0 = await p.rect('.world .o.line');
  // --- the connector follows a moved shape
  await p.escape();
  await p.letter('v');
  await p.drag(cx - 250, cy - 60, cx - 250, cy + 140);
  objs = await p.stored((o) => (byType(o, 'rect')[0]?.y ?? 0) > (rect0?.y ?? 0) + 100);
  const rect1 = objs && byType(objs, 'rect')[0];
  check(!!rect1, 'dragging the rectangle moves it', JSON.stringify(rect1));
  check(byType(objs || [], 'line')[0]?.a.id === rect1?.id, 'the arrow stays bound to the moved rectangle');
  const lineBox1 = await p.rect('.world .o.line');
  const rectBox1 = await p.rect('.world .o.rect');
  check(!!lineBox0 && !!lineBox1 && lineBox1.height > lineBox0.height + 100 && lineBox1.bottom > rectBox1.top - 30 && lineBox1.left < rectBox1.right + 30,
    'the drawn arrow follows the rectangle', JSON.stringify({ lineBox0, lineBox1, rectBox1 }));

  // --- a text box: typing and bold
  await p.escape();
  await p.letter('t');
  await p.click(cx + 120, cy + 150);
  check(await until(() => p.js(`document.activeElement?.classList.contains('rt') && document.activeElement.isContentEditable`), 3000), 'the text tool opens an editable text box');
  await p.type('Hello world');
  await p.selectAll();
  await p.letter('b', MOD);
  await p.escape();
  objs = await p.stored((o) => byType(o, 'text').some((t) => plain(t.text) === 'Hello world'));
  const txt = objs && byType(objs, 'text').find((t) => plain(t.text) === 'Hello world');
  check(!!txt, 'typed text is stored', JSON.stringify(byType(objs || (await p.objects()), 'text')));
  check(!!txt && txt.text.every((b) => b.r.every((r) => r.b === true)), 'Ctrl/Cmd+B makes it bold (marks in the model)', JSON.stringify(txt?.text));
  check(!!txt && !JSON.stringify(txt.text).includes('<'), 'no HTML is stored');
  check(await p.js(`[...document.querySelectorAll('.world .o.text .rt')].some((e) => e.textContent.includes('Hello world') && getComputedStyle(e.querySelector('span,b,strong') ?? e).fontWeight >= 600)`),
    'the text box shows bold text');

  // --- a sticky note: heading, list, color from the format bar
  await p.letter('n');
  await p.click(cx - 60, Math.max(120, cy - 260));
  check(await until(() => p.js(`document.activeElement?.classList.contains('rt')`), 3000), 'the sticky tool opens an editable note');
  await p.type('Plan');
  await p.key('1', 'Digit1', 49, MOD | ALT);
  await p.enter();
  await p.type('- first');
  await p.selectAll();
  check(await until(() => p.js(`!document.querySelector('.bar.ctx')?.hidden && !!document.querySelector('.bar.ctx .color')`), 3000), 'the format bar shows while editing');
  await p.clickSel('.bar.ctx .color');
  const swatch = await until(() => p.rect('.sw .s-red'), 2000);
  if (swatch) await p.click(swatch.x, swatch.y);
  check(!!swatch, 'the text color swatches open');
  await p.escape();
  objs = await p.stored((o) => byType(o, 'sticky').some((s) => s.text[0]?.k === 'h1' && s.text[1]?.k === 'ul'));
  const st = objs && byType(objs, 'sticky')[0];
  check(!!st, 'Ctrl/Cmd+Alt+1 makes a heading; "- " starts a bulleted list', JSON.stringify(byType(objs || (await p.objects()), 'sticky')[0]?.text));
  check(!!st && plain(st.text) === 'Plan\nfirst', 'the note keeps its text', JSON.stringify(st?.text));
  check(!!st && st.text.every((b) => b.r.every((r) => r.c === 'red')), 'the format bar colors the selected text', JSON.stringify(st?.text));
  check(await p.js(`!!document.querySelector('.world .o.sticky h1') && !!document.querySelector('.world .o.sticky ul li')`), 'the note shows a heading and a list');

  // --- undo / redo of a delete
  await p.escape();
  const rb = await p.rect('.world .o.rect');
  await p.click(rb.x, rb.y);
  await p.key('Delete', 'Delete', 46);
  objs = await p.stored((o) => byType(o, 'rect').length === 0);
  check(!!objs, 'Delete removes the selected rectangle');
  check(!!objs && !byType(objs, 'line')[0]?.a.id, 'the arrow end becomes free');
  await p.letter('z', MOD);
  objs = await p.stored((o) => byType(o, 'rect').length === 1 && byType(o, 'line')[0]?.a.id === byType(o, 'rect')[0].id);
  check(!!objs, 'Ctrl/Cmd+Z brings the rectangle back, bound again');
  await p.letter('z', MOD | SHIFT);
  check(!!(await p.stored((o) => byType(o, 'rect').length === 0)), 'Ctrl/Cmd+Shift+Z deletes it again');
  await p.letter('z', MOD);
  check(!!(await p.stored((o) => byType(o, 'rect').length === 1)), 'undo again');
  check(await until(async () => (await p.count('.world .o.rect')) === 1, 2000), 'the rectangle is drawn again');

  // --- pan and zoom
  await p.escape();
  const v0 = await p.view();
  const pct0 = await p.js(`document.querySelector('.pct').textContent`);
  await p.wheel(cx, cy, 0, -300, 2); // Ctrl+wheel (pinch arrives the same way)
  const v1 = await until(async () => {
    const v = await p.view();
    return v && v.z > v0.z * 1.2 ? v : false;
  }, 3000);
  check(!!v1, 'Ctrl+wheel zooms in', JSON.stringify({ v0, v1: await p.view() }));
  check(await until(async () => (await p.js(`document.querySelector('.pct').textContent`)) !== pct0, 2000), 'the zoom % follows');
  const va = await p.view();
  await p.wheel(cx, cy, 0, 120);
  const vb = await until(async () => {
    const v = await p.view();
    return v && Math.abs(v.ty - va.ty) > 30 && Math.abs(v.z - va.z) < 1e-6 ? v : false;
  }, 3000);
  check(!!vb, 'the wheel (trackpad scroll) pans', JSON.stringify({ va, vb: await p.view() }));
  const vc = await p.view();
  await p.drag(cx, cy + 200, cx + 150, cy + 200, 'middle');
  check(!!(await until(async () => Math.abs((await p.view()).tx - vc.tx - 150) < 3, 2000)), 'the middle button drags the view', JSON.stringify({ vc, now: await p.view() }));
  const vd = await p.view();
  await p.send('Input.dispatchKeyEvent', { type: 'rawKeyDown', key: ' ', code: 'Space', windowsVirtualKeyCode: 32 });
  await p.drag(cx, cy + 200, cx - 100, cy + 200);
  await p.send('Input.dispatchKeyEvent', { type: 'keyUp', key: ' ', code: 'Space', windowsVirtualKeyCode: 32 });
  check(!!(await until(async () => Math.abs((await p.view()).tx - vd.tx + 100) < 3, 2000)), 'Space + drag pans', JSON.stringify({ vd, now: await p.view() }));
  check((await p.count('.world .o.rect')) === 1 && byType(await p.objects(), 'rect').length === 1, 'panning never moves or makes objects');
  await p.key('!', 'Digit1', 49, SHIFT);
  check(await until(() => p.js(`[...document.querySelectorAll('.world .o')].every((e) => { const r = e.getBoundingClientRect(); return r.left >= -1 && r.top >= -1 && r.right <= innerWidth + 1 && r.bottom <= innerHeight + 1; })`), 3000),
    'Shift+1 zooms to fit everything');

  // --- the title
  await p.clickSel('.bar.top .title');
  await p.selectAll();
  await p.type('Plan board');
  await p.enter();
  check(await until(() => p.js(`document.title === 'Plan board'`), 2000), 'the title field renames the page');
  check(!!(await until(async () => (await p.doc())?.title === 'Plan board', 4000)), 'and the document');

  // --- export (the download is intercepted: the files are checked in the page, nothing is written)
  await p.js(`window.__exports = []; const oc = URL.createObjectURL.bind(URL);
    URL.createObjectURL = (b) => { window.__exports.push(b); return oc(b); };
    HTMLAnchorElement.prototype.click = function () { window.__exports.push(this.download); };`);
  for (const [label, type] of [['Export as SVG', 'image/svg+xml'], ['Export as PNG', 'image/png']]) {
    await p.clickSel('.bar.top button[aria-label="Menu"]');
    const item = await until(() => p.js(`(() => { const b = [...document.querySelectorAll('button.mi')].find((e) => e.textContent.includes(${JSON.stringify(label)}));
      if (!b) return null; const r = b.getBoundingClientRect(); return { x: r.left + r.width / 2, y: r.top + r.height / 2 }; })()`), 2000);
    if (item) await p.click(item.x, item.y);
    const got = await until(() => p.js(`(async () => { const b = window.__exports.find((x) => x instanceof Blob && x.type === ${JSON.stringify(type)});
      if (!b) return null; const head = new Uint8Array(await b.slice(0, 8).arrayBuffer());
      return { size: b.size, head: [...head].join(','), name: window.__exports.find((x) => typeof x === 'string' && x.endsWith(${JSON.stringify(type === 'image/png' ? '.png' : '.svg')})) ?? '' }; })()`), 8000);
    check(!!got && got.size > 200 && (type === 'image/png' ? got.head === '137,80,78,71,13,10,26,10' : true) && got.name.startsWith('Plan board'),
      `${label} makes a file`, JSON.stringify(got));
  }
  await p.escape();

  // --- reload: everything and the view come back
  const before = await p.objects();
  await sleep(600); // the view is stored 400 ms after it changes
  const vr = await p.view();
  await p.send('Page.reload');
  await sleep(300);
  check(await until(() => p.js(`!!document.querySelector('.vp') && document.querySelectorAll('.world .o').length === ${before.length}`), 10000), 'after a reload every object is back');
  const vr2 = await p.view();
  check(!!vr2 && Math.abs(vr2.z - vr.z) < 1e-3 && Math.abs(vr2.tx - vr.tx) < 1 && Math.abs(vr2.ty - vr.ty) < 1, 'and the view', JSON.stringify({ vr, vr2 }));
  check(await p.js(`[...document.querySelectorAll('.world .o.text .rt')].some((e) => e.textContent.includes('Hello world'))`), 'and the text');
  check((await p.js('document.title')) === 'Plan board', 'and the title');

  // --- two tabs on one document
  const r2 = await sb.call('tabs.new', { url: `veyra://canvas/?id=${id}` });
  check(!(typeof r2 === 'string' && /^\d{3} /.test(r2)), 'a second tab opens the same canvas', String(r2));
  const tab2 = await until(async () => {
    const t = await activeTab();
    return t && t !== tab1 ? t : 0;
  }, 8000);
  await until(async () => (await pageTargets(`veyra://canvas/?id=${id}`)).length === 2, 10000);
  const pB = await page(id, new Set([p.targetId]));
  check(!!pB, 'the second tab is a canvas page');
  if (pB) {
    check(await until(async () => (await pB.count()) === before.length, 8000), 'the second tab shows the same objects');
    const sz = await pB.size();
    await pB.click(Math.round(sz.w / 2), Math.round(sz.h / 2) + 260 > sz.h - 80 ? Math.round(sz.h / 2) : Math.round(sz.h / 2) + 260);
    await pB.letter('d');
    await pB.drag(40, 120, 160, 220);
    check(!!(await pB.stored((o) => byType(o, 'diamond').length === 1)), 'a diamond drawn in the second tab is stored');
    await sb.call('tabs.activate', { id: tab1 });
    check(await until(async () => (await p.count('.world .o.diamond')) === 1, 8000), 'the first tab shows the diamond');
    // And back: delete the note in the first tab.
    const sb1 = await p.rect('.world .o.sticky');
    if (sb1) {
      await p.click(sb1.x, sb1.y);
      await p.key('Delete', 'Delete', 46);
    }
    check(!!(await p.stored((o) => byType(o, 'sticky').length === 0 && byType(o, 'diamond').length === 1)), 'the first tab deletes the note, keeping the diamond');
    await sb.call('tabs.activate', { id: tab2 });
    check(await until(async () => (await pB.count('.world .o.sticky')) === 0 && (await pB.count('.world .o.diamond')) === 1, 8000), 'the second tab follows');
    check(pB.errors.length === 0, 'no script errors in the second tab', pB.errors.join(' | '));
    await sb.call('tabs.close', { id: tab2 }).catch(() => {});
    await sb.call('tabs.activate', { id: tab1 });
  }

  // --- bad data never breaks the page
  const bad = await sb.call('workspace.create', {
    kind: 'canvas',
    title: 'Damaged',
    data: { v: 1, objects: [{ id: 'aa1', type: 'rect', x: 0, y: 0, w: 100, h: 80 }, { type: 'rect' }, 'x', { id: 'BAD ID', type: 'pen' }, { id: 'aa2', type: 'line', a: 5 }, { id: 'aa3', type: 'line', a: { x: 0, y: 0, id: 'gone' }, b: { x: 50, y: 50 } }] },
  });
  if (check(typeof bad?.id === 'string', 'a damaged document can be stored', JSON.stringify(bad))) {
    await sb.call('nav.go', { text: `veyra://canvas/?id=${bad.id}` });
    const pd = await page(bad.id);
    check(!!pd && (await until(async () => (await pd.count()) === 2, 5000)), 'the damaged document opens with its 2 readable objects');
    check(!!pd && (await until(() => pd.js(`/damaged objects/.test(document.querySelector('.toast')?.textContent ?? '')`), 3000)), 'and says what was left out');
    check(!!pd && pd.errors.length === 0, 'without a script error', pd?.errors.join(' | '));
    pd?.close();
  }
  const future = await sb.call('workspace.create', { kind: 'canvas', title: 'Future', data: { v: 9, objects: [{ id: 'bb1', type: 'ellipse', x: 0, y: 0, w: 100, h: 80 }], extra: true } });
  if (typeof future?.id === 'string') {
    await sb.call('nav.go', { text: `veyra://canvas/?id=${future.id}` });
    const pf = await page(future.id);
    check(!!pf && (await until(() => pf.js(`!!document.querySelector('.banner') && document.querySelectorAll('.world .o').length === 1`), 5000)), 'a newer version opens read-only with a note');
    if (pf) {
      await pf.click(100, 300);
      await pf.letter('r');
      await pf.drag(200, 300, 320, 400);
      await sleep(800);
      const fd = await pf.doc();
      check(fd?.rev === future.rev && fd?.data?.v === 9, 'and is never overwritten', JSON.stringify({ rev: fd?.rev, v: fd?.data?.v }));
      pf.close();
    }
  }

  // --- lists typed in a text box, and resizing text boxes and notes
  const lists = await sb.call('workspace.create', { kind: 'canvas', title: 'Lists', data: { v: 1, objects: [] } });
  if (typeof lists?.id === 'string') {
    await sb.call('nav.go', { text: `veyra://canvas/?id=${lists.id}` });
    const pl = await page(lists.id);
    if (check(!!pl, 'a canvas for the list checks opens')) {
      const s = await pl.size();
      await pl.click(40, s.h / 2);
      /** A new text box at (x, y) with |text| typed; returns its stored blocks after Escape. */
      const textBox = async (x, y, keys) => {
        const had = byType(await pl.objects(), 'text').length;
        await pl.letter('t');
        await pl.click(x, y);
        await until(() => pl.js(`document.activeElement?.classList.contains('rt')`), 3000);
        await keys();
        await pl.escape();
        // Saving is debounced: wait until the new box is stored with the text it shows.
        let last;
        await until(async () => {
          const all = byType(await pl.objects(), 'text');
          last = all.length > had ? all[all.length - 1] : undefined;
          const shown = last && (await pl.js(`document.querySelector('.world .o[data-id="${last.id}"] .rt')?.textContent ?? ''`));
          return !!last && shown === plain(last.text).replace(/\n/g, '');
        }, 6000);
        return last;
      };
      // Every trigger, as its space is typed.
      let row = 0;
      for (const [m, k] of [['- ', 'ul'], ['* ', 'ul'], ['• ', 'ul'], ['1. ', 'ol'], ['1) ', 'ol'], ['1- ', 'ol']]) {
        const t = await textBox(80 + (row % 3) * 220, 80 + Math.floor(row / 3) * 90, () => pl.type(`${m}x`));
        row++;
        check(t?.text?.[0]?.k === k && plain(t.text) === 'x', `"${m.trim()} " at the start of a line makes a ${k === 'ol' ? 'numbered' : 'bulleted'} list`, JSON.stringify(t?.text));
      }
      // Enter continues the list (the next number), Enter on an empty item ends it.
      let t = await textBox(80, 280, async () => {
        await pl.type('1. milk');
        await pl.enter();
        await pl.type('eggs');
        await pl.enter();
        await pl.enter();
        await pl.type('done');
      });
      check(JSON.stringify(t?.text?.map((b) => b.k)) === '["ol","ol","p"]' && plain(t.text) === 'milk\neggs\ndone', 'Enter continues the numbered list; Enter on an empty item ends it', JSON.stringify(t?.text));
      check(await pl.js(`[...document.querySelectorAll('.world .o.text ol')].some((o) => o.children.length === 2 && getComputedStyle(o.children[1]).display === 'list-item')`), 'the list shows with two numbered items');
      // A marker typed before its text ("1- milk" with the space last does not run the shortcut): Enter makes it a list.
      t = await textBox(320, 280, async () => {
        await pl.type('1-milk');
        for (let i = 0; i < 4; i++) await pl.key('ArrowLeft', 'ArrowLeft', 37, 0, ['moveLeft']);
        await pl.type(' ');
        await pl.key('End', 'End', 35, 0, ['moveToEndOfLine']);
        await pl.enter();
        await pl.type('bread');
      });
      check(JSON.stringify(t?.text?.map((b) => b.k)) === '["ol","ol"]' && plain(t.text) === 'milk\nbread', 'Enter after "1- milk" turns the line into a list and continues it', JSON.stringify(t?.text));
      // One undo takes the shortcut back and keeps the typed marker.
      t = await textBox(560, 280, async () => {
        await pl.type('1. ');
        await pl.letter('z', MOD);
        await sleep(150);
        await pl.type('x');
      });
      check(t?.text?.[0]?.k === 'p' && plain(t.text) === '1. x', 'one undo turns the list back into the typed "1. "', JSON.stringify(t?.text));
      // Resize a text box by its side handle: the width is kept and the text wraps onto more lines.
      t = await textBox(80, 400, () => pl.type('A text box with a longer sentence in it that will wrap'));
      const box0 = await pl.rect(`.world .o[data-id="${t.id}"]`);
      await pl.click(box0.x, box0.y);
      const he = await until(() => pl.rect('.ov .handle.h-e'), 2000);
      check(!!he && he.height >= 12, 'a selected text box shows its side handles', JSON.stringify(he));
      if (he) await pl.drag(he.x, he.y, he.x - box0.width / 2, he.y);
      const tw = await pl.stored((o) => { const x = o.find((y) => y.id === t.id); return x && x.wrap && Math.abs(x.w - box0.width / 2) < 30; });
      const box1 = await pl.rect(`.world .o[data-id="${t.id}"]`);
      check(!!tw && box1.height > box0.height + 10, 'dragging the side handle narrows the box and the text wraps', JSON.stringify({ box0, box1 }));
      check(await pl.js(`(() => { const e = document.querySelector('.world .o[data-id="${t.id}"] .rt'); return e.scrollWidth <= e.clientWidth + 1; })()`), 'no text sticks out of the box');
      // While editing: the handles stay and resizing keeps the caret in the text.
      await pl.key('Enter', 'Enter', 13);
      await until(() => pl.js(`document.activeElement?.classList.contains('rt')`), 2000);
      const he2 = await until(() => pl.rect('.ov .handle.h-e'), 2000);
      check(!!he2, 'the box being edited shows its side handles');
      if (he2) await pl.drag(he2.x, he2.y, he2.x + 60, he2.y);
      const w2 = await pl.stored((o) => { const x = o.find((y) => y.id === t.id); return x && x.w > box0.width / 2 + 40; });
      check(!!w2 && (await pl.js(`document.activeElement?.classList.contains('rt')`)), 'resizing while editing widens it and keeps editing');
      await pl.escape();
      // A sticky note by its corner.
      await pl.letter('n');
      await pl.click(560, 420);
      await until(() => pl.js(`document.activeElement?.classList.contains('rt')`), 3000);
      await pl.type('Note');
      await pl.escape();
      const st0 = byType((await pl.stored((o) => byType(o, 'sticky').some((x) => plain(x.text) === 'Note'))) || [], 'sticky')[0] ?? { w: 1e9, h: 1e9 };
      const hse = await until(() => pl.rect('.ov .handle.h-se'), 2000);
      if (hse) await pl.drag(hse.x, hse.y, hse.x + 80, hse.y + 50);
      check(!!(await pl.stored((o) => { const x = byType(o, 'sticky')[0]; return x && x.w > st0.w + 60 && x.h > st0.h + 30; })), 'a sticky note resizes by its corner handle', JSON.stringify({ st0, hse, now: byType(await pl.objects(), 'sticky')[0] }));
      check(pl.errors.length === 0, 'no script errors on the list canvas', pl.errors.join(' | '));
      pl.close();
    }
  }

  // --- 1,200 objects: culling and smooth panning
  const many = [];
  for (let i = 0; i < 1200; i++) {
    const x = (i % 40) * 180;
    const y = Math.floor(i / 40) * 140;
    many.push(i % 3 === 0
      ? { id: `m${i}`, type: 'sticky', x, y, w: 150, h: 110, fill: 'yellow', text: [{ k: 'p', r: [{ t: `Note ${i}` }] }] }
      : { id: `m${i}`, type: i % 3 === 1 ? 'rect' : 'ellipse', x, y, w: 150, h: 110, fill: 'accent', stroke: 'accent', sw: 2, text: [] });
  }
  for (let i = 0; i < 1199; i += 7) many.push({ id: `l${i}`, type: 'line', a: { x: 0, y: 0, id: `m${i}` }, b: { x: 0, y: 0, id: `m${i + 1}` }, ha: 'none', hb: 'arrow', stroke: 'ink', sw: 2 });
  // From the page (one query up to 9 MiB there; 64 KiB from the sidebar).
  const big = await p.call('workspace.create', { kind: 'canvas', title: 'Big', data: { v: 1, objects: many } });
  if (check(typeof big?.id === 'string', `a document with ${many.length} objects is stored`, JSON.stringify(big).slice(0, 200))) {
    const t0 = Date.now();
    await sb.call('nav.go', { text: `veyra://canvas/?id=${big.id}` });
    const pg = await page(big.id);
    const loaded = !!pg && (await until(async () => (await pg.count()) > 0, 10000));
    check(loaded, `the big canvas opens (${Date.now() - t0} ms)`);
    if (pg) {
      await pg.clickSel('.bar.zoom .pct'); // 100 %
      await sleep(500);
      const dom = await pg.count();
      check(dom > 0 && dom < many.length / 2, `culling: ${dom} of ${many.length} objects in the DOM at 100 %`);
      await pg.js(`window.__frames = []; let last = performance.now(); (function f(t) { window.__frames.push(t - last); last = t; if (window.__frames.length < 400) requestAnimationFrame(f); })(performance.now());`);
      const s = await pg.size();
      for (let i = 0; i < 40; i++) {
        await pg.wheel(s.w / 2, s.h / 2, 40, 25);
        await sleep(16);
      }
      await sleep(200);
      const frames = await pg.js(`window.__frames.slice(2)`);
      const sorted = [...frames].sort((a, b) => a - b);
      const p95 = sorted[Math.floor(sorted.length * 0.95)] ?? 0;
      const avg = frames.reduce((a, b) => a + b, 0) / Math.max(1, frames.length);
      info(`panning 1,200 objects: ${frames.length} frames, average ${avg.toFixed(1)} ms, 95th percentile ${p95.toFixed(1)} ms`);
      check(avg < 34, 'panning a big canvas stays smooth (average frame under 34 ms)', `${avg.toFixed(1)} ms`);
      check(pg.errors.length === 0, 'no script errors on the big canvas', pg.errors.join(' | '));
      pg.close();
    }
  }

  check(p.errors.length === 0, 'no script errors on the canvas page', p.errors.join(' | '));
  const finalObjs = await p.objects();
  console.log(`IDS ${JSON.stringify({ id, count: finalObjs.length })}`);
  info('quitting for the restart phase');
  void sb.call('app.quit').catch(() => {});
  await sleep(1500); // let the quit request reach the browser before this script ends
}

// ================================================================ phase restart
if (phase === 'restart') {
  const ids = JSON.parse(process.env.VEYRA_CANVAS_IDS ?? '{}');
  if (!check(typeof ids.id === 'string', 'the main phase left a canvas', JSON.stringify(ids))) process.exit(1);
  const url = `veyra://canvas/?id=${ids.id}`;
  if (!(await pageTargets(url)).length) await sb.call('tabs.new', { url });
  const p = await page(ids.id);
  check(!!p, 'after a restart the canvas opens');
  if (p) {
    check(await until(async () => (await p.count()) === ids.count, 8000), `with its ${ids.count} objects`, String(await p.count()));
    check((await p.js('document.title')) === 'Plan board', 'and its title');
    check(await p.js(`[...document.querySelectorAll('.world .o.text .rt')].some((e) => e.textContent.includes('Hello world'))`), 'and its text');
    const o = await p.objects();
    check(byType(o, 'line')[0]?.a.id === byType(o, 'rect')[0]?.id, 'the arrow is still bound');
    // Still editable after the restart: a new note, then undo.
    const s = await p.size();
    await p.click(30, Math.round(s.h / 2));
    await p.letter('n');
    await p.click(90, Math.round(s.h / 2));
    await p.type('Again');
    await p.escape();
    check(!!(await p.stored((x) => x.length === ids.count + 1 && byType(x, 'sticky').some((s) => plain(s.text) === 'Again'))), 'a new note with its text is stored');
    await p.escape();
    await p.letter('z', MOD);
    check(!!(await p.stored((x) => x.length === ids.count)), 'and undone (one step for the note and its text)', JSON.stringify({
      objects: (await p.objects()).map((x) => x.type + (x.text ? ':' + plain(x.text) : '')),
      focus: await p.js(`document.activeElement?.className + ' ' + document.hasFocus()`),
    }));
    check(p.errors.length === 0, 'no script errors', p.errors.join(' | '));
  }
  void sb.call('app.quit').catch(() => {});
  await sleep(1500); // let the quit request reach the browser before this script ends
}

console.log(failed ? `${failed} check(s) failed` : 'all checks passed');
process.exit(failed ? 1 : 0);
