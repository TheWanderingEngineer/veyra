// The Kanban board's looks and card features (WRK-002), for kanban_cdp.mjs: a demo board, then
//  - colors: sticky card colors, a custom color, column colors and readable text, in light and dark, under every
//    finish and two palettes (computed styles, read back as pixels);
//  - priority chips carry their label ("Urgent", "High", ...); keys 0-4 set it;
//  - a checklist opens inside its card and closes again with the cards below moving with it (no overlap in any
//    frame); items are added and checked inline; the open state is saved;
//  - the card menu opens from the keyboard;
//  - screenshots in light and dark when VEYRA_KB_SHOTS names a folder.
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { createRequire } from 'node:module';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { check, info, sleep, until } from './ws_cdp_lib.mjs';

const here = dirname(fileURLToPath(import.meta.url));
const root = join(here, '..', '..');

/** The settings page's palette code (ui/src/lib/palette.ts), to set palettes as the Settings page does. */
async function paletteCode() {
  try {
    const ts = createRequire(join(root, 'ui', 'package.json'))('typescript');
    // palette.ts imports './themes' (THM-007): given as a data URL too (a data: URL module cannot resolve a path).
    const tsJs = (file) =>
      ts.transpileModule(readFileSync(join(root, 'ui', 'src', 'lib', file), 'utf8'), { compilerOptions: { module: ts.ModuleKind.ESNext, target: ts.ScriptTarget.ES2022 } }).outputText;
    const js = tsJs('palette.ts').replace("from './themes';", () => `from 'data:text/javascript;base64,${Buffer.from(tsJs('themes.ts')).toString('base64')}';`);
    return await import(`data:text/javascript;base64,${Buffer.from(js).toString('base64')}`);
  } catch (e) {
    info(`palette code not loaded (${String(e).slice(0, 80)}): palettes skipped`);
    return null;
  }
}

const day = (n) => {
  const d = new Date();
  d.setDate(d.getDate() + n);
  return `${d.getFullYear()}-${String(d.getMonth() + 1).padStart(2, '0')}-${String(d.getDate()).padStart(2, '0')}`;
};
const chk = (items) => items.map(([text, done], i) => ({ id: `q${i}`, text, done }));

export function demoBoard() {
  return {
    v: 2,
    columns: [
      { id: 'c1', title: 'Backlog', color: '', wip: 0, collapsed: false, cards: ['a', 'i', 'b', 'c'] },
      { id: 'c2', title: 'In progress', color: 'blue', wip: 2, collapsed: false, cards: ['d', 'e', 'f'] },
      { id: 'c3', title: 'Review', color: 'pink', wip: 0, collapsed: false, cards: ['g'] },
      { id: 'c4', title: 'Done', color: 'green', wip: 0, collapsed: false, cards: ['h'] },
    ],
    cards: {
      a: { title: 'Fix login redirect loop on expired sessions', prio: 4, due: day(-2), labels: ['l1'] },
      i: { title: 'Plan the Q1 roadmap', prio: 1, due: day(5), desc: 'x', checks: chk([['Collect ideas', true], ['Sort them by impact', false]]) },
      b: { title: 'Write the onboarding checklist', color: 'yellow', prio: 3, open: true, labels: ['l2'], checks: chk([['Draft the welcome screen copy', true], ['Pick three starter templates', true], ['Record a 30 second walkthrough video for the first run', false], ['Ask two friends to try it', false]]) },
      c: { title: 'Custom color note', color: '#3355cc', desc: 'notes', prio: 2 },
      d: { title: 'Purple sticky with a long title that wraps onto a second and maybe a third line', color: 'purple', prio: 2, due: day(0) },
      e: { title: 'Teal', color: 'teal', prio: 1, labels: ['l3'] },
      f: { title: 'Orange note', color: 'orange', due: day(1), checks: chk([['One', true], ['Two', true]]) },
      g: { title: 'Pink', color: 'pink', labels: ['l1', 'l2', 'l3'] },
      h: { title: 'Ship it', color: 'green', prio: 3, checks: chk([['Build', true], ['Test', true], ['Publish', true]]) },
    },
    labels: [
      { id: 'l1', name: 'Bug', color: 'pink' },
      { id: 'l2', name: 'Design', color: 'purple' },
      { id: 'l3', name: 'Backend', color: 'teal' },
    ],
    archive: [],
  };
}

