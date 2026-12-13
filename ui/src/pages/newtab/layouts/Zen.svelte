<script lang="ts">
  // The Zen layout (NTP-008): the background and a quiet time, nothing else. Moving the mouse, a key or a focus
  // brings the search (and the shortcuts, if switched on) and the Customize button in; 2.5 s of stillness fades them
  // out again (never while the keyboard focus or the pointer is on them). Reduced motion: they appear and go without
  // the fade.
  import { onMount } from 'svelte';
  import type { LayoutProps } from './types';

  let { config, clock, search, tiles, intro }: LayoutProps = $props();

  let awake = $state(false);
  let wake: HTMLDivElement | undefined = $state();
  const IDLE_MS = 2500;

  onMount(() => {
    const page = document.querySelector('.page');
    let timer = 0;
    const sleep = () => {
      // Keep everything while the user is in it: typing a search, a tile's menu, the Customize panel.
      const active = document.activeElement;
      if ((active && active !== document.body && wake?.contains(active)) || wake?.matches(':hover') || document.querySelector('dialog[open]')) {
        timer = window.setTimeout(sleep, IDLE_MS);
        return;
      }
      awake = false;
    };
    const stir = () => {
      awake = true;
      clearTimeout(timer);
      timer = window.setTimeout(sleep, IDLE_MS);
    };
    const events = ['pointermove', 'pointerdown', 'keydown', 'focusin', 'wheel', 'touchstart'] as const;
    for (const e of events) addEventListener(e, stir, { passive: true });
    return () => {
      clearTimeout(timer);
      for (const e of events) removeEventListener(e, stir);
      page?.removeAttribute('data-zen');
    };
  });
  // The Customize button (NewTab.svelte) rests with the rest.
  $effect(() => {
    document.querySelector('.page')?.setAttribute('data-zen', awake ? 'awake' : 'idle');
  });
</script>

<h1 class="sr-only">New Tab</h1>
{#if config.zen.time}
  <div class="zen-time">{@render clock('small', false)}</div>
{/if}
<div class="zen-wake" class:awake bind:this={wake}>
  {#if config.zen.search}{@render search()}{/if}
  {#if config.zen.shortcuts}{@render tiles()}{/if}
</div>
{@render intro()}

<style>
  :global(.page .stage.style-zen) {
    justify-content: center;
    gap: var(--space-5);
    padding-top: 0;
  }
  .zen-time {
    opacity: 0.92;
  }
  .zen-time :global(.time) {
    font-weight: 200;
  }
  .zen-time :global(.date) {
    margin-top: var(--space-2);
    color: var(--ink-2);
    font-size: var(--text-md);
    font-weight: var(--weight-regular);
    letter-spacing: 0.02em;
  }
  .zen-wake {
    display: grid;
    justify-items: center;
    gap: var(--space-6);
    width: min(616px, 100%);
    opacity: 0;
    translate: 0 8px;
    visibility: hidden;
    transition:
      opacity 0.6s var(--ease-out),
      translate 0.6s var(--ease-out),
      visibility 0s 0.6s;
  }
  .zen-wake.awake {
    opacity: 1;
    translate: 0;
    visibility: visible;
    transition:
      opacity 0.35s var(--ease-out),
      translate 0.35s var(--ease-out),
      visibility 0s;
  }
  .zen-wake :global(.search) {
    margin-top: 0;
  }
  .zen-wake :global(.search::before),
  .zen-wake :global(.search::after) {
    display: none;
  }
  :global(.page[data-zen='idle'] .customize) {
    opacity: 0;
    transition: opacity 0.6s var(--ease-out);
  }
  :global(.page[data-zen='awake'] .customize) {
    opacity: 1;
    transition: opacity 0.35s var(--ease-out);
  }
  @media (prefers-reduced-motion: reduce) {
    .zen-wake,
    .zen-wake.awake,
    :global(.page[data-zen] .customize) {
      translate: none;
      transition: none;
    }
  }
</style>
