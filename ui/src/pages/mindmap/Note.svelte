<script lang="ts">
  // A topic's note (lazy chunk): a side sheet with one text field, saved as you type (one undo step per pause).
  import { onMount } from 'svelte';
  import * as M from './map';
  import { PX } from '../kanban/icons-more';
  import I from '../kanban/I.svelte';

  let { map, id, commit, onclose }: { map: M.MindMap; id: string; commit: (next: M.MindMap, key?: string) => void; onclose: () => void } = $props();
  let area: HTMLTextAreaElement;
  const node = $derived(map.nodes[id]);

  onMount(() => area.focus());
  function key(e: KeyboardEvent) {
    e.stopPropagation();
    if (e.key === 'Escape') {
      e.preventDefault();
      onclose();
    }
  }
</script>

<!-- svelte-ignore a11y_no_noninteractive_element_interactions (keeps keys and drags inside the sheet) -->
<aside class="note" aria-label="Note" onkeydown={key} onpointerdown={(e) => e.stopPropagation()}>
  <header>
    <p class="for" dir="auto">{node?.text || 'Topic'}</p>
    <button type="button" class="x" aria-label="Close note" onclick={onclose}><I d={PX.close} /></button>
  </header>
  <textarea
    bind:this={area}
    dir="auto"
    placeholder="Note"
    aria-label="Note for {node?.text || 'topic'}"
    maxlength={M.LIMITS.note}
    value={node?.note ?? ''}
    oninput={(e) => commit(M.setNode(map, id, { note: e.currentTarget.value }), `note:${id}`)}
  ></textarea>
</aside>

<style>
  .note {
    position: absolute;
    top: 72px;
    right: var(--space-6);
    bottom: 96px;
    z-index: 3;
    display: flex;
    flex-direction: column;
    width: min(340px, calc(100vw - 48px));
    max-height: 520px;
    padding: var(--space-3) var(--space-4) var(--space-4);
    border-radius: var(--radius-xl);
    background-color: var(--glass, var(--surface-raised));
    backdrop-filter: var(--glass-blur, none);
    box-shadow: var(--rim), var(--shadow-3);
    transition:
      opacity var(--motion-standard) var(--ease-out),
      translate var(--motion-emphasis) var(--ease-spring);
    @starting-style {
      opacity: 0;
      translate: 16px 0;
    }
  }
  header {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    margin-bottom: var(--space-2);
  }
  .for {
    flex: 1;
    min-width: 0;
    margin: 0;
    overflow: hidden;
    color: var(--text-secondary);
    font-size: var(--text-sm);
    font-weight: var(--weight-medium);
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .x {
    display: inline-grid;
    place-items: center;
    width: 28px;
    height: 28px;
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
  textarea {
    flex: 1;
    width: 100%;
    padding: 0;
    border: 0;
    outline: none;
    background: transparent;
    color: var(--text-primary);
    line-height: 1.6;
    resize: none;
  }
</style>
