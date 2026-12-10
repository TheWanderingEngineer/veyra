<script lang="ts">
  // The board filter (lazy chunk): priorities, labels and a due range; any of the chosen priorities and any of the
  // chosen labels (./ops.ts matcher). A light-dismiss popover under the Filter button.
  import { onMount } from 'svelte';
  import * as B from './board';

  let { board, filter, x, y, onchange, onclose }: { board: B.Board; filter: B.Filter; x: number; y: number; onchange: (f: B.Filter) => void; onclose: () => void } = $props();
  let el: HTMLElement;
  const DUE = [
    ['', 'Any date'],
    ['overdue', 'Overdue'],
    ['week', 'Next 7 days'],
    ['none', 'No date'],
  ] as const;
  const flip = <T,>(list: T[], v: T) => (list.includes(v) ? list.filter((x) => x !== v) : [...list, v]);

  onMount(() => {
    el.showPopover();
    el.querySelector<HTMLElement>('button')?.focus();
  });
</script>

<div
  bind:this={el}
  popover="auto"
  class="menu"
  role="dialog"
  aria-label="Filter cards"
  tabindex="-1"
  style:left="{Math.max(8, Math.min(x, innerWidth - 300))}px"
  style:top="{y}px"
  ontoggle={(e) => e.newState === 'closed' && onclose()}
  onkeydown={(e) => e.stopPropagation()}
>
  <div class="sec">
    <span class="k">Priority</span>
    <div class="row">
      {#each B.PRIORITIES as name, p (p)}
        <button type="button" class="pill p{p}" aria-pressed={filter.prio.includes(p)} onclick={() => onchange({ ...filter, prio: flip(filter.prio, p) })}><span class="dot"></span>{name}</button>
      {/each}
    </div>
  </div>
  {#if board.labels.length}
    <div class="sec">
      <span class="k">Labels</span>
      <div class="row">
        {#each board.labels as l (l.id)}
          <button type="button" class="pill tone-{l.color}" aria-pressed={filter.labels.includes(l.id)} onclick={() => onchange({ ...filter, labels: flip(filter.labels, l.id) })} dir="auto"
            ><span class="dot lbl"></span>{l.name}</button
          >
        {/each}
      </div>
    </div>
  {/if}
  <div class="sec">
    <span class="k">Due</span>
    <div class="row" role="radiogroup" aria-label="Due">
      {#each DUE as [v, name] (v)}
        <button type="button" role="radio" class="pill" aria-checked={filter.due === v} onclick={() => onchange({ ...filter, due: v })}>{name}</button>
      {/each}
    </div>
  </div>
  <footer>
    <button type="button" class="button ghost small" disabled={!B.filterCount(filter)} onclick={() => onchange(B.NO_FILTER)}>Clear filter</button>
  </footer>
</div>

<style>
  .menu {
    position: fixed;
    inset: auto;
    width: 292px;
    margin: 0;
    padding: 6px;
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
  }
  .row {
    display: flex;
    flex-wrap: wrap;
    gap: 4px;
  }
  .pill {
    display: inline-flex;
    align-items: center;
    gap: 5px;
    max-width: 100%;
    height: 24px;
    padding: 0 9px;
    overflow: hidden;
    border: 0;
    border-radius: var(--radius-full);
    background: transparent;
    box-shadow: inset 0 0 0 1px var(--border-strong);
    color: var(--text-secondary);
    font-size: var(--text-sm);
    text-overflow: ellipsis;
    white-space: nowrap;
    cursor: pointer;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      box-shadow var(--motion-micro) var(--ease-standard);
  }
  .pill:hover {
    background: var(--surface-hover);
    color: var(--text-primary);
  }
  .pill:focus-visible {
    outline: var(--focus-w) solid var(--focus-ring);
    outline-offset: 1px;
  }
  .pill[aria-pressed='true'],
  .pill[aria-checked='true'] {
    background: var(--accent-soft);
    box-shadow: inset 0 0 0 1.5px var(--accent);
    color: var(--text-primary);
  }
  .dot {
    flex: none;
    width: 7px;
    height: 7px;
    border-radius: 50%;
    background: var(--c, var(--text-disabled));
  }
  .dot.lbl {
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
  footer {
    display: flex;
    justify-content: flex-end;
    padding: 6px 4px 2px;
    border-top: 1px solid var(--border);
  }
</style>
