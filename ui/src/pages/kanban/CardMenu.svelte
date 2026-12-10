<script lang="ts">
  // A card's quick menu (lazy chunk; the "..." button, right-click, M or the context-menu key on a focused card), in
  // the top layer as a light-dismiss popover: priority, color, due date, open, edit, checklist, duplicate, move to
  // another column, archive. The digits 0-4 set the priority here too.
  import { onMount } from 'svelte';
  import * as B from './board';
  import * as O from './ops';
  import { P } from './icons';
  import { PX } from './icons-more';
  import I from './I.svelte';
  import Swatches from './Swatches.svelte';

  let {
    board,
    id,
    x,
    y,
    edit,
    glide,
    onopen,
    onrename,
    onchecklist,
    onarchive,
    onclose,
  }: {
    board: B.Board;
    id: string;
    x: number;
    y: number;
    edit: (fn: (b: B.Board) => B.Board, key?: string) => void;
    glide: (change: () => void) => Promise<void>;
    onopen: () => void;
    onrename: () => void;
    onchecklist: () => void;
    onarchive: () => void;
    onclose: () => void;
  } = $props();

  let el: HTMLElement;
  let left = $state(0);
  let top = $state(0);
  const card = $derived(board.cards[id]);
  const here = $derived(board.columns.find((c) => c.cards.includes(id)));
  const patch = (p: Partial<B.Card>) => edit((b) => B.updateCard(b, id, p));
  const DUES = [
    ['Today', 0],
    ['Tomorrow', 1],
    ['Next week', 7],
  ] as const;

  onMount(() => {
    el.showPopover();
    // Keep it on screen (it opens below the anchor, or above it near the bottom).
    const r = el.getBoundingClientRect();
    left = Math.max(8, Math.min(x, innerWidth - r.width - 8));
    top = y + r.height > innerHeight - 8 ? Math.max(8, y - r.height - 40) : y;
    (el.querySelector<HTMLElement>('[aria-pressed="true"]') ?? el.querySelector<HTMLElement>('button'))?.focus();
  });
  const run = (fn: () => void) => () => {
    el.hidePopover();
    fn();
  };
  function key(e: KeyboardEvent) {
    e.stopPropagation();
    if (/^[0-4]$/.test(e.key) && !(e.target instanceof HTMLInputElement)) {
      e.preventDefault();
      patch({ prio: Number(e.key) });
      return;
    }
    if (e.key !== 'ArrowDown' && e.key !== 'ArrowUp') return;
    const items = [...el.querySelectorAll<HTMLElement>('button.item')];
    const i = items.indexOf(document.activeElement as HTMLElement);
    items[(i + (e.key === 'ArrowDown' ? 1 : -1) + items.length) % items.length]?.focus();
    e.preventDefault();
  }
  const moveTo = (colId: string) => run(() => void glide(() => edit((b) => O.moveCard(b, id, colId, 0))));
</script>

