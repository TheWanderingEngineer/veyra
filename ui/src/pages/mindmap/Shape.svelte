<script lang="ts">
  // The shape and style menu (lazy chunk): the tree shape (layout.ts Kind), the connector style and the topic style.
  // Every pick is one undoable change; the map morphs into the new shape.
  import { onMount } from 'svelte';
  import type * as M from './map';

  let { map, onpick, onclose }: { map: M.MindMap; onpick: (p: Pick<M.MindMap, 'layout' | 'edge' | 'style'>) => void; onclose: () => void } = $props();
  let panel: HTMLElement;

  type Kind = NonNullable<M.MindMap['layout']>;
  /** Each shape with a small drawing: boxes (x, y, w, h) and lines in a 40 x 28 box. */
  const SHAPES: { k: Kind; name: string; d: string; boxes: number[][] }[] = [
    { k: 'map', name: 'Map', d: 'M17 14h-6M11 14V7h-2M11 14v7h-2M23 14h6M29 14V7h2M29 14v7h2', boxes: [[15, 11, 10, 6], [3, 5, 6, 4], [3, 19, 6, 4], [31, 5, 6, 4], [31, 19, 6, 4]] },
    { k: 'right', name: 'Tree', d: 'M12 14h4M16 14V5h4M16 14h4M16 14v9h4', boxes: [[2, 11, 10, 6], [20, 3, 9, 4], [20, 12, 9, 4], [20, 21, 9, 4]] },
    { k: 'down', name: 'Org chart', d: 'M20 9v4M8 13h24M8 13v4M20 13v4M32 13v4', boxes: [[14, 3, 12, 6], [3, 17, 10, 6], [15, 17, 10, 6], [27, 17, 10, 6]] },
    { k: 'up', name: 'Upward', d: 'M20 19v-4M8 15h24M8 15v-4M20 15v-4M32 15v-4', boxes: [[14, 19, 12, 6], [3, 5, 10, 6], [15, 5, 10, 6], [27, 5, 10, 6]] },
    { k: 'timeline', name: 'Timeline', d: 'M11 14h27M17 14v-4M25 14v4M33 14v-4', boxes: [[2, 11, 9, 6], [13, 4, 8, 6], [21, 18, 8, 6], [29, 4, 8, 6]] },
    { k: 'free', name: 'Free', d: 'M13 13l7-6M13 15l6 6M24 9l6 5', boxes: [[4, 11, 10, 6], [19, 3, 8, 5], [18, 20, 9, 5], [29, 12, 8, 5]] },
  ];
  const EDGES: [NonNullable<M.MindMap['edge']>, string, string][] = [
    ['curve', 'Curved', 'M3 13C9 13 9 3 15 3'],
    ['elbow', 'Elbow', 'M3 13h4a2 2 0 0 0 2-2V5a2 2 0 0 1 2-2h4'],
    ['straight', 'Straight', 'M3 13L15 3'],
  ];
  const STYLES: [NonNullable<M.MindMap['style']>, string][] = [
    ['rounded', 'Card'],
    ['pill', 'Pill'],
    ['line', 'Underline'],
  ];
  const kind = $derived(map.layout ?? 'map');
  const edge = $derived(map.edge ?? 'curve');
  const style = $derived(map.style ?? 'rounded');

  onMount(() => {
    panel.querySelector<HTMLElement>('[aria-checked="true"]')?.focus();
    const outside = (e: PointerEvent) => {
      if (!panel.contains(e.target as Node) && !(e.target as Element).closest('[data-shape]')) onclose();
    };
    addEventListener('pointerdown', outside, true);
    return () => removeEventListener('pointerdown', outside, true);
  });

  function key(e: KeyboardEvent) {
    e.stopPropagation();
    if (e.key === 'Escape') {
      e.preventDefault();
      onclose();
      document.querySelector<HTMLElement>('[data-shape]')?.focus();
      return;
    }
    // Arrow keys move within a group (radio groups).
    const d = e.key === 'ArrowRight' || e.key === 'ArrowDown' ? 1 : e.key === 'ArrowLeft' || e.key === 'ArrowUp' ? -1 : 0;
    const group = (e.target as HTMLElement).closest('[role="radiogroup"]');
    if (!d || !group) return;
    e.preventDefault();
    const items = [...group.querySelectorAll<HTMLElement>('[role="radio"]')];
    const i = items.indexOf(e.target as HTMLElement);
    const next = items[(i + d + items.length) % items.length];
    next?.focus();
    next?.click();
  }
</script>

