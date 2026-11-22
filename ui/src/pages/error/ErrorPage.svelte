<script lang="ts">
  // veyra://error/ (UI-040): Veyra's page for failed main-frame loads and crashed tabs. The browser shows it in
  // place of Chromium's error page and keeps reporting the failed URL to the sidebar; Retry asks the browser
  // (nav.reload, docs/bridge/error.md) to load that URL again. Everything taken from the page URL is text only.
  import { onMount } from 'svelte';
  import { connectPage } from '../../lib/page-bridge';
  import { copyFor, explanationParts, parseErrorInfo } from './model';

  const info = parseErrorInfo(location.search);
  const copy = copyFor(info);
  const parts = explanationParts(copy, info);
  const bridge = connectPage(() => ({ ok: true }));
  let retrying = $state(false);
  let retryButton: HTMLButtonElement;

  document.title = copy.title;

  function retry() {
    if (retrying) return;
    retrying = true;
    bridge.call('nav.reload').then(
      () => {
        // The browser replaces this page; re-enable in case it stays (e.g. the dev mock).
        setTimeout(() => (retrying = false), 1500);
      },
      () => (retrying = false),
    );
  }

  onMount(() => retryButton.focus());
</script>

<main class:crashed={info.kind === 'crashed'}>
  <div class="icon" aria-hidden="true">
    <svg viewBox="0 0 24 24" width="40" height="40">
      {#if info.kind === 'offline'}
        <path d="M2 8.8a15 15 0 0 1 4.2-2.6M9.6 5.2A15 15 0 0 1 22 8.8M5 12.9a10 10 0 0 1 5.2-2.6M17.4 11.3a10 10 0 0 1 1.6 1.6M8.5 16.4a5 5 0 0 1 7 0M12 20h.01M3 3l18 18" />
      {:else if info.kind === 'dns'}
        <circle cx="11" cy="11" r="7" /><path d="m20 20-3.5-3.5M8.5 8.5l5 5M13.5 8.5l-5 5" />
      {:else if info.kind === 'timeout'}
        <circle cx="12" cy="13" r="8" /><path d="M12 9v4l2.5 2.5M9 2h6" />
      {:else if info.kind === 'ssl'}
        <rect x="4" y="11" width="16" height="10" rx="2" /><path d="M8 11V7a4 4 0 0 1 7.5-2M12 15v2" />
      {:else if info.kind === 'crashed'}
        <rect x="3" y="4" width="18" height="16" rx="2" /><path d="M3 9h18M9 13l2 2M11 13l-2 2M15 13l-2 2M13 13l2 2M9.5 18h5" />
      {:else}
        <circle cx="12" cy="12" r="9" /><path d="M12 7.5v5.5M12 16.5h.01" />
      {/if}
    </svg>
  </div>

  <h1>{copy.heading}</h1>
  <p class="explanation">
    {parts.before}{#if parts.host}<strong class="host">{parts.host}</strong>{/if}{parts.after}
  </p>
  <p class="hint">{copy.hint}</p>

  <div class="actions">
    <button class="primary" type="button" bind:this={retryButton} onclick={retry} disabled={retrying}>
      {retrying ? (info.kind === 'crashed' ? 'Reloading…' : 'Retrying…') : copy.action}
    </button>
  </div>

  <details>
    <summary>Details</summary>
    <dl>
      {#if info.name || info.code}
        <dt>{info.kind === 'crashed' ? 'Reason' : 'Error code'}</dt>
        <dd class="mono">{info.name || 'Unknown'}{info.code ? ` (${info.code})` : ''}</dd>
      {/if}
      {#if info.url}
        <dt>Address</dt>
        <dd class="mono url">{info.url}</dd>
      {/if}
    </dl>
  </details>
</main>

<style>
  main {
    max-width: 560px;
    margin: 0 auto;
    padding: 18vh var(--space-6) var(--space-6);
  }
  .icon {
    display: grid;
    place-items: center;
    width: 64px;
    height: 64px;
    margin-bottom: var(--space-5);
    border-radius: var(--radius-lg);
    background: var(--surface-hover);
    color: var(--text-secondary);
  }
  .crashed .icon {
    color: var(--warning);
  }
  svg {
    fill: none;
    stroke: currentColor;
    stroke-width: 1.6;
    stroke-linecap: round;
    stroke-linejoin: round;
  }
  h1 {
    margin: 0 0 var(--space-3);
    font-size: 24px;
    font-weight: var(--weight-semibold);
    line-height: 1.25;
  }
  p {
    margin: 0 0 var(--space-3);
  }
  .explanation {
    font-size: 15px;
    overflow-wrap: anywhere;
  }
  .host {
    font-weight: var(--weight-semibold);
  }
  .hint {
    color: var(--text-secondary);
  }
  .actions {
    display: flex;
    gap: var(--space-3);
    margin: var(--space-5) 0;
  }
  .primary {
    min-width: 96px;
    height: 36px;
    padding: 0 var(--space-5);
    border: 0;
    border-radius: var(--radius-md);
    background: var(--accent);
    color: var(--accent-text);
    font-weight: var(--weight-medium);
    cursor: pointer;
  }
  .primary:hover:not(:disabled) {
    background: color-mix(in oklab, var(--accent) 88%, var(--text-primary));
  }
  .primary:disabled {
    opacity: 0.7;
    cursor: default;
  }
  .primary:focus-visible {
    outline-offset: 2px;
  }
  details {
    color: var(--text-secondary);
    font-size: var(--text-sm);
  }
  summary {
    width: max-content;
    padding: var(--space-1) 0;
    border-radius: var(--radius-sm);
    cursor: pointer;
  }
  dl {
    display: grid;
    grid-template-columns: max-content 1fr;
    gap: var(--space-1) var(--space-4);
    margin: var(--space-2) 0 0;
  }
  dt {
    color: var(--text-secondary);
  }
  dd {
    margin: 0;
    min-width: 0;
    color: var(--text-primary);
  }
  .mono {
    font-family: ui-monospace, 'Cascadia Mono', Consolas, monospace;
    font-size: 12px;
  }
  .url {
    overflow-wrap: anywhere;
    max-height: 7.5em;
    overflow: auto;
  }
</style>