// In the page: a CSS color as RGBA bytes (any syntax: rgb, oklab, color-mix results), and contrast helpers.
const PAGE_HELPERS = `(() => {
  const cx = new OffscreenCanvas(1, 1).getContext('2d', { willReadFrequently: true });
  const px = (s) => { cx.clearRect(0, 0, 1, 1); cx.fillStyle = '#000'; cx.fillStyle = s; cx.fillRect(0, 0, 1, 1); return [...cx.getImageData(0, 0, 1, 1).data]; };
  const lum = ([r, g, b]) => { const f = (v) => { v /= 255; return v <= 0.03928 ? v / 12.92 : ((v + 0.055) / 1.055) ** 2.4; }; return 0.2126 * f(r) + 0.7152 * f(g) + 0.0722 * f(b); };
  const contrast = (a, b) => { const [x, y] = [lum(a), lum(b)].sort((m, n) => n - m); return (x + 0.05) / (y + 0.05); };
  window.__kb = { px, contrast };
})(); 1`;

async function colors(p) {
  return p.js(`(() => {
    const { px, contrast } = window.__kb;
    const cs = (sel) => { const e = document.querySelector(sel); return e ? getComputedStyle(e) : null; };
    const card = (id) => { const s = cs('.kc[data-id="' + id + '"]'); const t = cs('.kc[data-id="' + id + '"] .title'); return s && t ? { bg: px(s.backgroundColor), raw: s.backgroundColor, ink: px(t.color) } : null; };
    const col = (id) => { const s = cs('.col[data-col="' + id + '"]'); return s ? s.backgroundColor + ' ' + s.backgroundImage + ' ' + s.borderTopColor : null; };
    const r = { plain: card('a'), yellow: card('b'), pink: card('g'), purple: card('d'), custom: card('c'), colPlain: col('c1'), colBlue: col('c2'),
      dot: (() => { const s = cs('.col[data-col="c2"] .dot'); return s ? px(s.backgroundColor) : null; })() };
    r.ratio = Object.fromEntries(['yellow', 'pink', 'purple', 'custom', 'plain'].map((k) => [k, r[k] && r[k].bg[3] === 255 ? +contrast(r[k].bg, r[k].ink).toFixed(2) : null]));
    return r;
  })()`);
}

function judge(c, label) {
  const same = (x, y) => x && y && x.slice(0, 3).join() === y.slice(0, 3).join();
  const yellowish = c.yellow && c.yellow.bg[0] > c.yellow.bg[2] + 20 && c.yellow.bg[1] > c.yellow.bg[2] + 15;
  const pinkish = c.pink && c.pink.bg[0] > c.pink.bg[1] + 15;
  const purplish = c.purple && c.purple.bg[2] > c.purple.bg[1] + 10;
  const custom = same(c.custom?.bg, [51, 85, 204]);
  const tones = !same(c.plain?.bg, c.yellow?.bg) && !same(c.yellow?.bg, c.pink?.bg);
  const col = c.colPlain !== c.colBlue && c.dot && c.dot[2] > c.dot[0] + 30;
  const readable = Object.values(c.ratio).every((v) => v === null || v >= 4.5);
  const ok = yellowish && pinkish && purplish && custom && tones && col && readable;
  check(ok, `colors show (${label}): yellow, pink, purple, custom #3355cc, blue column; text readable`,
    ok ? `contrast ${JSON.stringify(c.ratio)}` : JSON.stringify({ yellowish, pinkish, purplish, custom, tones, col, readable, c }).slice(0, 600));
}

/** Rects of a card and the card below it on every frame for `ms`, while `act` runs. */
async function watchPair(p, upper, lower, ms, act) {
  await p.js(`(() => { const a = document.querySelector('.kc[data-id="${upper}"]'), b = document.querySelector('.kc[data-id="${lower}"]'); window.__pair = [];
    const t0 = performance.now(); const f = () => { const ra = a.getBoundingClientRect(), rb = b.getBoundingClientRect(); window.__pair.push([+(rb.top - ra.bottom).toFixed(1), +ra.height.toFixed(1), +rb.top.toFixed(1)]);
      if (performance.now() - t0 < ${ms}) requestAnimationFrame(f); }; requestAnimationFrame(f); })(); 1`);
  await act();
  await sleep(ms + 120);
  return p.js('window.__pair');
}

