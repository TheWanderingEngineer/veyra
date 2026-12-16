<script lang="ts">
  // Toast region (UI-031), bottom right on every internal page and in the sidebar. Queue and timers: lib/toast.ts.
  // Never moves focus: a toast is reached with Tab like any other control (it is last in the document), Escape on
  // it dismisses it and focus goes back to where it came from. The text is announced through one polite live
  // region. Mounted by the first toast (lazy chunk, components/feedback/mountToaster.ts); that first text is set a
  // moment after the empty region exists, since a region created together with its text is often not read.
  import { onMount } from 'svelte';
  import { flip } from 'svelte/animate';
  import type { TransitionConfig } from 'svelte/transition';
  import { toasts, type Toast } from '../../lib/toast';

  // A toast springs in from the bottom edge and fades out quickly; the others glide to their new places. Reduced
  // motion: a short fade, nothing moves. The springs and durations are lib/motion.ts's (copied: this chunk is also
  // the internal pages', which do not load that module).
  const MOTION = { micro: 110, standard: 200, emphasis: 280 };
  const glide = (t: number) => 1 - Math.exp(-9.24 * t) * (1 + 9.24 * t);
  const spring = (t: number) => 1 - Math.exp(-7.27 * t) * (Math.cos(7.01 * t) + 1.037 * Math.sin(7.01 * t));
  const still = () => matchMedia('(prefers-reduced-motion: reduce)').matches;
  const arrive = (_node: Element): TransitionConfig =>
    still()
      ? { duration: MOTION.micro, css: (t) => `opacity:${t}` }
      : {
          duration: MOTION.emphasis,
          easing: spring,
          css: (t) => `opacity:${Math.min(1, t * 2)};transform:translateY(${((1 - t) * 14).toFixed(2)}px) scale(${(0.96 + 0.04 * t).toFixed(4)})`,
        };
  const leave = (_node: Element): TransitionConfig => ({
    duration: MOTION.micro,
    css: (t) => (still() ? `opacity:${t}` : `opacity:${t};transform:scale(${(0.97 + 0.03 * t).toFixed(4)})`),
  });
  /** raised: sits higher, above a control fixed in the bottom right corner (the new tab page's Customize). */
  let { raised = false }: { raised?: boolean } = $props();

  let items: readonly Toast[] = $state.raw([]);
  let spoken = $state('');
  let lastId = 0;
  let live = false;
  let region: HTMLElement | undefined = $state();
  /** Where keyboard focus was before it entered a toast. */
  let returnTo: HTMLElement | null = null;

  function announce(list: readonly Toast[]): void {
    const newest = list[list.length - 1];
    if (!live) return;
    if (newest && newest.id > lastId) {
      lastId = newest.id;
      // The same text again (a replaced toast) must still change the region to be read.
      spoken = newest.text === spoken ? `${newest.text} ` : newest.text;
    } else if (!list.some((t) => t.id === lastId)) {
      spoken = '';
    }
  }

  onMount(() => {
    // A page opened in a background tab: its toasts wait until it is shown.
    if (document.hidden) toasts.hold('hidden');
    const timer = setTimeout(() => {
      live = true;
      announce(toasts.list);
    }, 100);
    const off = toasts.subscribe((list) => {
      announce(list);
      items = list;
      // A toast removed under the pointer or with focus inside sends no leave event.
      if (!list.length) {
        toasts.release('hover');
        toasts.release('focus');
      }
    });
    return () => {
      clearTimeout(timer);
      off();
    };
  });

  function restoreFocus(): void {
    if (region?.contains(document.activeElement) && returnTo?.isConnected) returnTo.focus({ preventScroll: true });
  }

  function close(t: Toast, run = false): void {
    restoreFocus();
    if (run) toasts.act(t.id);
    else toasts.dismiss(t.id);
  }

  function onFocusIn(e: FocusEvent): void {
    const from = e.relatedTarget;
    if (from instanceof HTMLElement && !region?.contains(from)) returnTo = from;
    toasts.hold('focus');
  }

  function onFocusOut(e: FocusEvent): void {
    if (!region?.contains(e.relatedTarget as Node | null)) toasts.release('focus');
  }

  function onKeydown(e: KeyboardEvent): void {
    if (e.key !== 'Escape') return;
    const el = (e.target as HTMLElement).closest<HTMLElement>('[data-toast]');
    const t = items.find((x) => String(x.id) === el?.dataset.toast);
    if (!t) return;
    e.preventDefault();
    e.stopPropagation();
    close(t);
  }
</script>

<svelte:document onvisibilitychange={() => (document.hidden ? toasts.hold('hidden') : toasts.release('hidden'))} />

<p class="sr-only" role="status" aria-live="polite" aria-atomic="true">{spoken}</p>
<!-- svelte-ignore a11y_no_noninteractive_element_interactions -->
<section
  class="toasts"
  class:raised
  aria-label="Notifications"
  bind:this={region}
  onpointerenter={() => toasts.hold('hover')}
  onpointerleave={() => toasts.release('hover')}
  onfocusin={onFocusIn}
  onfocusout={onFocusOut}
  onkeydown={onKeydown}
