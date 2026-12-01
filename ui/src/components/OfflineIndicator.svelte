<script lang="ts">
  // The "Offline" badge of the sidebar footer (UI-042, UI-009): a lazy chunk mounted by OfflineBadge.svelte. It takes
  // the form that fits its slot (offlineFit.ts), so it never overlaps the logo, the profile button or the actions:
  // re-checked whenever the slot's width changes (sidebar width, a footer button shown or hidden, the rail).
  import { onMount } from 'svelte';
  import { offlineFit } from './offlineFit';

  let pill: HTMLElement;

  onMount(() => {
    const slot = pill.parentElement;
    const footer = pill.closest<HTMLElement>('.footer');
    const logo = footer?.querySelector<SVGSVGElement>(':scope > svg') ?? null;
    if (!slot || !footer) return;
    let full = 0;
    let logoSpace = 0;
    const update = () => {
      // The rail shows the icon pill whatever the fit (its slot is only as wide as its content); checked on leaving.
      if (document.documentElement.hasAttribute('data-rail')) return;
      const fit = pill.dataset.fit;
      // The full pill never shrinks (nowrap, min-width auto): its width is its natural width even when it spills.
      if (fit === 'full') full = pill.offsetWidth;
      if (fit !== 'bare' && logo) logoSpace = logo.getBoundingClientRect().width + (parseFloat(getComputedStyle(footer).columnGap) || 0);
      pill.dataset.fit = offlineFit(slot.clientWidth - (fit === 'bare' ? logoSpace : 0), full);
    };
    const observer = new ResizeObserver(update);
    observer.observe(slot);
    return () => observer.disconnect();
  });
</script>

<span bind:this={pill} class="offline" data-fit="full" title="Offline: your computer reports no internet connection">
  <svg width="12" height="12" viewBox="0 0 24 24" aria-hidden="true">
    <path d="M2 8.8a15 15 0 0 1 4.2-2.6M9.6 5.2A15 15 0 0 1 22 8.8M5 12.9a10 10 0 0 1 5.2-2.6M8.5 16.4a5 5 0 0 1 7 0M12 20h.01M3 3l18 18" />
  </svg>
  <span class="word">Offline</span>
</span>

<style>
  .offline {
    display: inline-flex;
    flex: none;
    align-items: center;
    justify-content: center;
    gap: 4px;
    height: 20px;
    padding: 0 var(--space-2);
    border-radius: var(--radius-full);
    background: color-mix(in oklab, var(--warning) 14%, transparent);
    color: var(--warning);
    font-size: var(--text-xs);
    font-weight: var(--weight-semibold);
    white-space: nowrap;
  }
  svg {
    flex: none;
    fill: none;
    stroke: currentColor;
    stroke-width: 2;
    stroke-linecap: round;
    stroke-linejoin: round;
  }
  /* The icon pill (offlineFit.ts; always in the rail): a 20 px circle, the word for screen readers only. */
  .offline:not([data-fit='full']),
  :global(:root[data-rail]) .offline {
    width: 20px;
    padding: 0;
    gap: 0;
  }
  .offline:not([data-fit='full']) .word,
  :global(:root[data-rail]) .offline .word {
    position: absolute;
    width: 1px;
    height: 1px;
    overflow: hidden;
    clip-path: inset(50%);
  }
  /* While the pill shows, the lockup is the Fold mark alone; at the narrowest widths it gives way to the pill. */
  :global(.footer:has(.offline) > svg) {
    width: 22px;
  }
  :global(.footer:has(.offline[data-fit='bare']) > svg) {
    display: none;
  }
  @media (forced-colors: active) {
    .offline {
      border: 1px solid CanvasText;
    }
  }
</style>
