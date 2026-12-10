<script lang="ts">
  // The selection bar (lazy chunk): edit the text, color of the selected topics, text size, note, fold, add a
  // subtopic or a topic beside it, delete.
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
    onsibling,
    onedit,
    ontoggle,
    ondelete,
  }: {
    map: M.MindMap;
    sel: string[];
    commit: (next: M.MindMap, key?: string) => void;
    onnote: () => void;
    onadd: () => void;
    onsibling: () => void;
    onedit: () => void;
    ontoggle: () => void;
    ondelete: () => void;
  } = $props();

  /** Text size factors (layout.ts SIZES; repeated here so the bar does not load the layout code). */
  const SIZES = [0.85, 1, 1.25, 1.6];
  const ids = $derived(sel.filter((id) => map.nodes[id]));
  const cur = $derived(map.nodes[ids[ids.length - 1] ?? '']);
  const onlyRoot = $derived(ids.every((id) => id === map.root));
  const sizeAt = $derived(Math.max(0, SIZES.indexOf(cur?.fs ?? 1)));

  function paint(t: string) {
    let next = map;
    for (const id of ids) next = M.setNode(next, id, { color: t });
    commit(next);
  }

  function resize(d: number) {
    const fs = SIZES[Math.min(SIZES.length - 1, Math.max(0, sizeAt + d))]!;
    let next = map;
    for (const id of ids) next = M.setNode(next, id, { fs: fs === 1 ? undefined : fs });
    commit(next);
  }
</script>

{#if cur}
  <div class="bar" role="toolbar" tabindex="-1" aria-label="Selected topic" onpointerdown={(e) => e.stopPropagation()} ondblclick={(e) => e.stopPropagation()}>
    <button type="button" class="tool" aria-label="Edit text" title="Edit text (Enter, F2 or double-click)" onclick={onedit}><I d={P.pencil} /></button>
    <span class="sep"></span>
    <Swatches value={cur.color} onpick={paint} label="Topic color" none="Branch color" />
    <span class="sep"></span>
    <button type="button" class="tool txt" aria-label="Smaller text" title="Smaller text" disabled={sizeAt === 0} onclick={() => resize(-1)}>A<small>-</small></button>
    <button type="button" class="tool txt" aria-label="Larger text" title="Larger text" disabled={sizeAt === SIZES.length - 1} onclick={() => resize(1)}>A<small>+</small></button>
    <span class="sep"></span>
    <button type="button" class="tool" class:on={!!cur.note} aria-label="Note" title="Note (N)" onclick={onnote}><I d={P.note} /></button>
    {#if cur.kids.length}
      <button type="button" class="tool" aria-label={cur.fold ? 'Expand' : 'Collapse'} title={cur.fold ? 'Expand (Space)' : 'Collapse (Space)'} onclick={ontoggle}>
        <span class="chev" class:folded={cur.fold}><I d={PX.fold} /></span>
      </button>
    {/if}
    <button type="button" class="tool" aria-label="Add a subtopic" title="Add a subtopic (Tab)" onclick={onadd}><I d={P.plus} /></button>
    {#if !onlyRoot}
      <button type="button" class="tool" aria-label="Add a topic beside it" title="Add a topic beside it (Shift+Enter)" onclick={onsibling}><I d="M5 8h9M5 16h9M18 13v6M15 16h6" /></button>
    {/if}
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
    max-width: calc(100vw - 32px);
    padding: 6px 10px;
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
  .bar > :global(.sw) {
    flex: none;
    flex-wrap: nowrap;
  }
  .sep {
    flex: none;
    width: 1px;
    height: 20px;
    margin: 0 4px;
    background: var(--border);
  }
  .tool {
    display: inline-grid;
    flex: none;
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
  .txt {
    display: inline-flex;
    align-items: baseline;
    justify-content: center;
    font-size: 14px;
    font-weight: 600;
    line-height: 32px;
  }
  .txt small {
    font-size: 11px;
    font-weight: 600;
  }
  .chev {
    display: grid;
    transition: rotate var(--motion-standard) var(--ease-spring);
  }
  .chev.folded {
    rotate: -90deg;
  }
</style>
