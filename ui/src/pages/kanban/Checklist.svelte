<script lang="ts">
  // A card's checklist, expanded inline on the board (a lazy chunk, also used by the card sheet): tick, edit (click or
  // Enter on an item; Enter saves, Escape cancels), add (Enter keeps the field open for the next one), remove (the
  // cross, or Delete on a focused item), reorder (drag the grip, or Alt+Up / Alt+Down). Opening and closing grow and
  // shrink the height, so the cards below glide down and up with it (they are in the same flow: never overlapped).
  import { onMount, tick } from 'svelte';
  import type { Board, Card } from './board';
  import * as C from './checks';
  import { autofocus, autosize, capture, play, reduced } from './fx';
  import { P } from './icons';
  import { PX } from './icons-more';
  import I from './I.svelte';
  import { kb } from './ctl';

  let { card, instant = false, inSheet = false }: { card: Card; instant?: boolean; inSheet?: boolean } = $props();

  let editing = $state<string | null>(null);
  let dragging = $state<string | null>(null);
  let addEl: HTMLInputElement | undefined = $state();
  let list: HTMLUListElement | undefined = $state();

  /** Grows from nothing when it opens (the card's row gap included, so nothing jumps at the end); Kanban.svelte
   *  shrinks it (./ctl.ts shrink) before it closes. */
  function grow(node: HTMLElement) {
    if (instant || inSheet || reduced()) return;
    const h = node.offsetHeight;
    const gap = parseFloat(getComputedStyle(node.parentElement!).rowGap) || 0;
    node.style.overflow = 'clip';
    const a = node.animate(
      [
        { height: '0px', marginTop: `${-gap}px`, opacity: 0 },
        { height: `${h}px`, marginTop: '0px', opacity: 1 },
      ],
      { duration: Math.min(320, 200 + h * 0.25), easing: 'cubic-bezier(0.2, 0, 0, 1)' },
    );
    void a.finished.then(() => (node.style.overflow = ''), () => (node.style.overflow = ''));
  }

  /** Runs an edit that reorders or removes items and glides the others to their new places. */
  async function glide(fn: (b: Board) => Board, key = '') {
    const before = list ? capture(list, '[data-chk]', 'chk') : null;
    edit(fn, key);
    await tick();
    // The row being dragged follows the pointer instead.
    if (list && before) play(list, dragging ? `[data-chk]:not([data-chk="${dragging}"])` : '[data-chk]', 'chk', before, 200);
  }

  // Focus the add field when the checklist opens from the card menu's "Add checklist item".
  onMount(() => {
    if (kb.wantsAdd !== card.id) return;
    kb.wantsAdd = null;
    addEl?.focus();
  });

  const edit = (fn: (b: Board) => Board, key = '') => kb.edit(fn, key);

  function add(input: HTMLInputElement) {
    const t = input.value;
    if (!t.trim()) return;
    edit((b) => C.addCheck(b, card.id, t)[0]);
    input.value = '';
  }

  function save(id: string, el: HTMLTextAreaElement, keep: boolean) {
    if (editing !== id) return;
    editing = null;
    if (keep) edit((b) => C.editCheck(b, card.id, id, { text: el.value.replace(/\s*\n\s*/g, ' ') }));
    void tick().then(() => list?.querySelector<HTMLElement>(`[data-chk="${id}"] .tx`)?.focus());
  }

  async function move(id: string, d: number) {
    const i = card.checks.findIndex((k) => k.id === id);
    if (i + d < 0 || i + d >= card.checks.length) return;
    await glide((b) => C.moveCheck(b, card.id, id, i + d), `chk-move:${id}`);
    list?.querySelector<HTMLElement>(`[data-chk="${id}"] .tx`)?.focus();
  }

  function remove(id: string) {
    const i = card.checks.findIndex((k) => k.id === id);
    const near = card.checks[i + 1]?.id ?? card.checks[i - 1]?.id;
    void glide((b) => C.removeCheck(b, card.id, id));
    void tick().then(() => (near ? list?.querySelector<HTMLElement>(`[data-chk="${near}"] .tx`) : addEl)?.focus());
  }

  function itemKey(e: KeyboardEvent, id: string) {
    if (e.altKey && (e.key === 'ArrowUp' || e.key === 'ArrowDown')) {
      e.preventDefault();
      void move(id, e.key === 'ArrowUp' ? -1 : 1);
    } else if (e.key === 'Delete' || e.key === 'Backspace') {
      e.preventDefault();
      remove(id);
    } else if (e.key === 'Enter' || e.key === 'F2') {
      e.preventDefault();
      editing = id;
    } else return;
    e.stopPropagation();
  }

  /** Reorder with the grip: the row follows the pointer; the others make room (flip) as it passes their middles. */
  function grip(e: PointerEvent, id: string) {
    if (e.button !== 0 || !list) return;
    e.preventDefault();
    e.stopPropagation();
    const row = (e.currentTarget as HTMLElement).closest('li')!;
    let start = e.clientY;
    let busy = false;
    dragging = id;
    row.classList.add('lifted');
    const onMove = (ev: PointerEvent) => {
      if (ev.pointerId !== e.pointerId || !list) return;
      const dy = ev.clientY - start;
      row.style.translate = `0 ${dy}px`;
      if (busy) return;
      const mid = row.offsetTop + dy + row.offsetHeight / 2;
      const rows = [...list.children].filter((r) => r !== row) as HTMLElement[];
      const to = rows.filter((r) => r.offsetTop + r.offsetHeight / 2 < mid).length;
      const from = card.checks.findIndex((k) => k.id === id);
      if (to === from) return;
      busy = true;
      const was = row.offsetTop;
      void glide((b) => C.moveCheck(b, card.id, id, to), `chk-move:${id}`).then(() => {
        start += row.offsetTop - was;
        row.style.translate = `0 ${ev.clientY - start}px`;
        busy = false;
      });
    };
    const onUp = (ev: PointerEvent) => {
      if (ev.pointerId !== e.pointerId) return;
      removeEventListener('pointermove', onMove);
      removeEventListener('pointerup', onUp);
      removeEventListener('pointercancel', onUp);
      const from = row.style.translate || '0 0';
      row.style.translate = '';
      row.classList.remove('lifted');
      if (!reduced()) row.animate([{ translate: from }, { translate: '0 0' }], { duration: 180, easing: 'cubic-bezier(0.2, 0, 0, 1)' });
      dragging = null;
    };
    addEventListener('pointermove', onMove);
    addEventListener('pointerup', onUp);
    addEventListener('pointercancel', onUp);
  }

  function addKey(e: KeyboardEvent & { currentTarget: HTMLInputElement }) {
    e.stopPropagation();
    if (e.key === 'Enter') {
      e.preventDefault();
      add(e.currentTarget);
    } else if (e.key === 'Escape') {
      e.preventDefault();
      e.currentTarget.value = '';
      e.currentTarget.blur();
      if (!inSheet) kb.focusCard(card.id);
    }
  }

  function addBlur(e: FocusEvent & { currentTarget: HTMLInputElement }) {
    add(e.currentTarget);
    // An empty checklist opened from the menu closes again when nothing was added.
    if (!inSheet && !card.checks.length) kb.view((b) => (b.cards[card.id] ? { ...b, cards: { ...b.cards, [card.id]: { ...b.cards[card.id]!, open: false } } } : b));
  }
