<script lang="ts">
  // The Customize panel's "Live" group (NTP-003): the browser's catalog of video loops as poster thumbnails with
  // their size and download state. A clip on this device is chosen at once; one that is not is downloaded first
  // (a progress ring on its thumbnail) and chosen when it is ready (also after the panel closed), unless something
  // else was picked meanwhile.
  // A failed download shows Retry. Hidden while the catalog is empty (no clips compiled into this build).
  import { onMount } from 'svelte';
  import type { LiveBackground } from '../config';
  import { formatBytes, isBusy, progressOf, type LiveItem } from './parse';
  import { downloadLive, live, loadLive, removeLive } from './store.svelte';

  let {
    background,
    inUse,
    isPrivate,
    pickFor,
  }: {
    background: string;
    /** Every style's background (a clip in use is never offered for removal). */
    inUse: string[];
    isPrivate: boolean;
    /** Makes the change that chooses |bg| for the current style (made now, applied now or once downloaded). */
    pickFor: (bg: LiveBackground) => () => void;
  } = $props();

  let error = $state('');

  onMount(() => void loadLive(true));

  // Picking something else while a clip downloads cancels its "choose it when ready".
  let shown: string | undefined;
  $effect(() => {
    if (shown !== undefined && background !== shown) live.pending = null;
    shown = background;
  });

  async function choose(item: LiveItem) {
    error = '';
    const bg: LiveBackground = `live:${item.id}`;
    if (item.video) {
      live.pending = null;
      pickFor(bg)();
      return;
    }
    if (isPrivate || !live.available) return;
    live.pending = { id: item.id, pick: pickFor(bg) };
    try {
      await downloadLive(item.id);
    } catch {
      live.pending = null;
      error = 'Could not start the download.';
    }
  }

  const unused = $derived(live.items.filter((x) => x.video && !inUse.includes(`live:${x.id}`)));
  let removing = $state(false);
  async function removeUnused() {
    removing = true;
    error = '';
    try {
      for (const item of unused) await removeLive(item.id);
    } catch {
      error = 'Could not remove the downloads.';
    } finally {
      removing = false;
    }
  }

  const R = 15;
  const C = 2 * Math.PI * R;
</script>

