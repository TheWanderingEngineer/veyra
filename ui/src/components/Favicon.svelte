<script lang="ts">
  import { isImageDataUrl, tabMonogram } from '../lib/url';
  import type { Tab } from '../lib/types';

  // Only what an icon needs, so the extension buttons can use it too. A renamed tab's letter comes from its page
  // (pageTitle), not from its name (TAB-014).
  let { tab }: { tab: Pick<Tab, 'id' | 'title' | 'url' | 'loading' | 'favicon'> & Pick<Partial<Tab>, 'pageTitle'> } =
    $props();

  let brokenSrc: string | null = $state(null);
  const src = $derived(isImageDataUrl(tab.favicon) && tab.favicon !== brokenSrc ? tab.favicon : null);
  const mono = $derived(tabMonogram(tab)); // [letter, tint]
</script>

<span class="favicon" aria-hidden="true">
  {#if tab.loading}
    <span class="spinner"></span>
  {:else if src}
    <img {src} alt="" width="16" height="16" draggable="false" onerror={() => (brokenSrc = src)} />
  {:else}
    <span class="letter mono-{mono[1]}">{mono[0]}</span>
  {/if}
</span>

<style>
  .favicon {
    display: grid;
    place-items: center;
    flex: none;
    width: var(--icon-size);
    height: var(--icon-size);
  }
  img {
    width: 16px;
    height: 16px;
    border-radius: 3px;
  }
  .letter {
    display: grid;
    place-items: center;
    width: 16px;
    height: 16px;
    border-radius: var(--radius-sm);
    font-size: var(--text-2xs);
    font-weight: var(--weight-semibold);
    line-height: 1;
  }
  .mono-0 { background: var(--mono-0-bg); color: var(--mono-0-fg); }
  .mono-1 { background: var(--mono-1-bg); color: var(--mono-1-fg); }
  .mono-2 { background: var(--mono-2-bg); color: var(--mono-2-fg); }
  .mono-3 { background: var(--mono-3-bg); color: var(--mono-3-fg); }
  .mono-4 { background: var(--mono-4-bg); color: var(--mono-4-fg); }
  .mono-5 { background: var(--mono-5-bg); color: var(--mono-5-fg); }

  .spinner {
    width: 14px;
    height: 14px;
    border-radius: 50%;
    border: 2px solid color-mix(in oklab, var(--accent) 22%, transparent);
    border-top-color: var(--accent);
    /* Stepped (PERF-006, see ui/tests/sidebar-motion.test.mjs): a smooth infinite animation makes the sidebar draw
       a frame at every display refresh (120-144 Hz) for as long as a tab loads, which doubled the GPU process's CPU
       time next to a playing video (docs/PERF_REFERENCE.md, video playback). 12 steps: about 17 frames a second. */
    animation: spin 720ms steps(12) infinite;
  }
  @keyframes spin {
    to {
      transform: rotate(360deg);
    }
  }
  @media (prefers-reduced-motion: reduce) {
    .spinner {
      animation: pulse 1.6s steps(8) infinite;
      border-color: var(--accent);
    }
    @keyframes pulse {
      50% {
        opacity: 0.35;
      }
    }
  }
</style>
