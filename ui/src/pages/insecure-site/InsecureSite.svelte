<script lang="ts">
  // veyra://insecure-site/ (SEC-020): "Always use secure connections" is on and the site the tab was going to did
  // not answer over https. "Continue to site" asks the browser to remember the site (httpsonly.allow,
  // docs/bridge/httpsonly.md), then loads its http:// address in place of this page; "Go back" returns to the page
  // before (or the new tab page when there is none: httpsonly.leave). Everything from the page URL is text only.
  import { onMount } from 'svelte';
  import { connectPage } from '../../lib/page-bridge';
  import { COPY, parseInsecureSite } from './model';

  const info = parseInsecureSite(location.search);
  const isPrivate = document.documentElement.hasAttribute('data-private');
  const bridge = connectPage(() => ({ ok: true }));
  let busy = $state(false);
  let failed = $state('');
  let backButton: HTMLButtonElement;

  document.title = COPY.title;

  function proceed() {
    if (busy || !info.url) return;
    busy = true;
    failed = '';
    bridge.call('httpsonly.allow', { url: info.url }).then(
      () => location.replace(info.url),
      (e: unknown) => {
        busy = false;
        failed = e instanceof Error ? e.message : String(e);
      },
    );
  }

  function goBack() {
    if (history.length > 1) {
      history.back();
      return;
    }
    bridge.call('httpsonly.leave').catch(() => {});
  }

  onMount(() => backButton.focus());
</script>

<main>
  <div class="icon" aria-hidden="true">
    <svg viewBox="0 0 24 24" width="28" height="28">
      <rect x="4" y="11" width="16" height="10" rx="2" /><path d="M8 11V7a4 4 0 0 1 7.5-2M12 14.5v3" />
    </svg>
  </div>

  <h1>{COPY.heading}</h1>
  {#if info.host}<p class="site">{info.host}</p>{/if}
  <p class="explanation">{COPY.explanation}</p>
  <p class="hint">{isPrivate ? COPY.hintPrivate : COPY.hint}</p>

  <div class="actions">
    <button id="go-back" class="button primary" type="button" bind:this={backButton} onclick={goBack}>{COPY.back}</button>
    {#if info.url}
      <button id="proceed" class="button" type="button" onclick={proceed} disabled={busy}>{COPY.proceed}</button>
    {/if}
  </div>
  {#if failed}<p class="hint" role="alert">Could not continue: {failed}</p>{/if}
  {#if info.url}<p class="url mono">{info.url}</p>{/if}
</main>

<style>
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
      color: var(--warning);
    }
    .site {
      font-weight: var(--weight-semibold);
      overflow-wrap: anywhere;
    }
    .explanation {
      font-size: var(--text-lg);
    }
    .hint {
      color: var(--text-secondary);
    }
    .actions {
      display: flex;
      gap: var(--space-3);
      margin: var(--space-6) 0 var(--space-5);
    }
    .actions .button {
      min-width: 104px;
      height: 36px;
      padding: 0 var(--space-5);
      font-weight: var(--weight-medium);
    }
    .primary {
      /* Kit fix-up: page.css's `button { color: inherit }` outranks kit.css's :where() rules. */
      color: var(--accent-text);
    }
    .mono {
      font-family: var(--font-mono);
      font-size: var(--text-sm);
      color: var(--text-secondary);
    }
    .url {
      overflow-wrap: anywhere;
      max-height: 7.5em;
      overflow: auto;
    }
  }
</style>
