<script lang="ts">
  // The transfers tray (VAULT_SPEC §12.1), a lazy chunk shown while anything runs: "Uploading 3 of 7 · 1.2 GB left ·
  // 34 MB/s", expandable to the list (name, bar, speed or state, Cancel / Retry, "Show in folder" for finished
  // downloads); collapses to a pill; finished items leave after 10 s. Waiting states say why (network, metered,
  // server full) in words.
  import type { Transfer } from '../../lib/vault-types';
  import VIcon from '../../components/stash/VIcon.svelte';
  import { bytes } from '../../components/stash/format';
  import { ops as api } from './api2';
  import { transferErrorText, transfersSummary } from './model';
  import { fail, vault } from './store.svelte';

  let open = $state(false);
  let now = $state(Date.now());
  const seenDone = new Map<string, number>();

  $effect(() => {
    const t = setInterval(() => (now = Date.now()), 1000);
    return () => clearInterval(t);
  });

  /** Finished ones stay 10 s after this page saw them finish. */
  const list = $derived.by(() => {
    void now;
    return vault.transfers.filter((t) => {
      if (t.state !== 'done' && t.state !== 'cancelled') return true;
      if (!seenDone.has(t.id)) seenDone.set(t.id, Date.now());
      return Date.now() - seenDone.get(t.id)! < 10_000;
    });
  });
  const summary = $derived(transfersSummary(list));
  const active = $derived(list.filter((t) => t.state === 'running' || t.state === 'queued' || t.state === 'verifying'));
  const ratio = $derived.by(() => {
    const size = active.reduce((n, t) => n + t.size, 0);
    return size ? active.reduce((n, t) => n + t.done, 0) / size : 1;
  });

  function stateText(t: Transfer): string {
    switch (t.state) {
      case 'running':
        return `${bytes(t.done)} of ${bytes(t.size)}${t.speed ? ` · ${bytes(t.speed)}/s` : ''}`;
      case 'queued':
        return 'Waiting';
      case 'verifying':
        return 'Checking…';
      case 'waiting_network':
        return 'Waiting for the network';
      case 'waiting_metered':
        return 'Waiting: metered connection';
      case 'paused':
        return transferErrorText(t.error) || 'Paused';
      case 'done':
        return t.direction === 'down' ? 'Saved to Downloads' : `Uploaded to ${t.target || 'the Vault'}`;
      case 'failed':
        return transferErrorText(t.error) || 'Failed';
      default:
        return 'Cancelled';
    }
  }
</script>