{#if live.items.length}
  <div class="title">
    <span>Live</span>
    {#if isPrivate}
      <span class="hint">Downloads are off in a private window</span>
    {:else if !live.available}
      <span class="hint">Needs the update server, not set up in this build</span>
    {/if}
  </div>
  <div class="grid" role="group" aria-label="Live backgrounds">
    {#each live.items as item (item.id)}
      {@const selected = background === `live:${item.id}`}
      {@const waiting = live.pending?.id === item.id}
      {@const busy = isBusy(item)}
      {@const off = !item.video && (isPrivate || !live.available)}
      <button
        type="button"
        class="thumb"
        class:selected
        class:waiting
        aria-pressed={selected}
        disabled={off}
        title={item.video ? item.name : `${item.name}: ${formatBytes(item.bytes)} download`}
        onclick={() => choose(item)}
      >
        <span class="pic" aria-hidden="true">
          {#if item.poster}<img src={item.poster} alt="" decoding="async" />{/if}
          {#if busy}
            <svg class="ring" viewBox="0 0 36 36" width="36" height="36">
              <circle cx="18" cy="18" r={R} class="track" />
              <circle
                cx="18"
                cy="18"
                r={R}
                class="bar"
                stroke-dasharray={C}
                stroke-dashoffset={C * (1 - (item.state === 'verifying' ? 1 : progressOf(item)))}
              />
            </svg>
          {:else if !item.video && !off}
            <svg class="get" viewBox="0 0 24 24" width="22" height="22">
              <path d={item.state === 'failed' ? 'M4 12a8 8 0 1 0 2.34-5.66L4 8.5M4 3.5v5h5' : 'M12 5v10M7.5 10.5L12 15l4.5-4.5M6 19h12'} />
            </svg>
          {/if}
          {#if selected}<span class="tick"><svg viewBox="0 0 24 24" width="14" height="14"><path d="M5 12.5l4.5 4.5L19 7.5" /></svg></span>{/if}
        </span>
        <span class="cap">{item.name}</span>
        <span class="size" class:failed={item.state === 'failed'}>
          {#if busy}
            {item.state === 'verifying' ? 'Checking…' : item.state === 'queued' ? 'Waiting…' : `${Math.round(progressOf(item) * 100)}%`}
          {:else if item.state === 'failed'}
            Failed · Retry
          {:else if item.video}
            Ready · {formatBytes(item.bytes)}
          {:else}
            {formatBytes(item.bytes)}
          {/if}
        </span>
      </button>
    {/each}
  </div>
  {#if error}<p class="error" role="alert">{error}</p>{/if}
  <p class="note">
    Video loops, downloaded once and kept on this device; they play only while the page is visible.
    {#if unused.length && !isPrivate}
      <button type="button" class="link" disabled={removing} onclick={removeUnused}>
        Remove unused downloads ({formatBytes(unused.reduce((n, x) => n + x.bytes, 0))})
      </button>
    {/if}
  </p>
{/if}

<style>
  /* Same language as the panel's other thumbnails (Customize.svelte): an even grid, a concentric accent ring on the
     chosen one; a dashed ring while a picked clip is still downloading. */
  .title {
    display: flex;
    align-items: baseline;
    justify-content: space-between;
    gap: var(--space-2);
    margin-top: var(--space-2);
    color: var(--text-secondary);
    font-size: var(--text-xs);
  }
  .hint,
  .note {
    margin: 0;
    color: var(--text-secondary);
    font-size: var(--text-xs);
  }
  .hint {
    text-align: right;
  }
  .grid {
    display: grid;
    grid-template-columns: repeat(3, 1fr);
    gap: var(--space-3) var(--space-2);
  }
  .thumb {
    display: grid;
    justify-items: center;
    gap: 2px;
    min-width: 0;
    padding: 0;
    border: 0;
    background: none;
    color: inherit;
    font: inherit;
    cursor: pointer;
  }
  .thumb:disabled {
    cursor: default;
  }
  .pic {
    position: relative;
    display: grid;
    place-items: center;
    width: 100%;
    margin-bottom: 4px;
    aspect-ratio: 16 / 10;
    overflow: hidden;
    border-radius: var(--radius-lg);
    background: #15141c;
    outline: 2px solid transparent;
    outline-offset: 2px;
    transition:
      outline-color var(--motion-micro) var(--ease-standard),
      translate var(--motion-standard) var(--ease-spring),
      scale var(--motion-standard) var(--ease-spring);
  }
  .pic::after {
    content: '';
    position: absolute;
    inset: 0;
    border-radius: inherit;
    box-shadow: inset 0 0 0 var(--border-w) light-dark(rgb(19 18 26 / 0.1), rgb(255 255 255 / 0.08));
    pointer-events: none;
  }
  .thumb:hover:not(:disabled) .pic {
    translate: 0 -1px;
  }
  .thumb:active:not(:disabled) .pic {
    scale: 0.97;
  }
  .selected .pic {
    outline-color: var(--accent);
  }
  .waiting .pic {
    outline: 2px dashed var(--accent);
  }
  .thumb:focus-visible {
    outline: none;
  }
  .thumb:focus-visible .pic {
    outline-color: var(--focus-ring);
    box-shadow: 0 0 0 6px color-mix(in oklab, var(--focus-ring) 24%, transparent);
  }
  .thumb:disabled .pic {
    opacity: 0.55;
  }
  img {
    position: absolute;
    inset: 0;
    width: 100%;
    height: 100%;
    object-fit: cover;
  }
  svg {
    position: relative;
    fill: none;
    stroke-linecap: round;
    stroke-linejoin: round;
  }
  .get {
    padding: 6px;
    border-radius: var(--radius-full);
    background: rgb(0 0 0 / 0.45);
    box-sizing: content-box;
    stroke: #fff;
    stroke-width: 1.75;
  }
  .ring {
    rotate: -90deg;
  }
  .ring circle {
    stroke-width: 3;
  }
  .ring .track {
    stroke: rgb(255 255 255 / 0.3);
  }
  .ring .bar {
    stroke: #fff;
    transition: stroke-dashoffset var(--motion-standard) var(--ease-standard);
  }
  .tick {
    position: absolute;
    z-index: 1;
    top: 5px;
    right: 5px;
    display: grid;
    place-items: center;
    width: 18px;
    height: 18px;
    border-radius: var(--radius-full);
    background: var(--accent);
    box-shadow: 0 1px 3px rgb(0 0 0 / 0.3);
  }
  .tick svg {
    stroke: var(--accent-text);
    stroke-width: 2;
  }
  .cap,
  .size {
    max-width: 100%;
    overflow: hidden;
    color: var(--text-secondary);
    font-size: var(--text-xs);
    white-space: nowrap;
    text-overflow: ellipsis;
  }
  .selected .cap {
    color: var(--text-primary);
    font-weight: var(--weight-medium);
  }
  .size {
    color: var(--text-tertiary, var(--text-secondary));
    font-variant-numeric: tabular-nums;
  }
  .size.failed {
    color: var(--warning);
  }
  .error {
    margin: 0;
    color: var(--warning);
    font-size: var(--text-sm);
  }
  .link {
    display: inline;
    padding: 0;
    border: 0;
    background: none;
    color: var(--accent);
    font: inherit;
    cursor: pointer;
  }
  .link:disabled {
    opacity: 0.5;
    cursor: default;
  }
  @media (prefers-reduced-motion: reduce) {
    .ring .bar {
      transition: none;
    }
  }
</style>
