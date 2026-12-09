<script lang="ts">
  // veyra://kanban/?id=<doc> (WRK-002): one board per document (docs/bridge/workspace.md). Columns of cards, dragged
  // with the pointer or moved with Shift+arrows (./interact.ts, a lazy chunk loaded when the page is idle), edited
  // inline (F2, the pencil) or in the card sheet (Enter, click; lazy). Every edit is a new board value (./board.ts):
  // undo keeps the old ones, the autosaver stores the new one.
  import { onMount, tick } from 'svelte';
  import * as B from './board';
  import { openDoc, type DocSession } from '../../lib/docSession';
  import { inTextField, undoKey, undoStack } from '../../lib/undo';
  import { toneStyle } from '../../lib/tones';
  import { P } from './icons';
  import I from './I.svelte';
  import CardView from './Card.svelte';
  import type { Drag, Host } from './interact';

  const PH = '§';

  let status = $state<'loading' | 'ready' | 'gone'>('loading');
  let goneId = $state('');
  let goneError = $state('');
  let restorable = $state(false);
  let board = $state.raw<B.Board>({ v: B.VERSION, columns: [], cards: {}, labels: [], archive: [] });
  let title = $state('');
  let query = $state('');
  let session: DocSession<B.Board> | null = null;
  const history = undoStack<B.Board>();
  let canUndo = $state(false);
  let canRedo = $state(false);
  let editing = $state<string | null>(null);
  let renaming = $state<string | null>(null);
  let composer = $state<string | null>(null);
  let drag = $state<Drag | null>(null);
  let details = $state<string | null>(null);
  let archiveOpen = $state(false);
  let menu = $state<{ col: string; x: number; y: number } | null>(null);
  let live = $state('');
  let boardEl: HTMLElement | undefined = $state();

  // The filter (./ops.ts matcher) loads with the first letter typed.
  let ops = $state.raw<typeof import('./ops') | null>(null);
  const match = $derived(ops && query.trim() ? ops.matcher(board, query) : null);
  $effect(() => {
    if (query && !ops) void import('./ops').then((m) => (ops = m));
  });
  const labelMap = $derived(new Map(board.labels.map((l) => [l.id, l])));
  const cardCount = $derived(board.columns.reduce((n, c) => n + c.cards.length, 0));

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
      status = 'ready';
      // The interactions chunk, before the first drag or key.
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

  /** Runs a change and glides every card and column that moved because of it (once ./interact.ts is loaded). */
  async function glide(change: () => void) {
    if (ix && boardEl) await ix.glide(boardEl, change);
    else change();
  }

  async function step(dir: 'undo' | 'redo') {
    const next = dir === 'undo' ? history.undo(board) : history.redo(board);
    if (!next) return;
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
    boardEl?.scrollTo({ left: boardEl.scrollWidth, behavior: motion() });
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
    if (details === id) details = null;
    void notify('Card archived');
    if (next) void tick().then(() => focusCard(next));
  }

  function focusCard(id: string) {
    boardEl?.querySelector<HTMLElement>(`.card[data-id="${id}"]`)?.focus();
  }

  const collapse = (colId: string, collapsed: boolean) => glide(() => edit((b) => B.setColumn(b, colId, { collapsed })));

  // ------------------------------------------------------------------ input (./interact.ts)

  let ix: typeof import('./interact') | null = null;
  let Editor = $state.raw<typeof import('./TitleEdit.svelte').default | null>(null);
  const loadInteract = () => {
    void import('./TitleEdit.svelte').then((m) => (Editor = m.default));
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
    details: (id) => (details = id),
    edit: (id) => (editing = id),
    archive,
  };

  function onPointerDown(e: PointerEvent) {
    if (status !== 'ready') return;
    if (ix) ix.pointerDown(host, e);
    else void loadInteract().then((m) => m.pointerDown(host, e));
  }

  function onBoardClick(e: MouseEvent) {
    const t = e.target as HTMLElement;
    const card = t.closest<HTMLElement>('.card[data-id]');
    if (!card || card.dataset.id === editing) return;
    if (t.closest('[data-act="edit"]')) editing = card.dataset.id!;
    else if (!t.closest('button, a, input, textarea')) details = card.dataset.id!;
  }

  function onBoardKey(e: KeyboardEvent) {
    const t = e.target as HTMLElement;
    if (!ix || inTextField(t) || !t.matches('.card[data-id]')) return;
    if (ix.cardKey(host, e, t.dataset.id!)) e.preventDefault();
  }

  function onWindowKey(e: KeyboardEvent) {
    if (status !== 'ready' || details || archiveOpen || inTextField(e.target)) return;
    const u = undoKey(e);
    if (u) {
      e.preventDefault();
      void step(u);
    } else if (e.key === '/') {
      e.preventDefault();
      document.getElementById('kb-search')?.focus();
    }
  }

  const motion = (): ScrollBehavior => (matchMedia('(prefers-reduced-motion: reduce)').matches ? 'auto' : 'smooth');
  const focus = (el: HTMLInputElement) => queueMicrotask(() => (el.focus(), el.select()));
  const ref = (el: HTMLElement) => {
    boardEl = el;
  };

  function openMenu(colId: string, btn: HTMLElement) {
    const r = btn.getBoundingClientRect();
    menu = { col: colId, x: Math.min(r.left, innerWidth - 248), y: r.bottom + 6 };
  }
