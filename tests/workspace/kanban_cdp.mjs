// Drives the Kanban board page (WRK-002) of a Veyra test build over its test-only CDP port (TST-003), for
// tests/workspace/kanban_e2e.ps1 (Windows) and kanban_e2e_mac.sh:
//   node kanban_cdp.mjs <port> <win|mac> <main|restart>
// Input is DevTools Input events into the page and bridge commands (never OS input). Covers:
//  - a new board: three columns (To do, Doing, Done), the tab title and tab icon;
//  - quick add with Enter, inline title edit (F2), dragging a card to another column with the mouse (a real
//    pointer gesture), Shift+Arrow moves a card, the card's color, undo / redo (keys), board name;
//  - every change is saved (workspace.get) and survives a reload; two tabs of one board follow each other;
//  - deleted in the sidebar: the page shows Restore, which brings it back; bad stored data never breaks the page;
//  - a checklist added with the keyboard (C) opens inside its card and stays open across the restart;
//  - looks and card features on a demo board (./kanban_looks.mjs): colors under every theme, finish and two palettes,
//    priority labels, checklists opening with no overlap, the card menu;
//  - a 320-card board renders and drags with no slow frame (frame gaps checked);
//  - across a restart (phase "restart"): the board's tab comes back with its cards.
// Prints "PASS|FAIL <what>" and "INFO <what>" lines; exits 1 on any failure.
import { cdp, check, failures, info, sleep, until } from './ws_cdp_lib.mjs';
import { looks } from './kanban_looks.mjs';

const [port, platform, phase = 'main'] = process.argv.slice(2);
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

/** The columns and card titles on screen. */
const columns = (p) =>
  p.js(`[...document.querySelectorAll('.board .col[data-col]')].map((c) => ({ id: c.dataset.col, title: c.querySelector('.col-title')?.textContent.trim() ?? '',
    cards: [...c.querySelectorAll('.kc[data-id] .title')].map((t) => t.textContent.trim()) }))`);
const cardsIn = async (p, i) => (await columns(p))[i]?.cards ?? [];
const saved = async (p, id) => {
  const d = await p.call('workspace.get', { id });
  return d?.data ? { title: d.title, cols: d.data.columns.map((c) => c.cards.map((k) => d.data.cards[k].title)), data: d.data, rev: d.rev } : null;
};
const same = (a, b) => JSON.stringify(a) === JSON.stringify(b);
const cardSel = (p, title) =>
  p.js(`(() => { const t = [...document.querySelectorAll('.kc[data-id] .title')].find((e) => e.textContent.trim() === ${JSON.stringify(title)});
    return t ? '.kc[data-id="' + t.closest('.kc').dataset.id + '"]' : null; })()`);
async function openPage(id) {
  let t;
  await until(async () => (t = (await pageTargets(`veyra://kanban/?id=${id}`))[0]), 10000);
  if (!t) return null;
  const p = await connect(t);
  await until(() => p.js(`!!document.querySelector('.board .col[data-col]') || !!document.querySelector('.gone')`), 10000);
  return p;
}
async function addCards(p, colIndex, titles) {
  const add = await p.rect(`.board .col[data-col]:nth-of-type(${colIndex + 1}) .add-card`);
  if (!add) return false;
  await p.click(add.x, add.y);
  if (!(await until(() => p.js(`document.activeElement?.classList.contains('new-card')`), 3000))) return false;
  for (const t of titles) {
    await p.type(t);
    await p.key('Enter');
    await sleep(60);
  }
  await p.key('Escape');
  return true;
}

