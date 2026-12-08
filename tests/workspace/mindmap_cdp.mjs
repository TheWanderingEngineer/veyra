// Drives the Mind map page (WRK-004) of a Veyra test build over its test-only CDP port (TST-003), for
// tests/workspace/mindmap_e2e.ps1 (Windows) and mindmap_e2e_mac.sh:
//   node mindmap_cdp.mjs <port> <win|mac> <main|restart> [download dir]
// Input is DevTools Input events into the page and bridge commands (never OS input). Covers:
//  - a new map: the central topic is the document's name, the tab title and tab icon;
//  - Tab adds a child, Enter a sibling, typing names them; main branches balance left and right;
//  - Space folds and unfolds a branch; dragging a topic onto another re-parents it (a real pointer gesture);
//    undo / redo (keys); arrows move the selection; Delete removes a branch; N opens its note;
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
    return { id: e.dataset.id, text: e.querySelector('.txt')?.textContent ?? e.querySelector('textarea')?.value ?? '', level: Number(e.getAttribute('aria-level')),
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
  await p.key('Enter');
  check(await typeTopic(p, 'Branch B'), 'Enter adds a sibling');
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
