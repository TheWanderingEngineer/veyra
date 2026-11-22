<script lang="ts">
  // Update status for the sidebar (UPD-001, UPD-006, UPD-008; docs/bridge/update.md): reads update.status once
  // and follows update.changed into lib/update.svelte.ts, which drives the main menu's dot and "Restart to
  // update" item. A critical (security) update also gets this one-line prompt under the navigation row, more
  // prominent than the dot shown for a normal update (UPD-001; CriticalUpdate.svelte).
  import { call, onFeatureEvent, ui } from '../../lib/store.svelte';
  import { applyUpdateStatus, update } from '../../lib/update.svelte';

  $effect(() => onFeatureEvent('update.changed', applyUpdateStatus));
  // Asked once the bridge is up (first snapshot). Builds without the update feature answer 404: nothing to show.
  $effect(() => {
    if (ui.connected) call('update.status').then(applyUpdateStatus, () => {});
  });
  // The prompt itself is a lazy chunk (sidebar budget, PERF-013): only a security update ever shows it.
  let Prompt = $state.raw<typeof import('./CriticalUpdate.svelte').default | null>(null);
  $effect(() => {
    if (update.critical && !Prompt) void import('./CriticalUpdate.svelte').then((m) => (Prompt = m.default));
  });
</script>

<div role="status">
  {#if update.critical && Prompt}<Prompt />{/if}
</div>
