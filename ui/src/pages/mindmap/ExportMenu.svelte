<script lang="ts">
  // The export menu (lazy chunk): the map as a PNG or SVG image, saved through the normal download path.
  import { onMount } from 'svelte';
  import type * as M from './map';
  import type { Layout } from './layout';
  import { fileName, save, sceneFromPage, toPng, toSvg } from './export';

  let { map, lay, title, stage, onclose }: { map: M.MindMap; lay: Layout; title: string; stage: HTMLElement; onclose: () => void } = $props();
  let menu: HTMLElement;
  let error = $state('');

  onMount(() => {
    menu.querySelector<HTMLElement>('[role="menuitem"]')?.focus();
    const outside = (e: PointerEvent) => {
      if (!menu.contains(e.target as Node) && !(e.target as Element).closest('[aria-haspopup="menu"]')) onclose();
    };
    addEventListener('pointerdown', outside, true);
    return () => removeEventListener('pointerdown', outside, true);
  });

  async function run(kind: 'png' | 'svg') {
    try {
      const s = sceneFromPage(lay, (id) => !map.nodes[id]?.text, stage, map.style ?? 'rounded');
      const name = fileName(title, kind);
      if (kind === 'svg') save(new Blob([toSvg(s, title)], { type: 'image/svg+xml' }), name);
      else save(await toPng(s), name);
      onclose();
    } catch (e) {
      error = e instanceof Error ? e.message : String(e);
    }
  }

  function key(e: KeyboardEvent) {
    e.stopPropagation();
    const items = [...menu.querySelectorAll<HTMLElement>('[role="menuitem"]')];
    const i = items.indexOf(document.activeElement as HTMLElement);
    if (e.key === 'Escape') {
      e.preventDefault();
      onclose();
      document.querySelector<HTMLElement>('[aria-haspopup="menu"]')?.focus();
    } else if (e.key === 'ArrowDown' || e.key === 'ArrowUp') {
      e.preventDefault();
      items[(i + (e.key === 'ArrowDown' ? 1 : items.length - 1)) % items.length]?.focus();
    }
  }
</script>

<div class="menu" role="menu" aria-label="Export" tabindex="-1" bind:this={menu} onkeydown={key}>
  <button type="button" role="menuitem" data-export="png" onclick={() => run('png')}>PNG image</button>
  <button type="button" role="menuitem" data-export="svg" onclick={() => run('svg')}>SVG image</button>
  {#if error}<p role="alert">{error}</p>{/if}
</div>

<style>
  .menu {
    position: absolute;
    top: 64px;
    right: var(--space-6);
    z-index: 4;
    display: grid;
    min-width: 168px;
    padding: 4px;
    border-radius: var(--radius-lg);
    background-color: var(--glass, var(--surface-raised));
    backdrop-filter: var(--glass-blur, none);
    box-shadow: var(--rim), var(--shadow-popover);
    transform-origin: top right;
    transition:
      opacity var(--motion-micro) var(--ease-out),
      scale var(--motion-standard) var(--ease-spring);
    @starting-style {
      opacity: 0;
      scale: 0.94;
    }
  }
  button {
    height: 32px;
    padding: 0 var(--space-3);
    border: 0;
    border-radius: var(--radius-md);
    background: transparent;
    color: var(--text-primary);
    text-align: start;
    cursor: pointer;
  }
  button:hover,
  button:focus-visible {
    outline: none;
    background: var(--surface-hover);
  }
  p {
    max-width: 200px;
    margin: 4px var(--space-3);
    color: var(--danger, var(--text-secondary));
    font-size: var(--text-sm);
  }
</style>