>
  {#each items as t (t.id)}
    <div
      class="toast"
      class:error={t.kind === 'error'}
      data-toast={t.id}
      in:arrive
      out:leave
      animate:flip={{ duration: still() ? 0 : MOTION.standard, easing: glide }}
    >
      {#if t.kind === 'error'}
        <svg class="icon" width="16" height="16" viewBox="0 0 24 24" aria-hidden="true"><path d="M12 3.5a8.5 8.5 0 1 0 0 17a8.5 8.5 0 1 0 0-17zM12 8v5M12 16v.01" /></svg>
      {:else}
        <svg class="icon" width="16" height="16" viewBox="0 0 24 24" aria-hidden="true"><path d="M12 3.5a8.5 8.5 0 1 0 0 17a8.5 8.5 0 1 0 0-17zM8.5 12.2l2.4 2.4 4.6-4.9" /></svg>
      {/if}
      <span class="text">{t.text}</span>
      {#if t.action}
        <button type="button" class="act" onclick={() => close(t, true)}>{t.action.label}</button>
      {/if}
      <button type="button" class="close" aria-label="Dismiss" title="Dismiss" onclick={() => close(t)}>
        <svg class="icon" width="14" height="14" viewBox="0 0 24 24" aria-hidden="true"><path d="M7 7l10 10M17 7L7 17" /></svg>
      </button>
    </div>
  {/each}
</section>

<style>
  .toasts {
    position: fixed;
    right: var(--space-3);
    bottom: var(--space-3);
    z-index: 1000;
    display: flex;
    flex-direction: column;
    align-items: flex-end;
    gap: var(--space-2);
    max-width: min(420px, calc(100vw - 2 * var(--space-3)));
    /* Only the toasts take clicks, not the empty corner. */
    pointer-events: none;
  }
  .raised {
    bottom: 56px;
  }
  /* In the sidebar: above its footer (44 px), so the footer's buttons stay reachable while a toast shows. */
  :global(body:has(> #app .footer)) .toasts {
    right: var(--space-2);
    /* Above the "Already open" notice (DupNotice.svelte) and the spaces switcher (spaces/host.ts) while they show. */
    bottom: calc(52px + var(--dup-notice-h, 0px) + var(--spaces-h, 0px));
    max-width: calc(100vw - 2 * var(--space-2));
  }
  /* A compact inverted sheet (ink on light, paper on dark) with the icon first; the error tone is its icon (a
     different shape, in the danger color), never color alone. */
  .toast {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    min-height: 36px;
    padding: 2px 2px 2px 10px;
    border-radius: var(--radius-lg);
    background: var(--text-primary);
    color: var(--bg);
    font: var(--text-md) / 1.35 var(--font-ui);
    box-shadow:
      inset 0 0.5px 0 light-dark(rgb(255 255 255 / 0.12), rgb(255 255 255 / 0.6)),
      var(--shadow-popover);
    pointer-events: auto;
  }
  .icon {
    flex: none;
    fill: none;
    stroke: currentColor;
    stroke-width: 2;
    stroke-linecap: round;
    stroke-linejoin: round;
  }
  .toast > .icon {
    /* The other theme's success / danger ink: they meet AA on the inverted sheet. */
    color: light-dark(#81c995, #18763a);
  }
  .error > .icon {
    color: light-dark(#ff8f85, #c4281c);
  }
  .text {
    flex: 1;
    min-width: 0;
    padding: 7px 2px;
    overflow-wrap: anywhere;
  }
  button {
    display: grid;
    flex: none;
    place-items: center;
    height: 30px;
    min-width: 30px;
    padding: 0;
    border: 0;
    border-radius: var(--radius-md);
    background: none;
    color: inherit;
    font: inherit;
    cursor: pointer;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      opacity var(--motion-micro) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  .act {
    padding: 0 10px;
    /* The other theme's accent: readable on the inverted sheet. */
    color: light-dark(#a49bff, #4b3fd1);
    font-weight: var(--weight-semibold);
  }
  .close {
    opacity: 0.6;
  }
  button:hover {
    background: color-mix(in oklab, currentColor 14%, transparent);
    opacity: 1;
    transition-duration: var(--motion-instant);
  }
  .close:hover {
    background: color-mix(in oklab, var(--bg) 14%, transparent);
  }
  button:active {
    scale: 0.94;
  }
  button:focus-visible {
    outline: var(--focus-w) solid currentColor;
    outline-offset: -2px;
  }
  .sr-only {
    position: absolute;
    width: 1px;
    height: 1px;
    overflow: hidden;
    clip-path: inset(50%);
    white-space: nowrap;
  }
  @media (forced-colors: active) {
    .toast {
      border: 1px solid CanvasText;
    }
  }
</style>