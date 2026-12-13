<script lang="ts">
  // The Customize panel's "Live backgrounds" row (NTP-003, NTP-006): the clip this style shows (its poster, name and
  // state) and "Open library", which opens the library (Library.svelte, its own chunk) over the page. Hidden while
  // the catalog is empty (no clips compiled into this build). Only the shown clip's poster is fetched here.
  import { onMount } from 'svelte';
  import type { LiveBackground } from '../config';
  import Heart from './Heart.svelte';
  import { formatBytes, formatSeconds, isBusy, progressOf } from './parse';
  import { findLive, live, loadLive, requestPosters } from './store.svelte';

  let {
    background,
    inUse,
    isPrivate,
    pickFor,
  }: {
    background: string;
    /** Every style's background. */
    inUse: string[];
    isPrivate: boolean;
    /** Makes the change that chooses |bg| for the current style (made now, applied now or once downloaded). */
    pickFor: (bg: LiveBackground) => () => void;
  } = $props();

  let Library = $state.raw<typeof import('./Library.svelte').default | null>(null);
  let open = $state(false);

  onMount(() => void loadLive());

  // Picking something else (here or in another style) while a clip downloads cancels its "choose it when ready".
  let shown: string | undefined;
  $effect(() => {
    if (shown !== undefined && background !== shown && live.pending && `live:${live.pending.id}` !== background) {
      live.pending = null;
    }
    shown = background;
  });

  const current = $derived(background.startsWith('live:') ? findLive(background.slice(5)) : null);
  // A clip picked in the library that is still downloading (shown here until it is applied).
  const pending = $derived(live.pending ? findLive(live.pending.id) : null);
  const item = $derived(pending ?? current);
  $effect(() => {
    if (item && !item.poster) requestPosters([item.id]);
  });
  const collection = $derived(item ? (live.collections.find((c) => c.id === item.collection)?.name ?? '') : '');

  async function openLibrary() {
    Library ??= (await import('./Library.svelte')).default;
    open = true;
  }

  function status(): string {
    if (!item) return '';
    if (isBusy(item)) {
      return item.state === 'verifying' ? 'Checking…' : item.state === 'queued' ? 'Waiting…' : `Downloading ${Math.round(progressOf(item) * 100)}%`;
    }
    if (item.state === 'failed') return 'Download failed';
    return `${collection ? `${collection} · ` : ''}${formatSeconds(item.seconds)}${item.video ? '' : ` · ${formatBytes(item.bytes)}`}`;
  }
</script>

