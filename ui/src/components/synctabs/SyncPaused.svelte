<script lang="ts">
  // "Sync is paused" (SYNC-011 follow-up): the OS keystore refused this device's sync keys (macOS: a Keychain
  // question was cancelled or denied after an update), so nothing syncs until they can be read again. Before this
  // card the only way back was Settings → Sync → "Try again", which nobody found. A lazy chunk that synctabs/host.ts
  // mounts above the footer while sync.status / sync.changed say keysLocked; it removes itself when they no longer do.
  import { call } from '../../lib/store.svelte';

  let { mac, ondismiss }: { mac: boolean; ondismiss: () => void } = $props();

  let busy = $state(false);
  let failed = $state(false);

  async function retry(): Promise<void> {
    busy = true;
    failed = false;
    try {
      // Reads the keys again (on the Mac this asks the Keychain: "Always Allow" keeps it from asking again).
      await call('sync.syncNow');
      // The read may finish a moment later (the Keychain question): ask again before saying it is still locked.
      await new Promise((r) => setTimeout(r, 1500));
      const r = (await call('sync.status')) as { keysLocked?: boolean } | null;
      failed = r?.keysLocked === true;
    } catch {
      failed = true;
    } finally {
      busy = false;
    }
  }
</script>

<div class="paused" role="status" aria-live="polite">
  <div class="top">
    <svg class="glyph" width="14" height="14" viewBox="0 0 24 24" aria-hidden="true">
      <rect x="5" y="10.5" width="14" height="9.5" rx="2" /><path d="M8.5 10.5V8a3.5 3.5 0 0 1 7 0v2.5" />
    </svg>
    <strong>Sync is paused</strong>
  </div>
  <p>
    {#if failed}
      Still locked. {mac ? 'When the Keychain asks, enter your Mac password and choose “Always Allow”.' : 'Try again, or sign in again in Settings → Sync.'}
    {:else}
      Veyra couldn’t read its sync keys{mac ? ' from the Keychain' : ''}. Nothing was deleted.
    {/if}
  </p>
  <div class="actions">
    <button type="button" class="btn primary" disabled={busy} onclick={retry}>{busy ? 'Trying…' : 'Try again'}</button>
    <button type="button" class="btn" onclick={ondismiss}>Later</button>
  </div>
</div>

<style>
  .paused {
    position: absolute;
    right: var(--space-2);
    bottom: 52px; /* Above the footer (44 px). */
    left: var(--space-2);
    z-index: 11;
    display: flex;
    flex-direction: column;
    gap: var(--space-2);
    padding: 10px var(--space-3) var(--space-2);
    border: var(--border-w) solid var(--border);
    border-radius: var(--radius-lg);
    background: var(--surface-raised);
    box-shadow: var(--rim), var(--shadow-popover);
    animation: rise var(--motion-emphasis) var(--ease-spring) both;
  }
  @keyframes rise {
    from {
      opacity: 0;
      transform: translateY(12px) scale(0.97);
    }
  }
  @media (prefers-reduced-motion: reduce) {
    .paused {
      animation: none;
    }
  }
  .top {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    color: var(--text-primary);
    font-size: var(--text-sm);
  }
  .top strong {
    font-weight: var(--weight-semibold);
  }
  .glyph {
    flex: none;
    fill: none;
    stroke: var(--warning, var(--accent));
    stroke-width: 1.8;
    stroke-linecap: round;
    stroke-linejoin: round;
  }
  p {
    margin: 0;
    color: var(--text-secondary);
    font-size: var(--text-xs);
    line-height: 1.45;
  }
  .actions {
    display: flex;
    align-items: center;
    gap: var(--space-1);
  }
  .btn {
    height: 28px;
    padding: 0 var(--space-3);
    border: var(--border-w) solid var(--border-strong);
    border-radius: var(--radius-md);
    background: var(--surface-raised);
    color: var(--text-primary);
    font-size: var(--text-sm);
    font-weight: var(--weight-medium);
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  .btn:hover {
    background: color-mix(in oklab, var(--surface-raised), var(--text-primary) 5%);
  }
  .btn:active {
    scale: 0.97;
  }
  .btn.primary {
    border-color: transparent;
    background: var(--accent);
    color: var(--accent-text);
  }
  .btn.primary:hover {
    background: var(--accent);
    filter: brightness(1.08);
  }
  .btn:disabled {
    opacity: 0.6;
  }
  .btn:focus-visible {
    outline: none;
    box-shadow: 0 0 0 var(--focus-w) var(--focus-ring);
  }
</style>
