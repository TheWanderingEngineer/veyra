// Veyra's local translation engine, page side (TRN-002). Runs in the engine's hidden browser
// (app/features/translate/translate_engine.cc), never in a tab. The browser process gives it jobs by calling
// veyraEngine.event("translate.job", {...}); it hands them to Web Workers (engine-worker.js: Mozilla's Bergamot
// translator, WebAssembly) and answers with a POST to /result of its own origin (the engine's scheme handler).
// The page itself never blocks: all translation work runs in the workers, off every UI thread.
//
// Scheduling: one queue, ordered by priority (0: a selection the user is waiting for, 1: the visible part of a
// page, 2: the rest of a page) then age. A second worker starts when page work queues up (machines with 6+
// threads); a worker that crashed fails its job and is replaced.
'use strict';
(() => {
  const post = (path, data) =>
    fetch(path, { method: 'POST', body: JSON.stringify(data), headers: { 'content-type': 'application/json' } });

  const maxWorkers = (navigator.hardwareConcurrency || 2) >= 6 ? 2 : 1;
  /** @type {{w: Worker, busy: any, pairs: Set<string>, ready: Promise<void>}[]} */
  const workers = [];
  /** @type {any[]} */
  const queue = [];
  let engineFile = '';
  let quiet = null;

  function spawn() {
    const w = new Worker('engine-worker.js');
    const slot = { w, busy: null, pairs: new Set(), dead: false };
    w.onmessage = (e) => onWorkerMessage(slot, e.data);
    w.onerror = (e) => {
      e.preventDefault();
      replace(slot, `engine error: ${e.message || 'crashed'}`);
    };
    w.postMessage({ type: 'init', engine: engineFile });
    workers.push(slot);
    return slot;
  }

  function replace(slot, why) {
    if (slot.dead) return;
    slot.dead = true;
    try {
      slot.w.terminate();
    } catch {}
    const i = workers.indexOf(slot);
    if (i >= 0) workers.splice(i, 1);
    if (slot.busy) finish(slot.busy, null, why);
    slot.busy = null;
    pump();
  }

  function finish(job, texts, error, ms) {
    post('result', { id: job.id, texts: texts || [], error: error || '', ms: ms || 0 }).catch(() => {});
  }

  function onWorkerMessage(slot, m) {
    if (!m || typeof m !== 'object') return;
    if (m.type === 'loaded') {
      slot.pairs.add(m.pair);
      return;
    }
    if (m.type === 'unloaded') {
      slot.pairs.delete(m.pair);
      return;
    }
    if (m.type === 'result' || m.type === 'error') {
      const job = slot.busy;
      slot.busy = null;
      // A failed init/load (no id) fails the job that was waiting for it too.
      if (job && (job.id === m.id || m.fatal)) {
        if (m.type === 'result') finish(job, m.texts, '', m.ms);
        else finish(job, null, m.error || 'translation failed');
      }
      if (m.fatal) replace(slot, m.error);
      pump();
    }
  }

  function pump() {
    queue.sort((a, b) => a.priority - b.priority || a.seq - b.seq);
    while (queue.length) {
      let idle = workers.filter((s) => !s.busy && !s.dead);
      const pageWork = queue.filter((j) => j.priority > 0).length;
      if (!idle.length && workers.length < maxWorkers && (workers.length === 0 || pageWork > 1)) {
        idle = [spawn()];
      }
      if (!idle.length) return;
      const job = queue.shift();
      const ids = job.route.map((p) => p.id);
      const slot = idle.find((s) => ids.every((id) => s.pairs.has(id))) || idle[0];
      slot.busy = job;
      for (const p of job.route) {
        if (!slot.pairs.has(p.id)) slot.w.postMessage({ type: 'load', pair: p });
      }
      slot.w.postMessage({ type: 'translate', id: job.id, route: ids, texts: job.texts, html: job.html });
    }
  }

  function busy(on) {
    // While translating, a silent audio stream keeps this hidden page's process out of background priority
    // (where Windows' efficiency mode would slow the engine down many times).
    if (on && !quiet) {
      try {
        quiet = new AudioContext();
        const gain = quiet.createGain();
        gain.gain.value = 0;
        const source = quiet.createOscillator();
        source.connect(gain).connect(quiet.destination);
        source.start();
      } catch {
        quiet = null;
      }
    } else if (!on && quiet) {
      quiet.close().catch(() => {});
      quiet = null;
    }
  }

  let seq = 0;
  function onEvent(name, d) {
    if (!d || typeof d !== 'object') return;
    switch (name) {
      case 'translate.setup':
        engineFile = String(d.engine || '');
        break;
      case 'translate.job':
        queue.push({
          id: d.id,
          route: Array.isArray(d.route) ? d.route : [],
          texts: Array.isArray(d.texts) ? d.texts : [],
          html: !!d.html,
          priority: Number(d.priority) || 0,
          seq: seq++,
        });
        pump();
        break;
      case 'translate.cancel': {
        const ids = new Set(Array.isArray(d.ids) ? d.ids : []);
        for (let i = queue.length - 1; i >= 0; i--) {
          if (ids.has(queue[i].id)) queue.splice(i, 1);
        }
        break;
      }
      case 'translate.unload':
        for (const s of workers) s.w.postMessage({ type: 'unload', pair: String(d.pair || '') });
        break;
      case 'translate.busy':
        busy(!!d.on);
        break;
    }
  }

  Object.defineProperty(window, 'veyraEngine', { value: Object.freeze({ event: onEvent }) });
  window.addEventListener('error', (e) => post('log', { error: String(e.message) }).catch(() => {}));
  post('ready', {}).catch(() => {});
})();
