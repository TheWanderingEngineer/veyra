<script lang="ts">
  // veyra://kanban/?id=<doc> (WRK-002): one board per document (docs/bridge/workspace.md). Columns of cards, dragged
  // with the pointer or moved with Shift+arrows (./interact.ts, a lazy chunk loaded when the page is idle), edited
  // inline (F2) or in the card sheet (Enter, click; lazy), with a quick menu per card (lazy) and checklists that
  // expand inside the card (./Checklist.svelte, lazy). Every edit is a new board value (./board.ts): undo keeps the
  // old ones, the autosaver stores the new one.
  import { onMount, tick } from 'svelte';
  import * as B from './board';
  import { openDoc, type DocSession } from '../../lib/docSession';
  import { inTextField, undoKey, undoStack } from '../../lib/undo';
  import { toneStyle } from '../../lib/tones';
  import { P } from './icons';
  import I from './I.svelte';
  import CardView from './Card.svelte';
  import type { Drag, Host } from './interact';
  import { kb, shrink } from './ctl';
  import type { Overlay, OverlayApi } from './Overlays.svelte';

  const FILTER = 'M4 6h16M7 12h10M10 18h4';
  const HELP = 'M12 21a9 9 0 1 0 0-18a9 9 0 1 0 0 18zM9.6 9.3a2.5 2.5 0 0 1 4.8.9c0 1.7-2.4 2.2-2.4 3.6M12 17h.01';

  const PH = '§';

  let status = $state<'loading' | 'ready' | 'gone'>('loading');
  let goneId = $state('');
  let goneError = $state('');
  let restorable = $state(false);
  let board = $state.raw<B.Board>({ v: B.VERSION, columns: [], cards: {}, labels: [], archive: [] });
  let title = $state('');
  let query = $state('');
  let filter = $state.raw<B.Filter>(B.NO_FILTER);
  let session: DocSession<B.Board> | null = null;
  const history = undoStack<B.Board>();
  let canUndo = $state(false);
  let canRedo = $state(false);
  let editing = $state<string | null>(null);
  let renaming = $state<string | null>(null);
  let composer = $state<string | null>(null);
  let drag = $state<Drag | null>(null);
  /** The card sheet, archive, shortcuts, a menu or the filter (./Overlays.svelte, one lazy chunk). */
  let overlay = $state.raw<Overlay | null>(null);
  let live = $state('');
  let boardEl: HTMLElement | undefined = $state();
  let fadeL = $state(false);
  let fadeR = $state(false);

  // The filter (./ops.ts matcher) loads with the first letter typed or the first filter chosen.
  let ops = $state.raw<typeof import('./ops') | null>(null);
  const filters = $derived(B.filterCount(filter));
  const match = $derived(ops && (query.trim() || filters) ? ops.matcher(board, query, filter) : null);
  $effect(() => {
    if ((query || filters) && !ops) void import('./ops').then((m) => (ops = m));
  });
  // The same Map while the labels are the same array: a card move must not re-render every card's labels.
  let labelSrc: B.Label[] | null = null;
  let labelMemo = new Map<string, B.Label>();
  const labelMap = $derived.by(() => {
    if (board.labels !== labelSrc) labelMemo = new Map((labelSrc = board.labels).map((l) => [l.id, l]));
    return labelMemo;
  });
  const stats = $derived.by(() => {
    let cards = 0;
    let overdue = 0;
    let shown = 0;
    for (const c of board.columns)
      for (const id of c.cards) {
        const card = board.cards[id]!;
        cards++;
        if (card.due && B.dueState(card.due) === 'overdue') overdue++;
        if (match?.(card)) shown++;
      }
    return { cards, overdue, shown };
  });

  const shownOf = (c: B.Column) => (match ? c.cards.filter((id) => match(board.cards[id]!)) : c.cards);
  function itemsOf(c: B.Column): string[] {
    const shown = shownOf(c);
    if (drag?.kind !== 'card') return shown;
    const rest = shown.filter((id) => id !== drag!.id);
    if (drag.col === c.id) rest.splice(drag.slot, 0, PH);
    return rest;
  }
  const columnItems = $derived.by(() => {
    if (drag?.kind !== 'col') return board.columns;
    const rest: (B.Column | null)[] = board.columns.filter((c) => c.id !== drag!.id);
    rest.splice(drag.slot, 0, null);
    return rest;
  });

  // ------------------------------------------------------------------ document

  onMount(() => {
    void (async () => {
      const S = await import('./schema');
      const r = await openDoc<B.Board>({
        kind: 'kanban',
        parse: S.parseBoard,
        isNew: S.isEmptyData,
        toJson: B.toJson,
        onRemote: (data, t) => {
          history.clear();
          syncUndo();
          board = data;
          title = t;
        },
        onGone: () => {
          goneId = session?.id ?? '';
          restorable = true;
          status = 'gone';
        },
      });
      if (!r.ok) {
        goneId = r.id;
        goneError = r.error ?? '';
        restorable = !!r.restorable;
        status = 'gone';
        return;
      }
      session = r.session;
      board = session.data;
      title = session.title;
      // Expanded checklists are drawn on the first frame (no jump once the page shows).
      if (Object.values(board.cards).some((c) => c.open)) await loadChecklist();
      status = 'ready';
      setTimeout(() => (instant = false), 400);
      // The interactions and the checklist, before the first drag, key or expand.
      setTimeout(loadInteract, 200);
    })();
  });

  const syncUndo = () => {
    canUndo = history.canUndo;
    canRedo = history.canRedo;
  };

  /** Shows and saves an edited board; `key` merges quick edits of one thing into one undo step. */
  function commit(next: B.Board, key = '') {
    if (next === board) return;
    history.record(board, key);
    board = next;
    session?.save(next);
    syncUndo();
  }
  const edit = (fn: (b: B.Board) => B.Board, key = '') => commit(fn(board), key);
  /** A view change (an expanded checklist): saved, not an undo step. */
  function view(fn: (b: B.Board) => B.Board) {
    const next = fn(board);
    if (next === board) return;
    board = next;
    session?.save(next);
  }

  /** Runs a change and glides every card and column that moved because of it (once ./interact.ts is loaded). */
  async function glide(change: () => void) {
    if (ix && boardEl) await ix.glide(boardEl, change);
    else change();
  }

  async function step(dir: 'undo' | 'redo') {
    const prev = dir === 'undo' ? history.undo(board) : history.redo(board);
    if (!prev) return;
    const next = B.keepOpen(prev, board);
    editing = renaming = null;
    await glide(() => {
      board = next;
      session?.save(next);
    });
    syncUndo();
    say(dir === 'undo' ? 'Undone' : 'Redone');
  }

  function rename(t: string) {
    session?.rename(t);
    title = session?.title ?? t;
  }

  function say(text: string) {
    live = '';
    queueMicrotask(() => (live = text));
  }

  const notify = (text: string) =>
    import('../../lib/toast').then((m) => m.toast(text, { action: { label: 'Undo', run: () => step('undo') } }));

  // ------------------------------------------------------------------ checklists

  let Checklist = $state.raw<typeof import('./Checklist.svelte').default | null>(null);
  let instant = $state(true);
  const loadChecklist = () => import('./Checklist.svelte').then((m) => (Checklist = m.default));
  Object.assign(kb, { edit, view, focusCard, say });

  async function toggle(id: string, open?: boolean) {
    const card = board.cards[id];
    if (!card) return;
    const want = open ?? !card.open;
    if (want && !Checklist) await loadChecklist();
    if (want && !card.checks.length) kb.wantsAdd = id;
    // Closing: the list shrinks away first, the cards below glide up with it.
    if (!want && card.open) await shrink(boardEl?.querySelector(`.kc[data-id="${id}"] .cl`), reduced());
    view((b) => B.updateCard(b, id, { open: want }));
    say(want ? 'Checklist shown' : 'Checklist hidden');
    if (want && card.open) boardEl?.querySelector<HTMLInputElement>(`.kc[data-id="${id}"] .cl .add`)?.focus();
  }

  // ------------------------------------------------------------------ cards and columns

  function saveTitle(id: string, t: string | null) {
    editing = null;
    if (t !== null && t.trim()) edit((b) => B.updateCard(b, id, { title: t.trim() }));
    void tick().then(() => focusCard(id));
  }

  function addCard(colId: string, input: HTMLInputElement) {
    if (!input.value.trim()) return;
    commit(B.addCard(board, colId, input.value)[0]);
    input.value = '';
    void tick().then(() => {
      const list = boardEl?.querySelector(`.col[data-col="${colId}"] .cards`);
      list?.scrollTo({ top: list.scrollHeight, behavior: motion() });
    });
  }

  async function addColumn() {
    const [next, id] = B.addColumn(board, 'New column');
    if (!id) return;
    commit(next);
    renaming = id;
    await tick();
    boardEl?.scrollTo({ left: document.dir === 'rtl' ? -boardEl.scrollWidth : boardEl.scrollWidth, behavior: motion() });
  }

  function saveColumnTitle(colId: string, input: HTMLInputElement, keep: boolean) {
    if (renaming !== colId) return;
    renaming = null;
    const t = input.value.trim();
    if (keep && t) edit((b) => B.setColumn(b, colId, { title: t }));
  }

  function archive(id: string) {
    const at = B.locate(board, id);
    const next = at && board.columns[at.col]!.cards[at.index + 1];
    void glide(() => edit((b) => B.archiveCard(b, id)));
    if (overlay?.kind === 'details' && overlay.id === id) overlay = null;
    void notify('Card archived');
    if (next) void tick().then(() => focusCard(next));
  }

  function setPrio(id: string, prio: number) {
    const card = board.cards[id];
    if (!card || card.prio === prio) return;
    edit((b) => B.updateCard(b, id, { prio }));
    say(prio ? `${B.PRIORITIES[prio]} priority` : 'No priority');
  }

  function focusCard(id: string) {
    boardEl?.querySelector<HTMLElement>(`.kc[data-id="${id}"]`)?.focus();
  }

  const collapse = (colId: string, collapsed: boolean) => glide(() => edit((b) => B.setColumn(b, colId, { collapsed })));

  function cardMenuAt(id: string) {
    const card = boardEl?.querySelector<HTMLElement>(`.kc[data-id="${id}"]`);
    const r = card?.querySelector('.more')?.getBoundingClientRect();
    const c = card?.getBoundingClientRect();
    if (c) overlay = { kind: 'card', id, x: r ? r.right - 288 : c.left, y: (r ?? c).bottom + 6 };
  }

  const api: OverlayApi = {
    edit,
    glide,
    notify,
    archive,
    toggle: (id) => void toggle(id),
    setFilter: (f) => (filter = f),
    rename: (colId) => (renaming = colId),
    editTitle: (id) => (editing = id),
    collapse: (colId) => collapse(colId, true),
    show: (o) => (overlay = o),
    closed: (o) => overlay === o && (overlay = null),
    focusCard: (id) => void tick().then(() => !overlay && focusCard(id)),
  };

  // ------------------------------------------------------------------ input (./interact.ts)

  let ix: typeof import('./interact') | null = null;
  let Editor = $state.raw<typeof import('./TitleEdit.svelte').default | null>(null);
  const loadInteract = () => {
    void import('./TitleEdit.svelte').then((m) => (Editor = m.default));
    void loadChecklist();
    void import('./Overlays.svelte');
    return import('./interact').then((m) => (ix = m));
  };

  const host: Host = {
    get board() {
      return board;
    },
    get drag() {
      return drag;
    },
    set drag(d) {
      drag = d;
    },
    get editing() {
      return editing;
    },
    get renaming() {
      return renaming;
    },
    get root() {
      return boardEl;
    },
    shownOf,
    commit,
    glide,
    focusCard,
    say,
    details: (id) => (overlay = { kind: 'details', id }),
    edit: (id) => (editing = id),
    archive,
    prio: setPrio,
    menu: cardMenuAt,
    toggle: (id) => void toggle(id),
    compose: (colId) => (composer = colId),
  };

  function onPointerDown(e: PointerEvent) {
    if (status !== 'ready') return;
    if (ix) ix.pointerDown(host, e);
    else void loadInteract().then((m) => m.pointerDown(host, e));
  }

  function onBoardClick(e: MouseEvent) {
    const t = e.target as HTMLElement;
    const card = t.closest<HTMLElement>('.kc[data-id]');
    if (!card || card.dataset.id === editing || t.closest('.cl')) return;
    const id = card.dataset.id!;
    const act = t.closest<HTMLElement>('[data-act]')?.dataset.act;
    if (act === 'menu') cardMenuAt(id);
    else if (act === 'checks') void toggle(id);
    else if (!t.closest('button, a, input, textarea')) overlay = { kind: 'details', id };
  }

  function onContextMenu(e: MouseEvent) {
    const t = e.target as HTMLElement;
    const card = t.closest<HTMLElement>('.kc[data-id]');
    if (!card || inTextField(t) || t.closest('.cl')) return;
    e.preventDefault();
    overlay = { kind: 'card', id: card.dataset.id!, x: e.clientX, y: e.clientY };
  }

  function onBoardKey(e: KeyboardEvent) {
    const t = e.target as HTMLElement;
    if (!ix || inTextField(t) || !t.matches('.kc[data-id]')) return;
    if (ix.cardKey(host, e, t.dataset.id!)) e.preventDefault();
  }

  function onWindowKey(e: KeyboardEvent) {
    if (status !== 'ready' || (overlay && overlay.kind !== 'filter') || inTextField(e.target)) return;
    const u = undoKey(e);
    if (u) {
      e.preventDefault();
      void step(u);
    } else if (e.key === '/' && !e.ctrlKey && !e.metaKey) {
      e.preventDefault();
      document.getElementById('kb-search')?.focus();
    } else if (e.key === '?' && !e.ctrlKey && !e.metaKey) {
      e.preventDefault();
      overlay = { kind: 'help' };
    }
  }

  const reduced = () => matchMedia('(prefers-reduced-motion: reduce)').matches;
  const motion = (): ScrollBehavior => (reduced() ? 'auto' : 'smooth');
  const focus = (el: HTMLInputElement) => queueMicrotask(() => (el.focus(), el.select()));

  /** The board element: fades its edges where more columns lie beyond them (scroll, resize, columns added). */
  function boardRef(el: HTMLElement) {
    boardEl = el;
    let raf = 0;
    const measure = () => {
      raf = 0;
      const x = Math.abs(el.scrollLeft);
      const l = x > 1;
      const r = x + el.clientWidth < el.scrollWidth - 1;
      const rtl = getComputedStyle(el).direction === 'rtl';
      if ((rtl ? r : l) !== fadeL) fadeL = rtl ? r : l;
      if ((rtl ? l : r) !== fadeR) fadeR = rtl ? l : r;
    };
    const queue = () => (raf ||= requestAnimationFrame(measure));
    el.addEventListener('scroll', queue, { passive: true });
    const ro = new ResizeObserver(queue);
    ro.observe(el);
    const mo = new MutationObserver(queue);
    mo.observe(el, { childList: true });
    queue();
    return {
      destroy() {
        ro.disconnect();
        mo.disconnect();
        cancelAnimationFrame(raf);
      },
    };
  }

  function openMenu(colId: string, btn: HTMLElement) {
    const r = btn.getBoundingClientRect();
    overlay = { kind: 'col', col: colId, x: Math.min(r.left, innerWidth - 248), y: r.bottom + 6 };
  }
  function openFilter(btn: HTMLElement) {
    const r = btn.getBoundingClientRect();
    overlay = { kind: 'filter', x: r.right - 292, y: r.bottom + 6 };
  }