export async function looks({ sb, pageTargets, connect, mac }) {
  const shots = process.env.VEYRA_KB_SHOTS || '';
  if (shots) mkdirSync(shots, { recursive: true });
  const doc = await sb.call('workspace.create', { kind: 'kanban', title: 'Product launch', data: demoBoard() });
  if (!check(!!doc?.id, 'the demo board is created', JSON.stringify(doc).slice(0, 200))) return;
  await sb.call('tabs.new', { url: `veyra://kanban/?id=${doc.id}` });
  let t;
  await until(async () => (t = (await pageTargets(`veyra://kanban/?id=${doc.id}`))[0]), 10000);
  const p = await connect(t);
  check(await until(() => p.js(`document.querySelectorAll('.kc[data-id]').length === 9`), 10000), 'the demo board shows its 9 cards');
  await sleep(700); // The checklist chunk and the interactions (idle preload).
  await p.js(PAGE_HELPERS);
  const saved = async () => (await p.call('workspace.get', { id: doc.id }))?.data;

  // ---------------------------------------------------------------- colors
  const P = await paletteCode();
  for (const theme of ['light', 'dark']) {
    await sb.call('settings.set', { key: 'appearance.theme', value: theme });
    for (const finish of ['matte', 'glossy', 'frosted', 'satin', 'paper', 'aurora']) {
      await sb.call('settings.set', { key: 'appearance.finish', value: finish });
      await sleep(350);
      judge(await colors(p), `${theme}, ${finish}`);
    }
    await sb.call('settings.set', { key: 'appearance.finish', value: 'matte' });
    if (P) {
      for (const id of ['aurora', 'graphite']) {
        const preset = P.PRESETS.find((x) => x.id === id);
        await sb.call('settings.set', { key: 'appearance.palette', value: P.encodePalette(P.presetSource(preset)) });
        await sleep(350);
        judge(await colors(p), `${theme}, palette ${id}`);
      }
      await sb.call('settings.set', { key: 'appearance.palette', value: '' });
    }
    await sleep(350);
    if (shots) {
      const s = await p.send('Page.captureScreenshot', { format: 'png' });
      writeFileSync(join(shots, `kanban_${mac ? 'mac' : 'win'}_${theme}.png`), Buffer.from(s.data, 'base64'));
    }
  }
  await sb.call('settings.set', { key: 'appearance.theme', value: 'light' });

  // ---------------------------------------------------------------- priority
  const prio = (id) => p.js(`document.querySelector('.kc[data-id="${id}"] .chip.prio')?.textContent.trim() ?? ''`);
  const labels = [await prio('a'), await prio('b'), await prio('c'), await prio('i')];
  check(JSON.stringify(labels) === JSON.stringify(['Urgent', 'High', 'Medium', 'Low']), 'priority chips say Urgent, High, Medium, Low', JSON.stringify(labels));
  await p.js(`document.querySelector('.kc[data-id="e"]').focus(); 1`);
  await p.key('4');
  check(await until(async () => (await prio('e')) === 'Urgent', 2000), 'key 4 on a card sets Urgent');
  check(await until(async () => (await saved())?.cards.e.prio === 4, 3000), 'the priority is saved');
  await p.key('0');
  check(await until(async () => (await prio('e')) === '', 2000), 'key 0 clears the priority');

  // ---------------------------------------------------------------- checklist: open inside the card, nothing overlaps
  const toggle = await p.rect('.kc[data-id="i"] .chip.prog');
  const h0 = (await p.rect('.kc[data-id="i"]')).height;
  const open = await watchPair(p, 'i', 'b', 600, () => p.click(toggle.x, toggle.y));
  const gaps = open.map((f) => f[0]);
  const h1 = open.at(-1)[1];
  check(h1 > h0 + 40, `the checklist opens inside the card (height ${h0.toFixed(0)} -> ${h1.toFixed(0)} px)`);
  check(open.length > 8 && Math.min(...gaps) >= Math.max(...gaps) - 1 && Math.min(...gaps) > 0,
    `the card below moves with it in every frame: no overlap (${open.length} frames, gap ${Math.min(...gaps)}..${Math.max(...gaps)} px)`);
  check(new Set(open.map((f) => f[1])).size > 3, 'the opening is animated (the height grows over several frames)');
  check(await p.js(`document.querySelector('.kc[data-id="i"] .chip.prog').getAttribute('aria-expanded') === 'true'`), 'the toggle says expanded');
  check(await until(async () => (await saved())?.cards.i.open === true, 3000), 'the open checklist is saved');
  // Add and check items inline.
  const add = await p.rect('.kc[data-id="i"] .cl .add');
  if (check(!!add, 'the checklist has an add field')) {
    await p.click(add.x, add.y);
    await p.type('Write the plan');
    await p.key('Enter');
    check(await until(async () => (await saved())?.cards.i.checks.length === 3, 3000), 'Enter adds an item (saved)');
    await p.key('Escape');
    const box = await p.rect('.kc[data-id="i"] .cl .row:not(.done) input[type="checkbox"]');
    if (box) await p.click(box.x, box.y);
    check(await until(async () => (await saved())?.cards.i.checks.filter((c) => c.done).length === 2, 3000), 'clicking a box checks the item (saved)');
    check(await until(() => p.js(`document.querySelector('.kc[data-id="i"] .chip.prog').textContent.includes('2/3')`), 2000), 'the progress chip says 2/3');
    // Reorder: Alt+ArrowUp on the last item, then drag the first item's grip below the others.
    const order = async () => (await saved())?.cards.i.checks.map((c) => c.text).join(' | ');
    await p.js(`[...document.querySelectorAll('.kc[data-id="i"] .cl .tx')].at(-1).focus(); 1`);
    await p.key('ArrowUp', 'alt');
    check(await until(async () => (await order()) === 'Collect ideas | Write the plan | Sort them by impact', 3000), 'Alt+ArrowUp moves an item up (saved)', await order());
    const grip = await p.rect('.kc[data-id="i"] .cl .row:first-child .grip');
    const last = await p.rect('.kc[data-id="i"] .cl .row:last-child');
    if (grip && last) await p.drag(grip, { x: grip.x, y: last.bottom - 2 }, 12, 20);
    check(await until(async () => (await order()) === 'Write the plan | Sort them by impact | Collect ideas', 3000), 'dragging the grip reorders items (saved)', await order());
    check(await p.js(`document.querySelectorAll('.kc[data-id="i"] .cl .row').length === 3 && !document.querySelector('.kc[data-id="i"] .cl .row.dragging')`), 'after the drag: three rows, none left lifted');
  }
  const close = await watchPair(p, 'i', 'b', 600, async () => {
    const r = await p.rect('.kc[data-id="i"] .chip.prog');
    await p.click(r.x, r.y);
  });
  const cg = close.map((f) => f[0]);
  check(close.length > 8 && Math.min(...cg) >= Math.max(...cg) - 1 && Math.min(...cg) > 0, `closing: no overlap in any frame (gap ${Math.min(...cg)}..${Math.max(...cg)} px)`);
  check(Math.abs(close.at(-1)[1] - h0) < 2, `closed, the card is its old height again (${close.at(-1)[1]} px)`);
  check(await until(async () => (await saved())?.cards.i.open === false, 3000), 'the closed checklist is saved');

  // ---------------------------------------------------------------- the lifted card follows the pointer
  {
    const a = await p.rect('.kc[data-id="e"]');
    const to = { x: a.x + 260, y: a.y + 40 };
    await p.mouse('mouseMoved', a.x, a.y);
    await p.mouse('mousePressed', a.x, a.y, { button: 'left', clickCount: 1, buttons: 1 });
    for (let i = 1; i <= 12; i++) {
      await p.mouse('mouseMoved', a.x + (to.x - a.x) * (i / 12), a.y + (to.y - a.y) * (i / 12), { button: 'left', buttons: 1 });
      await sleep(16);
    }
    await sleep(250);
    const g = await p.js(`(() => { const g = document.querySelector('.kb-ghost'); if (!g) return null; const r = g.getBoundingClientRect(); const s = getComputedStyle(g);
      return { pos: s.position, left: r.left, right: r.right, top: r.top, bottom: r.bottom, ph: !!document.querySelector('.ph') }; })()`);
    const under = g && g.pos === 'fixed' && g.left <= to.x && to.x <= g.right && g.top <= to.y && to.y <= g.bottom;
    check(!!under && g.ph, 'mid-drag: the lifted card is on screen under the pointer, a placeholder marks the slot', JSON.stringify(g));
    await p.key('Escape');
    await p.mouse('mouseReleased', to.x, to.y, { button: 'left', clickCount: 1 });
    check(await until(() => p.js(`!document.querySelector('.kb-ghost') && document.querySelector('.col[data-col="c2"] .kc[data-id="e"]') !== null`), 2000), 'Escape cancels the drag: the card stays');
  }

  // ---------------------------------------------------------------- the card menu from the keyboard
  await p.js(`document.querySelector('.kc[data-id="g"]').focus(); 1`);
  await p.key('m');
  check(await until(() => p.js(`!!document.querySelector('.menu[popover]:popover-open')`), 3000), 'M opens the card menu');
  await p.key('Escape');
  check(await until(() => p.js(`!document.querySelector('.menu[popover]:popover-open')`), 2000), 'Escape closes it');
  check(p.errors.length === 0, 'demo board: no page errors', p.errors.join(' | ').slice(0, 300));
  const tabs = await sb.js(`[...document.querySelectorAll('.tabs .tab[data-key^="t"]')].map((e) => ({ id: Number(e.dataset.key.slice(1)), active: e.classList.contains('active') }))`);
  const active = tabs.find((x) => x.active);
  p.close();
  if (active) await sb.call('tabs.close', { id: active.id });
}
