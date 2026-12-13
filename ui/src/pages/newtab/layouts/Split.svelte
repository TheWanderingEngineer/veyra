<script lang="ts">
  // The Split layout (NTP-008): the time, date and greeting on the left; search, today's focus, the shortcuts and
  // the widgets on the right, a hairline between. Mirrored in right-to-left languages; one column on narrow windows.
  import type { LayoutProps } from './types';

  let { config, clock, search, tiles, focus, closed, quote, intro }: LayoutProps = $props();
</script>

<section class="split-left" aria-label="Clock">
  {@render clock(config.clock.size, config.split.greeting)}
</section>
<section class="split-right" aria-label="Search and shortcuts">
  <h1 class="sr-only">New Tab</h1>
  {@render search()}
  {@render focus()}
  {@render intro()}
  {@render tiles()}
  {@render closed()}
</section>
{@render quote()}

<style>
  :global(.page .stage.style-split) {
    display: grid;
    grid-template-columns: minmax(0, 1fr) minmax(0, 1.15fr);
    align-content: center;
    align-items: center;
    gap: var(--space-4) 0;
    padding: 6vh var(--space-6) 88px;
  }
  .split-left {
    display: grid;
    justify-items: end;
    align-self: stretch;
    align-content: center;
    padding-inline-end: clamp(var(--space-6), 5vw, 88px);
    border-inline-end: var(--border-w) solid color-mix(in oklab, var(--ink) 18%, transparent);
  }
  .split-left :global(.clock) {
    justify-items: end;
    text-align: end;
  }
  .split-right {
    display: grid;
    justify-items: start;
    gap: var(--space-6);
    padding-inline-start: clamp(var(--space-6), 5vw, 88px);
  }
  .split-right :global(.search) {
    width: min(560px, 100%);
    margin-top: 0;
  }
  .split-right :global(.search::before),
  .split-right :global(.search::after) {
    display: none;
  }
  .split-right :global(.tiles) {
    justify-content: flex-start;
  }
  .split-right :global(.focus) {
    justify-items: start;
    text-align: start;
  }
  /* The reading list and meters (mounted by the page after this) go under the right column. */
  :global(.page .stage.style-split > .nt-extra) {
    grid-column: 2;
    width: min(560px, calc(100% - clamp(var(--space-6), 5vw, 88px)));
    margin-inline-start: clamp(var(--space-6), 5vw, 88px);
  }
  :global(.page .stage.style-split > .quote) {
    grid-column: 1 / -1;
    justify-self: center;
    margin: var(--space-6) 0 0;
  }
  @media (max-width: 860px) {
    :global(.page .stage.style-split) {
      grid-template-columns: minmax(0, 1fr);
    }
    .split-left {
      justify-items: center;
      padding: 0 0 var(--space-6);
      border-inline-end: 0;
      border-bottom: var(--border-w) solid color-mix(in oklab, var(--ink) 18%, transparent);
    }
    .split-left :global(.clock) {
      justify-items: center;
      text-align: center;
    }
    .split-right {
      justify-items: center;
      padding: 0;
    }
    :global(.page .stage.style-split > .nt-extra) {
      grid-column: 1;
      margin-inline-start: 0;
      justify-self: center;
    }
  }
</style>
