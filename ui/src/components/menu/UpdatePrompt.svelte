<script lang="ts">
  // Update status for the sidebar (UPD-001, UPD-006, UPD-008; docs/bridge/update.md): reads update.status once
  // and follows update.changed into lib/update.svelte.ts, which drives the main menu's dot and "Restart to
  // update" item. A staged update also gets the footer's "Update" pill, and a critical (security) one the one-line
  // prompt under the navigation row (UpdateReady.svelte, UpdatePill.svelte, CriticalUpdate.svelte).
  import { call, onFeatureEvent, ui } from '../../lib/store.svelte';
  import { applyUpdateStatus, update } from '../../lib/update.svelte';

  $effect(() => onFeatureEvent('update.changed', applyUpdateStatus));
  // Asked once the bridge is up (first snapshot). Builds without the update feature answer 404: nothing to show.
  $effect(() => {
    if (ui.connected) call('update.status').then(applyUpdateStatus, () => {});
  });
  // A lazy chunk (sidebar budget, PERF-013): only a staged update ever loads it.
  let Prompt = $state.raw<typeof import('./UpdateReady.svelte').default | null>(null);
  $effect(() => {
    if (update.ready && !Prompt) void import('./UpdateReady.svelte').then((m) => (Prompt = m.default));
  });
</script>

<div role="status">
  {#if update.ready && Prompt}<Prompt />{/if}
</div>