<div bind:this={el} popover="auto" class="menu" role="menu" tabindex="-1" aria-label="Card options" style:left="{left}px" style:top="{top}px" ontoggle={(e) => e.newState === 'closed' && onclose()} onkeydown={key}>
  {#if card}
    <div class="sec">
      <span class="k">Priority</span>
      <!-- Four on one line; the chosen one again clears it (as key 0 does). -->
      <div class="prios" role="group" aria-label="Priority">
        {#each B.PRIORITIES as name, p (p)}
          {#if p}
            <button type="button" class="pr p{p}" aria-pressed={card.prio === p} title={card.prio === p ? `${name}: click to clear (0)` : `${name} (${p})`} onclick={() => patch({ prio: card.prio === p ? 0 : p })}>
              <span class="dot"></span>{name}
            </button>
          {/if}
        {/each}
      </div>
    </div>
    <div class="sec">
      <span class="k">Color</span>
      <Swatches value={card.color} onpick={(t) => patch({ color: t })} label="Card color" />
    </div>
    <div class="sec">
      <span class="k">Due</span>
      <div class="dues">
        {#each DUES as [name, days] (name)}
          {@const v = O.isoDay(days)}
          <button type="button" class="pill" aria-pressed={card.due === v} onclick={() => patch({ due: card.due === v ? '' : v })}>{name}</button>
        {/each}
        <input class="date" type="date" aria-label="Due date" value={card.due} onchange={(e) => patch({ due: e.currentTarget.value })} />
        {#if card.due}<button type="button" class="pill icon" aria-label="Clear the due date" title="Clear" onclick={() => patch({ due: '' })}><I d={PX.close} size={13} /></button>{/if}
      </div>
    </div>
    <hr />
    <button type="button" role="menuitem" class="item" onclick={run(onopen)}><I d={P.note} size={15} />Open card<kbd>Enter</kbd></button>
    <button type="button" role="menuitem" class="item" onclick={run(onrename)}><I d={P.pencil} size={15} />Edit title<kbd>F2</kbd></button>
    <button type="button" role="menuitem" class="item" onclick={run(onchecklist)}><I d={P.check} size={15} />{card.checks.length ? (card.open ? 'Hide checklist' : 'Show checklist') : 'Add a checklist'}<kbd>C</kbd></button>
    <button type="button" role="menuitem" class="item" onclick={run(() => void glide(() => edit((b) => O.duplicateCard(b, id)[0])))}><I d={PX.copy} size={15} />Duplicate</button>
    {#if board.columns.length > 1}
      <div class="sec move">
        <span class="k">Move to</span>
        <div class="cols">
          {#each board.columns as c (c.id)}
            {#if c !== here}<button type="button" class="pill" onclick={moveTo(c.id)} dir="auto">{c.title || 'Column'}</button>{/if}
          {/each}
        </div>
      </div>
    {/if}
    <hr />
    <button type="button" role="menuitem" class="item danger" onclick={run(onarchive)}><I d={P.archive} size={15} />Archive<kbd>Del</kbd></button>
  {/if}
</div>

<style>
  .menu {
    position: fixed;
    inset: auto;
    width: 288px;
    max-height: calc(100vh - 16px);
    margin: 0;
    padding: 6px;
    overflow: auto;
    border: 0;
    border-radius: var(--radius-lg);
    background: var(--glass, var(--surface-raised));
    backdrop-filter: var(--glass-blur, none);
    box-shadow: var(--rim), var(--shadow-popover);
    color: var(--text-primary);
  }
  .menu:popover-open {
    animation: pop var(--motion-standard) var(--ease-spring);
  }
  @keyframes pop {
    from {
      opacity: 0;
      scale: 0.97;
      translate: 0 -4px;
    }
  }
  @media (prefers-reduced-motion: reduce) {
    .menu:popover-open {
      animation: none;
    }
  }
  .sec {
    display: flex;
    flex-direction: column;
    gap: 6px;
    padding: 6px 8px 8px;
  }
  .k {
    color: var(--text-tertiary);
    font-size: var(--text-xs);
    font-weight: var(--weight-medium);
    letter-spacing: 0.02em;
  }
  .prios {
    display: flex;
    gap: 4px;
  }
  .dues,
  .cols {
    display: flex;
    flex-wrap: wrap;
    gap: 4px;
  }
  .pr,
  .pill {
    display: inline-flex;
    align-items: center;
    gap: 5px;
    height: 24px;
    padding: 0 8px;
    border: 0;
    border-radius: var(--radius-full);
    background: transparent;
    box-shadow: inset 0 0 0 1px var(--border-strong);
    color: var(--text-secondary);
    font-size: var(--text-sm);
    white-space: nowrap;
    cursor: pointer;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      box-shadow var(--motion-micro) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  .pr:hover,
  .pill:hover {
    background: var(--surface-hover);
    color: var(--text-primary);
  }
  .pr:active,
  .pill:active {
    scale: 0.95;
  }
  .pr .dot {
    width: 7px;
    height: 7px;
    border-radius: 50%;
    background: var(--c, var(--text-disabled));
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
  .pr[aria-pressed='true'] {
    background: color-mix(in oklab, var(--c, var(--text-tertiary)) 14%, transparent);
    box-shadow: inset 0 0 0 1.5px var(--c, var(--text-tertiary));
    color: var(--text-primary);
    font-weight: var(--weight-medium);
  }
  .pill[aria-pressed='true'] {
    background: var(--accent-soft);
    box-shadow: inset 0 0 0 1.5px var(--accent);
    color: var(--text-primary);
  }
  .pill.icon {
    width: 24px;
    justify-content: center;
    padding: 0;
  }
  .cols .pill {
    max-width: 100%;
    overflow: hidden;
    text-overflow: ellipsis;
  }
  .date {
    height: 24px;
    padding: 0 6px;
    border: 0;
    border-radius: var(--radius-full);
    background: transparent;
    box-shadow: inset 0 0 0 1px var(--border-strong);
    color: var(--text-secondary);
    font: inherit;
    font-size: var(--text-sm);
    color-scheme: inherit;
  }
  .date:focus-visible,
  .pr:focus-visible,
  .pill:focus-visible {
    outline: var(--focus-w) solid var(--focus-ring);
    outline-offset: 1px;
  }
  .item {
    display: flex;
    align-items: center;
    gap: 10px;
    width: 100%;
    height: 32px;
    padding: 0 10px;
    border: 0;
    border-radius: var(--radius-md);
    background: transparent;
    color: inherit;
    font-size: var(--text-md);
    text-align: start;
    cursor: pointer;
  }
  .item:hover,
  .item:focus-visible {
    outline: none;
    background: var(--surface-hover);
  }
  kbd {
    margin-inline-start: auto;
    color: var(--text-tertiary);
    font: inherit;
    font-size: var(--text-xs);
  }
  .danger {
    color: var(--danger);
  }
  hr {
    margin: 4px 6px;
    border: 0;
    border-top: 1px solid var(--border);
  }
</style>