if (phase === 'main') {
  // ---------------------------------------------------------------- a new board
  const opened = await sb.call('workspace.open', { kind: 'kanban' });
  const id = opened?.id;
  check(/^[0-9a-f]{16}$/.test(id ?? ''), 'workspace.open makes a board', JSON.stringify(opened));
  const p = await openPage(id);
  if (!check(!!p, 'the board opens in a tab')) process.exit(1);
  const cols = await columns(p);
  check(same(cols.map((c) => c.title), ['To do', 'Doing', 'Done']), 'a new board has To do, Doing, Done', JSON.stringify(cols.map((c) => c.title)));
  check((await p.js('document.title')) === 'Kanban board', 'the tab title is the board name');
  check(await until(() => p.js(`document.querySelector('link[rel="icon"]')?.href.startsWith('data:image/png')`), 3000), 'the tab icon is the Kanban icon (PNG data URL)');
  check(await until(async () => (await saved(p, id))?.cols.length === 3, 3000), 'the starting columns are saved');

  // ---------------------------------------------------------------- cards
  check(await addCards(p, 0, ['Alpha', 'Beta', 'Gamma', 'مهمة عربية']), 'the composer takes titles with Enter');
  check(same(await cardsIn(p, 0), ['Alpha', 'Beta', 'Gamma', 'مهمة عربية']), 'four cards in To do (one right-to-left)', JSON.stringify(await cardsIn(p, 0)));
  check(await until(async () => (await saved(p, id))?.cols[0].length === 4, 3000), 'the cards are saved');
  check(await p.js(`getComputedStyle([...document.querySelectorAll('.kc .title')].at(-1)).direction === 'rtl'`), 'Arabic text runs right to left');

  // Drag Alpha into Doing with the mouse.
  await sleep(400); // The interactions chunk (preloaded at 200 ms).
  const from = await p.rect(await cardSel(p, 'Alpha'));
  const to = await p.rect('.board .col[data-col]:nth-of-type(2) .cards');
  await p.drag(from, { x: to.x, y: to.top + 30 });
  check(await until(async () => same(await cardsIn(p, 1), ['Alpha']), 3000), 'a mouse drag moves Alpha to Doing', JSON.stringify(await columns(p)));
  check(await until(() => p.js(`!document.querySelector('.kb-ghost') && !document.documentElement.classList.contains('grabbing')`), 2000), 'the drag cleans up (no ghost left)');
  check(await until(async () => same((await saved(p, id))?.cols, [['Beta', 'Gamma', 'مهمة عربية'], ['Alpha'], []]), 3000), 'the move is saved');
  // Reorder inside a column: Gamma above Beta.
  const g = await p.rect(await cardSel(p, 'Gamma'));
  const b = await p.rect(await cardSel(p, 'Beta'));
  await p.drag(g, { x: b.x, y: b.top + 4 });
  check(await until(async () => same((await cardsIn(p, 0)).slice(0, 2), ['Gamma', 'Beta']), 3000), 'a drag inside a column reorders', JSON.stringify(await cardsIn(p, 0)));

  // Undo / redo with the keys (focus on the page body).
  await p.js(`document.activeElement?.blur(); 1`);
  await p.key('z', 'mod');
  check(await until(async () => same((await cardsIn(p, 0)).slice(0, 2), ['Beta', 'Gamma']), 2000), `${mac ? 'Cmd' : 'Ctrl'}+Z undoes the reorder`);
  await p.key('z', 'mod');
  check(await until(async () => same(await cardsIn(p, 1), []), 2000), 'a second undo puts Alpha back in To do');
  await p.key('z', 'mod+shift');
  check(await until(async () => same(await cardsIn(p, 1), ['Alpha']), 2000), `${mac ? 'Cmd' : 'Ctrl'}+Shift+Z redoes`);
  check(await until(async () => same((await saved(p, id))?.cols[1], ['Alpha']), 3000), 'undo and redo are saved');

  // Keyboard: Shift+ArrowRight moves the focused card to the next column; F2 edits its title.
  await p.js(`document.querySelector(${JSON.stringify(await cardSel(p, 'Alpha'))}).focus(); 1`);
  await p.key('ArrowRight', 'shift');
  check(await until(async () => same(await cardsIn(p, 2), ['Alpha']), 2000), 'Shift+ArrowRight moves the card to Done', JSON.stringify(await columns(p)) + ' focus=' + (await p.js('document.activeElement?.className')));
  check(await until(() => p.js(`document.activeElement?.matches('.kc[data-id]') && document.activeElement.textContent.includes('Alpha')`), 2000), 'the moved card keeps the focus');
  await p.key('F2');
  if (await until(() => p.js(`document.activeElement?.tagName === 'TEXTAREA'`), 3000)) {
    await p.js(`document.activeElement.select(); 1`);
    await p.type('Alpha done');
    await p.key('Enter');
    check(await until(async () => (await cardsIn(p, 2))[0] === 'Alpha done', 2000), 'F2 edits the title inline');
  } else check(false, 'F2 opens the inline editor');

  // The card's color (details sheet: Enter on the card).
  await p.js(`document.querySelector(${JSON.stringify(await cardSel(p, 'Beta'))}).focus(); 1`);
  await p.key('Enter');
  if (check(await until(() => p.js(`!!document.querySelector('dialog.sheet[open]')`), 3000), 'Enter opens the card sheet')) {
    const sw = await p.rect('dialog.sheet .swatch[aria-label="pink"], dialog.sheet .swatch.tone-pink');
    if (sw) await p.click(sw.x, sw.y);
    await p.key('Escape');
    await until(() => p.js(`!document.querySelector('dialog.sheet[open]')`), 2000);
    const beta = await cardSel(p, 'Beta');
    check(await until(() => p.js(`document.querySelector(${JSON.stringify(beta)})?.classList.contains('tone-pink')`), 2000),'the card takes its own color (pink sticky note)');
    check(await until(async () => {
      const s = await saved(p, id);
      return Object.values(s.data.cards).find((c) => c.title === 'Beta')?.color === 'pink';
    }, 3000), 'the color is saved');
  }

  // Board name -> tab title.
  await p.js(`(() => { const i = document.querySelector('.board-title'); i.focus(); i.select(); return 1; })()`);
  await p.type('Launch plan');
  await p.key('Enter');
  check(await until(() => p.js(`document.title === 'Launch plan'`), 2000), 'renaming the board renames the tab');
  check(await until(async () => (await saved(p, id))?.title === 'Launch plan', 3000), 'the name is saved');

  // A checklist from the keyboard: C on Beta opens it with the add field focused.
  await p.js(`document.querySelector(${JSON.stringify(await cardSel(p, 'Beta'))}).focus(); 1`);
  await p.key('c');
  if (check(await until(() => p.js(`!!document.activeElement?.matches('.kc .cl .add')`), 3000), 'C opens a checklist with the add field focused')) {
    await p.type('Step one');
    await p.key('Enter');
    await p.type('Step two');
    await p.key('Enter');
    await p.key('Escape');
    check(await until(async () => {
      const s = await saved(p, id);
      const beta = Object.values(s.data.cards).find((c) => c.title === 'Beta');
      return beta?.open === true && beta.checks.map((c) => c.text).join() === 'Step one,Step two';
    }, 3000), 'the items and the open checklist are saved');
    const [betaSel, gammaSel] = [await cardSel(p, 'Beta'), await cardSel(p, 'Gamma')];
    const gap = await p.js(`document.querySelector(${JSON.stringify(gammaSel)}).getBoundingClientRect().top - document.querySelector(${JSON.stringify(betaSel)}).getBoundingClientRect().bottom`);
    check(gap > 0, `the open checklist does not overlap the card below (gap ${gap} px)`);
  }

  await looks({ sb, pageTargets, connect, mac });
  // Back to the board's tab (closing the demo tab may have activated another one).
  const rows = await sb.js(`[...document.querySelectorAll('.tabs .tab[data-key^="t"]')].map((e) => ({ id: Number(e.dataset.key.slice(1)), title: e.querySelector('.title')?.textContent.trim() ?? '' }))`);
  const mine = rows.find((r) => r.title.startsWith('Launch plan'));
  if (mine) await sb.call('tabs.activate', { id: mine.id });
  await sleep(300);

  // ---------------------------------------------------------------- reload
  const before = await columns(p);
  await sb.call('nav.reload'); // The browser's Reload (a page's own location.reload loses its event subscription: reported).
  await sleep(300);
  await until(() => p.js(`!!document.querySelector('.board .col[data-col] .kc')`), 10000);
  check(same(await columns(p), before), 'everything is there after a reload', JSON.stringify(await columns(p)));
  check(p.errors.length === 0, 'no page errors', p.errors.join(' | ').slice(0, 300));

  // ---------------------------------------------------------------- two tabs of one board
  await sb.call('tabs.new', { url: `veyra://kanban/?id=${id}` });
  let p2;
  await until(async () => {
    const ts = await pageTargets(`veyra://kanban/?id=${id}`);
    if (ts.length !== 2) return false;
    for (const t of ts) {
      const c = await connect(t);
      if ((await c.js('performance.timeOrigin')) !== (await p.js('performance.timeOrigin'))) return (p2 = c);
      c.close();
    }
    return false;
  }, 8000);
  if (check(!!p2, 'a second tab opens the same board')) {
    await until(() => p2.js(`!!document.querySelector('.board .kc')`), 8000);
    await addCards(p2, 1, ['From tab two']);
    check(await until(async () => (await cardsIn(p, 1)).includes('From tab two'), 4000), 'a card added in one tab shows in the other');
    p2.close();
    const tabs = (await sb.js(`[...document.querySelectorAll('.tabs .tab[data-key^="t"]')].map((e) => ({ id: Number(e.dataset.key.slice(1)), active: e.classList.contains('active') }))`));
    const active = tabs.find((t) => t.active);
    if (active) await sb.call('tabs.close', { id: active.id });
  }

  // ---------------------------------------------------------------- deleted, then restored
  check((await sb.call('workspace.delete', { id }))?.ok === true, 'the sidebar deletes the board');
  check(await until(() => p.js(`!!document.querySelector('.gone') && [...document.querySelectorAll('.gone button')].some((b) => b.textContent.trim() === 'Restore')`), 4000), 'the open page shows "deleted" with Restore');
  const restore = await p.js(`(() => { const b = [...document.querySelectorAll('.gone button')].find((b) => b.textContent.trim() === 'Restore'); if (!b) return null; const r = b.getBoundingClientRect(); return { x: r.left + r.width / 2, y: r.top + r.height / 2 }; })()`);
  if (restore) await p.click(restore.x, restore.y);
  else await sb.call('workspace.restore', { id });
  await sleep(500);
  check(await until(async () => (await cardsIn(p, 0)).length === 3, 8000), 'Restore brings the board back with its cards', (await p.js('location.href + " | " + document.body.innerText.slice(0, 120)').catch((e) => String(e))));

  // ---------------------------------------------------------------- bad data never breaks the page
  const bad = await sb.call('workspace.create', { kind: 'kanban', title: 'Bad data', data: { v: 99, columns: [{ id: 'BAD ID', title: 7, cards: 'x' }, null, { id: 'ok1', title: 'Kept', cards: ['c1', 'c1', 'nope'] }], cards: { c1: { id: 'c1', title: 'Valid card', color: 'url(x)', prio: 99, checks: 'no' } } } });
  if (bad?.id) {
    await sb.call('tabs.new', { url: `veyra://kanban/?id=${bad.id}` });
    const pb = await openPage(bad.id);
    const bc = pb ? await columns(pb) : [];
    check(!!pb && bc.some((c) => c.title === 'Kept' && same(c.cards, ['Valid card'])), 'bad stored data: the page shows what is valid', JSON.stringify(bc));
    check(!!pb && pb.errors.length === 0, 'bad stored data: no page errors', pb?.errors.join(' | ').slice(0, 300));
    pb?.close();
  } else check(false, 'workspace.create with bad data', JSON.stringify(bad));

  // ---------------------------------------------------------------- a big board
  const big = { v: 2, columns: [], cards: {}, labels: [{ id: 'l1', name: 'Bug', color: 'pink' }], archive: [] };
  const tones = ['', 'yellow', 'blue', 'green', 'pink', 'purple'];
  for (let c = 0; c < 4; c++) {
    const col = { id: `c${c}`, title: `Column ${c + 1}`, color: '', wip: 0, collapsed: false, cards: [] };
    for (let i = 0; i < 80; i++) {
      const cid = `k${c}x${i}`;
      big.cards[cid] = { id: cid, title: `Card ${c}-${i} with a title long enough to wrap onto a second line`, desc: i % 3 ? '' : 'Notes', color: tones[i % tones.length], labels: i % 4 ? [] : ['l1'], due: '', prio: i % 5, checks: [], created: 0 };
      col.cards.push(cid);
    }
    big.columns.push(col);
  }
  const bigDoc = await sb.call('workspace.create', { kind: 'kanban', title: 'Big board', data: big });
  if (bigDoc?.id) {
    const t0 = Date.now();
    await sb.call('tabs.new', { url: `veyra://kanban/?id=${bigDoc.id}` });
    const pg = await openPage(bigDoc.id);
    await until(() => pg.js(`document.querySelectorAll('.kc[data-id]').length === 320`), 10000);
    const n = await pg.js(`document.querySelectorAll('.kc[data-id]').length`);
    check(n === 320, `a 320-card board renders (${n} cards, ${Date.now() - t0} ms from opening the tab)`);
    await sleep(500);
    // Frame gaps while dragging a card across the board.
    await pg.js(`window.__gaps = []; (() => { let last = performance.now(); const f = (t) => { window.__gaps.push(t - last); last = t; if (window.__gaps.length < 2000) requestAnimationFrame(f); }; requestAnimationFrame(f); })(); 1`);
    const a = await pg.rect(await cardSel(pg, 'Card 0-1 with a title long enough to wrap onto a second line'));
    const dest = await pg.rect('.board .col[data-col]:nth-of-type(3) .cards');
    await pg.drag(a, { x: dest.x, y: dest.top + 40 }, 30, 16);
    const moved = await until(async () => (await cardsIn(pg, 2)).includes('Card 0-1 with a title long enough to wrap onto a second line'), 3000);
    check(moved, 'a card drags on the 320-card board');
    const gaps = await pg.js(`window.__gaps.slice(2)`);
    const sorted = [...gaps].sort((x, y) => x - y);
    const p95 = sorted[Math.floor(sorted.length * 0.95)] ?? 0;
    info(`320 cards, during the drag: ${gaps.length} frames, median ${sorted[Math.floor(sorted.length / 2)]?.toFixed(1)} ms, p95 ${p95.toFixed(1)} ms, max ${sorted.at(-1)?.toFixed(1)} ms`);
    // Up to 0.3.1 each pick-up and drop cost a 240-350 ms frame here (a layout per card in the glide).
    check(sorted.at(-1) < 100, `320 cards: no slow frame while dragging (max ${sorted.at(-1)?.toFixed(1)} ms, limit 100)`);
    check(pg.errors.length === 0, 'big board: no page errors', pg.errors.join(' | ').slice(0, 300));
    pg.close();
  } else check(false, 'workspace.create big board', JSON.stringify(bigDoc).slice(0, 200));

  // ---------------------------------------------------------------- restart
  check((await sb.call('session.setStartup', { mode: 'restore' }))?.ok === true, 'startup: continue where you left off');
  console.log(`IDS ${JSON.stringify({ kanban: id })}`);
  p.close();
  await sleep(1200); // Let the last save land.
  info('quitting for the restart phase');
  void sb.call('app.quit').catch(() => {});
  await sleep(500);
  process.exit(failures() ? 1 : 0);
}

