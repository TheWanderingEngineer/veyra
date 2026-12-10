<script lang="ts">
  // The card sheet (lazy chunk): title, priority, due date, labels, color, description and checklist (the same
  // ./Checklist.svelte as on the board). Every change is saved at once through `edit` (one undo step each; typing in
  // one field merges into one step).
  import { onMount, type Component } from 'svelte';
  import * as B from './board';
  import * as O from './ops';
  import { TONES } from '../../lib/tones';
  import { autosize } from './fx';
  import { P } from './icons';
  import { PX } from './icons-more';
  import I from './I.svelte';
  import Swatches from './Swatches.svelte';

  let {
    board,
    id,
    edit,
    Checklist,
    onarchive,
    onclose,
  }: {
    board: B.Board;
    id: string;
    edit: (fn: (b: B.Board) => B.Board, key?: string) => void;
    Checklist: Component<{ card: B.Card; inSheet?: boolean }> | null;
    onarchive: (id: string) => void;
    onclose: () => void;
  } = $props();

  let dialog: HTMLDialogElement;
  let newLabel = $state('');
  let addingLabel = $state(false);
  const card = $derived(board.cards[id]);
  const prog = $derived(card ? B.progress(card) : { done: 0, total: 0 });
  const col = $derived(board.columns.find((c) => c.cards.includes(id)));
  const DUES = [
    ['Today', 0],
    ['Tomorrow', 1],
    ['Next week', 7],
  ] as const;

  onMount(() => {
    dialog.showModal();
    dialog.focus();
  });

  const patch = (p: Partial<B.Card>, key = '') => edit((b) => B.updateCard(b, id, p), key);

  function toggleLabel(l: string) {
    if (!card) return;
    patch({ labels: card.labels.includes(l) ? card.labels.filter((x) => x !== l) : [...card.labels, l] });
  }

  function createLabel() {
    const name = newLabel.trim();
    addingLabel = false;
    newLabel = '';
    if (!name) return;
    const used = new Set(board.labels.map((l) => l.color));
    const color = TONES.find((t) => !used.has(t)) ?? TONES[board.labels.length % TONES.length]!;
    edit((b) => {
      const [next, lid] = O.addLabel(b, name, color);
      const c = next.cards[id];
      return lid && c && !c.labels.includes(lid) ? B.updateCard(next, id, { labels: [...c.labels, lid] }) : next;
    });
  }

  function key(e: KeyboardEvent) {
    // The board's undo keys while the sheet is open, outside text fields.
    e.stopPropagation();
  }
</script>

