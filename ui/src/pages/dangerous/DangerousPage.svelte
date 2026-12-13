<script lang="ts">
  // veyra://dangerous/ (SAFE-003): shown instead of a site that is on one of the local phishing / malware lists
  // (app/features/safebrowsing/). "Go back" is the main action; "Continue anyway" asks the browser
  // (safebrowsing.proceed, docs/bridge/safebrowsing.md) to load the address and remember the site for this
  // session. Everything taken from the page URL is text only.
  import { onMount } from 'svelte';
  import { connectPage } from '../../lib/page-bridge';
  import { copyFor, explanationParts, parseWarningInfo } from './model';

  const info = parseWarningInfo(location.search);
  const copy = copyFor(info);
  const parts = explanationParts(copy, info);
  const bridge = connectPage(() => ({ ok: true }));
  let busy = $state(false);
  let backButton: HTMLButtonElement;

  document.title = copy.title;

  function goBack() {
    if (busy) return;
    busy = true;
    // The page before the dangerous one, or a new tab page when there is none (a link opened in a new tab).
    if (history.length > 1) {
      history.back();
      setTimeout(() => (busy = false), 1500);
    } else {
      bridge.call('safebrowsing.leave').finally(() => setTimeout(() => (busy = false), 1500));
    }
  }

  function proceed() {
    if (busy) return;
    busy = true;
    bridge.call('safebrowsing.proceed').finally(() => setTimeout(() => (busy = false), 1500));
  }

  onMount(() => backButton.focus());
</script>

<main>
  <div class="icon" aria-hidden="true">
    <svg viewBox="0 0 24 24" width="28" height="28">
      <path d="M12 3 4.5 6v5.5c0 4.6 3.1 8.2 7.5 9.5 4.4-1.3 7.5-4.9 7.5-9.5V6L12 3Z" /><path d="M12 8v5M12 16.5h.01" />
    </svg>
  </div>

  <h1>{copy.heading}</h1>
  <p class="explanation">
    {parts.before}{#if parts.host}<strong class="host">{parts.host}</strong>{/if}{parts.after}
  </p>
  <p class="hint">{copy.hint}</p>
  <p class="hint">Veyra checked the address against lists kept on this computer and stopped before opening it.</p>

  <div class="actions">
    <button class="button primary" type="button" id="go-back" bind:this={backButton} onclick={goBack} disabled={busy}>
      Go back (recommended)
    </button>
  </div>
  <p class="risk">
    <button class="link-button" type="button" id="continue" onclick={proceed} disabled={busy || !info.url}>
      Continue anyway
    </button>
    <span class="hint">Lists can be wrong. Veyra will not warn about this site again until you restart it.</span>
  </p>

  {#if info.url}
    <details>
      <summary>Details</summary>
      <div class="card more">
        <p class="mono url">{info.url}</p>
      </div>
    </details>
  {/if}
</main>

<style>
  /* The error page's calm layout with the danger color (UI-041: security warnings look distinct, the safe action
     is the main one). */
  main {
    max-width: 560px;
    margin: 0 auto;
    padding: 18vh var(--space-5) var(--space-6);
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
    font-size: var(--text-4xl);
    line-height: 1.25;
    color: var(--danger);
  }
  p {
    margin: 0 0 var(--space-2);
  }
  details {
    color: var(--text-secondary);
    font-size: var(--text-sm);
  }
  summary {
    display: inline-flex;
    align-items: center;
    gap: 6px;
    padding: 2px 6px 2px 2px;
    border-radius: var(--radius-sm);
    list-style: none;
    font-weight: var(--weight-medium);
    cursor: pointer;
  }
  summary::-webkit-details-marker {
    display: none;
  }
  summary::before {
    content: '';
    width: 6px;
    height: 6px;
    margin: 0 3px;
    border: solid currentColor;
    border-width: 0 1.5px 1.5px 0;
    rotate: -45deg;
    transition: rotate var(--motion-standard) var(--ease-spring);
  }
  summary:hover {
    color: var(--text-primary);
  }
  :global {
    .icon {
      display: grid;
      place-items: center;
      width: 56px;
      height: 56px;
      margin-bottom: var(--space-6);
      border-radius: var(--radius-xl);
      background: var(--surface);
      box-shadow: var(--rim), var(--shadow-1);
      color: var(--danger);
    }
    .explanation {
      font-size: var(--text-lg);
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
      margin: var(--space-6) 0 var(--space-5);
    }
    .primary {
      min-width: 104px;
      height: 36px;
      padding: 0 var(--space-5);
      color: var(--accent-text);
      font-weight: var(--weight-medium);
    }
    [open] > summary::before {
      rotate: 45deg;
    }
    .risk {
      margin: 0 0 var(--space-5);
      font-size: var(--text-sm);
    }
    .risk .link-button {
      margin-right: var(--space-2);
    }
    .more {
      margin: var(--space-3) 0 0;
      padding: var(--space-3) var(--space-4);
    }
    .mono {
      font-family: var(--font-mono);
      font-size: var(--text-sm);
      color: var(--text-primary);
    }
    .url {
      overflow-wrap: anywhere;
      max-height: 7.5em;
      overflow: auto;
    }
  }
</style>