if (phase === 'restart') {
  const ids = JSON.parse(process.env.VEYRA_KB_IDS || '{}');
  check(!!ids.kanban, 'the main phase passed the board id');
  // The restored tab may sleep until activated: find its row by title and activate it.
  let row;
  await until(async () => {
    const rows = await sb.js(`[...document.querySelectorAll('.tabs .tab[data-key^="t"]')].map((e) => ({ id: Number(e.dataset.key.slice(1)), title: e.querySelector('.title')?.textContent.trim() ?? '' }))`);
    return (row = rows.find((r) => r.title.startsWith('Launch plan')));
  }, 10000);
  check(!!row, 'the board\'s tab is back after the restart');
  if (row) await sb.call('tabs.activate', { id: row.id });
  const p = await openPage(ids.kanban);
  if (check(!!p, 'the restored tab loads the board')) {
    const cols = await columns(p);
    check(cols[0]?.cards.length === 3 && cols[2]?.cards[0] === 'Alpha done', 'the cards survived the restart', JSON.stringify(cols));
    const beta = await cardSel(p, 'Beta');
    check(!!beta && (await until(() => p.js(`document.querySelectorAll(${JSON.stringify(beta + '.expanded .cl .row')}).length === 2`), 4000)), 'the open checklist (two items) survived the restart');
    check((await p.js('document.title')) === 'Launch plan', 'the name survived the restart');
  }
  void sb.call('app.quit').catch(() => {});
  await sleep(500);
  process.exit(failures() ? 1 : 0);
}
