<script lang="ts">
  // The selection bar (lazy chunk): color of the selected topics, note, fold, add a child, delete.
  import * as M from './map';
  import { P } from '../kanban/icons';
  import { PX } from '../kanban/icons-more';
  import I from '../kanban/I.svelte';
  import Swatches from '../kanban/Swatches.svelte';

  let {
    map,
    sel,
    commit,
    onnote,
    onadd,
    ontoggle,
    ondelete,
  }: {
    map: M.MindMap;
    sel: string[];
    commit: (next: M.MindMap, key?: string) => void;
    onnote: () => void;
    onadd: () => void;
    ontoggle: () => void;
    ondelete: () => void;
  } = $props();

  const ids = $derived(sel.filter((id) => map.nodes[id]));
  const cur = $derived(map.nodes[ids[ids.length - 1] ?? '']);
  const onlyRoot = $derived(ids.every((id) => id === map.root));

  function paint(t: string) {
    let next = map;
    for (const id of ids) next = M.setNode(next, id, { color: t });
    commit(next);
  }
</script>

{#if cur}
  <div class="bar" role="toolbar" tabindex="-1" aria-label="Selected topic" onpointerdown={(e) => e.stopPropagation()}>
    <Swatches value={cur.color} onpick={paint} label="Topic color" none="Branch color" />
    <span class="sep"></span>
    <button type="button" class="tool" class:on={!!cur.note} aria-label="Note" title="Note (N)" onclick={onnote}><I d={P.note} /></button>
    {#if cur.kids.length}
      <button type="button" class="tool" aria-label={cur.fold ? 'Expand' : 'Collapse'} title={cur.fold ? 'Expand (Space)' : 'Collapse (Space)'} onclick={ontoggle}>
        <span class="chev" class:folded={cur.fold}><I d={PX.fold} /></span>
      </button>
    {/if}
    <button type="button" class="tool" aria-label="Add a subtopic" title="Add a subtopic (Tab)" onclick={onadd}><I d={P.plus} /></button>
    <button type="button" class="tool" aria-label="Delete" title="Delete" disabled={onlyRoot} onclick={ondelete}><I d={PX.trash} /></button>
  </div>
{/if}

<style>
  .bar {
    position: absolute;
    bottom: var(--space-6);
    left: 50%;
    z-index: 2;
    display: flex;
    align-items: center;
    gap: 4px;
    padding: 6px 8px 6px 12px;
    border-radius: var(--radius-full);
    background-color: var(--glass, color-mix(in oklab, var(--surface-raised) 90%, transparent));
    backdrop-filter: var(--glass-blur, blur(14px));
    box-shadow: var(--rim), var(--shadow-popover);
    translate: -50% 0;
    transition:
      opacity var(--motion-standard) var(--ease-out),
      translate var(--motion-emphasis) var(--ease-spring);
    @starting-style {
      opacity: 0;
      translate: -50% 12px;
    }
  }
  .sep {
    width: 1px;
    height: 20px;
    margin: 0 6px;
    background: var(--border);
  }
  .tool {
    display: inline-grid;
    place-items: center;
    width: 32px;
    height: 32px;
    padding: 0;
    border: 0;
    border-radius: var(--radius-full);
    background: transparent;
    color: var(--text-secondary);
    cursor: pointer;
    transition: background-color var(--motion-micro) var(--ease-standard);
  }
  .tool:hover:not(:disabled) {
    background: var(--surface-hover);
    color: var(--text-primary);
  }
  .tool:disabled {
    color: var(--text-disabled);
    cursor: default;
  }
  .tool.on {
    color: var(--accent);
  }
  .chev {
    display: grid;
    transition: rotate var(--motion-standard) var(--ease-spring);
  }
  .chev.folded {
    rotate: -90deg;
  }
</style>