<!-- svelte-ignore a11y_no_noninteractive_element_interactions -->
<div class="shape-menu" role="dialog" aria-label="Shape and style" tabindex="-1" bind:this={panel} onkeydown={key} onpointerdown={(e) => e.stopPropagation()}>
  <p class="h">Shape</p>
  <div class="shapes" role="radiogroup" aria-label="Shape">
    {#each SHAPES as s (s.k)}
      <button type="button" role="radio" class="shape" aria-checked={kind === s.k} tabindex={kind === s.k ? 0 : -1} data-kind={s.k} onclick={() => kind !== s.k && onpick({ layout: s.k })}>
        <svg viewBox="0 0 40 28" width="56" height="39" aria-hidden="true">
          <path class="ln" d={s.d} />
          {#each s.boxes as b, i (i)}<rect class:main={i === 0} x={b[0]} y={b[1]} width={b[2]} height={b[3]} rx="1.6" />{/each}
        </svg>
        <span>{s.name}</span>
      </button>
    {/each}
  </div>
  <p class="h">Connectors</p>
  <div class="seg" role="radiogroup" aria-label="Connectors">
    {#each EDGES as [k, name, d] (k)}
      <button type="button" role="radio" aria-checked={edge === k} tabindex={edge === k ? 0 : -1} data-edge={k} onclick={() => edge !== k && onpick({ edge: k })}>
        <svg viewBox="0 0 18 16" width="18" height="16" aria-hidden="true"><path class="ln" {d} /></svg>{name}
      </button>
    {/each}
  </div>
  <p class="h">Topics</p>
  <div class="seg" role="radiogroup" aria-label="Topics">
    {#each STYLES as [k, name] (k)}
      <button type="button" role="radio" aria-checked={style === k} tabindex={style === k ? 0 : -1} data-style={k} onclick={() => style !== k && onpick({ style: k })}>
        <span class="chip {k}"></span>{name}
      </button>
    {/each}
  </div>
</div>

<style>
  .shape-menu {
    position: absolute;
    top: 66px;
    right: var(--space-6);
    z-index: 4;
    width: 300px;
    padding: 14px;
    border-radius: var(--radius-xl);
    background-color: var(--glass, var(--surface-raised));
    backdrop-filter: var(--glass-blur, blur(16px));
    box-shadow: var(--rim), var(--shadow-popover);
    transform-origin: top right;
    transition:
      opacity var(--motion-standard) var(--ease-out),
      scale var(--motion-emphasis) var(--ease-spring);
    @starting-style {
      opacity: 0;
      scale: 0.96;
    }
  }
  .h {
    margin: 10px 4px 8px;
    color: var(--text-tertiary);
    font-size: var(--text-xs);
    font-weight: 600;
    letter-spacing: 0.04em;
    text-transform: uppercase;
  }
  .h:first-child {
    margin-top: 0;
  }
  .shapes {
    display: grid;
    grid-template-columns: repeat(3, 1fr);
    gap: 6px;
  }
  .shape {
    display: grid;
    justify-items: center;
    gap: 4px;
    padding: 8px 4px 7px;
    border: 0;
    border-radius: var(--radius-lg);
    background: color-mix(in oklab, var(--text-primary) 4%, transparent);
    color: var(--text-secondary);
    font-size: var(--text-xs);
    cursor: pointer;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      box-shadow var(--motion-micro) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  .shape:hover {
    background: var(--surface-hover);
    color: var(--text-primary);
  }
  .shape:active {
    scale: 0.96;
  }
  .shape[aria-checked='true'] {
    background: color-mix(in oklab, var(--accent) 14%, transparent);
    box-shadow: inset 0 0 0 1.5px var(--accent);
    color: var(--text-primary);
  }
  .shape rect {
    fill: color-mix(in oklab, var(--text-primary) 18%, transparent);
  }
  .shape rect.main,
  .shape[aria-checked='true'] rect.main {
    fill: var(--accent);
  }
  .shape[aria-checked='true'] rect:not(.main) {
    fill: color-mix(in oklab, var(--accent) 45%, transparent);
  }
  .ln {
    fill: none;
    stroke: currentColor;
    stroke-width: 1.4;
    stroke-linecap: round;
    stroke-linejoin: round;
    opacity: 0.7;
  }
  .seg {
    display: grid;
    grid-template-columns: repeat(3, 1fr);
    gap: 2px;
    padding: 3px;
    border-radius: var(--radius-lg);
    background: color-mix(in oklab, var(--text-primary) 5%, transparent);
  }
  .seg button {
    display: inline-flex;
    align-items: center;
    justify-content: center;
    gap: 6px;
    height: 30px;
    padding: 0 8px;
    border: 0;
    border-radius: var(--radius-md);
    background: transparent;
    color: var(--text-secondary);
    font-size: var(--text-sm);
    white-space: nowrap;
    cursor: pointer;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      box-shadow var(--motion-micro) var(--ease-standard);
  }
  .seg button:hover {
    color: var(--text-primary);
  }
  .seg button[aria-checked='true'] {
    background: var(--surface);
    box-shadow: var(--rim), 0 1px 3px light-dark(rgb(19 18 26 / 0.12), rgb(0 0 0 / 0.4));
    color: var(--text-primary);
  }
  .chip {
    width: 14px;
    height: 9px;
    border-radius: 3px;
    background: color-mix(in oklab, var(--accent) 22%, transparent);
    box-shadow: inset 0 0 0 1.25px var(--accent);
  }
  .chip.pill {
    border-radius: 5px;
  }
  .chip.line {
    border-radius: 0;
    background: transparent;
    box-shadow: inset 0 -1.5px 0 var(--accent);
  }
  button:focus-visible {
    outline: 2px solid var(--focus-ring);
    outline-offset: 1px;
  }
</style>
