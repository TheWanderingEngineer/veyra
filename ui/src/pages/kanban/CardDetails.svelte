<script lang="ts">
  // The card sheet (lazy chunk): title, look (tone), labels, due date, priority, description and checklist. Every
  // change is saved at once through `edit` (one undo step each; typing in one field merges into one step).
  import { onMount } from 'svelte';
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
    onarchive,
    onclose,
  }: { board: B.Board; id: string; edit: (fn: (b: B.Board) => B.Board, key?: string) => void; onarchive: (id: string) => void; onclose: () => void } = $props();

  let dialog: HTMLDialogElement;
  let newLabel = $state('');
  let addingLabel = $state(false);
  const card = $derived(board.cards[id]);
  const prog = $derived(card ? B.progress(card) : { done: 0, total: 0 });
  const colName = $derived(board.columns.find((c) => c.cards.includes(id))?.title ?? '');

  onMount(() => {
    dialog.showModal();
    dialog.focus();
  });

  const patch = (p: Partial<B.Card>, key = '') => edit((b) => B.updateCard(b, id, p), key);
  const setChecks = (fn: (c: B.Check[]) => B.Check[], key = '') => card && patch({ checks: fn(card.checks) }, key);

  function addCheck(input: HTMLInputElement) {
    const t = input.value.trim();
    if (!t || !card || card.checks.length >= B.LIMITS.checks) return;
    setChecks((c) => [...c, { id: B.newId(), text: t.slice(0, B.LIMITS.title), done: false }]);
    input.value = '';
  }

  function toggleLabel(l: string) {
    if (!card) return;
    patch({ labels: card.labels.includes(l) ? card.labels.filter((x) => x !== l) : [...card.labels, l] });
  }

  function createLabel() {
    const name = newLabel.trim();
    if (!name) return;
    const used = new Set(board.labels.map((l) => l.color));
    const color = TONES.find((t) => !used.has(t)) ?? TONES[board.labels.length % TONES.length]!;
    edit((b) => {
      const [next, lid] = O.addLabel(b, name, color);
      const c = next.cards[id];
      return lid && c && !c.labels.includes(lid) ? B.updateCard(next, id, { labels: [...c.labels, lid] }) : next;
    });
    newLabel = '';
    addingLabel = false;
  }

  function key(e: KeyboardEvent) {
    // The board's undo keys while the sheet is open, outside text fields.
    e.stopPropagation();
  }
</script>

