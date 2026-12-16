<script lang="ts">
  // "Already open" notice (TAB-012), part of the lazy tabs pack chunk (lib/tabsPlus.svelte.ts mounts it on the first
  // "tabs.duplicate" event): the page just opened is already open in another tab. Quiet and non-blocking, like the
  // toasts (UI-031) it sits with: it never takes the focus, is announced politely, goes away by itself (the timer
  // stops while the pointer or the focus is on it), Esc dismisses it. Switch shows the other tab (and closes this one
  // if it was opened for the page, else goes back: tabs.switchToDuplicate); Keep both just dismisses it.
  import { onMount } from 'svelte';
  import { MOTION, glide } from '../lib/motion';
  import { send } from '../lib/store.svelte';
  import type { DuplicateNotice } from '../lib/tabsPlus.svelte';

  let { notice, onDone }: { notice: DuplicateNotice; onDone: () => void } = $props();

  const SHOW_MS = 9000;
  let timer: ReturnType<typeof setTimeout> | undefined;
  let held = 0;
  const arm = () => {
    clearTimeout(timer);
    if (!held) timer = setTimeout(onDone, SHOW_MS);
  };
  const hold = (on: boolean) => {
    held = Math.max(0, held + (on ? 1 : -1));
    if (held) clearTimeout(timer);
    else arm();
  };
  $effect(() => {
    void notice.seq; // A new notice restarts the timer.
    arm();
  });
  onMount(() => () => clearTimeout(timer));

  // The toasts (feedback/Toaster.svelte) stack above this notice instead of covering it: they read its height.
  let height = $state(0);
  $effect(() => {
    const root = document.documentElement.style;
    root.setProperty('--dup-notice-h', height ? `${height + 8}px` : '0px');
    return () => root.removeProperty('--dup-notice-h');
  });

  function switchTo() {
    void send('tabs.switchToDuplicate', { id: notice.id, other: notice.other });
    onDone();
  }

  const still = () => matchMedia('(prefers-reduced-motion: reduce)').matches;
  const arrive = (_node: Element) =>
    still()
      ? { duration: MOTION.micro, css: (t: number) => `opacity:${t}` }
      : { duration: MOTION.emphasis, easing: glide, css: (t: number) => `opacity:${t};transform:translateY(${((1 - t) * 10).toFixed(2)}px)` };
  const leave = (_node: Element) => ({ duration: MOTION.micro, css: (t: number) => `opacity:${t}` });
</script>

<!-- svelte-ignore a11y_no_noninteractive_element_interactions -->
<section
  class="dup"
  role="status"
  aria-live="polite"
  aria-label="Already open"
  data-dup={notice.id}
  bind:offsetHeight={height}
  in:arrive
  out:leave
  onpointerenter={() => hold(true)}
  onpointerleave={() => hold(false)}
  onfocusin={() => hold(true)}
  onfocusout={() => hold(false)}
  onkeydown={(e) => {
    if (e.key === 'Escape') {
      e.preventDefault();
      e.stopPropagation();
      onDone();
    }
  }}
>
  <svg class="icon" width="16" height="16" viewBox="0 0 24 24" aria-hidden="true">
    <rect x="4" y="7" width="12" height="13" rx="2.5" /><path d="M8 4h9.5A2.5 2.5 0 0 1 20 6.5V16" />
  </svg>
  <p class="text">
    Already open in {notice.otherWindow ? 'another window' : 'another tab'}{#if notice.title}<span class="title">{notice.title}</span>{/if}
  </p>
  <div class="actions">
    <button type="button" class="act" onclick={switchTo}>Switch to it</button>
    <button type="button" class="act quiet" onclick={onDone}>Keep both</button>
  </div>
</section>

<style>
  /* The toasts' compact inverted sheet (components/feedback/Toaster.svelte), above the sidebar's footer. */
  .dup {
    position: fixed;
    inset-inline: var(--space-2);
    bottom: calc(52px + var(--spaces-h, 0px)); /* Above the spaces switcher (spaces/host.ts) too. */
    z-index: 999;
    display: grid;
    grid-template-columns: auto 1fr;
    align-items: start;
    gap: 2px var(--space-2);
    padding: 8px 6px 6px 10px;
    border-radius: var(--radius-lg);
    background: var(--text-primary);
    color: var(--bg);
    font: var(--text-md) / 1.35 var(--font-ui);
    box-shadow:
      inset 0 0.5px 0 light-dark(rgb(255 255 255 / 0.12), rgb(255 255 255 / 0.6)),
      var(--shadow-popover);
  }
  .icon {
    margin-top: 2px;
    fill: none;
    stroke: currentColor;
    stroke-width: 2;
    stroke-linecap: round;
    stroke-linejoin: round;
    color: light-dark(#a49bff, #4b3fd1);
  }
  .text {
    min-width: 0;
    overflow-wrap: anywhere;
  }
  .title {
    display: block;
    overflow: hidden;
    opacity: 0.72;
    font-size: var(--text-sm);
    white-space: nowrap;
    text-overflow: ellipsis;
  }
  .actions {
    display: flex;
    grid-column: 1 / -1;
    justify-content: flex-end;
    gap: 2px;
  }
  button {
    height: 30px;
    padding: 0 10px;
    border: 0;
    border-radius: var(--radius-md);
    background: none;
    color: light-dark(#a49bff, #4b3fd1);
    font: inherit;
    font-weight: var(--weight-semibold);
    cursor: pointer;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  .quiet {
    color: inherit;
    opacity: 0.8;
    font-weight: var(--weight-medium);
  }
  button:hover {
    background: color-mix(in oklab, currentColor 14%, transparent);
    opacity: 1;
  }
  button:active {
    scale: 0.94;
  }
  button:focus-visible {
    outline: var(--focus-w) solid currentColor;
    outline-offset: -2px;
  }
  @media (forced-colors: active) {
    .dup {
      border: 1px solid CanvasText;
    }
  }
</style>
