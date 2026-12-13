<script lang="ts">
  // The Dashboard layout (NTP-008): the page's widgets as glass cards in a tidy 12-column grid. The clock (with date
  // and greeting) and the shortcuts across the top; today's focus, recently closed, the reading list, the usage meters
  // and the quote below, each where it is switched on in Customize › Widgets (and hidden while empty). The cards are
  // the widgets' own elements, styled here; the reading list and meters (Extras.svelte) join the grid when mounted.
  import type { LayoutProps } from './types';

  let { config, clock, search, tiles, focus, closed, quote, intro }: LayoutProps = $props();
</script>

<h1 class="sr-only">Dashboard</h1>
<section class="dash-card dash-hero" aria-label="Clock">
  {@render clock('small', config.dashboard.greeting)}
</section>
<section class="dash-card dash-main" aria-label="Search and shortcuts">
  <div class="dash-search">{@render search()}</div>
  {#if config.dashboard.shortcuts}{@render tiles()}{/if}
</section>
{#if config.widgets.focus}
  <section class="dash-card dash-focus">{@render focus()}</section>
{/if}
{@render closed()}
{@render quote()}
{@render intro()}

<style>
  /* The grid: 12 columns, 16 px gutters, centered in the window; cards are frosted panels in the page's ink (they read
     over any background in both themes). Narrow windows: one column. */
  :global(.page .stage.style-dashboard) {
    display: grid;
    grid-template-columns: repeat(12, minmax(0, 1fr));
    grid-auto-flow: row dense;
    align-content: center;
    align-items: stretch;
    gap: var(--space-4);
    width: min(1160px, 100%);
    margin: 0 auto;
    padding: 8vh var(--space-6) 96px;
  }
  :global(.page .stage.style-dashboard > :is(.dash-card, .recent, .quote, .nt-extra)) {
    width: auto;
    margin: 0;
    padding: var(--space-4) var(--space-5);
    border-radius: var(--radius-xl);
    background: var(--field-bg);
    box-shadow:
      inset 0 0 0 var(--border-w) var(--field-border),
      0 14px 40px -24px rgb(0 0 0 / 0.5);
    backdrop-filter: blur(22px) saturate(1.4);
    animation: dash-in var(--motion-emphasis) var(--ease-out) both;
  }
  :global(.page .stage.style-dashboard > .recent),
  :global(.page .stage.style-dashboard > .nt-extra) {
    grid-column: span 4;
  }
  :global(.page .stage.style-dashboard > .quote) {
    order: 1;
    grid-column: 1 / -1;
    align-self: end;
    padding-block: var(--space-3);
  }
  .dash-hero {
    display: grid;
    place-items: center;
    grid-column: span 4;
    min-height: 220px;
  }
  .dash-main {
    display: grid;
    align-content: center;
    justify-items: center;
    gap: var(--space-4);
    grid-column: span 8;
  }
  .dash-search {
    display: contents;
  }
  .dash-search :global(.search) {
    margin-top: 0;
  }
  .dash-search :global(.search::before),
  .dash-search :global(.search::after) {
    display: none;
  }
  .dash-focus {
    display: grid;
    place-items: center;
    grid-column: span 4;
  }
  .dash-hero :global(.date) {
    margin-top: var(--space-3);
    font-size: var(--text-lg);
  }
  @keyframes dash-in {
    from {
      opacity: 0;
      translate: 0 8px;
    }
  }
  @media (max-width: 900px) {
    :global(.page .stage.style-dashboard > *) {
      grid-column: 1 / -1 !important;
    }
  }
  @media (prefers-reduced-motion: reduce) {
    :global(.page .stage.style-dashboard > *) {
      animation: none !important;
    }
  }
</style>