<dialog bind:this={dialog} class="sheet" tabindex="-1" aria-label="Card details" onclose={onclose} onkeydown={key}>
  {#if card}
    <header class="head">
      <span class="where">{colName}</span>
      <button type="button" class="x" aria-label="Close" onclick={() => dialog.close()}><I d={PX.close} /></button>
    </header>
    <textarea
      class="title display"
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
      <span class="k"><I d={PX.drop} size={15} />Color</span>
      <Swatches value={card.color} onpick={(t) => patch({ color: t })} label="Card color" />

      <span class="k"><I d={PX.tag} size={15} />Labels</span>
      <div class="labels">
        {#each board.labels as l (l.id)}
          <button type="button" class="label tone tone-{l.color}" aria-pressed={card.labels.includes(l.id)} onclick={() => toggleLabel(l.id)}>
            {l.name}
          </button>
        {/each}
        {#if addingLabel}
          <input
            class="label-new"
            dir="auto"
            placeholder="Label"
            aria-label="New label"
            maxlength={B.LIMITS.label}
            bind:value={newLabel}
            onkeydown={(e) => {
              if (e.key === 'Enter') createLabel();
              else if (e.key === 'Escape') (e.stopPropagation(), e.preventDefault(), (addingLabel = false));
            }}
            onblur={createLabel}
          />
        {:else}
          <button type="button" class="label add" aria-label="New label" title="New label" onclick={() => (addingLabel = true)}><I d={P.plus} size={13} /></button>
        {/if}
      </div>

      <span class="k"><I d={P.calendar} size={15} />Due</span>
      <div class="row">
        <input class="field date {B.dueState(card.due)}" type="date" aria-label="Due date" value={card.due} onchange={(e) => patch({ due: e.currentTarget.value })} />
        {#if card.due}<button type="button" class="x" aria-label="Clear due date" onclick={() => patch({ due: '' })}><I d={PX.close} size={14} /></button>{/if}
        {#if B.dueState(card.due) === 'overdue'}<span class="late">Overdue</span>{/if}
      </div>

      <span class="k"><I d={P.flag} size={15} />Priority</span>
      <div class="prios" role="radiogroup" aria-label="Priority">
        {#each B.PRIORITIES as name, p (p)}
          <button type="button" role="radio" class="prio p{p}" aria-checked={card.prio === p} title={name} onclick={() => patch({ prio: p })}>
            {#if p}<I d={P.flag} size={13} />{/if}{name}
          </button>
        {/each}
      </div>
    </div>

    <textarea
      class="desc"
      dir="auto"
      rows="3"
      placeholder="Description"
      aria-label="Description"
      maxlength={B.LIMITS.desc}
      value={card.desc}
      use:autosize
      oninput={(e) => patch({ desc: e.currentTarget.value }, `desc:${id}`)}
    ></textarea>

    <section class="checks" aria-label="Checklist">
      {#if prog.total}
        <div class="bar" role="progressbar" aria-label="Checklist" aria-valuemin="0" aria-valuemax={prog.total} aria-valuenow={prog.done}>
          <span style:scale="{prog.done / prog.total} 1"></span>
        </div>
      {/if}
      <ul>
        {#each card.checks as c (c.id)}
          <li class:done={c.done}>
            <input type="checkbox" checked={c.done} aria-label="Done" onchange={(e) => setChecks((l) => l.map((x) => (x.id === c.id ? { ...x, done: e.currentTarget.checked } : x)))} />
            <input
              class="check-text"
              dir="auto"
              value={c.text}
              aria-label="Item"
              oninput={(e) => setChecks((l) => l.map((x) => (x.id === c.id ? { ...x, text: e.currentTarget.value } : x)), `chk:${c.id}`)}
            />
            <button type="button" class="x" aria-label="Remove item" onclick={() => setChecks((l) => l.filter((x) => x.id !== c.id))}><I d={PX.close} size={13} /></button>
          </li>
        {/each}
      </ul>
      <input class="check-add" dir="auto" placeholder="Add an item" aria-label="Add a checklist item" onkeydown={(e) => e.key === 'Enter' && addCheck(e.currentTarget)} />
    </section>

    <footer class="foot">
      <button type="button" class="button ghost small" onclick={() => onarchive(id)}><I d={P.archive} size={15} />Archive</button>
      <button type="button" class="button primary small" onclick={() => dialog.close()}>Done</button>
    </footer>
  {/if}
</dialog>

<style>
  .sheet:focus-visible {
    outline: none;
  }
  .sheet {
    width: min(560px, calc(100vw - 32px));
    max-height: calc(100vh - 48px);
    padding: var(--space-4) var(--space-6) var(--space-4);
    border: 0;
    overflow: auto;
  }
  .head {
    display: flex;
    align-items: center;
    margin-bottom: 2px;
  }
  .where {
    color: var(--text-tertiary);
    font-size: var(--text-xs);
    font-weight: var(--weight-medium);
    letter-spacing: 0.04em;
    text-transform: uppercase;
  }
  .x {
    display: inline-grid;
    place-items: center;
    width: 26px;
    height: 26px;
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
    margin: 0 -6px var(--space-3);
    padding: 2px 6px;
    border: 0;
    border-radius: var(--radius-md);
    outline: none;
    background: transparent;
    font-size: var(--text-3xl);
    line-height: 1.3;
    resize: none;
    overflow: hidden;
    box-sizing: content-box;
  }
  .title:focus-visible,
  .desc:focus-visible {
    box-shadow: inset 0 0 0 1.5px var(--focus-ring);
  }
  .grid {
    display: grid;
    grid-template-columns: 96px 1fr;
    align-items: center;
    gap: 12px var(--space-3);
  }
  .k {
    display: inline-flex;
    align-items: center;
    gap: 6px;
    color: var(--text-secondary);
    font-size: var(--text-sm);
  }
  .labels,
  .row,
  .prios {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: 6px;
  }
  .label {
    height: 24px;
    padding: 0 10px;
    border: 0;
    border-radius: var(--radius-full);
    background: color-mix(in oklab, var(--tone, var(--text-tertiary)) 14%, transparent);
    color: var(--text-secondary);
    font-size: var(--text-sm);
    cursor: pointer;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  .label[aria-pressed='true'] {
    background: var(--tone);
    color: light-dark(#fff, #14131b);
    font-weight: var(--weight-medium);
  }
  .label:active {
    scale: 0.95;
  }
  .label.add {
    display: inline-grid;
    place-items: center;
    width: 24px;
    padding: 0;
  }
  .label-new {
    width: 120px;
    height: 24px;
    padding: 0 10px;
    border: 0;
    border-radius: var(--radius-full);
    outline: none;
    background: var(--surface);
    box-shadow: inset 0 0 0 1.5px var(--focus-ring);
    font-size: var(--text-sm);
  }
  .date {
    height: 30px;
    color-scheme: inherit;
  }
  .date.overdue {
    color: var(--danger);
  }
  .late {
    color: var(--danger);
    font-size: var(--text-sm);
  }
  .prio {
    display: inline-flex;
    align-items: center;
    gap: 4px;
    height: 26px;
    padding: 0 9px;
    border: 0;
    border-radius: var(--radius-full);
    background: transparent;
    box-shadow: inset 0 0 0 1px var(--border);
    color: var(--text-secondary);
    font-size: var(--text-sm);
    cursor: pointer;
  }
  .prio[aria-checked='true'] {
    background: var(--accent-soft);
    box-shadow: inset 0 0 0 1.5px var(--accent);
    color: var(--text-primary);
  }
  .prio.p2 :global(svg) {
    color: light-dark(#2a6fd6, #8ab8ff);
  }
  .prio.p3 :global(svg) {
    color: light-dark(#cc5f12, #ffae6e);
  }
  .prio.p4 :global(svg) {
    color: var(--danger);
  }
  .desc {
    width: 100%;
    min-height: 72px;
    margin: var(--space-4) 0 var(--space-2);
    padding: 10px 12px;
    border: 0;
    border-radius: var(--radius-lg);
    outline: none;
    background: var(--surface-hover);
    line-height: 1.55;
    resize: none;
    overflow: hidden;
  }
  .checks ul {
    margin: 0;
    padding: 0;
    list-style: none;
  }
  .bar {
    height: 4px;
    margin: var(--space-2) 0;
    overflow: hidden;
    border-radius: var(--radius-full);
    background: var(--surface-hover);
  }
  .bar span {
    display: block;
    height: 100%;
    background: var(--success);
    transform-origin: 0 50%;
    transition: scale var(--motion-emphasis) var(--ease-spring);
  }
  .checks li {
    display: flex;
    align-items: center;
    gap: 8px;
    min-height: 32px;
  }
  .checks li .x {
    opacity: 0;
  }
  .checks li:hover .x,
  .checks li:focus-within .x {
    opacity: 1;
  }
  input[type='checkbox'] {
    width: 16px;
    height: 16px;
    margin: 0;
    accent-color: var(--accent);
  }
  .check-text,
  .check-add {
    flex: 1;
    min-width: 0;
    height: 28px;
    padding: 0 6px;
    border: 0;
    border-radius: var(--radius-sm);
    outline: none;
    background: transparent;
  }
  .check-text:focus-visible,
  .check-add:focus-visible {
    background: var(--surface-hover);
  }
  .done .check-text {
    color: var(--text-tertiary);
    text-decoration: line-through;
  }
  .check-add {
    width: 100%;
    margin-top: 2px;
    padding-inline-start: 30px;
  }
  .foot {
    display: flex;
    justify-content: space-between;
    margin-top: var(--space-4);
    padding-top: var(--space-3);
    border-top: 1px solid var(--border);
  }
</style>
