// Drives the Mind map page (WRK-004) of a Veyra test build over its test-only CDP port (TST-003), for
// tests/workspace/mindmap_e2e.ps1 (Windows) and mindmap_e2e_mac.sh:
//   node mindmap_cdp.mjs <port> <win|mac> <main|restart> [download dir]
// Input is DevTools Input events into the page and bridge commands (never OS input). Covers:
//  - a new map: the central topic is the document's name, the tab title and tab icon;
//  - Tab adds a child, Shift+Enter a sibling, typing names them; main branches balance left and right;
//  - Space folds and unfolds a branch; dragging a topic onto another re-parents it (a real pointer gesture);
//    undo / redo (keys); arrows move the selection; Delete removes a branch; N opens its note;
//  - editing a topic: Enter, F2, double-click, a click on the selected topic, typing over it; long text wraps inside the
//    topic and the width handle rewraps it; every tree shape (right, down, up, timeline, free, map) with no overlapping
//    topics and no connector through a topic;
//  - wheel zoom and F (fit); export as PNG and SVG through the normal download path (files in [download dir]);
//  - every change is saved (workspace.get) and survives a reload; two tabs of one map follow each other;
//  - across a restart (phase "restart"): the map's tab comes back with its topics.
// Prints "PASS|FAIL <what>" and "INFO <what>" lines; exits 1 on any failure.
import { existsSync, readFileSync, readdirSync } from 'node:fs';
import { join } from 'node:path';
import { cdp, check, failures, info, sleep, until } from './ws_cdp_lib.mjs';

const [port, platform, phase = 'main', dlDir = ''] = process.argv.slice(2);
const mac = platform === 'mac';
const { pageTargets, connect } = cdp(port, mac);

let sbTarget;
await until(async () => (sbTarget = (await pageTargets('veyra://ui/'))[0]), 20000);
if (!sbTarget) {
  console.log('FAIL  sidebar target');
  process.exit(1);
}
const sb = await connect(sbTarget);
await until(() => sb.js(`!!document.querySelector('.tabs .new-tab')`), 20000);

/** The topics on screen: text, depth, side, position. */
const nodes = (p) =>
  p.js(`[...document.querySelectorAll('.stage .node[data-id]')].map((e) => { const r = e.getBoundingClientRect();
    return { id: e.dataset.id, text: (e.querySelector('.txt')?.textContent ?? e.querySelector('textarea')?.value ?? '').replace(/\\s+/g, ' '), level: Number(e.getAttribute('aria-level')),
      selected: e.getAttribute('aria-selected') === 'true', x: r.left + r.width / 2, y: r.top + r.height / 2, folded: !!e.querySelector('.fold.folded') }; })`);
const byText = async (p, t) => (await nodes(p)).find((n) => n.text === t);
/** The saved tree as { text: [kid texts] } plus the raw document. */
async function saved(p, id) {
  const d = await p.call('workspace.get', { id });
  if (!d?.data?.nodes) return null;
  const n = d.data.nodes;
  const tree = {};
  for (const v of Object.values(n)) tree[v.text] = v.kids.map((k) => n[k]?.text);
  return { title: d.title, tree, root: n[d.data.root], nodes: n };
}
const same = (a, b) => JSON.stringify(a) === JSON.stringify(b);
async function openPage(id) {
  let t;
  await until(async () => (t = (await pageTargets(`veyra://mindmap/?id=${id}`))[0]), 10000);
  if (!t) return null;
  const p = await connect(t);
  await until(() => p.js(`!!document.querySelector('.page:not(.loading) .stage .node[data-id]') || !!document.querySelector('.gone')`), 10000);
  return p;
}
async function clickNode(p, text) {
  const n = await byText(p, text);
  if (!n) return false;
  await p.click(n.x, n.y);
  return until(async () => (await byText(p, text))?.selected, 2000);
}
async function typeTopic(p, text) {
  if (!(await until(() => p.js(`document.activeElement?.matches('textarea.edit')`), 3000))) return false;
  await p.type(text);
  await p.key('Enter');
  return until(() => p.js(`!document.querySelector('textarea.edit')`), 2000);
}
const files = () => (dlDir && existsSync(dlDir) ? readdirSync(dlDir) : []);

