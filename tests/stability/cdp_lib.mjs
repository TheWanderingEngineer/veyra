// Small CDP helpers shared by the stability tests (tests/stability/*_cdp.mjs, tests/session/keeptabs_cdp.mjs).
// Talks to a Veyra test build over its test-only CDP port (TST-003); bridge commands go into the sidebar pages of
// each window (never OS input).
export const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

export function reporter() {
  let failed = 0;
  return {
    check(ok, what, detail = '') {
      console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}${detail ? ` (${detail})` : ''}`);
      if (!ok) failed++;
      return ok;
    },
    info: (what) => console.log(`INFO  ${what}`),
    get failed() {
      return failed;
    },
  };
}

export async function targets(port) {
  try {
    return await (await fetch(`http://127.0.0.1:${port}/json/list`)).json();
  } catch {
    return [];
  }
}

/** True while the browser process answers on its CDP port. */
export async function alive(port) {
  try {
    const r = await fetch(`http://127.0.0.1:${port}/json/version`, { signal: AbortSignal.timeout(3000) });
    return r.ok;
  } catch {
    return false;
  }
}

export async function connect(target) {
  const ws = new WebSocket(target.webSocketDebuggerUrl);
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
  ws.onclose = () => {
    for (const p of pending.values()) p.rej(new Error('closed'));
    pending.clear();
  };
  // A browser that died mid-call never answers: every call gives up after 20 s.
  const send = (method, params = {}) =>
    new Promise((res, rej) => {
      const id = ++seq;
      const timer = setTimeout(() => {
        if (pending.delete(id)) rej(new Error(`timeout: ${method}`));
      }, 20000);
      pending.set(id, {
        res: (v) => (clearTimeout(timer), res(v)),
        rej: (e) => (clearTimeout(timer), rej(e)),
      });
      try {
        ws.send(JSON.stringify({ id, method, params }));
      } catch (e) {
        pending.delete(id);
        clearTimeout(timer);
        rej(e);
      }
    });
  const js = async (expression) => {
    const r = await send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true });
    if (r.exceptionDetails) throw new Error(JSON.stringify(r.exceptionDetails).slice(0, 300));
    return r.result.value;
  };
  const call = (cmd, args = {}) =>
    js(`new Promise((res) => window.cefQuery({ request: JSON.stringify({ v: 1, cmd: ${JSON.stringify(cmd)}, args: ${JSON.stringify(args)} }),
      persistent: false, onSuccess: (r) => { try { res(JSON.parse(r)); } catch { res(r); } }, onFailure: (c, m) => res(c + ' ' + m) }))`);
  const close = () => {
    try {
      ws.close();
    } catch {
      /* Gone. */
    }
  };
  return { ws, send, js, call, target, close, on: (l) => listeners.push(l) };
}

export const untilFn = async (fn, ms = 10000, step = 150) => {
  for (let waited = 0; waited < ms; waited += step) {
    try {
      if (await fn()) return true;
    } catch {
      /* Not yet. */
    }
    await sleep(step);
  }
  return false;
};

/** Connections to every window's sidebar (veyra://ui/), ready for bridge calls; waits for at least |count|. */
export async function sidebars(port, count = 1, ms = 30000, known = new Map()) {
  await untilFn(async () => {
    const t = (await targets(port)).filter((x) => x.type === 'page' && x.url.startsWith('veyra://ui/'));
    for (const x of t) {
      if (!known.has(x.id)) {
        const c = await connect(x);
        if (await untilFn(() => c.js("typeof window.cefQuery === 'function'"), 5000)) known.set(x.id, c);
      }
    }
    for (const [id, c] of known) {
      if (!t.some((x) => x.id === id)) {
        c.close();
        known.delete(id);
      }
    }
    return known.size >= count;
  }, ms);
  return [...known.values()];
}
