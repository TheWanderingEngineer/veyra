<script lang="ts">
  // Tab hover card (TAB-008), part of the lazy tabs pack chunk (lib/tabsPlus.svelte.ts mounts it once and moves it):
  // a small sheet next to the tab the pointer rests on (or that has the keyboard focus) with a picture of the page,
  // its full title, where it comes from and its state (asleep, playing sound, muted, loading, pinned, its group).
  // The sidebar cannot draw over the page, so the card stays inside the sidebar: under the row, or above it near the
  // bottom; it never covers the row itself and never takes the pointer (pointer-events: none), so the rows under it
  // stay usable. The picture is the tab's last capture (a sleeping tab keeps it); without one, a tile with the site's
  // icon; where pictures are off or not available (macOS before 14.4), the card is just the text. Fades and slides in a little;
  // reduced motion: a plain fade.
  import { fade } from 'svelte/transition';
  import Favicon from './Favicon.svelte';
  import { MOTION, glide } from '../lib/motion';
  import { ui } from '../lib/store.svelte';
  import { colorName } from '../lib/groupColor';
  import { hostOf } from '../lib/url';
  import type { HoverCardState } from '../lib/tabsPlus.svelte';
  import { ghostLine } from './ghostModel';

  let { card }: { card: HoverCardState } = $props();

  const tab = $derived(card.id === null ? null : (ui.tabs.find((t) => t.id === card.id) ?? null));
  const group = $derived(tab?.group ? ui.groups.find((g) => g.id === tab.group) : undefined);

  function origin(url: string): string {
    const host = hostOf(url);
    if (host) return host.replace(/^www\./, '');
    if (/^file:/i.test(url)) return 'File on this device';
    if (/^veyra:\/\/newtab/i.test(url) || !url) return 'New tab page';
    if (/^(veyra|chrome):/i.test(url)) return 'Veyra';
    return url.split(':')[0] ?? '';
  }

  const states = $derived.by(() => {
    if (!tab) return [];
    const out: string[] = [];
    if (tab.id === ui.activeId) out.push('Current tab');
    if (tab.sleeping) out.push('Asleep');
    if (tab.loading) out.push('Loading');
    if (tab.muted) out.push('Muted');
    else if (tab.audible) out.push('Playing sound');
    if (tab.pinned) out.push('Pinned');
    if (group) out.push(group.title || `${colorName(group.color)} group`);
    // TAB-017: when a ghost tab closes if it stays unused.
    const ghost = ghostLine(tab.ghost, Date.now());
    if (ghost) out.push(ghost);
    return out;
  });

  let height = $state(0);
  // Under the row if it fits, else above it; the sidebar's own height decides (it is the viewport here).
  const below = $derived(card.bottom + 6 + height <= card.viewport - 8 || card.top - 6 - height < 8);
  const top = $derived(below ? card.bottom + 6 : card.top - 6 - height);

  const still = () => matchMedia('(prefers-reduced-motion: reduce)').matches;
  function rise(_node: Element) {
    const dy = below ? -6 : 6;
    return still()
      ? { duration: MOTION.micro, css: (t: number) => `opacity:${t}` }
      : {
          duration: MOTION.standard,
          easing: glide,
          css: (t: number) => `opacity:${t};transform:translateY(${((1 - t) * dy).toFixed(2)}px) scale(${(0.985 + 0.015 * t).toFixed(4)})`,
        };
  }
</script>

{#if tab}
  <div
    class="card"
    class:text-only={!card.thumbs}
    id="tab-hover-card"
    role="tooltip"
    style:top="{top}px"
    bind:offsetHeight={height}
    in:rise
    out:fade={{ duration: MOTION.micro }}
    data-thumb={card.thumb ? 'yes' : 'no'}
  >
    {#if card.thumbs}
      <div class="shot" class:dim={tab.sleeping}>
        {#if card.thumb}
          <img src={card.thumb} alt="" draggable="false" />
        {:else}
          <!-- No picture yet (a tab opened in the background, restored, never shown): the site's icon. -->
          <div class="tile"><Favicon {tab} /></div>
        {/if}
      </div>
    {/if}
    <div class="text">
      <!-- TAB-018: the full page title, also when the row shows a shorter one (a name the user gave wins). -->
      <p class="title">{(!tab.renamed && tab.pageTitle?.trim()) || tab.title.trim() || origin(tab.url) || 'New Tab'}</p>
      <p class="meta">
        {#if !card.thumbs}<Favicon {tab} />{/if}
        <span class="origin">{origin(tab.url)}</span>
      </p>
      {#if states.length}
        <p class="states">
          {#each states as s (s)}<span class="chip">{s}</span>{/each}
        </p>
      {/if}
    </div>
  </div>
{/if}

<style>
  .card {
    position: fixed;
    left: var(--space-2);
    right: var(--space-2);
    z-index: 30;
    max-width: 360px;
    overflow: hidden;
    border-radius: var(--radius-lg);
    background: var(--surface-raised);
    color: var(--text-primary);
    box-shadow: var(--rim), var(--shadow-popover);
    pointer-events: none;
    transform-origin: 50% 0;
  }
  .shot {
    aspect-ratio: 16 / 10;
    background: var(--surface-hover);
    border-bottom: var(--border-w) solid var(--border);
  }
  .shot img {
    display: block;
    width: 100%;
    height: 100%;
    object-fit: cover;
    object-position: top center;
  }
  .shot.dim img {
    filter: saturate(0.7);
    opacity: 0.85;
  }
  .tile {
    display: grid;
    place-items: center;
    height: 100%;
    background: radial-gradient(circle at 50% 45%, color-mix(in oklab, var(--accent) 12%, transparent), transparent 70%);
  }
  .tile :global(.favicon) {
    scale: 2.25;
  }
  .text {
    display: grid;
    gap: 3px;
    padding: var(--space-2) var(--space-3) 10px;
  }
  .title {
    display: -webkit-box;
    overflow: hidden;
    font-weight: var(--weight-medium);
    line-height: 1.3;
    overflow-wrap: anywhere;
    -webkit-box-orient: vertical;
    -webkit-line-clamp: 2;
    line-clamp: 2;
  }
  .meta {
    display: flex;
    align-items: center;
    gap: var(--space-1);
    min-width: 0;
    color: var(--text-secondary);
    font-size: var(--text-sm);
  }
  .meta :global(.favicon) {
    width: 16px;
    height: 16px;
  }
  .origin {
    overflow: hidden;
    white-space: nowrap;
    text-overflow: ellipsis;
  }
  .states {
    display: flex;
    flex-wrap: wrap;
    gap: 4px;
    margin-top: 2px;
  }
  .chip {
    padding: 1px 7px;
    border-radius: var(--radius-full);
    background: var(--surface-hover);
    color: var(--text-secondary);
    font-size: var(--text-xs);
    line-height: 1.5;
  }
  @media (forced-colors: active) {
    .card {
      border: 1px solid CanvasText;
    }
  }
</style>
