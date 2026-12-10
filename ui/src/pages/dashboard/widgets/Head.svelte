<script lang="ts">
  // A widget's header row: its name, optional controls (children), and on the other side a quiet status (updated 5 min
  // ago, offline, an error). The row ends --tools before the card's edge (Frame.svelte): that corner belongs to the
  // card's options button, so the button never covers the name or the status. Long names end in an ellipsis.
  import type { Snippet } from 'svelte';
  let { title, meta = '', tone = '', children }: { title: string; meta?: string; tone?: '' | 'warn' | 'off'; children?: Snippet } = $props();
</script>

<div class="head">
  <h2 dir="auto" title={title}>{title}</h2>
  {#if children}{@render children()}{/if}
  {#if meta}<span class="meta {tone}" title={meta}>{meta}</span>{/if}
</div>

<style>
  .head {
    display: flex;
    flex: none;
    align-items: center;
    gap: var(--space-2);
    min-height: 28px;
    padding-block: 8px 0;
    padding-inline: 16px calc(8px + var(--tools, 8px));
  }
  h2 {
    flex: 1;
    min-width: 0;
    margin: 0;
    overflow: hidden;
    color: var(--text-secondary);
    font-size: var(--text-sm);
    font-weight: var(--weight-medium);
    letter-spacing: 0.01em;
    line-height: 18px;
    white-space: nowrap;
    text-overflow: ellipsis;
  }
  .meta {
    flex: 0 1 auto;
    max-width: 50%;
    overflow: hidden;
    color: var(--text-tertiary);
    font-size: var(--text-xs);
    font-variant-numeric: tabular-nums;
    line-height: 18px;
    white-space: nowrap;
    text-overflow: ellipsis;
  }
  .meta.warn {
    color: var(--warning);
  }
</style>