</script>

<svelte:window onkeydown={onWindowKey} />

{#if status === 'gone'}
  {#await import('./Gone.svelte') then G}<G.default kind="kanban" id={goneId} noun="board" error={goneError} {restorable} />{/await}
{:else}
  <div class="page" class:loading={status === 'loading'}>
    <header class="top">
      <input
        class="board-title display"
        dir="auto"
        aria-label="Board name"
        value={title}
        maxlength="120"
        onchange={(e) => rename(e.currentTarget.value)}
        onkeydown={(e) => e.key === 'Enter' && e.currentTarget.blur()}
      />
      <div class="tools">
        <label class="search">
          <I d={P.search} size={15} />
          <input id="kb-search" type="search" placeholder="Filter" aria-label="Filter cards" value={query} oninput={(e) => (query = e.currentTarget.value)} onkeydown={(e) => e.key === 'Escape' && (query = e.currentTarget.value = '')} />
        </label>
        <button type="button" class="tool" aria-label="Undo" title="Undo" disabled={!canUndo} onclick={() => step('undo')}><I d={P.undo} /></button>
        <button type="button" class="tool" aria-label="Redo" title="Redo" disabled={!canRedo} onclick={() => step('redo')}><I d={P.redo} /></button>
        <button type="button" class="tool" aria-label="Archived cards ({board.archive.length})" title="Archive" onclick={() => (archiveOpen = true)}>
          <I d={P.archive} />{#if board.archive.length}<span class="badge">{board.archive.length}</span>{/if}
        </button>
      </div>
    </header>

    <!-- svelte-ignore a11y_no_noninteractive_element_interactions -->
    <main
      class="board"
      use:ref
      aria-label="Board, {board.columns.length} columns, {cardCount} cards"
      onpointerdown={onPointerDown}
      onclick={onBoardClick}
      onkeydown={onBoardKey}
    >
      {#each columnItems as col (col?.id ?? PH)}
        {#if !col}
          <div class="col col-ph" style:width="{drag?.w}px" style:height="{drag?.h}px"></div>
        {:else}
          {@const tone = toneStyle(col.color)}
          {@const items = itemsOf(col)}
          <section
            class="col {tone.cls}"
            class:collapsed={col.collapsed}
            class:over={col.wip > 0 && col.cards.length > col.wip}
            class:dropping={drag?.kind === 'card' && drag.col === col.id}
            data-col={col.id}
            style:--tone-fill={tone.fill}
            aria-label={col.title || 'Column'}
          >
            {#if col.collapsed}
              <button type="button" class="expand" title="Expand" onclick={() => collapse(col.id, false)}>
                <span class="v-title" dir="auto">{col.title || 'Column'}</span>
                <span class="count">{col.cards.length}</span>
              </button>
            {:else}
              <header class="col-head">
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
                <span class="count" title={col.wip ? 'Cards / limit' : 'Cards'}>{col.cards.length}{col.wip ? ` / ${col.wip}` : ''}</span>
                <button type="button" class="tool sm" aria-label="Add a card to {col.title}" title="Add a card" onclick={() => (composer = col.id)}><I d={P.plus} size={15} /></button>
                <button type="button" class="tool sm" aria-label="Column options" title="Column options" aria-haspopup="menu" onclick={(e) => openMenu(col.id, e.currentTarget)}><I d={P.more} size={15} /></button>
              </header>
              <ol class="cards" aria-label="Cards in {col.title}">
                {#each items as id (id)}
                  {#if id === PH}
                    <li class="ph" style:height="{drag?.h}px" aria-hidden="true"></li>
                  {:else}
                    <CardView card={board.cards[id]!} labels={labelMap} editing={editing === id} {Editor} onsave={saveTitle} />
                  {/if}
                {/each}
              </ol>
              {#if composer === col.id}
                <div class="composer">
                  <input
                    class="new-card"
                    dir="auto"
                    placeholder="Card title, then Enter"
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
                </div>
              {:else}
                <button type="button" class="add-card" onclick={() => (composer = col.id)}><I d={P.plus} size={15} />Add card</button>
              {/if}
            {/if}
          </section>
        {/if}
      {/each}
      <button type="button" class="add-col" onclick={addColumn}><I d={P.plus} />Column</button>
    </main>
  </div>

  {#if details && board.cards[details]}
    {#await import('./CardDetails.svelte') then M}
      <M.default {board} id={details} {edit} onarchive={archive} onclose={() => {
        const id = details;
        details = null;
        if (id) void tick().then(() => focusCard(id));
      }} />
    {/await}
  {/if}
  {#if archiveOpen}
    {#await import('./Archive.svelte') then M}
      <M.default {board} {edit} onclose={() => (archiveOpen = false)} />
    {/await}
  {/if}
  {#if menu}
    {@const m = menu}
    {#await import('./ColumnMenu.svelte') then M}
      <M.default
        {board}
        colId={m.col}
        x={m.x}
        y={m.y}
        {edit}
        {glide}
        {notify}
        onrename={() => (renaming = m.col)}
        oncollapse={() => collapse(m.col, true)}
        onclose={() => (menu = null)}
      />
    {/await}
  {/if}
{/if}
<div class="sr" aria-live="polite">{live}</div>

<style>
  :global(html, body) {
    height: 100%;
    overflow: hidden;
  }
  :global(html.grabbing),
  :global(html.grabbing *) {
    cursor: grabbing !important;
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
  .top {
    display: flex;
    flex: none;
    align-items: center;
    gap: var(--space-3);
    padding: var(--space-4) var(--space-6) var(--space-3);
  }
  .board-title {
    flex: 1 1 auto;
    min-width: 0;
    max-width: 640px;
    height: 36px;
    margin-inline-start: -8px;
    padding: 0 8px;
    border: 0;
    border-radius: var(--radius-md);
    background: transparent;
    font-size: var(--text-3xl);
    text-overflow: ellipsis;
    transition: background-color var(--motion-micro) var(--ease-standard);
  }
  .board-title:hover {
    background: var(--surface-hover);
  }
  .board-title:focus-visible {
    outline: none;
    background: var(--surface);
    box-shadow: inset 0 0 0 1.5px var(--focus-ring);
  }
  .tools {
    display: flex;
    align-items: center;
    gap: 2px;
    margin-inline-start: auto;
  }
  .search {
    display: flex;
    align-items: center;
    gap: 6px;
    height: 32px;
    margin-inline-end: var(--space-2);
    padding: 0 10px;
    border-radius: var(--radius-full);
    background: var(--surface);
    box-shadow: inset 0 0 0 1px var(--border);
    color: var(--text-tertiary);
    transition: box-shadow var(--motion-micro) var(--ease-standard);
  }
  .search:focus-within {
    box-shadow:
      inset 0 0 0 1.5px var(--focus-ring),
      0 0 0 3px color-mix(in oklab, var(--focus-ring) 22%, transparent);
  }
  .search input {
    width: 150px;
    border: 0;
    outline: none;
    background: none;
    color: var(--text-primary);
    font-size: var(--text-md);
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

  .board {
    position: relative;
    display: flex;
    flex: 1;
    align-items: flex-start;
    gap: var(--space-3);
    min-height: 0;
    padding: var(--space-2) var(--space-6) var(--space-6);
    overflow: auto hidden;
    overscroll-behavior: contain;
    user-select: none;
  }
  .col {
    position: relative;
    display: flex;
    flex: none;
    flex-direction: column;
    width: 284px;
    max-height: 100%;
    border-radius: var(--radius-xl);
    background: color-mix(in oklab, var(--surface) 50%, var(--bg));
    box-shadow: inset 0 0 0 1px var(--border);
    transition:
      background-color var(--motion-standard) var(--ease-standard),
      box-shadow var(--motion-standard) var(--ease-standard);
  }
  /* A column's own color: a bar along the top and a breath of it in the well. */
  .col.tone {
    background: color-mix(in oklab, var(--tone) 7%, color-mix(in oklab, var(--surface) 50%, var(--bg)));
  }
  .col.tone::before {
    content: '';
    position: absolute;
    inset: 0 14px auto;
    height: 3px;
    border-radius: 0 0 3px 3px;
    background: var(--tone);
  }
  .col.dropping {
    box-shadow: inset 0 0 0 1.5px color-mix(in oklab, var(--accent) 40%, transparent);
  }
  .col.over .count {
    border-radius: var(--radius-full);
    background: color-mix(in oklab, var(--warning) 16%, transparent);
    color: var(--warning);
    padding: 0 6px;
  }
  .col.collapsed {
    width: 44px;
  }
  .col-ph {
    flex: none;
    border-radius: var(--radius-xl);
    background: var(--accent-soft);
    box-shadow: inset 0 0 0 1.5px color-mix(in oklab, var(--accent) 35%, transparent);
    max-height: 100%;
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
  }
  .expand:hover {
    color: var(--text-primary);
  }
  .v-title {
    max-height: 260px;
    overflow: hidden;
    font-weight: var(--weight-semibold);
    text-overflow: ellipsis;
    white-space: nowrap;
    writing-mode: vertical-rl;
  }
  .col-head {
    display: flex;
    align-items: center;
    gap: 6px;
    padding: 12px 8px 8px 14px;
    cursor: grab;
  }
  .col-title {
    flex: 1;
    min-width: 0;
    margin: 0;
    overflow: hidden;
    font-size: var(--text-md);
    font-weight: var(--weight-semibold);
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .col-title-edit {
    flex: 1;
    min-width: 0;
    height: 26px;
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
    color: var(--text-tertiary);
    font-size: var(--text-xs);
    font-variant-numeric: tabular-nums;
    line-height: 18px;
  }
  .cards {
    position: relative;
    display: flex;
    flex-direction: column;
    gap: 8px;
    min-height: 8px;
    margin: 0;
    padding: 2px 8px 8px;
    overflow-y: auto;
    list-style: none;
    scrollbar-width: thin;
  }
  .ph {
    flex: none;
    border-radius: var(--radius-lg);
    background: var(--accent-soft);
    box-shadow: inset 0 0 0 1.5px color-mix(in oklab, var(--accent) 35%, transparent);
  }
  .composer {
    padding: 0 8px 10px;
  }
  .new-card {
    width: 100%;
    height: 38px;
    padding: 0 12px;
    border: 0;
    border-radius: var(--radius-lg);
    outline: none;
    background: var(--surface);
    box-shadow:
      inset 0 0 0 1.5px var(--focus-ring),
      0 0 0 3px color-mix(in oklab, var(--focus-ring) 20%, transparent);
    font-size: var(--text-md);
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
    margin: 0 8px 8px;
    padding: 7px 8px;
    border-radius: var(--radius-md);
  }
  .add-col {
    width: 200px;
    height: 44px;
    padding: 0 14px;
    border-radius: var(--radius-xl);
    box-shadow: inset 0 0 0 1px var(--border);
  }
  .add-card:hover,
  .add-col:hover {
    background: var(--surface-hover);
    color: var(--text-primary);
  }

  /* The lifted copy that follows the pointer (outside the board, in <body>). */
  :global(.kb-ghost) {
    position: fixed;
    z-index: 100;
    margin: 0;
    pointer-events: none;
    will-change: translate;
    transition:
      rotate var(--motion-emphasis) var(--ease-spring),
      scale var(--motion-emphasis) var(--ease-spring),
      box-shadow var(--motion-standard) var(--ease-out);
  }
  :global(.kb-ghost.lifted) {
    rotate: 2.5deg;
    scale: 1.035;
    box-shadow:
      0 0 0 0.5px rgb(0 0 0 / 0.08),
      0 12px 28px -8px light-dark(rgb(19 18 26 / 0.3), rgb(0 0 0 / 0.7)),
      0 30px 60px -20px light-dark(rgb(19 18 26 / 0.3), rgb(0 0 0 / 0.6)) !important;
  }
  :global(.kb-ghost.col-ghost.lifted) {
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
</style>