<dialog bind:this={dialog} class="sheet" tabindex="-1" aria-label="Card details" onclose={onclose} onkeydown={key}>
  {#if card}
    <header class="head">
      {#if col}<span class="where" dir="auto"><span class="dot tone tone-{col.color || 'grey'}"></span>{col.title || 'Column'}</span>{/if}
      <button type="button" class="x" aria-label="Close" title="Close (Esc)" onclick={() => dialog.close()}><I d={PX.close} /></button>
    </header>
    <textarea
      class="title"
      dir="auto"
      rows="1"
      aria-label="Title"
      maxlength={B.LIMITS.title}
      value={card.title}
      use:autosize
      oninput={(e) => e.currentTarget.value.trim() && patch({ title: e.currentTarget.value }, `title:${id}`)}
      onkeydown={(e) => e.key === 'Enter' && (e.preventDefault(), e.currentTarget.blur())}
    ></textarea>

    <div class="grid">
      <span class="k"><I d={P.flag} size={15} />Priority</span>
      <div class="row" role="radiogroup" aria-label="Priority">
        {#each B.PRIORITIES as name, p (p)}
          <button type="button" role="radio" class="pill pr p{p}" aria-checked={card.prio === p} onclick={() => patch({ prio: p })}><span class="pdot"></span>{name}</button>
        {/each}
      </div>

      <span class="k"><I d={P.calendar} size={15} />Due</span>
      <div class="row">
        {#each DUES as [name, days] (name)}
          {@const v = O.isoDay(days)}
          <button type="button" class="pill" aria-pressed={card.due === v} onclick={() => patch({ due: card.due === v ? '' : v })}>{name}</button>
        {/each}
        <input class="pill date {B.dueState(card.due)}" type="date" aria-label="Due date" value={card.due} onchange={(e) => patch({ due: e.currentTarget.value })} />
        {#if card.due}<button type="button" class="pill icon" aria-label="Clear the due date" title="Clear" onclick={() => patch({ due: '' })}><I d={PX.close} size={13} /></button>{/if}
        {#if B.dueState(card.due) === 'overdue'}<span class="late">Overdue</span>{/if}
      </div>

      <span class="k"><I d={PX.tag} size={15} />Labels</span>
      <div class="row">
        {#each board.labels as l (l.id)}
          <button type="button" class="pill label tone-{l.color}" aria-pressed={card.labels.includes(l.id)} onclick={() => toggleLabel(l.id)} dir="auto"><span class="ldot"></span>{l.name}</button>
        {/each}
        {#if addingLabel}
          <input
            class="pill label-new"
            dir="auto"
            placeholder="Label name"
            aria-label="New label"
            maxlength={B.LIMITS.label}
            bind:value={newLabel}
            onkeydown={(e) => {
              if (e.key === 'Enter') createLabel();
              else if (e.key === 'Escape') (e.stopPropagation(), e.preventDefault(), (addingLabel = false));
            }}
            onblur={createLabel}
            use:focusNow
          />
        {:else}
          <button type="button" class="pill icon" aria-label="New label" title="New label" onclick={() => (addingLabel = true)}><I d={P.plus} size={13} /></button>
        {/if}
      </div>

      <span class="k"><I d={PX.drop} size={15} />Color</span>
      <Swatches value={card.color} onpick={(t) => patch({ color: t })} label="Card color" />
    </div>

    <textarea
      class="desc"
      dir="auto"
      rows="3"
      placeholder="Add a description"
      aria-label="Description"
      maxlength={B.LIMITS.desc}
      value={card.desc}
      use:autosize
      oninput={(e) => patch({ desc: e.currentTarget.value }, `desc:${id}`)}
    ></textarea>

    <section class="checks" aria-label="Checklist">
      <div class="checks-head">
        <span class="k"><I d={P.check} size={15} />Checklist</span>
        {#if prog.total}<span class="n">{prog.done} of {prog.total}</span>{/if}
      </div>
      {#if prog.total}
        <div class="bar" role="progressbar" aria-label="Checklist" aria-valuemin="0" aria-valuemax={prog.total} aria-valuenow={prog.done}>
          <span style:scale="{prog.done / prog.total} 1"></span>
        </div>
      {/if}
      {#if Checklist}<Checklist {card} inSheet />{/if}
    </section>

    <footer class="foot">
      <button type="button" class="button ghost small" onclick={() => onarchive(id)}><I d={P.archive} size={15} />Archive</button>
      <button type="button" class="button primary small" onclick={() => dialog.close()}>Done</button>
    </footer>
  {/if}
</dialog>

<script lang="ts" module>
  function focusNow(el: HTMLInputElement) {
    queueMicrotask(() => el.focus());
  }
</script>

<style>
  .sheet:focus-visible {
    outline: none;
  }
  .sheet {
    width: min(600px, calc(100vw - 32px));
    max-height: calc(100vh - 48px);
    padding: var(--space-4) 28px var(--space-4);
    border: 0;
    overflow: auto;
  }
  .sheet[open] {
    animation: rise var(--motion-emphasis) var(--ease-spring);
  }
  .sheet[open]::backdrop {
    animation: fade var(--motion-standard) var(--ease-out);
  }
  @keyframes rise {
    from {
      opacity: 0;
      translate: 0 10px;
      scale: 0.985;
    }
  }
  @keyframes fade {
    from {
      opacity: 0;
    }
  }
  @media (prefers-reduced-motion: reduce) {
    .sheet[open],
    .sheet[open]::backdrop {
      animation: none;
    }
  }
  .head {
    display: flex;
    align-items: center;
    min-height: 28px;
    margin-bottom: 4px;
  }
  .where {
    display: inline-flex;
    align-items: center;
    gap: 7px;
    max-width: 70%;
    overflow: hidden;
    color: var(--text-secondary);
    font-size: var(--text-sm);
    font-weight: var(--weight-medium);
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .dot {
    flex: none;
    width: 8px;
    height: 8px;
    border-radius: 50%;
    background: var(--tone);
  }
  .x {
    display: inline-grid;
    place-items: center;
    width: 28px;
    height: 28px;
    margin-inline-start: auto;
    padding: 0;
    border: 0;
    border-radius: var(--radius-sm);
    background: transparent;
    color: var(--text-secondary);
    cursor: pointer;
  }
  .x:hover {
    background: var(--surface-hover);
    color: var(--text-primary);
  }
  .title {
    width: 100%;
    margin: 0 -8px var(--space-4);
    padding: 4px 8px;
    border: 0;
    border-radius: var(--radius-md);
    outline: none;
    background: transparent;
    font-size: 22px;
    font-weight: var(--weight-semibold);
    font-feature-settings: var(--font-display-features);
    letter-spacing: -0.012em;
    line-height: 1.3;
    resize: none;
    overflow: hidden;
    box-sizing: content-box;
  }
  .title:hover {
    background: var(--surface-hover);
  }
  .title:focus-visible,
  .desc:focus-visible {
    box-shadow: inset 0 0 0 1.5px var(--focus-ring);
  }
  .grid {
    display: grid;
    grid-template-columns: 100px 1fr;
    align-items: center;
    gap: 14px var(--space-3);
  }
  .k {
    display: inline-flex;
    align-items: center;
    gap: 7px;
    color: var(--text-secondary);
    font-size: var(--text-sm);
    font-weight: var(--weight-medium);
  }
  .row {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: 5px;
  }
  .pill {
    display: inline-flex;
    align-items: center;
    gap: 6px;
    max-width: 100%;
    height: 26px;
    padding: 0 10px;
    border: 0;
    border-radius: var(--radius-full);
    background: transparent;
    box-shadow: inset 0 0 0 1px var(--border-strong);
    color: var(--text-secondary);
    font: inherit;
    font-size: var(--text-sm);
    white-space: nowrap;
    cursor: pointer;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      box-shadow var(--motion-micro) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  .pill:hover {
    background: var(--surface-hover);
    color: var(--text-primary);
  }
  .pill:active {
    scale: 0.96;
  }
  .pill:focus-visible {
    outline: var(--focus-w) solid var(--focus-ring);
    outline-offset: 1px;
  }
  .pill.icon {
    width: 26px;
    justify-content: center;
    padding: 0;
  }
  .pill[aria-pressed='true'] {
    background: var(--accent-soft);
    box-shadow: inset 0 0 0 1.5px var(--accent);
    color: var(--text-primary);
  }
  .pdot,
  .ldot {
    flex: none;
    width: 7px;
    height: 7px;
    border-radius: 50%;
    background: var(--c, var(--text-disabled));
  }
  .ldot {
    background: var(--tone);
  }
  .p1 {
    --c: light-dark(#5b6478, #a3acc2);
  }
  .p2 {
    --c: light-dark(#946200, #f0c35a);
  }
  .p3 {
    --c: light-dark(#c2410c, #ffa86b);
  }
  .p4 {
    --c: var(--danger);
  }
  .pr[aria-checked='true'] {
    background: color-mix(in oklab, var(--c, var(--text-tertiary)) 14%, transparent);
    box-shadow: inset 0 0 0 1.5px var(--c, var(--text-tertiary));
    color: var(--text-primary);
    font-weight: var(--weight-medium);
  }
  .label[aria-pressed='true'] {
    background: color-mix(in oklab, var(--tone) 16%, transparent);
    box-shadow: inset 0 0 0 1.5px var(--tone);
  }
  .label-new {
    width: 130px;
    outline: none;
    background: var(--surface);
    box-shadow: inset 0 0 0 1.5px var(--focus-ring);
    color: var(--text-primary);
    cursor: text;
  }
  .date {
    padding: 0 8px;
    color-scheme: inherit;
  }
  .date.overdue {
    color: var(--danger);
  }
  .late {
    color: var(--danger);
    font-size: var(--text-sm);
    font-weight: var(--weight-medium);
  }
  .desc {
    width: 100%;
    min-height: 84px;
    margin: var(--space-5) 0 var(--space-4);
    padding: 12px 14px;
    border: 0;
    border-radius: var(--radius-lg);
    outline: none;
    background: var(--surface-hover);
    line-height: 1.6;
    resize: none;
    overflow: hidden;
  }
  .checks-head {
    display: flex;
    align-items: center;
    justify-content: space-between;
    margin-bottom: 6px;
  }
  .n {
    color: var(--text-tertiary);
    font-size: var(--text-sm);
    font-variant-numeric: tabular-nums;
  }
  .bar {
    height: 4px;
    margin-bottom: 8px;
    overflow: hidden;
    border-radius: var(--radius-full);
    background: var(--surface-hover);
  }
  .bar span {
    display: block;
    height: 100%;
    border-radius: inherit;
    background: var(--success);
    transform-origin: 0 50%;
    transition: scale var(--motion-emphasis) var(--ease-spring);
  }
  .foot {
    display: flex;
    justify-content: space-between;
    margin-top: var(--space-4);
    padding-top: var(--space-3);
    border-top: 1px solid var(--border);
  }
</style>
