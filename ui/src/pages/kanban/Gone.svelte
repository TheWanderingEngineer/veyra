<script lang="ts">
  // A workspace page whose document is missing (docs/bridge/workspace.md "Page rules"): never a blank page.
  import { workspace, type Kind } from '../../lib/workspace';
  import { openHere, reload } from '../../lib/docSession';

  let { kind, id, noun, error = '', restorable = false }: { kind: Kind; id: string; noun: string; error?: string; restorable?: boolean } = $props();
  let failed = $state('');

  /** "New board": a fresh document in this tab. */
  async function replaceWithNew() {
    const m = await workspace.create(kind);
    openHere(kind, m.id);
  }

  async function restoreAndReload() {
    await workspace.restore(id);
    reload();
  }

  async function run(fn: () => Promise<void>) {
    try {
      await fn();
    } catch (e) {
      failed = e instanceof Error ? e.message : String(e);
    }
  }
</script>

<div class="gone" role="alert">
  <svg width="40" height="40" viewBox="0 0 24 24" aria-hidden="true"><path d="M5 7h14M10 7V5h4v2M7 7l1 12h8l1-12" /></svg>
  <h1>{error ? `This ${noun} could not be opened` : restorable ? `This ${noun} was deleted` : `No ${noun} here`}</h1>
  {#if error || failed}<p>{failed || error}</p>{/if}
  <div class="row">
    {#if restorable && !error}<button type="button" class="button" onclick={() => run(restoreAndReload)}>Restore</button>{/if}
    <button type="button" class="button primary" onclick={() => run(replaceWithNew)}>New {noun}</button>
  </div>
</div>

<style>
  .gone {
    display: grid;
    place-items: center;
    align-content: center;
    gap: var(--space-3);
    min-height: 100vh;
    padding: var(--space-6);
    color: var(--text-secondary);
    text-align: center;
  }
  svg {
    padding: var(--space-3);
    border-radius: var(--radius-full);
    background: var(--surface-hover);
    fill: none;
    stroke: currentColor;
    stroke-width: 1.5;
    stroke-linecap: round;
    stroke-linejoin: round;
  }
  h1 {
    margin: 0;
    color: var(--text-primary);
    font-size: var(--text-2xl);
  }
  p {
    max-width: 44ch;
    margin: 0;
  }
  .row {
    display: flex;
    gap: var(--space-2);
    margin-top: var(--space-2);
  }
</style>