</script>

<div class="cl" class:sheet={inSheet} use:grow>
  {#if card.checks.length}
    <ul bind:this={list} aria-label="Checklist">
      {#each card.checks as c (c.id)}
        <li class="row" class:done={c.done} class:dragging={dragging === c.id} data-chk={c.id}>
          <span class="grip" aria-hidden="true" onpointerdown={(e) => grip(e, c.id)} title="Drag to reorder"
            ><svg width="8" height="14" viewBox="0 0 8 14"><circle cx="2" cy="3" r="1.2" /><circle cx="6" cy="3" r="1.2" /><circle cx="2" cy="7" r="1.2" /><circle cx="6" cy="7" r="1.2" /><circle cx="2" cy="11" r="1.2" /><circle cx="6" cy="11" r="1.2" /></svg
          ></span>
          <label class="box">
            <input
              type="checkbox"
              checked={c.done}
              aria-label={c.text}
              onchange={(e) => edit((b) => C.editCheck(b, card.id, c.id, { done: e.currentTarget.checked }))}
            />
            <svg viewBox="0 0 16 16" aria-hidden="true"><path d="M4 8.4l2.6 2.6L12 5.4" /></svg>
          </label>
          {#if editing === c.id}
            <textarea
              class="tx-edit"
              dir="auto"
              rows="1"
              aria-label="Item"
              maxlength="500"
              value={c.text}
              use:autofocus
              use:autosize
              onkeydown={(e) => {
                e.stopPropagation();
                if (e.key === 'Enter') (e.preventDefault(), save(c.id, e.currentTarget, true));
                else if (e.key === 'Escape') (e.preventDefault(), save(c.id, e.currentTarget, false));
              }}
              onblur={(e) => save(c.id, e.currentTarget, true)}
            ></textarea>
          {:else}
            <button type="button" class="tx" dir="auto" onclick={() => (editing = c.id)} onkeydown={(e) => itemKey(e, c.id)} title="Edit (Enter). Alt+Up / Alt+Down move it, Delete removes it">{c.text}</button>
          {/if}
          <button type="button" class="x" aria-label="Remove {c.text}" title="Remove" onclick={() => remove(c.id)}><I d={PX.close} size={13} /></button>
        </li>
      {/each}
    </ul>
  {/if}
  <div class="add-row">
    <I d={P.plus} size={14} />
    <input bind:this={addEl} class="add" dir="auto" placeholder="Add an item" aria-label="Add a checklist item" maxlength="500" onkeydown={addKey} onblur={addBlur} />
  </div>
</div>

<style>
  .cl {
    margin: 0 -4px;
    padding-top: 6px;
    border-top: 1px solid color-mix(in oklab, currentColor 10%, transparent);
    cursor: auto;
  }
  .cl.sheet {
    margin: 0;
    padding-top: 0;
    border-top: 0;
  }
  ul {
    margin: 0;
    padding: 0;
    list-style: none;
  }
  .row {
    position: relative;
    display: flex;
    align-items: flex-start;
    gap: 6px;
    min-height: 28px;
    padding: 2px 2px 2px 0;
    border-radius: var(--radius-sm);
    transition: background-color var(--motion-micro) var(--ease-standard);
  }
  .row:hover,
  .row:focus-within {
    background: color-mix(in oklab, currentColor 6%, transparent);
  }
  .row.dragging {
    z-index: 1;
    background: color-mix(in oklab, currentColor 9%, transparent);
  }
  .row:global(.lifted) {
    box-shadow: 0 6px 16px -6px light-dark(rgb(19 18 26 / 0.3), rgb(0 0 0 / 0.6));
  }
  .grip {
    display: grid;
    flex: none;
    place-items: center;
    width: 12px;
    height: 24px;
    fill: currentColor;
    opacity: 0;
    cursor: grab;
    touch-action: none;
    transition: opacity var(--motion-micro) var(--ease-standard);
  }
  .row:hover .grip,
  .row.dragging .grip {
    opacity: 0.45;
  }
  .box {
    position: relative;
    display: grid;
    flex: none;
    place-items: center;
    width: 24px;
    height: 24px;
    cursor: pointer;
  }
  .box input {
    width: 16px;
    height: 16px;
    margin: 0;
    border-radius: 5px;
    background: transparent;
    box-shadow: inset 0 0 0 1.5px color-mix(in oklab, currentColor 38%, transparent);
    cursor: pointer;
    appearance: none;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      box-shadow var(--motion-micro) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  .box input:hover {
    box-shadow: inset 0 0 0 1.5px color-mix(in oklab, currentColor 60%, transparent);
  }
  .box input:active {
    scale: 0.88;
  }
  .box input:checked {
    background: var(--accent);
    background-image: var(--accent-image, none);
    box-shadow: none;
  }
  .box input:focus-visible {
    outline: var(--focus-w) solid var(--focus-ring);
    outline-offset: 1px;
  }
  .box svg {
    position: absolute;
    width: 16px;
    height: 16px;
    fill: none;
    stroke: var(--accent-text);
    stroke-width: 2;
    stroke-linecap: round;
    stroke-linejoin: round;
    stroke-dasharray: 12;
    stroke-dashoffset: 12;
    pointer-events: none;
    transition: stroke-dashoffset var(--motion-standard) var(--ease-out);
  }
  .box input:checked + svg {
    stroke-dashoffset: 0;
  }
  .tx,
  .tx-edit {
    flex: 1;
    min-width: 0;
    min-height: 24px;
    margin: 0;
    padding: 3px 4px;
    border: 0;
    border-radius: var(--radius-sm);
    background: transparent;
    color: inherit;
    font: inherit;
    font-size: var(--text-md);
    line-height: 18px;
    text-align: start;
    overflow-wrap: anywhere;
    white-space: pre-wrap;
  }
  .tx {
    cursor: text;
    transition:
      color var(--motion-standard) var(--ease-standard),
      opacity var(--motion-standard) var(--ease-standard);
  }
  .tx:focus-visible {
    outline: var(--focus-w) solid var(--focus-ring);
    outline-offset: -1px;
  }
  .done .tx {
    opacity: 0.5;
    text-decoration: line-through;
    text-decoration-color: color-mix(in oklab, currentColor 60%, transparent);
  }
  .tx-edit {
    outline: none;
    background: color-mix(in oklab, currentColor 6%, transparent);
    box-shadow: inset 0 0 0 1.5px var(--focus-ring);
    resize: none;
    overflow: hidden;
  }
  .x {
    display: grid;
    flex: none;
    place-items: center;
    width: 24px;
    height: 24px;
    padding: 0;
    border: 0;
    border-radius: var(--radius-sm);
    background: transparent;
    color: inherit;
    opacity: 0;
    cursor: pointer;
    transition: opacity var(--motion-micro) var(--ease-standard);
  }
  .row:hover .x,
  .row:focus-within .x {
    opacity: 0.55;
  }
  .x:hover {
    background: color-mix(in oklab, currentColor 10%, transparent);
    opacity: 1 !important;
  }
  .add-row {
    display: flex;
    align-items: center;
    gap: 6px;
    height: 30px;
    padding-inline-start: 17px;
    color: color-mix(in oklab, currentColor 55%, transparent);
  }
  .add {
    flex: 1;
    min-width: 0;
    height: 26px;
    padding: 0 4px;
    border: 0;
    border-radius: var(--radius-sm);
    outline: none;
    background: transparent;
    color: inherit;
    font: inherit;
    font-size: var(--text-md);
  }
  .add::placeholder {
    color: inherit;
  }
  .add:focus {
    background: color-mix(in oklab, currentColor 6%, transparent);
    box-shadow: inset 0 0 0 1.5px var(--focus-ring);
    color: var(--text-primary);
  }
  :global(.kc.tone) .add:focus {
    color: var(--tone-ink);
  }
</style>
