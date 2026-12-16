<script lang="ts">
  // The space switcher (WS-002) at the bottom of the tab list, a lazy chunk host.ts mounts once the window has two or
  // more spaces: one round button per space (its emoji or first letter, ringed in its colour; a dot under the shown
  // one), a click switches, a right click (or the menu key, Shift+F10) edits it (SpaceEditor.svelte, lazy). Left /
  // Right / Home / End move between the buttons (one tab stop). A tab dragged onto a button moves there
  // (lib/tabDrag.ts marks it with .drop). "+" adds a space.
  import { call } from '../../lib/store.svelte';
  import { badgeOf, colorCss, MAX_SPACES, type SpaceInfo } from './model';
  import { newSpace, spaces } from './state.svelte';

  let { onedit }: { onedit: (id: string, anchor: HTMLElement) => void } = $props();

  let bar: HTMLElement | undefined = $state();
  /** The button that holds the tab stop (the shown space unless the keys moved it). */
  let focusId = $state('');
  $effect(() => void (focusId = spaces.active));

  const title = (s: SpaceInfo) => `${s.name} (${s.tabs === 1 ? '1 tab' : `${s.tabs} tabs`})`;
  const pick = (s: SpaceInfo) => {
    if (s.id !== spaces.active) void call('spaces.switch', { id: s.id }).catch(() => {});
  };

  function key(e: KeyboardEvent, s: SpaceInfo): void {
    const list = spaces.spaces;
    const at = list.findIndex((x) => x.id === s.id);
    const rtl = getComputedStyle(bar!).direction === 'rtl';
    let to = -1;
    if (e.key === 'ArrowRight' || e.key === 'ArrowDown') to = (at + (rtl && e.key === 'ArrowRight' ? -1 : 1) + list.length) % list.length;
    else if (e.key === 'ArrowLeft' || e.key === 'ArrowUp') to = (at + (rtl && e.key === 'ArrowLeft' ? 1 : -1) + list.length) % list.length;
    else if (e.key === 'Home') to = 0;
    else if (e.key === 'End') to = list.length - 1;
    else if (e.key === 'ContextMenu' || (e.key === 'F10' && e.shiftKey)) {
      e.preventDefault();
      onedit(s.id, e.currentTarget as HTMLElement);
      return;
    }
    if (to < 0) return;
    e.preventDefault();
    focusId = list[to]!.id;
    bar?.querySelector<HTMLElement>(`[data-space-id="${focusId}"]`)?.focus();
  }
</script>

<div class="spaces" role="toolbar" aria-label="Spaces" aria-orientation="horizontal" bind:this={bar}>
  {#each spaces.spaces as s (s.id)}
    {@const on = s.id === spaces.active}
    <button
      class="space"
      class:on
      type="button"
      data-space-id={s.id}
      tabindex={s.id === focusId ? 0 : -1}
      aria-label={title(s)}
      aria-current={on ? 'true' : undefined}
      title={title(s)}
      style:--sc={colorCss(s.color)}
      onclick={() => pick(s)}
      oncontextmenu={(e) => {
        e.preventDefault();
        onedit(s.id, e.currentTarget);
      }}
      onkeydown={(e) => key(e, s)}
    >
      <span class="badge" dir="auto">{badgeOf(s)}</span>
    </button>
  {/each}
  {#if spaces.spaces.length < MAX_SPACES}
    <button class="space add" type="button" tabindex="-1" aria-label="New space" title="New space" onclick={() => newSpace({ show: true })}>
      <svg width="14" height="14" viewBox="0 0 24 24" aria-hidden="true"><path d="M12 5v14M5 12h14" /></svg>
    </button>
  {/if}
</div>

<style>
  .spaces {
    display: flex;
    flex-wrap: wrap;
    justify-content: center;
    align-items: center;
    gap: 2px;
    padding: var(--space-1) var(--space-2);
    border-top: 1px solid var(--border);
  }
  .space {
    position: relative;
    display: grid;
    place-items: center;
    width: 28px;
    height: 28px;
    padding: 0;
    border: 0;
    border-radius: var(--radius-full, 999px);
    background: transparent;
    color: var(--text-secondary);
    font: inherit;
    cursor: pointer;
    transition:
      background-color var(--motion-micro) var(--ease-out),
      transform var(--motion-standard) var(--ease-spring);
  }
  .space:hover {
    background: var(--surface-hover);
  }
  .space:active {
    transform: scale(0.92);
  }
  .space:focus-visible {
    outline: 2px solid var(--focus-ring, var(--accent));
    outline-offset: 1px;
  }
  .badge {
    display: grid;
    place-items: center;
    width: 20px;
    height: 20px;
    border-radius: inherit;
    font-size: 12px;
    font-weight: 600;
    line-height: 1;
    color: var(--sc);
    box-shadow: inset 0 0 0 1.5px color-mix(in oklab, var(--sc) 55%, transparent);
    overflow: hidden;
    unicode-bidi: isolate;
  }
  .on .badge {
    background: var(--sc);
    color: var(--group-on);
    box-shadow: none;
  }
  /* The shown space: a small dot under it as well (not colour alone). */
  .on::after {
    content: '';
    position: absolute;
    bottom: -1px;
    width: 4px;
    height: 4px;
    border-radius: 50%;
    background: var(--text-primary);
  }
  /* A tab dragged over the button (lib/tabDrag.ts). */
  .space:global(.drop) {
    background: color-mix(in oklab, var(--sc) 22%, transparent);
    transform: scale(1.15);
  }
  .add {
    color: var(--text-secondary);
  }
  .add svg {
    fill: none;
    stroke: currentColor;
    stroke-width: 2;
    stroke-linecap: round;
  }
  /* The icon rail (VT-002): one column. */
  :global(html[data-rail]) .spaces {
    flex-direction: column;
    flex-wrap: nowrap;
    padding-inline: 0;
  }
  @media (prefers-reduced-motion: reduce) {
    .space {
      transition: none;
    }
  }
  /* THM-008: the shown space's colour, very faint, rising from the bottom of the panel (host.ts puts this layer under
     everything; --tint is a --group-* token, so it follows the light / dark theme). */
  :global(.space-tint) {
    position: absolute;
    inset: 0;
    z-index: -1;
    pointer-events: none;
    background: linear-gradient(to top, color-mix(in oklab, var(--tint) 11%, transparent), transparent 55%);
  }
</style>
