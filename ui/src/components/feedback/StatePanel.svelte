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
    background: var(--skeleton);
  }
  .glyph {
    fill: none;
    stroke: currentColor;
    stroke-width: 1.6;
    stroke-linecap: round;
    stroke-linejoin: round;
  }
  .error .glyph {
    color: var(--warning);
  }
  .spinner {
    width: 20px;
    height: 20px;
    padding: 0;
    margin: 14px;
    border: 2px solid var(--border-strong);
    border-top-color: var(--accent);
    background: none;
    animation: spin 0.9s linear infinite;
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
    font-weight: var(--weight-semibold);
  }
  .text {
    margin-top: var(--space-1);
    font-size: var(--text-md);
  }
  .action {
    height: var(--control-h);
    padding: 0 var(--space-4);
    border: var(--border-w) solid var(--border-strong);
    border-radius: var(--radius-md);
    background: var(--surface);
    color: var(--text-primary);
    font: inherit;
    font-size: var(--text-md);
    cursor: pointer;
  }
  .action:hover {
    background: var(--surface-hover);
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
  }
  .compact .spinner {
    width: 12px;
    height: 12px;
    margin: 0 1px;
  }
  .compact .words {
    flex: 1;
    max-width: none;
  }
  .compact .title {
    color: inherit;
    font-weight: var(--weight-regular);
    font-size: var(--text-md);
  }
  .compact .text {
    margin: 0;
  }
  .compact .action {
    height: 28px;
    padding: 0 var(--space-3);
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
</style>
