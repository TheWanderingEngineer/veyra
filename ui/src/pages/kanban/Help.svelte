<script lang="ts">
  // The board's keyboard shortcuts (lazy chunk; "?" or the toolbar button).
  import { onMount } from 'svelte';
  import { PX } from './icons-more';
  import I from './I.svelte';

  let { onclose }: { onclose: () => void } = $props();
  let dialog: HTMLDialogElement;
  const mod = /Mac/.test(navigator.platform) ? 'Cmd' : 'Ctrl';
  const KEYS: [string, string][] = [
    ['Arrows', 'Move between cards'],
    ['Shift + Arrows', 'Move the card'],
    ['Enter', 'Open the card'],
    ['F2', 'Edit the title'],
    ['1  2  3  4', 'Priority Low, Medium, High, Urgent'],
    ['0', 'No priority'],
    ['C', 'Show or hide the checklist'],
    ['M', 'Card menu'],
    ['N', 'New card in this column'],
    ['Delete', 'Archive the card'],
    ['/', 'Search'],
    [`${mod} + Z`, 'Undo'],
    [`${mod} + Shift + Z`, 'Redo'],
    ['Esc', 'Cancel a drag or close'],
  ];
  onMount(() => dialog.showModal());
</script>

<dialog bind:this={dialog} class="help" aria-label="Keyboard shortcuts" onclose={onclose} onkeydown={(e) => e.stopPropagation()}>
  <header class="head">
    <h2>Keyboard shortcuts</h2>
    <button type="button" class="x" aria-label="Close" onclick={() => dialog.close()}><I d={PX.close} /></button>
  </header>
  <dl>
    {#each KEYS as [k, what] (k)}
      <dt><kbd>{k}</kbd></dt>
      <dd>{what}</dd>
    {/each}
  </dl>
</dialog>

<style>
  .help {
    width: min(440px, calc(100vw - 32px));
    padding: var(--space-4) var(--space-6) var(--space-5);
    border: 0;
  }
  header {
    display: flex;
    align-items: center;
    margin-bottom: var(--space-3);
  }
  h2 {
    margin: 0;
    font-size: var(--text-xl);
    font-weight: var(--weight-semibold);
  }
  .x {
    display: grid;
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
  dl {
    display: grid;
    grid-template-columns: auto 1fr;
    gap: 8px var(--space-4);
    align-items: center;
    margin: 0;
  }
  dt {
    justify-self: start;
  }
  dd {
    margin: 0;
    color: var(--text-secondary);
    font-size: var(--text-sm);
  }
  kbd {
    display: inline-block;
    padding: 2px 7px;
    border-radius: var(--radius-sm);
    background: var(--surface-hover);
    box-shadow: inset 0 -1px 0 var(--border-strong);
    color: var(--text-primary);
    font: inherit;
    font-size: var(--text-xs);
    font-weight: var(--weight-medium);
    white-space: pre;
  }
</style>