{#if live.items.length}
  <p class="title">Live backgrounds</p>
  <div class="live">
    <span class="pic">
      {#if item?.poster}
        <img src={item.poster} alt="" decoding="async" aria-hidden="true" />
      {:else}
        <span class="stack" aria-hidden="true"><i></i><i></i><i></i></span>
      {/if}
      {#if item}<span class="fav-slot"><Heart id={item.id} name={item.name} size={12} /></span>{/if}
      {#if item && isBusy(item)}<span class="bar" style:inline-size="{Math.round(progressOf(item) * 100)}%"></span>{/if}
    </span>
    <span class="text">
      {#if item}
        <span class="name" dir="auto">{item.name}</span>
        <span class="state" class:warn={item.state === 'failed'}>{status()}</span>
      {:else}
        <span class="name">Video loops</span>
        <span class="state">{live.items.length} in {live.collections.length} moods · a still camera</span>
      {/if}
    </span>
    <button type="button" class="open" onclick={openLibrary} aria-haspopup="dialog">Open library</button>
  </div>
  {#if isPrivate}
    <p class="note">Downloads are off in a private window.</p>
  {/if}
{/if}

{#if open && Library}
  <Library {background} {inUse} {isPrivate} {pickFor} onClose={() => (open = false)} />
{/if}

<style>
  /* One quiet well like the panel's other groups: a 16:9 thumbnail, two lines of text, the button at the end. */
  /* As Customize's group titles. */
  .title {
    margin: var(--space-2) 0 0;
    color: var(--text-secondary);
    font-size: var(--text-xs);
  }
  .live {
    display: grid;
    grid-template-columns: 84px minmax(0, 1fr) auto;
    align-items: center;
    gap: var(--space-3);
    margin-top: var(--space-2);
    padding: var(--space-2) var(--space-3) var(--space-2) var(--space-2);
    border-radius: var(--radius-lg);
    background: light-dark(rgb(19 18 26 / 0.035), rgb(247 247 250 / 0.045));
  }
  .pic {
    position: relative;
    aspect-ratio: 16 / 9;
    overflow: hidden;
    border-radius: var(--radius-md);
    background: light-dark(#e6e5ee, #15141c);
  }
  /* The heart over the thumbnail: the clip shown here can be made a favorite without opening the library. */
  .fav-slot {
    position: absolute;
    z-index: 1;
    top: 3px;
    inset-inline-start: 3px;
  }
  .fav-slot :global(.heart) {
    width: 22px;
    height: 22px;
  }
  .pic::after {
    content: '';
    position: absolute;
    inset: 0;
    border-radius: inherit;
    box-shadow: inset 0 0 0 var(--border-w) light-dark(rgb(19 18 26 / 0.1), rgb(255 255 255 / 0.08));
  }
  img {
    position: absolute;
    inset: 0;
    width: 100%;
    height: 100%;
    object-fit: cover;
  }
  /* No clip in use: three offset frames hint at a collection. */
  .stack {
    position: absolute;
    inset: 0;
    display: grid;
    place-items: center;
  }
  .stack i {
    grid-area: 1 / 1;
    width: 46%;
    aspect-ratio: 16 / 9;
    border-radius: 3px;
    background: light-dark(rgb(19 18 26 / 0.12), rgb(247 247 250 / 0.14));
  }
  .stack i:nth-child(1) {
    translate: -9px -5px;
    opacity: 0.5;
  }
  .stack i:nth-child(2) {
    translate: 9px 5px;
    opacity: 0.75;
  }
  .stack i:nth-child(3) {
    background: var(--accent-soft);
    box-shadow: inset 0 0 0 1px color-mix(in oklab, var(--accent) 45%, transparent);
  }
  .bar {
    position: absolute;
    inset-inline-start: 0;
    bottom: 0;
    height: 3px;
    background: var(--accent);
    transition: inline-size var(--motion-standard) var(--ease-standard);
  }
  .text {
    display: grid;
    gap: 1px;
    min-width: 0;
  }
  .name,
  .state {
    overflow: hidden;
    white-space: nowrap;
    text-overflow: ellipsis;
  }
  .name {
    font-size: var(--text-md);
    font-weight: var(--weight-medium);
  }
  .state {
    color: var(--text-secondary);
    font-size: var(--text-xs);
    font-variant-numeric: tabular-nums;
  }
  .state.warn {
    color: var(--warning);
  }
  .open {
    height: 30px;
    padding: 0 var(--space-3);
    border: 0;
    border-radius: var(--radius-md);
    background: var(--accent);
    box-shadow: inset 0 0.5px 0 rgb(255 255 255 / 0.25);
    color: var(--accent-text);
    font: inherit;
    font-size: var(--text-sm);
    font-weight: var(--weight-medium);
    white-space: nowrap;
    cursor: pointer;
    transition:
      filter var(--motion-micro) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  .open:hover {
    filter: brightness(1.08);
  }
  .open:active {
    scale: 0.97;
  }
  .open:focus-visible {
    outline: var(--focus-w) solid var(--focus-ring);
    outline-offset: 2px;
  }
  .note {
    margin: 0;
    color: var(--text-secondary);
    font-size: var(--text-xs);
  }
  @media (prefers-reduced-motion: reduce) {
    .bar {
      transition: none;
    }
  }
</style>