</script>

<svelte:window onkeydown={onWindowKey} />

{#if status === 'gone'}
  {#await Promise.all([import('./Gone.svelte'), import('../../styles/kit.css')]) then [G]}<G.default kind="kanban" id={goneId} noun="board" error={goneError} {restorable} />{/await}
{:else}
  <div class="page" class:loading={status === 'loading'}>
    <div class="top">
      <div class="heading">
        <input
          class="board-title"
          dir="auto"
          aria-label="Board name"
          value={title}
          maxlength="120"
          onchange={(e) => rename(e.currentTarget.value)}
          onkeydown={(e) => e.key === 'Enter' && e.currentTarget.blur()}
        />
        <p class="sub" aria-live="off">
          <span>{board.columns.length} {board.columns.length === 1 ? 'column' : 'columns'}</span><span class="sep">·</span><span
            >{stats.cards} {stats.cards === 1 ? 'card' : 'cards'}</span
          >{#if stats.overdue}<span class="sep">·</span><span class="late">{stats.overdue} overdue</span>{/if}{#if match}<span class="sep">·</span><span class="shown"
              >{stats.shown} shown</span
            >{/if}
        </p>
      </div>
      <div class="tools">
        <label class="search">
          <I d={P.search} size={15} />
          <input id="kb-search" type="search" placeholder="Search cards" aria-label="Search cards" value={query} oninput={(e) => (query = e.currentTarget.value)} onkeydown={(e) => e.key === 'Escape' && (query = e.currentTarget.value = '')} />
          {#if !query}<kbd aria-hidden="true">/</kbd>{/if}
        </label>
        <button type="button" class="pillbtn" class:on={filters > 0} aria-haspopup="dialog" aria-label="Filter{filters ? ` (${filters} on)` : ''}" onclick={(e) => openFilter(e.currentTarget)}>
          <I d={FILTER} size={15} />Filter{#if filters}<span class="count-badge">{filters}</span>{/if}
        </button>
        <span class="divider" aria-hidden="true"></span>
        <button type="button" class="tool" aria-label="Undo" title="Undo" disabled={!canUndo} onclick={() => step('undo')}><I d={P.undo} /></button>
        <button type="button" class="tool" aria-label="Redo" title="Redo" disabled={!canRedo} onclick={() => step('redo')}><I d={P.redo} /></button>
        <button type="button" class="tool" aria-label="Archived cards ({board.archive.length})" title="Archive" onclick={() => (overlay = { kind: 'archive' })}>
          <I d={P.archive} />{#if board.archive.length}<span class="badge">{board.archive.length}</span>{/if}
        </button>
        <button type="button" class="tool" aria-label="Keyboard shortcuts" title="Keyboard shortcuts (?)" onclick={() => (overlay = { kind: 'help' })}><I d={HELP} /></button>
      </div>
    </div>

    <!-- svelte-ignore a11y_no_noninteractive_element_interactions -->
    <main
      class="board"
      class:fade-l={fadeL}
      class:fade-r={fadeR}
      use:boardRef
      aria-label="Board, {board.columns.length} columns, {stats.cards} cards"
      onpointerdown={onPointerDown}
      onclick={onBoardClick}
      oncontextmenu={onContextMenu}
      onkeydown={onBoardKey}
    >
      {#each columnItems as col (col?.id ?? PH)}
        {#if !col}
          <div class="col col-ph" style:width="{drag?.w}px" style:height="{drag?.h}px"></div>
        {:else}
          {@const tone = toneStyle(col.color)}
          {@const items = itemsOf(col)}
          {@const over = col.wip > 0 && col.cards.length > col.wip}
          <section
            class="col {tone.cls}"
            class:collapsed={col.collapsed}
            class:over
            class:dropping={drag?.kind === 'card' && drag.col === col.id}
            data-col={col.id}
            style:--tone-fill={tone.fill}
            aria-label={col.title || 'Column'}
          >
            {#if col.collapsed}
              <button type="button" class="expand" title="Expand {col.title || 'Column'}" onclick={() => collapse(col.id, false)}>
                <span class="count">{col.cards.length}</span>
                <span class="v-title" dir="auto">{col.title || 'Column'}</span>
              </button>
            {:else}
              <div class="col-head">
                {#if tone.cls}<span class="dot" aria-hidden="true"></span>{/if}
                {#if renaming === col.id}
                  <input
                    class="col-title-edit"
                    dir="auto"
                    aria-label="Column name"
                    value={col.title}
                    maxlength="120"
                    use:focus
                    onblur={(e) => saveColumnTitle(col.id, e.currentTarget, true)}
                    onkeydown={(e) => {
                      if (e.key === 'Enter') saveColumnTitle(col.id, e.currentTarget, true);
                      else if (e.key === 'Escape') saveColumnTitle(col.id, e.currentTarget, false);
                    }}
                  />
                {:else}
                  <h2 class="col-title" dir="auto" ondblclick={() => (renaming = col.id)}>{col.title || 'Column'}</h2>
                {/if}
                <span class="count" title={col.wip ? (over ? 'Over the card limit' : 'Cards / limit') : 'Cards'}>{col.cards.length}{#if col.wip}<span class="wip">/{col.wip}</span>{/if}</span>
                <span class="head-tools">
                  <button type="button" class="tool sm" aria-label="Add a card to {col.title}" title="Add a card" onclick={() => (composer = col.id)}><I d={P.plus} size={15} /></button>
                  <button type="button" class="tool sm" aria-label="Column options" title="Column options" aria-haspopup="menu" onclick={(e) => openMenu(col.id, e.currentTarget)}><I d={P.more} size={15} /></button>
                </span>
              </div>
              <ol class="cards" aria-label="Cards in {col.title}">
                {#each items as id (id)}
                  {#if id === PH}
                    <li class="ph" style:height="{drag?.h}px" aria-hidden="true"></li>
                  {:else}
                    <CardView card={board.cards[id]!} labels={labelMap} editing={editing === id} {Editor} {Checklist} {instant} onsave={saveTitle} />
                  {/if}
                {/each}
                {#if !items.length}<li class="empty">{match && col.cards.length ? 'No matching cards' : 'No cards yet'}</li>{/if}
              </ol>
              {#if composer === col.id}
                <div class="composer">
                  <input
                    class="new-card"
                    dir="auto"
                    placeholder="Card title"
                    aria-label="New card in {col.title}"
                    maxlength="500"
                    use:focus
                    onkeydown={(e) => {
                      if (e.key === 'Enter') addCard(col.id, e.currentTarget);
                      else if (e.key === 'Escape') {
                        e.currentTarget.value = '';
                        composer = null;
                      }
                    }}
                    onblur={(e) => {
                      addCard(col.id, e.currentTarget);
                      composer = null;
                    }}
                  />
                  <span class="hint" aria-hidden="true">Enter to add · Esc to close</span>
                </div>
              {:else}
                <button type="button" class="add-card" onclick={() => (composer = col.id)}><I d={P.plus} size={15} />Add card</button>
              {/if}
            {/if}
          </section>
        {/if}
      {/each}
      <button type="button" class="add-col" onclick={addColumn}><I d={P.plus} />Add column</button>
    </main>
  </div>

  {#if overlay}
    {#await import('./Overlays.svelte') then M}{#key overlay}<M.default {overlay} {board} {filter} {Checklist} {api} />{/key}{/await}
  {/if}
{/if}
<div class="sr" aria-live="polite">{live}</div>

<style>
  :global(html, body) {
    height: 100%;
    overflow: hidden;
  }
  .page {
    display: flex;
    flex-direction: column;
    height: 100vh;
    transition: opacity var(--motion-standard) var(--ease-out);
  }
  .page.loading {
    opacity: 0;
  }

  /* ------------------------------------------------------------------ header */
  .top {
    display: flex;
    flex: none;
    align-items: center;
    gap: var(--space-4);
    padding: 22px 28px 14px;
  }
  .heading {
    display: flex;
    flex: 1 1 auto;
    flex-direction: column;
    gap: 2px;
    min-width: 0;
  }
  .board-title {
    width: 100%;
    max-width: 640px;
    height: 34px;
    margin-inline-start: -8px;
    padding: 0 8px;
    border: 0;
    border-radius: var(--radius-md);
    background: transparent;
    color: var(--text-primary);
    font-size: 22px;
    font-weight: var(--weight-semibold);
    font-feature-settings: var(--font-display-features);
    letter-spacing: -0.012em;
    text-overflow: ellipsis;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      box-shadow var(--motion-micro) var(--ease-standard);
  }
  .board-title:hover {
    background: var(--surface-hover);
  }
  .board-title:focus-visible {
    outline: none;
    background: var(--surface);
    box-shadow: inset 0 0 0 1.5px var(--focus-ring);
  }
  .sub {
    display: flex;
    flex-wrap: wrap;
    gap: 6px;
    margin: 0;
    color: var(--text-tertiary);
    font-size: var(--text-sm);
    font-variant-numeric: tabular-nums;
  }
  .sep {
    opacity: 0.6;
  }
  .late {
    color: var(--danger);
  }
  .shown {
    color: var(--accent);
  }
  .tools {
    display: flex;
    flex: none;
    align-items: center;
    gap: 2px;
  }
  .search {
    display: flex;
    align-items: center;
    gap: 7px;
    height: 34px;
    margin-inline-end: 6px;
    padding: 0 8px 0 11px;
    border-radius: var(--radius-full);
    background: var(--fx-surface, var(--surface));
    box-shadow:
      var(--fx-edge, 0 0 #0000),
      inset 0 0 0 1px var(--border),
      0 1px 2px light-dark(rgb(19 18 26 / 0.04), rgb(0 0 0 / 0.2));
    color: var(--text-tertiary);
    transition: box-shadow var(--motion-micro) var(--ease-standard);
  }
  .search:focus-within {
    box-shadow:
      inset 0 0 0 1.5px var(--focus-ring),
      0 0 0 3px color-mix(in oklab, var(--focus-ring) 22%, transparent);
  }
  .search input {
    width: 168px;
    border: 0;
    outline: none;
    background: none;
    color: var(--text-primary);
    font-size: var(--text-md);
  }
  .search input::-webkit-search-cancel-button {
    cursor: pointer;
  }
  kbd {
    display: inline-grid;
    place-items: center;
    min-width: 18px;
    height: 18px;
    border-radius: var(--radius-sm);
    box-shadow: inset 0 0 0 1px var(--border-strong);
    font: inherit;
    font-size: var(--text-xs);
  }
  .pillbtn {
    display: inline-flex;
    align-items: center;
    gap: 6px;
    height: 34px;
    padding: 0 12px;
    border: 0;
    border-radius: var(--radius-full);
    background: transparent;
    color: var(--text-secondary);
    font-size: var(--text-md);
    font-weight: var(--weight-medium);
    cursor: pointer;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  .pillbtn:hover {
    background: var(--surface-hover);
    color: var(--text-primary);
  }
  .pillbtn:active {
    scale: 0.96;
  }
  .pillbtn.on {
    background: var(--accent-soft);
    color: var(--accent);
  }
  .count-badge {
    min-width: 18px;
    height: 18px;
    padding: 0 5px;
    border-radius: var(--radius-full);
    background: var(--accent);
    color: var(--accent-text);
    font-size: var(--text-2xs);
    font-weight: var(--weight-semibold);
    line-height: 18px;
    text-align: center;
  }
  .divider {
    width: 1px;
    height: 18px;
    margin: 0 6px;
    background: var(--border-strong);
  }
  .tool {
    position: relative;
    display: inline-grid;
    place-items: center;
    width: 32px;
    height: 32px;
    padding: 0;
    border: 0;
    border-radius: var(--radius-md);
    background: transparent;
    color: var(--text-secondary);
    cursor: pointer;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      opacity var(--motion-micro) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  .tool.sm {
    width: 26px;
    height: 26px;
    border-radius: var(--radius-sm);
  }
  .tool:hover:not(:disabled) {
    background: var(--surface-hover);
    color: var(--text-primary);
  }
  .tool:active:not(:disabled) {
    scale: 0.92;
  }
  .tool:disabled {
    color: var(--text-disabled);
    cursor: default;
  }
  .tool:focus-visible,
  .pillbtn:focus-visible,
  .add-card:focus-visible,
  .add-col:focus-visible,
  .expand:focus-visible {
    outline: var(--focus-w) solid var(--focus-ring);
    outline-offset: 1px;
  }
  .badge {
    position: absolute;
    top: 1px;
    inset-inline-end: 0;
    min-width: 16px;
    padding: 0 4px;
    border-radius: var(--radius-full);
    background: var(--accent);
    color: var(--accent-text);
    font-size: var(--text-2xs);
    line-height: 16px;
    font-variant-numeric: tabular-nums;
  }

  /* ------------------------------------------------------------------ board */
  .board {
    --fl: 0px;
    --fr: 0px;
    position: relative;
    display: flex;
    flex: 1;
    align-items: flex-start;
    gap: 14px;
    min-height: 0;
    padding: 4px 28px 24px;
    overflow: auto hidden;
    overscroll-behavior: contain;
    user-select: none;
    scrollbar-width: thin;
    /* More columns beyond an edge: that edge fades out. */
    mask-image: linear-gradient(90deg, transparent, #000 var(--fl), #000 calc(100% - var(--fr)), transparent);
  }
  .board.fade-l {
    --fl: 36px;
  }
  .board.fade-r {
    --fr: 36px;
  }
  .col {
    position: relative;
    display: flex;
    flex: none;
    flex-direction: column;
    width: 292px;
    max-height: 100%;
    border-radius: var(--radius-xl);
    background: color-mix(in oklab, var(--fx-surface, var(--surface)) 45%, var(--bg));
    box-shadow: inset 0 0 0 1px var(--border);
    contain: layout style;
    transition:
      background-color var(--motion-standard) var(--ease-standard),
      box-shadow var(--motion-standard) var(--ease-standard);
  }
  /* A column's own color: its dot by the name, a wash from the top and a tinted rim. */
  .col.tone {
    background:
      linear-gradient(180deg, color-mix(in oklab, var(--tone) 14%, transparent), transparent 120px),
      color-mix(in oklab, var(--tone) 5%, color-mix(in oklab, var(--fx-surface, var(--surface)) 45%, var(--bg)));
    box-shadow: inset 0 0 0 1px color-mix(in oklab, var(--tone) 24%, var(--border));
  }
  .col.dropping {
    box-shadow:
      inset 0 0 0 1.5px color-mix(in oklab, var(--accent) 45%, transparent),
      0 0 0 4px color-mix(in oklab, var(--accent) 10%, transparent);
  }
  .col.over {
    box-shadow: inset 0 0 0 1.5px color-mix(in oklab, var(--warning) 55%, transparent);
  }
  .col.collapsed {
    width: 48px;
  }
  .col-ph {
    flex: none;
    max-height: 100%;
    border-radius: var(--radius-xl);
    background: color-mix(in oklab, var(--accent) 7%, transparent);
    box-shadow: inset 0 0 0 1.5px color-mix(in oklab, var(--accent) 35%, transparent);
  }
  .expand {
    display: flex;
    flex-direction: column;
    align-items: center;
    gap: var(--space-2);
    width: 100%;
    padding: var(--space-3) 0;
    border: 0;
    border-radius: inherit;
    background: transparent;
    color: var(--text-secondary);
    cursor: pointer;
    transition: background-color var(--motion-micro) var(--ease-standard);
  }
  .expand:hover {
    background: var(--surface-hover);
    color: var(--text-primary);
  }
  .v-title {
    max-height: 260px;
    overflow: hidden;
    font-size: var(--text-md);
    font-weight: var(--weight-semibold);
    text-overflow: ellipsis;
    white-space: nowrap;
    writing-mode: vertical-rl;
  }
  .col-head {
    display: flex;
    align-items: center;
    gap: 8px;
    min-height: 46px;
    padding: 10px 8px 6px 16px;
    cursor: grab;
  }
  .dot {
    flex: none;
    width: 8px;
    height: 8px;
    border-radius: 50%;
    background: var(--tone);
    box-shadow: 0 0 0 3px color-mix(in oklab, var(--tone) 22%, transparent);
  }
  .col-title {
    flex: 0 1 auto;
    min-width: 0;
    margin: 0;
    overflow: hidden;
    color: var(--text-primary);
    font-size: var(--text-md);
    font-weight: var(--weight-semibold);
    letter-spacing: -0.003em;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .col-title-edit {
    flex: 1;
    min-width: 0;
    height: 28px;
    margin-inline-start: -6px;
    padding: 0 6px;
    border: 0;
    border-radius: var(--radius-sm);
    outline: none;
    background: var(--surface);
    box-shadow: inset 0 0 0 1.5px var(--focus-ring);
    font-size: var(--text-md);
    font-weight: var(--weight-semibold);
  }
  .count {
    flex: none;
    min-width: 20px;
    height: 20px;
    padding: 0 6px;
    border-radius: var(--radius-full);
    background: color-mix(in oklab, var(--text-primary) 7%, transparent);
    color: var(--text-secondary);
    font-size: var(--text-xs);
    font-weight: var(--weight-medium);
    font-variant-numeric: tabular-nums;
    line-height: 20px;
    text-align: center;
  }
  .wip {
    color: var(--text-tertiary);
  }
  .col.over .count {
    background: color-mix(in oklab, var(--warning) 16%, transparent);
    color: var(--warning);
  }
  .col.over .wip {
    color: inherit;
  }
  .head-tools {
    display: flex;
    gap: 2px;
    margin-inline-start: auto;
    opacity: 0;
    transition: opacity var(--motion-micro) var(--ease-standard);
  }
  .col:hover .head-tools,
  .col-head:focus-within .head-tools {
    opacity: 1;
  }
  .cards {
    position: relative;
    display: flex;
    flex-direction: column;
    gap: 8px;
    min-height: 12px;
    margin: 0;
    padding: 4px 10px 10px;
    overflow-y: auto;
    list-style: none;
    scrollbar-width: thin;
    overscroll-behavior: contain;
  }
  .ph {
    flex: none;
    border-radius: var(--radius-lg);
    background: color-mix(in oklab, var(--accent) 7%, transparent);
    box-shadow: inset 0 0 0 1.5px color-mix(in oklab, var(--accent) 38%, transparent);
  }
  .empty {
    display: grid;
    place-items: center;
    height: 64px;
    border-radius: var(--radius-lg);
    box-shadow: inset 0 0 0 1px color-mix(in oklab, var(--text-primary) 9%, transparent);
    color: var(--text-tertiary);
    font-size: var(--text-sm);
    background-image: repeating-linear-gradient(135deg, transparent 0 6px, color-mix(in oklab, var(--text-primary) 2.5%, transparent) 6px 7px);
  }
  .composer {
    display: flex;
    flex-direction: column;
    gap: 6px;
    padding: 0 10px 10px;
  }
  .new-card {
    width: 100%;
    height: 40px;
    padding: 0 12px;
    border: 0;
    border-radius: var(--radius-lg);
    outline: none;
    background: var(--surface);
    box-shadow:
      inset 0 0 0 1.5px var(--focus-ring),
      0 0 0 3px color-mix(in oklab, var(--focus-ring) 20%, transparent);
    color: var(--text-primary);
    font-size: var(--text-md);
  }
  .hint {
    padding: 0 4px;
    color: var(--text-tertiary);
    font-size: var(--text-xs);
  }
  .add-card,
  .add-col {
    display: flex;
    flex: none;
    align-items: center;
    gap: 6px;
    border: 0;
    background: transparent;
    color: var(--text-tertiary);
    font-size: var(--text-md);
    cursor: pointer;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      color var(--motion-micro) var(--ease-standard);
  }
  .add-card {
    margin: 0 10px 10px;
    padding: 8px 8px;
    border-radius: var(--radius-md);
  }
  .add-col {
    width: 220px;
    height: 46px;
    padding: 0 16px;
    border-radius: var(--radius-xl);
    box-shadow: inset 0 0 0 1px var(--border);
    background-image: repeating-linear-gradient(135deg, transparent 0 6px, color-mix(in oklab, var(--text-primary) 2.5%, transparent) 6px 7px);
  }
  .add-card:hover,
  .add-col:hover {
    background-color: var(--surface-hover);
    color: var(--text-primary);
  }

  /* The lifted copy that follows the pointer (outside the board, in <body>). It is a copy of a card or column, so its
     own rules (.kc.svelte-x: position: relative, a spring transition on translate) must lose: hence the doubled
     class. Before, the copy sat below the page, out of sight, and would have trailed the pointer. */
  :global(body > .kb-ghost.kb-ghost) {
    position: fixed;
    z-index: 100;
    margin: 0;
    cursor: grabbing;
    content-visibility: visible !important;
    will-change: translate;
    transition:
      rotate var(--motion-emphasis) var(--ease-spring),
      scale var(--motion-emphasis) var(--ease-spring),
      box-shadow var(--motion-standard) var(--ease-out);
  }
  :global(body > .kb-ghost.kb-ghost *) {
    pointer-events: none;
  }
  :global(body > .kb-ghost.kb-ghost.lifted) {
    rotate: 2.5deg;
    scale: 1.035;
    box-shadow:
      0 0 0 0.5px rgb(0 0 0 / 0.08),
      0 12px 28px -8px light-dark(rgb(19 18 26 / 0.3), rgb(0 0 0 / 0.7)),
      0 30px 60px -20px light-dark(rgb(19 18 26 / 0.3), rgb(0 0 0 / 0.6)) !important;
  }
  :global(body > .kb-ghost.kb-ghost.col-ghost.lifted) {
    rotate: 1deg;
    scale: 1.01;
    overflow: hidden;
  }
  .sr {
    position: absolute;
    width: 1px;
    height: 1px;
    overflow: hidden;
    clip-path: inset(50%);
    white-space: nowrap;
  }
  @media (prefers-reduced-motion: reduce) {
    :global(body > .kb-ghost.kb-ghost.lifted) {
      rotate: 0deg;
    }
  }
</style>