{#if list.length}
  <section class="tray" class:open aria-label="Transfers">
    <button class="head" type="button" aria-expanded={open} onclick={() => (open = !open)}>
      <span class="ring" aria-hidden="true">
        <svg viewBox="0 0 20 20" width="20" height="20"><circle cx="10" cy="10" r="8" class="t" /><circle cx="10" cy="10" r="8" class="a" stroke-dasharray="{ratio * 50.27} 50.27" /></svg>
      </span>
      <span class="sum">{summary}</span>
      <span class="chev" class:up={open}><VIcon name="chevron" size={14} /></span>
    </button>
    {#if open}
      <ul>
        {#each list.slice().reverse() as t (t.id)}
          <li>
            <span class="dir" aria-hidden="true"><VIcon name={t.direction === 'up' ? 'upload' : 'download'} size={15} /></span>
            <span class="body">
              <span class="nm">{t.name}</span>
              {#if t.state === 'running' || t.state === 'verifying'}
                <span class="bar"><span style:width="{t.size ? Math.round((t.done / t.size) * 100) : 100}%"></span></span>
              {/if}
              <span class="st" class:warn={t.state === 'failed'}>{stateText(t)}</span>
            </span>
            {#if t.state === 'failed'}
              <button class="ib" type="button" aria-label="Retry {t.name}" title="Retry" onclick={() => api.retryTransfer(t.id).catch(fail)}><VIcon name="restore" size={15} /></button>
            {:else if t.state === 'done' && t.direction === 'down'}
              <button class="ib" type="button" aria-label="Show {t.name} in folder" title="Show in folder" onclick={() => api.showInFolder(t.id).catch(fail)}><VIcon name="folder" size={15} /></button>
            {:else if t.state !== 'done' && t.state !== 'cancelled'}
              <button class="ib" type="button" aria-label="Cancel {t.name}" title="Cancel" onclick={() => api.cancelTransfer(t.id).catch(fail)}><VIcon name="close" size={15} /></button>
            {/if}
          </li>
        {/each}
      </ul>
    {/if}
  </section>
{/if}

<style>
  .tray {
    position: fixed;
    z-index: 45;
    right: var(--space-5);
    bottom: var(--space-5);
    width: min(360px, calc(100vw - 32px));
    border-radius: var(--radius-xl);
    background-color: var(--glass, var(--surface-raised));
    -webkit-backdrop-filter: var(--glass-blur, none);
    backdrop-filter: var(--glass-blur, none);
    box-shadow:
      var(--edge-highlight, 0 0 #0000),
      var(--rim),
      inset 0 0 0 var(--border-w) var(--border),
      var(--shadow-popover);
    overflow: hidden;
    transform-origin: 100% 100%;
    animation: rise var(--motion-emphasis) var(--ease-spring);
  }
  .tray:not(.open) {
    width: auto;
    max-width: min(360px, calc(100vw - 32px));
    border-radius: var(--radius-full);
  }
  @keyframes rise {
    from {
      opacity: 0;
      scale: 0.96;
      translate: 0 8px;
    }
  }
  .head {
    display: flex;
    align-items: center;
    gap: var(--space-3);
    width: 100%;
    height: 44px;
    padding: 0 var(--space-4) 0 var(--space-3);
    border: 0;
    background: none;
    color: var(--text-primary);
    font-size: var(--text-md);
    font-weight: var(--weight-medium);
    text-align: left;
    cursor: pointer;
    transition: background-color var(--motion-micro) var(--ease-out);
  }
  .head:hover {
    background: var(--surface-hover);
    transition-duration: var(--motion-instant);
  }
  .head:focus-visible {
    outline-offset: -2px;
  }
  .sum {
    flex: 1;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
    font-variant-numeric: tabular-nums;
  }
  .ring circle {
    fill: none;
    stroke-width: 2.5;
  }
  .ring .t {
    stroke: var(--skeleton);
  }
  .ring .a {
    stroke: var(--accent);
    stroke-linecap: round;
    transform: rotate(-90deg);
    transform-origin: 10px 10px;
  }
  .chev {
    display: grid;
    color: var(--text-secondary);
    transform: rotate(-90deg);
    transition: transform var(--motion-standard) var(--ease-spring);
  }
  .chev.up {
    transform: rotate(90deg);
  }
  ul {
    max-height: 320px;
    margin: 0;
    padding: var(--space-1) var(--space-2) var(--space-2);
    overflow-y: auto;
    list-style: none;
    border-top: var(--border-w) solid var(--border);
    scrollbar-width: thin;
  }
  li {
    display: flex;
    align-items: center;
    gap: 10px;
    padding: var(--space-2) var(--space-1) var(--space-2) var(--space-2);
    border-radius: var(--radius-md);
  }
  li:hover {
    background: var(--surface-hover);
  }
  .dir {
    color: var(--text-secondary);
  }
  .body {
    display: flex;
    flex: 1;
    flex-direction: column;
    gap: 3px;
    min-width: 0;
  }
  .nm,
  .st {
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .nm {
    font-size: var(--text-sm);
    font-weight: var(--weight-medium);
  }
  .st {
    color: var(--text-secondary);
    font-size: var(--text-xs);
    font-variant-numeric: tabular-nums;
  }
  .st.warn {
    color: var(--warning);
  }
  .bar {
    height: 3px;
    border-radius: var(--radius-full);
    background: var(--skeleton);
    overflow: hidden;
  }
  .bar span {
    display: block;
    height: 100%;
    border-radius: inherit;
    background: var(--accent);
  }
</style>
