<script lang="ts">
  // Archived cards (lazy chunk): newest first, restore to the column they came from, or delete for good (undoable).
  import { onMount } from 'svelte';
  import * as B from './board';
  import * as O from './ops';
  import { PX } from './icons-more';
  import I from './I.svelte';

  let { board, edit, onclose }: { board: B.Board; edit: (fn: (b: B.Board) => B.Board) => void; onclose: () => void } = $props();
  let dialog: HTMLDialogElement;
  const colName = (id?: string) => board.columns.find((c) => c.id === id)?.title ?? '';

  onMount(() => {
    dialog.showModal();
    dialog.focus();
  });
</script>

<dialog bind:this={dialog} class="sheet" tabindex="-1" aria-labelledby="arch-h" onclose={onclose} onkeydown={(e) => e.stopPropagation()}>
  <header class="head">
    <h2 id="arch-h">Archive</h2>
    <button type="button" class="x" aria-label="Close" onclick={() => dialog.close()}><I d={PX.close} /></button>
  </header>
  {#if board.archive.length}
    <ul class="list">
      {#each board.archive as id (id)}
        {@const c = board.cards[id]!}
        <li class="item">
          <div class="words">
            <p class="t" dir="auto">{c.title}</p>
            {#if colName(c.col)}<p class="from" dir="auto">{colName(c.col)}</p>{/if}
          </div>
          <button type="button" class="button small" onclick={() => edit((b) => O.restoreCard(b, id))}><I d={PX.restore} size={14} />Restore</button>
          <button type="button" class="x" aria-label="Delete for good" title="Delete for good" onclick={() => edit((b) => O.deleteCard(b, id))}><I d={PX.trash} size={15} /></button>
        </li>
      {/each}
    </ul>
  {:else}
    <p class="empty">Archived cards appear here.</p>
  {/if}
</dialog>

<style>
  .sheet:focus-visible {
    outline: none;
  }
  .sheet {
    width: min(480px, calc(100vw - 32px));
    max-height: min(640px, calc(100vh - 48px));
    padding: var(--space-4) var(--space-5);
    border: 0;
    overflow: auto;
  }
  .head {
    display: flex;
    align-items: center;
    margin-bottom: var(--space-2);
  }
  h2 {
    margin: 0;
    font-size: var(--text-xl);
    font-weight: var(--weight-semibold);
  }
  .x {
    display: inline-grid;
    flex: none;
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
  .list {
    margin: 0;
    padding: 0;
    list-style: none;
  }
  .item {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    padding: 8px 0;
    border-top: 1px solid var(--border);
  }
  .words {
    flex: 1;
    min-width: 0;
  }
  .t,
  .from {
    margin: 0;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .from {
    color: var(--text-tertiary);
    font-size: var(--text-xs);
  }
  .item .x {
    margin: 0;
  }
  .empty {
    margin: var(--space-6) 0;
    color: var(--text-secondary);
    text-align: center;
  }
</style>
