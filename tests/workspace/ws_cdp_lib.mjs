// Shared helpers of kanban_cdp.mjs and mindmap_cdp.mjs (not a test itself): the test-only CDP port (TST-003), page
// targets, bridge calls from a page, DevTools Input events (mouse, keys, text: never OS input), PASS/FAIL lines.
export const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

let failed = 0;
export const failures = () => failed;
export const check = (ok, what, detail = '') => {
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}${!ok && detail ? ` (${detail})` : ''}`);
  if (!ok) failed++;
  return ok;
};
export const info = (what) => console.log(`INFO  ${what}`);

export const until = async (fn, ms = 10000) => {
  for (let waited = 0; waited < ms; waited += 100) {
    try {
      if (await fn()) return true;
    } catch {
      /* Not yet / reloading. */
    }
    await sleep(100);
  }
  return false;
};

export function cdp(port, mac) {
  async function targets() {
    try {
      return await (await fetch(`http://127.0.0.1:${port}/json/list`)).json();
    } catch {
      return [];
    }
  }
  const pageTargets = async (prefix) => (await targets()).filter((x) => x.type === 'page' && x.url.startsWith(prefix));

  async function connect(target) {
    const ws = new WebSocket(target.webSocketDebuggerUrl);
    await new Promise((res, rej) => ((ws.onopen = res), (ws.onerror = rej)));
    let seq = 0;
    const pending = new Map();
    const errors = [];
    const logs = [];
    ws.onmessage = (m) => {
      const msg = JSON.parse(m.data);
      if (msg.id && pending.has(msg.id)) {
        const p = pending.get(msg.id);
        pending.delete(msg.id);
        msg.error ? p.rej(new Error(JSON.stringify(msg.error))) : p.res(msg.result);
      } else if (msg.method === 'Runtime.exceptionThrown') {
        errors.push(msg.params.exceptionDetails?.exception?.description ?? msg.params.exceptionDetails?.text);
      } else if (msg.method === 'Runtime.consoleAPICalled') {
        logs.push(`${msg.params.type}: ${msg.params.args.map((a) => a.value ?? a.description ?? '').join(' ')}`);
      }
    };
    const send = (method, params = {}) =>
      new Promise((res, rej) => {
        const id = ++seq;
        pending.set(id, { res, rej });
        ws.send(JSON.stringify({ id, method, params }));
      });
    await send('Runtime.enable').catch(() => {});
    const js = async (expression) => {
      const r = await send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true });
      if (r.exceptionDetails) throw new Error(JSON.stringify(r.exceptionDetails).slice(0, 300));
      return r.result.value;
    };
    const call = (cmd, args = {}) =>
      js(`new Promise((res) => window.cefQuery({ request: JSON.stringify({ v: 1, cmd: ${JSON.stringify(cmd)}, args: ${JSON.stringify(args)} }),
        persistent: false, onSuccess: (r) => { try { res(JSON.parse(r)); } catch { res(r); } }, onFailure: (c, m) => res({ error: c, message: m }) }))`);
    const mouse = (type, x, y, extra = {}) => send('Input.dispatchMouseEvent', { type, x, y, ...extra });
    async function click(x, y, clickCount = 1) {
      await mouse('mouseMoved', x, y);
      await mouse('mousePressed', x, y, { button: 'left', clickCount, buttons: 1 });
      await mouse('mouseReleased', x, y, { button: 'left', clickCount });
    }
    /** A mouse drag in steps (a real gesture: start threshold, moves, release). */
    async function drag(from, to, steps = 14, pause = 16) {
      await mouse('mouseMoved', from.x, from.y);
      await mouse('mousePressed', from.x, from.y, { button: 'left', clickCount: 1, buttons: 1 });
      for (let i = 1; i <= steps; i++) {
        const t = i / steps;
        await mouse('mouseMoved', from.x + (to.x - from.x) * t, from.y + (to.y - from.y) * t, { button: 'left', buttons: 1 });
        await sleep(pause);
      }
      await sleep(80);
      await mouse('mouseReleased', to.x, to.y, { button: 'left', clickCount: 1 });
    }
    const MODS = { alt: 1, ctrl: 2, meta: 4, shift: 8 };
    /** A key; `mods` like 'ctrl+shift', with 'mod' = Cmd on the Mac, Ctrl elsewhere. */
    async function key(k, mods = '') {
      const code = k.length === 1 ? (/[a-z]/i.test(k) ? `Key${k.toUpperCase()}` : k === ' ' ? 'Space' : '') : k;
      const vk = { Enter: 13, Escape: 27, Tab: 9, Backspace: 8, Delete: 46, ArrowLeft: 37, ArrowUp: 38, ArrowRight: 39, ArrowDown: 40, F2: 113, ' ': 32, Home: 36, End: 35 }[k] ?? (k.length === 1 ? k.toUpperCase().charCodeAt(0) : 0);
      const modifiers = mods
        .split('+')
        .filter(Boolean)
        .reduce((m, x) => m | MODS[x === 'mod' ? (mac ? 'meta' : 'ctrl') : x], 0);
      const text = k.length === 1 && !(modifiers & (MODS.ctrl | MODS.meta | MODS.alt)) ? k : k === 'Enter' ? '\r' : undefined;
      await send('Input.dispatchKeyEvent', { type: text ? 'keyDown' : 'rawKeyDown', key: k, code, windowsVirtualKeyCode: vk, ...(mac ? {} : { nativeVirtualKeyCode: vk }), modifiers, ...(text ? { text, unmodifiedText: text } : {}) });
      await send('Input.dispatchKeyEvent', { type: 'keyUp', key: k, code, windowsVirtualKeyCode: vk, ...(mac ? {} : { nativeVirtualKeyCode: vk }), modifiers });
    }
    const type = (text) => send('Input.insertText', { text });
    const rect = (sel) =>
      js(`(() => { const e = document.querySelector(${JSON.stringify(sel)}); if (!e) return null; const r = e.getBoundingClientRect();
        return { x: r.left + r.width / 2, y: r.top + r.height / 2, left: r.left, top: r.top, right: r.right, bottom: r.bottom, width: r.width, height: r.height }; })()`);
    const close = () => ws.close();
    return { ws, send, js, call, mouse, click, drag, key, type, rect, close, errors, logs };
  }

  return { targets, pageTargets, connect };
}