if (phase === 'main') {
  // ---------------------------------------------------------------- a new map
  const opened = await sb.call('workspace.open', { kind: 'mindmap' });
  const id = opened?.id;
  check(/^[0-9a-f]{16}$/.test(id ?? ''), 'workspace.open makes a map', JSON.stringify(opened));
  const p = await openPage(id);
  if (!check(!!p, 'the map opens in a tab')) process.exit(1);
  const first = await nodes(p);
  check(first.length === 1 && first[0].text === 'Mind map' && first[0].level === 1, 'a new map has one central topic named after the document', JSON.stringify(first));
  check((await p.js('document.title')) === 'Mind map', 'the tab title is the map name');
  check(await until(() => p.js(`document.querySelector('link[rel="icon"]')?.href.startsWith('data:image/png')`), 3000), 'the tab icon is the Mind map icon (PNG data URL)');
  await sleep(500); // The keys chunk (loaded at 200 ms).

  // ---------------------------------------------------------------- add topics with the keys
  await p.key('Tab');
  check(await typeTopic(p, 'Branch A'), 'Tab adds a child and opens it for typing');
  await p.key('Enter', 'shift');
  check(await typeTopic(p, 'Branch B'), 'Shift+Enter adds a sibling');
  check(await clickNode(p, 'Branch A'), 'a click selects a topic');
  await p.key('Tab');
  check(await typeTopic(p, 'Leaf'), 'Tab on Branch A adds Leaf');
  await p.key('Tab');
  check(await typeTopic(p, 'فكرة'), 'a right-to-left topic');
  let s1;
  const topicsSaved = await until(async () => {
    s1 = await saved(p, id);
    return same(s1?.tree['Mind map'], ['Branch A', 'Branch B']) && same(s1?.tree['Branch A'], ['Leaf']) && same(s1?.tree.Leaf, ['فكرة']);
  }, 3000);
  check(topicsSaved, 'the topics are saved', JSON.stringify(s1?.tree));
  await sleep(600); // Layout transitions.
  const root = await byText(p, 'Mind map');
  const a = await byText(p, 'Branch A');
  const bb = await byText(p, 'Branch B');
  check(Math.sign(a.x - root.x) !== Math.sign(bb.x - root.x), 'the two main branches sit on both sides of the center', `${a.x} ${root.x} ${bb.x}`);

  // ---------------------------------------------------------------- fold
  await clickNode(p, 'Branch A');
  await p.key(' ');
  check(await until(async () => !(await byText(p, 'Leaf')) && (await byText(p, 'Branch A'))?.folded, 2000), 'Space folds Branch A (Leaf hidden, count shown)');
  check(await until(async () => (await saved(p, id))?.nodes[a.id]?.fold === true, 3000), 'the fold is saved');
  await p.key(' ');
  check(await until(async () => !!(await byText(p, 'Leaf')), 2000), 'Space again unfolds it');

  // ---------------------------------------------------------------- re-parent with the mouse, undo, redo
  await sleep(600);
  const leaf = await byText(p, 'Leaf');
  const target = await byText(p, 'Branch B');
  await p.drag({ x: leaf.x, y: leaf.y }, { x: target.x, y: target.y }, 18, 16);
  check(await until(async () => same((await saved(p, id))?.tree['Branch B'], ['Leaf']), 3000), 'dragging Leaf onto Branch B makes it its child', JSON.stringify((await saved(p, id))?.tree));
  check(await until(() => p.js(`!document.querySelector('.mm-ghost')`), 2000), 'the drag cleans up (no ghost left)');
  await p.js(`document.activeElement?.blur(); 1`);
  await p.key('z', 'mod');
  check(await until(async () => same((await saved(p, id))?.tree['Branch A'], ['Leaf']), 3000), `${mac ? 'Cmd' : 'Ctrl'}+Z undoes the move`);
  await p.key('z', 'mod+shift');
  check(await until(async () => same((await saved(p, id))?.tree['Branch B'], ['Leaf']), 3000), `${mac ? 'Cmd' : 'Ctrl'}+Shift+Z redoes it`);

  // ---------------------------------------------------------------- arrows, delete, note
  await clickNode(p, 'Mind map');
  const bSide = Math.sign((await byText(p, 'Branch B')).x - (await byText(p, 'Mind map')).x);
  await p.key(bSide > 0 ? 'ArrowRight' : 'ArrowLeft');
  check(await until(async () => (await byText(p, 'Branch B'))?.selected, 2000), 'an arrow key moves the selection to Branch B');
  await p.key(bSide > 0 ? 'ArrowRight' : 'ArrowLeft');
  check(await until(async () => (await byText(p, 'Leaf'))?.selected, 2000), 'and on to its child');
  await p.key('Delete');
  check(await until(async () => !(await byText(p, 'Leaf')) && !(await saved(p, id))?.tree.Leaf, 3000), 'Delete removes the branch (saved)');
  await p.key('z', 'mod');
  check(await until(async () => !!(await byText(p, 'Leaf')), 2000), 'undo brings it back');
  await clickNode(p, 'Branch A');
  await p.key('n');
  if (check(await until(() => p.js(`document.activeElement?.closest('.note') !== null && document.activeElement?.tagName === 'TEXTAREA'`), 3000), 'N opens the topic\'s note')) {
    await p.type('Remember this');
    await p.key('Escape');
    check(await until(async () => (await saved(p, id))?.nodes[a.id]?.note === 'Remember this', 3000), 'the note is saved');
    check(await until(() => p.js(`!!document.querySelector('.node[data-id="${a.id}"] .note-dot')`), 2000), 'the topic shows it has a note');
  }

  // ---------------------------------------------------------------- editing a topic's text
  const editing = () => p.js(`document.activeElement?.matches('textarea.edit') ? document.activeElement.value : null`);
  const editsTo = (v) => until(async () => (await editing()) === v, 2000);
  const finish = async () => {
    await p.key('Enter');
    await until(() => p.js(`!document.querySelector('textarea.edit')`), 2000);
  };
  await clickNode(p, 'Branch B');
  await p.key('Tab');
  await typeTopic(p, 'Edit me');
  await p.key('Enter');
  check(await editsTo('Edit me'), 'Enter on a selected topic opens its text for editing (not a new topic)', String(await editing()));
  await p.type(' now');
  await finish();
  check(await until(async () => !!(await saved(p, id))?.tree['Edit me now'], 3000), 'the caret starts at the end: the typed words are added and saved');
  await p.key('F2');
  check(await editsTo('Edit me now'), 'F2 edits it');
  await p.key('Escape');
  await clickNode(p, 'Mind map');
  let n = await byText(p, 'Edit me now');
  await p.click(n.x, n.y, 1);
  await p.click(n.x, n.y, 2);
  check(await editsTo('Edit me now'), 'a double-click edits it');
  await p.key('Escape');
  await until(() => p.js(`!document.querySelector('textarea.edit')`), 2000);
  await p.click(n.x, n.y);
  check(await editsTo('Edit me now'), 'a click on the selected topic edits it');
  await p.key('Escape');
  await until(() => p.js(`!document.querySelector('textarea.edit')`), 2000);
  await p.key('R');
  await p.type('enamed with a much longer sentence that has to wrap onto more lines inside its topic');
  await finish();
  const long = 'Renamed with a much longer sentence that has to wrap onto more lines inside its topic';
  check(await until(async () => !!(await saved(p, id))?.tree[long], 3000), 'typing on a selected topic replaces its text');
  await sleep(500);
  const overflow = () => p.js(`[...document.querySelectorAll('.stage .node .txt')].filter((t) => t.scrollWidth > t.clientWidth + 1 || t.scrollHeight > t.clientHeight + 1).length`);
  const lines = (t) => p.js(`(() => { const e = [...document.querySelectorAll('.stage .node .txt')].find((x) => x.textContent.replace(/\\s+/g, ' ') === ${JSON.stringify(t)}); return e ? Math.round(e.getBoundingClientRect().height / parseFloat(getComputedStyle(e).lineHeight)) : 0; })()`);
  const l0 = await lines(long);
  check(l0 >= 2 && (await overflow()) === 0, `a long topic wraps inside its box (${l0} lines, nothing sticks out)`);

  // ---------------------------------------------------------------- the width handle
  n = await byText(p, long);
  await clickNode(p, long);
  await until(() => p.rect('.node.sel .grip'), 2000);
  const grip = await p.rect('.node.sel .grip');
  if (check(!!grip, 'a selected topic shows its width handle')) {
    const sign = grip.x > n.x ? -1 : 1;
    await p.drag({ x: grip.x, y: grip.y }, { x: grip.x + sign * 80, y: grip.y }, 12, 16);
    await until(async () => (await saved(p, id))?.nodes[n.id]?.w, 3000);
    const w = (await saved(p, id))?.nodes[n.id]?.w;
    await sleep(500);
    const l1 = await lines(long);
    check(!!w && l1 > l0 && (await overflow()) === 0, `dragging it narrows the topic (width ${w}) and the text rewraps (${l0} -> ${l1} lines)`);
  }

  // ---------------------------------------------------------------- tree shapes: no overlaps, no connector through a topic
  const parents = async () => {
    const s = await saved(p, id);
    const par = {};
    for (const [pid, v] of Object.entries(s.nodes)) for (const k of v.kids) par[k] = pid;
    return par;
  };
  /** Topic boxes that overlap, and connectors that run through a topic other than their own two. */
  const clashes = async () => {
    const par = await parents();
    return p.js(`(() => {
      const par = ${JSON.stringify(par)};
      const R = new Map([...document.querySelectorAll('.stage .node[data-id]')].map((e) => [e.dataset.id, e.getBoundingClientRect()]));
      const ids = [...R.keys()];
      let overlaps = 0;
      for (let i = 0; i < ids.length; i++) for (let j = i + 1; j < ids.length; j++) {
        const a = R.get(ids[i]), b = R.get(ids[j]);
        if (a.left < b.right - 0.5 && b.left < a.right - 0.5 && a.top < b.bottom - 0.5 && b.top < a.bottom - 0.5) overlaps++;
      }
      const svg = document.querySelector('.stage svg.links');
      const M = svg.getScreenCTM();
      let crossings = 0;
      let parsed = 0;
      for (const path of svg.querySelectorAll('path[data-for]')) {
        const d = /path\\(["']([^"']*)["']\\)/.exec(path.getAttribute('style') ?? '')?.[1] ?? '';
        const v = d.match(/-?[\\d.]+(e-?\\d+)?/g)?.map(Number) ?? [];
        const own = [path.dataset.for, par[path.dataset.for]];
        if (v.length >= 8) parsed++;
        let hit = false;
        for (let s = 2; s + 6 <= v.length && !hit; s += 6) {
          const [x0, y0] = [v[s - 2], v[s - 1]];
          for (let t = 0; t <= 1 && !hit; t += 0.05) {
            const u = 1 - t;
            const x = u * u * u * x0 + 3 * u * u * t * v[s] + 3 * u * t * t * v[s + 2] + t * t * t * v[s + 4];
            const y = u * u * u * y0 + 3 * u * u * t * v[s + 1] + 3 * u * t * t * v[s + 3] + t * t * t * v[s + 5];
            const px = M.a * x + M.c * y + M.e, py = M.b * x + M.d * y + M.f;
            for (const [k, r] of R) if (!own.includes(k) && px > r.left + 3 && px < r.right - 3 && py > r.top + 3 && py < r.bottom - 3) hit = true;
          }
        }
        if (hit) crossings++;
      }
      return { overlaps, crossings, parsed, nodes: ids.length, links: svg.querySelectorAll('path[data-for]').length };
    })()`);
  };
  const shapeBtn = await p.rect('[data-shape]');
  for (const kind of ['right', 'down', 'up', 'timeline', 'free', 'map']) {
    await p.click(shapeBtn.x, shapeBtn.y);
    await until(() => p.rect(`[data-kind="${kind}"]`), 2000);
    const opt = await p.rect(`[data-kind="${kind}"]`);
    if (!check(!!opt, `the shape menu offers "${kind}"`)) continue;
    await p.click(opt.x, opt.y);
    await p.key('Escape');
    await sleep(1000); // The shape change animates.
    const c = await clashes();
    info(`shape ${kind}: ${JSON.stringify(c)}`);
    check(c.overlaps === 0 && c.crossings === 0 && c.links === c.nodes - 1 && c.parsed === c.links, `shape "${kind}": no topics overlap, no connector crosses a topic`, JSON.stringify(c));
  }
  check((await overflow()) === 0, 'after every shape no text sticks out of a topic');

  // ---------------------------------------------------------------- zoom and fit
  const pct = () => p.js(`parseInt(document.querySelector('.pct').textContent)`);
  const before = await pct();
  const st = await p.rect('.stage');
  await p.send('Input.dispatchMouseEvent', { type: 'mouseWheel', x: st.x, y: st.y, deltaX: 0, deltaY: -400 });
  check(await until(async () => (await pct()) > before, 2000), `the wheel zooms in (${before}% -> ${await pct()}%)`);
  await p.js(`document.activeElement?.blur(); 1`);
  await p.key('f');
  check(await until(async () => (await pct()) <= 100, 2000), `F fits the map (${await pct()}%)`);

  // ---------------------------------------------------------------- export
  if (dlDir) {
    const had = new Set(files());
    const exp = await p.rect('.tools [aria-label="Export"]');
    await p.click(exp.x, exp.y);
    const item = await until(() => p.js(`!!document.querySelector('[data-export="png"]')`), 3000);
    if (check(item, 'the Export menu opens')) {
      const png = await p.rect('[data-export="png"]');
      await p.click(png.x, png.y);
      let name;
      const got = await until(() => (name = files().find((f) => !had.has(f) && f.endsWith('.png') && !f.endsWith('.crdownload'))), 8000);
      if (check(got, `PNG export downloads a file (${name ?? 'none'})`)) {
        await sleep(300);
        const buf = readFileSync(join(dlDir, name));
        check(buf.length > 2000 && buf.subarray(1, 4).toString() === 'PNG', `it is a PNG image (${buf.length} bytes)`);
        const w = buf.readUInt32BE(16);
        const h = buf.readUInt32BE(20);
        info(`PNG ${w} x ${h}`);
        check(w > 300 && h > 100, 'the PNG has the map\'s size');
      }
      await p.click(exp.x, exp.y);
      await until(() => p.js(`!!document.querySelector('[data-export="svg"]')`), 3000);
      const svg = await p.rect('[data-export="svg"]');
      await p.click(svg.x, svg.y);
      const got2 = await until(() => (name = files().find((f) => !had.has(f) && f.endsWith('.svg'))), 8000);
      if (check(got2, `SVG export downloads a file (${name ?? 'none'})`)) {
        await sleep(300);
        const text = readFileSync(join(dlDir, name), 'utf8');
        check(text.startsWith('<svg') && ['Mind map', 'Branch A', 'Branch B', 'Leaf', 'فكرة'].every((t) => text.includes(t)), 'the SVG holds every topic');
      }
    }
  } else info('no download dir: export not checked');
  check(p.errors.length === 0, 'no page errors', p.errors.join(' | ').slice(0, 300));

  // ---------------------------------------------------------------- reload
  const shape = async () => (await nodes(p)).map((n) => `${n.level}:${n.text}`).sort();
  const was = await shape();
  await sb.call('nav.reload'); // The browser's Reload (a page's own location.reload loses its event subscription: reported).
  await sleep(400);
  await until(async () => (await nodes(p)).length === was.length, 10000);
  check(same(await shape(), was), 'every topic is there after a reload', JSON.stringify(await shape()));

  // ---------------------------------------------------------------- two tabs of one map
  await sb.call('tabs.new', { url: `veyra://mindmap/?id=${id}` });
  let p2;
  await until(async () => {
    const ts = await pageTargets(`veyra://mindmap/?id=${id}`);
    if (ts.length !== 2) return false;
    for (const t of ts) {
      const c = await connect(t);
      if ((await c.js('performance.timeOrigin')) !== (await p.js('performance.timeOrigin'))) return (p2 = c);
      c.close();
    }
    return false;
  }, 8000);
  if (check(!!p2, 'a second tab opens the same map')) {
    await until(() => p2.js(`!!document.querySelector('.page:not(.loading) .stage .node[data-id]')`), 8000);
    await sleep(500);
    await clickNode(p2, 'Mind map');
    await p2.key('Tab');
    await typeTopic(p2, 'From tab two');
    check(await until(async () => !!(await byText(p, 'From tab two')), 4000), 'a topic added in one tab shows in the other');
    p2.close();
    const active = (await sb.js(`[...document.querySelectorAll('.tabs .tab[data-key^="t"]')].map((e) => ({ id: Number(e.dataset.key.slice(1)), active: e.classList.contains('active') }))`)).find((t) => t.active);
    if (active) await sb.call('tabs.close', { id: active.id });
  }

  // ---------------------------------------------------------------- bad data never breaks the page
  const bad = await sb.call('workspace.create', { kind: 'mindmap', title: 'Bad map', data: { v: 7, root: 'r', nodes: { r: { text: 'Center', kids: ['a', 'a', 'r', 'zz', 5] }, a: { text: 'Kept', kids: ['r'], color: 'javascript:x' } } } });
  if (bad?.id) {
    await sb.call('tabs.new', { url: `veyra://mindmap/?id=${bad.id}` });
    const pb = await openPage(bad.id);
    const got = pb ? (await nodes(pb)).map((n) => n.text).sort() : [];
    check(same(got, ['Center', 'Kept']), 'bad stored data: the page shows what is valid (no cycles)', JSON.stringify(got));
    check(!!pb && pb.errors.length === 0, 'bad stored data: no page errors', pb?.errors.join(' | ').slice(0, 300));
    pb?.close();
  }

  // ---------------------------------------------------------------- restart
  check((await sb.call('session.setStartup', { mode: 'restore' }))?.ok === true, 'startup: continue where you left off');
  console.log(`IDS ${JSON.stringify({ mindmap: id })}`);
  p.close();
  await sleep(1200);
  info('quitting for the restart phase');
  void sb.call('app.quit').catch(() => {});
  await sleep(500);
  process.exit(failures() ? 1 : 0);
}

if (phase === 'restart') {
  const ids = JSON.parse(process.env.VEYRA_MM_IDS || '{}');
  check(!!ids.mindmap, 'the main phase passed the map id');
  let row;
  await until(async () => {
    const rows = await sb.js(`[...document.querySelectorAll('.tabs .tab[data-key^="t"]')].map((e) => ({ id: Number(e.dataset.key.slice(1)), title: e.querySelector('.title')?.textContent.trim() ?? '' }))`);
    return (row = rows.find((r) => r.title.startsWith('Mind map')));
  }, 10000);
  check(!!row, 'the map\'s tab is back after the restart');
  if (row) await sb.call('tabs.activate', { id: row.id });
  const p = await openPage(ids.mindmap);
  if (check(!!p, 'the restored tab loads the map')) {
    await sleep(300);
    const texts = (await nodes(p)).map((n) => n.text).sort();
    check(['Branch A', 'Branch B', 'From tab two', 'Leaf', 'Mind map'].every((t) => texts.includes(t)), 'the topics survived the restart', JSON.stringify(texts));
  }
  void sb.call('app.quit').catch(() => {});
  await sleep(500);
  process.exit(failures() ? 1 : 0);
}
