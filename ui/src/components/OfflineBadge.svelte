<script lang="ts">
  // Offline indicator (UI-042): shown while the OS reports no internet connection (network.status /
  // network.changed, docs/bridge/network.md). Lives in a fixed-height row, so it never shifts the layout.
  import { onMount } from 'svelte';
  import { call, onFeatureEvent } from '../lib/store.svelte';

  let offline = $state(false);
  // The badge is a lazy chunk (sidebar budget, PERF-013): loaded the first time the OS reports no connection.
  let Badge = $state.raw<typeof import('./OfflineIndicator.svelte').default | null>(null);
  $effect(() => {
    if (offline && !Badge) void import('./OfflineIndicator.svelte').then((m) => (Badge = m.default));
  });

  // Only an explicit {online: false} (any other reply or shape: online). Kept short: the sidebar bundle is at its budget.
  const isOffline = (v: unknown) => (v as { online?: unknown } | null)?.online === false;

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
  {#if offline && Badge}<Badge />{/if}
</span>

<style>
  .slot {
    display: flex;
    flex: 1;
    justify-content: center;
    min-width: 0;
  }
</style>
