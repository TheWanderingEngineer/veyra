<script lang="ts">
  // veyra://error/ (UI-040): Veyra's page for failed main-frame loads and crashed tabs. The browser shows it in
  // place of Chromium's error page and keeps reporting the failed URL to the sidebar; Retry asks the browser
  // (nav.reload, docs/bridge/error.md) to load that URL again. Everything taken from the page URL is text only.
  import { onMount } from 'svelte';
  import { connectPage } from '../../lib/page-bridge';
  import { copyFor, explanationParts, parseDnsCheck, parseErrorInfo, secureDnsCopy, vpnFailedCopy } from './model';

  const info = parseErrorInfo(location.search);
  const base = copyFor(info);
  let copy = $state(base);
  const parts = $derived(explanationParts(copy, info));
  const bridge = connectPage(() => ({ ok: true }));
  let retrying = $state(false);
  let retryButton: HTMLButtonElement;
  /** SEC-022: secure DNS explains this "can't be found" page; offers its setting. */
  let dnsSettings = $state(false);

  document.title = base.title;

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

  // VPN-004: the kill switch's page loads the address again by itself once this tab's VPN is connected (or off).
  function checkVpn() {
    bridge.call('vpn.status').then((reply) => {
      const status = reply as Record<string, Record<string, unknown> | string>;
      const target = (status.here === 'private' ? status.private : status.normal) as Record<string, unknown> | undefined;
      if (!target || target.on !== true || target.state === 'connected') {
        retry();
        return;
      }
      copy = target.state === 'failed' ? vpnFailedCopy(base, String(target.error ?? '')) : base;
    }, () => {});
  }

  // SEC-022: does secure DNS explain a "can't be found" page? Not while this tab's VPN is on (names are looked up
  // by the VPN then, not by the secure DNS provider).
  async function checkSecureDns() {
    let vpnOn = false;
    try {
      const status = (await bridge.call('vpn.status')) as Record<string, Record<string, unknown> | string>;
      const target = (status.here === 'private' ? status.private : status.normal) as Record<string, unknown> | undefined;
      vpnOn = target?.on === true;
    } catch {
      /* No VPN feature: off. */
    }
    if (vpnOn) return;
    try {
      const check = parseDnsCheck(await bridge.call('privacy.dnsCheck', { host: info.host }));
      const dns = secureDnsCopy(base, check);
      if (dns) {
        copy = dns;
        dnsSettings = true;
      }
    } catch {
      /* Keep the normal wording. */
    }
  }

  function openDnsSettings() {
    bridge.call('privacy.openDnsSettings').catch(() => {});
  }

  onMount(() => {
    retryButton.focus();
    if (info.kind === 'dns') void checkSecureDns();
    if (info.kind !== 'vpn') return;
    bridge.subscribe((e) => {
      if (e.event === 'vpn.changed') checkVpn();
    });
    checkVpn();
  });
</script>

<main class:crashed={info.kind === 'crashed'} class:vpn={info.kind === 'vpn'}>
  <div class="icon" aria-hidden="true">
    <svg viewBox="0 0 24 24" width="28" height="28">
      {#if info.kind === 'offline'}
        <path d="M2 8.8a15 15 0 0 1 4.2-2.6M9.6 5.2A15 15 0 0 1 22 8.8M5 12.9a10 10 0 0 1 5.2-2.6M17.4 11.3a10 10 0 0 1 1.6 1.6M8.5 16.4a5 5 0 0 1 7 0M12 20h.01M3 3l18 18" />
      {:else if info.kind === 'dns'}
        <circle cx="11" cy="11" r="7" /><path d="m20 20-3.5-3.5M8.5 8.5l5 5M13.5 8.5l-5 5" />
      {:else if info.kind === 'timeout'}
        <circle cx="12" cy="13" r="8" /><path d="M12 9v4l2.5 2.5M9 2h6" />
      {:else if info.kind === 'ssl'}
        <rect x="4" y="11" width="16" height="10" rx="2" /><path d="M8 11V7a4 4 0 0 1 7.5-2M12 15v2" />
      {:else if info.kind === 'vpn'}
        <path d="M12 3 5 6v5c0 4.4 3 8.3 7 10 4-1.7 7-5.6 7-10V6l-7-3Z" /><path d="M9.5 12.5a2.5 2.5 0 1 0 2.5-2.5h-1M11 8.5 12.5 10 11 11.5" />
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
    <button class="button primary" type="button" bind:this={retryButton} onclick={retry} disabled={retrying}>
      {retrying ? (info.kind === 'crashed' ? 'Reloading…' : 'Retrying…') : copy.action}
    </button>
    {#if dnsSettings}
      <button class="button" type="button" onclick={openDnsSettings}>Secure DNS settings</button>
    {/if}
  </div>

  <details>
    <summary>Details</summary>
    <dl class="card">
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
  /* Calm and clear: a quiet icon on a small sheet, the title in the display voice, one plain explanation, the one
     primary action, and the technical details folded away. */
  main {
    max-width: 540px;
    margin: 0 auto;
    padding: 20vh var(--space-5) var(--space-6);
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
  /* A chevron that turns when the details open. */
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
  dl {
    display: grid;
    grid-template-columns: max-content 1fr;
    gap: var(--space-2) var(--space-4);
    margin: var(--space-3) 0 0;
    padding: var(--space-3) var(--space-4);
  }
  dd {
    margin: 0;
    min-width: 0;
    color: var(--text-primary);
  }
  /* Page-only class names, written global to keep the page within its CSS budget (Svelte's scoping hash costs
     15-23 bytes per selector); none of them is used by a component on this page. */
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
      color: var(--text-secondary);
    }
    .crashed .icon {
      color: var(--warning);
    }
    .vpn .icon {
      color: var(--accent);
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
      /* Kit fix-up: page.css's `button { color: inherit }` outranks kit.css's :where() rules. */
      color: var(--accent-text);
      font-weight: var(--weight-medium);
    }
    [open] > summary::before {
      rotate: 45deg;
    }
    .mono {
      font-family: var(--font-mono);
      font-size: var(--text-sm);
    }
    .url {
      overflow-wrap: anywhere;
      max-height: 7.5em;
      overflow: auto;
    }
  }
</style>
