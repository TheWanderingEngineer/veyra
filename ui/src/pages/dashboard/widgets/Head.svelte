<script lang="ts">
  // A widget's header row: its name, and on the other side a quiet status (updated 5 min ago, offline, an error).
  import type { Snippet } from 'svelte';
  let { title, meta = '', tone = '', children }: { title: string; meta?: string; tone?: '' | 'warn' | 'off'; children?: Snippet } = $props();
</script>

<header class="head">
  <h2 dir="auto">{title}</h2>
  {#if children}{@render children()}{/if}
  {#if meta}<span class="meta {tone}" title={meta}>{meta}</span>{/if}
</header>

<style>
  .head {
    display: flex;
    flex: none;
    align-items: baseline;
    gap: var(--space-2);
    min-height: 22px;
    padding: 12px 16px 0;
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
    white-space: nowrap;
    text-overflow: ellipsis;
  }
  .meta {
    flex: none;
    max-width: 55%;
    overflow: hidden;
    color: var(--text-tertiary);
    font-size: var(--text-xs);
    font-variant-numeric: tabular-nums;
    white-space: nowrap;
    text-overflow: ellipsis;
    /* The settings button takes this corner on hover. */
    transition: opacity var(--motion-micro) var(--ease-standard);
  }
  :global(.frame:hover) .meta,
  :global(.frame:focus-within) .meta {
    opacity: 0;
  }
  .meta.warn {
    color: var(--warning);
  }
</style>
