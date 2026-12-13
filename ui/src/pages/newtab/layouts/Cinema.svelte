<script lang="ts">
  // The Cinema layout (NTP-008): the background front and centre (best with a live clip or a scene), with one small
  // glass bar at the bottom (or the top) for the time and the search. Either can be switched off; with both off the
  // page is the background alone.
  import type { LayoutProps } from './types';
  import { liveNow } from './now.svelte';

  let { config, search, intro }: LayoutProps = $props();

  const clock = liveNow();
  const time = $derived(
    new Intl.DateTimeFormat(undefined, { hour: 'numeric', minute: '2-digit', hourCycle: config.clock24h ? 'h23' : 'h12' }).format(
      clock.now,
    ),
  );
  const date = $derived(new Intl.DateTimeFormat(undefined, { weekday: 'short', month: 'short', day: 'numeric' }).format(clock.now));
</script>

<h1 class="sr-only">New Tab</h1>
{@render intro()}
{#if config.cinema.time || config.cinema.search}
  <div class="cine-bar at-{config.cinema.bar}">
    {#if config.cinema.time}
      <span class="cine-time"><time>{time}</time><span class="cine-date">{date}</span></span>
    {/if}
    {#if config.cinema.time && config.cinema.search}<span class="sep" aria-hidden="true"></span>{/if}
    {#if config.cinema.search}<div class="cine-search">{@render search()}</div>{/if}
  </div>
{/if}

<style>
  :global(.page .stage.style-cinema) {
    justify-content: center;
    padding-top: 0;
  }
  /* A frosted pill fixed over the picture; the search inside it loses its own box. */
  .cine-bar {
    position: fixed;
    z-index: 1;
    left: 50%;
    display: flex;
    align-items: center;
    gap: var(--space-3);
    max-width: calc(100vw - 220px);
    height: 52px;
    padding: 0 6px 0 var(--space-5);
    border-radius: var(--radius-full);
    background: color-mix(in oklab, var(--field-bg) 80%, transparent);
    box-shadow:
      inset 0 0 0 var(--border-w) var(--field-border),
      inset 0 1px 0 rgb(255 255 255 / 0.12),
      0 18px 50px -20px rgb(0 0 0 / 0.55);
    backdrop-filter: blur(24px) saturate(1.5);
    translate: -50% 0;
    animation: bar-in var(--motion-emphasis) var(--ease-out) both;
  }
  .at-bottom {
    bottom: 28px;
  }
  .at-top {
    top: 24px;
  }
  .cine-bar:not(:has(.cine-search)) {
    padding-inline-end: var(--space-5);
  }
  .cine-time {
    display: flex;
    align-items: baseline;
    gap: var(--space-2);
    white-space: nowrap;
    text-shadow: var(--ink-shadow, none);
  }
  time {
    font-size: var(--text-xl);
    font-weight: var(--weight-medium);
    font-variant-numeric: tabular-nums;
    letter-spacing: -0.02em;
  }
  .cine-date {
    color: var(--ink-2);
    font-size: var(--text-sm);
  }
  .sep {
    width: var(--border-w);
    height: 22px;
    background: var(--field-border);
  }
  .cine-search {
    width: min(380px, 40vw);
  }
  .cine-search :global(.search) {
    width: 100%;
    margin: 0;
  }
  .cine-search :global(.search::before),
  .cine-search :global(.search::after) {
    display: none;
  }
  .cine-search :global(input) {
    height: 40px;
    padding-left: 40px;
    border-color: transparent;
    border-radius: var(--radius-full);
    background: transparent;
    box-shadow: none;
    backdrop-filter: none;
    font-size: var(--text-md);
  }
  .cine-search :global(input:hover) {
    background: var(--tile-hover);
  }
  .cine-search :global(.lead) {
    left: 14px;
  }
  @keyframes bar-in {
    from {
      opacity: 0;
      translate: -50% 10px;
    }
  }
  @media (prefers-reduced-motion: reduce) {
    .cine-bar {
      animation: none;
    }
  }
</style>
