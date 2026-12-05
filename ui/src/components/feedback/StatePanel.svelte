<script lang="ts">
  // Designed empty, loading and error states (UI-009) for every list and panel of the internal pages: a glyph, a
  // title, one line of help and at most one action (Try again for failed bridge calls). `compact` is the one-row
  // form for settings cards and small panels. Loading stays invisible for its first 150 ms (CSS only), so a fast
  // answer never flashes "Loading…". Glyphs other than the default empty tray and error circle come from
  // ./glyphs.ts as `glyph={GLYPH.folder}`; each page imports only the ones it shows (page JS budgets).
  let {
    kind = 'empty',
    glyph,
    title,
    text = '',
    action,
    compact = false,
  }: {
    kind?: 'empty' | 'loading' | 'error';
    /** SVG path (24 px grid, stroked), see ./glyphs.ts. */
    glyph?: string;
    /** Default for loading: "Loading…". */
    title?: string;
    text?: string;
    action?: { label: string; run: () => unknown };
    compact?: boolean;
  } = $props();
</script>

<div class="state {kind}" class:compact role={kind === 'error' ? 'alert' : kind === 'loading' ? 'status' : undefined}>
  {#if kind === 'loading'}
    <span class="spinner" aria-hidden="true"></span>
  {:else}
    <svg class="glyph" width="24" height="24" viewBox="0 0 24 24" aria-hidden="true" focusable="false"><path
        d={glyph ?? (kind === 'error' ? 'M12 3.5a8.5 8.5 0 1 0 0 17a8.5 8.5 0 1 0 0-17zM12 8v5M12 16v.01' : 'M4 13l2.5-7h11L20 13v5a1 1 0 0 1-1 1H5a1 1 0 0 1-1-1zM4 13h4.5l1 2h5l1-2H20')}
      /></svg>
  {/if}
  <div class="words">
    <p class="title">{title ?? 'Loading…'}</p>
    {#if text}<p class="text">{text}</p>{/if}
  </div>
  {#if action}<button type="button" class="action" onclick={action.run}>{action.label}</button>{/if}
</div>

<style>
  /* A quiet glyph in a soft disc, the title in the display voice, one secondary line, at most one button in the
     kit's look (styles/kit.css .button). */
  .state {
    display: flex;
    flex-direction: column;
    align-items: center;
    gap: var(--space-3);
    padding: var(--space-6) var(--space-4) calc(var(--space-6) * 2);
    color: var(--text-secondary);
    text-align: center;
  }
  .glyph,
  .spinner {
    flex: none;
    box-sizing: content-box;
    width: 24px;
    height: 24px;
    padding: var(--space-3);
    border-radius: var(--radius-full);
    background: color-mix(in oklab, var(--text-primary) 5%, transparent);
    box-shadow: inset 0 0 0 var(--border-w) var(--border);
  }
  .glyph {
    fill: none;
    stroke: currentColor;
    stroke-width: 1.6;
    stroke-linecap: round;
    stroke-linejoin: round;
  }
  .error .glyph {
    background: color-mix(in oklab, var(--danger) 10%, transparent);
    box-shadow: none;
    color: var(--danger);
  }
  /* A ring with a tail, turning in twelve steps (PERF-006: the sidebar never runs a smooth endless animation; a
     stepped one draws only when the value changes). */
  .spinner {
    width: 20px;
    height: 20px;
    padding: 0;
    margin: 14px;
    border-radius: 50%;
    background: conic-gradient(from 0deg, transparent 10%, var(--accent));
    box-shadow: none;
    mask: radial-gradient(farthest-side, transparent calc(100% - 2.5px), #000 calc(100% - 2px));
    animation: spin 0.9s steps(12) infinite;
  }
  .loading {
    /* Hidden for the first 150 ms: fast loads show nothing at all. */
    animation: appear 1ms 150ms backwards;
  }
  .words {
    max-width: 44ch;
  }
  p {
    margin: 0;
  }
  .title {
    color: var(--text-primary);
    font-size: var(--text-xl);
    font-weight: var(--weight-semibold);
    font-feature-settings: var(--font-display-features);
    letter-spacing: -0.02em;
    line-height: 1.3;
  }
  .text {
    margin-top: var(--space-1);
    font-size: var(--text-md);
    line-height: 1.45;
  }
  .action {
    height: var(--control-h);
    padding: 0 14px;
    border: var(--border-w) solid var(--border-strong);
    border-radius: var(--radius-md);
    background: var(--surface-raised);
    box-shadow: var(--rim), 0 1px 2px light-dark(rgb(19 18 26 / 0.06), rgb(0 0 0 / 0.25));
    color: var(--text-primary);
    font: inherit;
    font-size: var(--text-md);
    font-weight: var(--weight-medium);
    cursor: pointer;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  .action:hover {
    background-color: color-mix(in oklab, var(--surface-raised), var(--text-primary) 5%);
    transition-duration: var(--motion-instant), var(--motion-standard);
  }
  .action:active {
    background-color: color-mix(in oklab, var(--surface-raised), var(--text-primary) 9%);
    scale: 0.97;
  }

  /* One row: settings cards, small panels. */
  .compact {
    flex-direction: row;
    gap: var(--space-2);
    padding: 0;
    text-align: left;
  }
  .compact .glyph {
    width: 16px;
    height: 16px;
    padding: 0;
    background: none;
    box-shadow: none;
  }
  .compact .spinner {
    width: 14px;
    height: 14px;
    margin: 0 1px;
    mask: radial-gradient(farthest-side, transparent calc(100% - 2px), #000 calc(100% - 1.5px));
  }
  .compact .words {
    flex: 1;
    max-width: none;
  }
  .compact .title {
    color: inherit;
    font-size: var(--text-md);
    font-weight: var(--weight-regular);
    font-feature-settings: normal;
    letter-spacing: 0;
  }
  .compact .text {
    margin: 0;
  }
  .compact .action {
    height: 28px;
    padding: 0 var(--space-3);
    font-size: var(--text-sm);
  }

  @keyframes spin {
    to {
      transform: rotate(1turn);
    }
  }
  @keyframes appear {
    from {
      visibility: hidden;
    }
  }
  @media (prefers-reduced-motion: reduce) {
    .spinner {
      animation-duration: 2.4s;
    }
  }
</style>