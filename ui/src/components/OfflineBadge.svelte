<script lang="ts">
  // Offline indicator (UI-042): shown while the OS reports no internet connection (network.status /
  // network.changed, docs/bridge/network.md). Lives in a fixed-height row, so it never shifts the layout.
  import { onMount } from 'svelte';
  import { call, onFeatureEvent } from '../lib/store.svelte';

  let offline = $state(false);

  const isOffline = (v: unknown) =>
    typeof v === 'object' && v !== null && (v as Record<string, unknown>).online === false;

  onMount(() => {
    const unsubscribe = onFeatureEvent('network.changed', (data) => (offline = isOffline(data)));
    // The bridge connects after the first render: retry until it answers (about 2 s at most).
    let attempts = 0;
    const load = (): void => {
      call('network.status').then(
        (reply) => (offline = isOffline(reply)),
        () => {
          if (++attempts < 20) setTimeout(load, 100);
        },
      );
    };
    load();
    return unsubscribe;
  });
</script>

<span class="slot" role="status">
  {#if offline}
    <span class="badge" title="Windows reports no internet connection">
      <svg width="12" height="12" viewBox="0 0 24 24" aria-hidden="true">
        <path d="M2 8.8a15 15 0 0 1 4.2-2.6M9.6 5.2A15 15 0 0 1 22 8.8M5 12.9a10 10 0 0 1 5.2-2.6M8.5 16.4a5 5 0 0 1 7 0M12 20h.01M3 3l18 18" />
      </svg>
      Offline
    </span>
  {/if}
</span>

<style>
  .slot {
    display: flex;
    flex: 1;
    justify-content: center;
    min-width: 0;
  }
  .badge {
    display: inline-flex;
    align-items: center;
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
    fill: none;
    stroke: currentColor;
    stroke-width: 2;
    stroke-linecap: round;
    stroke-linejoin: round;
  }
  @media (forced-colors: active) {
    .badge {
      border: 1px solid CanvasText;
    }
  }
</style>
