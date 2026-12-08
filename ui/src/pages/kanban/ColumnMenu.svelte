<script lang="ts">
  // A column's options (lazy chunk), in the top layer as a light-dismiss popover: rename, color, work-in-progress
  // limit, collapse, move, delete.
  import { onMount } from 'svelte';
  import * as B from './board';
  import * as O from './ops';
  import { P } from './icons';
  import { PX } from './icons-more';
  import I from './I.svelte';
  import Swatches from './Swatches.svelte';

  let {
    board,
    colId,
    x,
    y,
    edit,
    glide,
    notify,
    onrename,
    oncollapse,
    onclose,
  }: {
    board: B.Board;
    colId: string;
    x: number;
    y: number;
    edit: (fn: (b: B.Board) => B.Board, key?: string) => void;
    glide: (change: () => void) => Promise<void>;
    notify: (text: string) => unknown;
    onrename: () => void;
    oncollapse: () => void;
    onclose: () => void;
  } = $props();

  let el: HTMLElement;
  const col = $derived(board.columns.find((c) => c.id === colId));
  const index = $derived(board.columns.findIndex((c) => c.id === colId));
  const onmove = (d: number) => glide(() => edit((b) => O.moveColumn(b, colId, index + d)));
  const ondelete = () => {
    void glide(() => edit((b) => O.deleteColumn(b, colId)));
    void notify('Column deleted, its cards are in the archive');
  };

  onMount(() => {
    el.showPopover();
    el.querySelector<HTMLElement>('button')?.focus();
  });
  const run = (fn: () => void) => () => {
    el.hidePopover();
    fn();
  };
  function key(e: KeyboardEvent) {
    e.stopPropagation();
    if (e.key !== 'ArrowDown' && e.key !== 'ArrowUp') return;
    const items = [...el.querySelectorAll<HTMLElement>('button.item, input')];
    const i = items.indexOf(document.activeElement as HTMLElement);
    items[(i + (e.key === 'ArrowDown' ? 1 : -1) + items.length) % items.length]?.focus();
    e.preventDefault();
  }
</script>

<div bind:this={el} popover="auto" class="menu" role="menu" tabindex="-1" aria-label="Column options" style:left="{x}px" style:top="{y}px" ontoggle={(e) => e.newState === 'closed' && onclose()} onkeydown={key}>
  {#if col}
    <button type="button" role="menuitem" class="item" onclick={run(onrename)}><I d={P.pencil} size={15} />Rename</button>
    <div class="block">
      <Swatches value={col.color} onpick={(t) => edit((b) => B.setColumn(b, colId, { color: t }))} label="Column color" none="No color" />
    </div>
    <label class="item wip">
      <I d={P.flag} size={15} />Card limit
      <input
        type="number"
        min="0"
        max={B.LIMITS.wip}
        placeholder="None"
        value={col.wip || ''}
        onchange={(e) => {
          const n = Math.max(0, Math.min(B.LIMITS.wip, Math.floor(Number(e.currentTarget.value) || 0)));
          edit((b) => B.setColumn(b, colId, { wip: n }));
        }}
      />
    </label>
    <hr />
    <button type="button" role="menuitem" class="item" onclick={run(oncollapse)}><I d={PX.left} size={15} />Collapse</button>
    <button type="button" role="menuitem" class="item" disabled={index <= 0} onclick={() => onmove(-1)}><I d={PX.left} size={15} />Move left</button>
    <button type="button" role="menuitem" class="item" disabled={index >= board.columns.length - 1} onclick={() => onmove(1)}><I d={PX.right} size={15} />Move right</button>
    <hr />
    <button type="button" role="menuitem" class="item danger" onclick={run(ondelete)}><I d={PX.trash} size={15} />Delete column</button>
  {/if}
</div>

<style>
  .menu {
    position: fixed;
    inset: auto;
    width: 236px;
    margin: 0;
    padding: 6px;
    border: 0;
    border-radius: var(--radius-lg);
    background: var(--surface-raised);
    box-shadow: var(--rim), var(--shadow-popover);
    color: var(--text-primary);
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
    font-size: var(--text-md);
    text-align: start;
    cursor: pointer;
  }
  .item:hover:not(:disabled),
  .item:focus-visible {
    outline: none;
    background: var(--surface-hover);
  }
  .item:disabled {
    color: var(--text-disabled);
    cursor: default;
  }
  .danger {
    color: var(--danger);
  }
  .block {
    padding: 8px 10px;
  }
  .wip {
    cursor: default;
  }
  .wip input {
    width: 64px;
    height: 26px;
    margin-inline-start: auto;
    padding: 0 6px;
    border: 0;
    border-radius: var(--radius-sm);
    outline: none;
    background: var(--surface-hover);
    font-variant-numeric: tabular-nums;
  }
  .wip input:focus-visible {
    box-shadow: inset 0 0 0 1.5px var(--focus-ring);
  }
  hr {
    margin: 4px 6px;
    border: 0;
    border-top: 1px solid var(--border);
  }
</style>
