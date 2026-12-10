<script lang="ts">
  // A dashboard that cannot be shown (WRK-005): deleted (Restore, within 30 days), missing, or storage unreadable.
  // A lazy chunk: almost never needed.
  import WIcon from './WIcon.svelte';
  import './icons-more';
  import { workspace } from '../../lib/workspace';

  let { status, onrestore }: { status: 'missing' | 'restorable' | 'error'; onrestore: () => void } = $props();
</script>

<div class="gone card lg">
  <WIcon name="layout" size={28} />
  <h1>{status === 'restorable' ? 'This dashboard was deleted' : status === 'missing' ? 'This dashboard does not exist' : 'This dashboard could not be opened'}</h1>
  <p>
    {status === 'restorable'
      ? 'It stays in recently deleted for 30 days.'
      : status === 'missing'
        ? 'It may have been deleted more than 30 days ago.'
        : 'Its storage could not be read. Try again in a moment.'}
  </p>
  <div class="row">
    {#if status === 'restorable'}<button type="button" class="button primary" onclick={onrestore}>Restore</button>{/if}
    {#if status === 'error'}<button type="button" class="button" onclick={() => location.reload()}>Try again</button>{/if}
    <button type="button" class="button" onclick={() => void workspace.open('dashboard').catch(() => {})}>New dashboard</button>
  </div>
</div>

<style>
  .gone {
    display: grid;
    justify-items: center;
    gap: var(--space-2);
    max-width: 440px;
    margin: 12vh auto 0;
    padding: 32px;
    color: var(--text-secondary);
    text-align: center;
  }
  h1 {
    margin: 6px 0 0;
    color: var(--text-primary);
    font-size: var(--text-xl);
  }
  p {
    margin: 0;
  }
  .row {
    display: flex;
    gap: var(--space-2);
    margin-top: var(--space-3);
  }
</style>
