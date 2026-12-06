<script lang="ts">
  // The translate button's popover (TRN-001, TRN-004, TRN-005), lazily loaded by control.svelte.ts on its first open:
  // what language the page is in, Translate / Show original, the engine (and whether the text leaves the device),
  // progress, and always / never choices. Esc closes (focus back on the button). Contract: docs/bridge/translate.md.
  import { onMount } from 'svelte';
  import { dismissible } from '../../lib/dismiss';
  import { call, send, ui } from '../../lib/store.svelte';
  import type { PageState } from './model';

  interface Props {
    page: PageState;
    onclose: (returnFocus: boolean) => void;
  }
  let { page, onclose }: Props = $props();

  let panel: HTMLElement;
  let busy = $state(false);
  let message = $state('');
  const text = (e: unknown) => (e instanceof Error ? e.message : String(e));

  onMount(() => {
    (panel.querySelector<HTMLElement>('button.primary') ?? panel).focus();
    return dismissible(() => onclose(false));
  });

  async function run(cmd: string, args: Record<string, unknown> = {}, close = false): Promise<void> {
    busy = true;
    message = '';
    try {
      await call(cmd, { tabId: ui.activeId, ...args });
      if (close) onclose(false);
    } catch (e) {
      message = text(e);
    } finally {
      busy = false;
    }
  }

  function settings(): void {
    void send('tabs.new', { url: 'veyra://settings/#translation' });
    onclose(false);
  }

  function onKeydown(e: KeyboardEvent): void {
    if (e.key === 'Escape') {
      e.preventDefault();
      e.stopPropagation();
      onclose(true);
    }
  }
  const pct = (n: number) => `${Math.round(n * 100)}%`;
</script>

<div class="pop" role="dialog" aria-labelledby="trn-title" tabindex="-1" bind:this={panel} onkeydown={onKeydown}>
  {#if page.active}
    <h2 id="trn-title">Translated to {page.toName}</h2>
    <p class="line">From {page.fromName}</p>
    <p class="engine" class:remote={page.remote}>
      {#if page.remote}Sent to {page.engineName}, your AI provider{:else}{page.engineName === 'On device' ? 'Translated on this device' : `Translated with ${page.engineName}`}{/if}
    </p>
    {#if page.total}
      <div class="bar" role="progressbar" aria-label="Translated" aria-valuemin="0" aria-valuemax={page.total} aria-valuenow={page.done}>
        <i style:width={pct(page.done / Math.max(1, page.total))}></i>
      </div>
      <p class="note">
        {page.status === 'done' ? 'Everything on the page so far' : 'The rest follows as you scroll'}{page.failed ? ` · ${page.failed} parts could not be translated` : ''}
      </p>
    {/if}
    <div class="acts">
      <button type="button" class="primary" disabled={busy} onclick={() => run('translate.showOriginal', {}, true)}>Show original</button>
    </div>
  {:else if page.status === 'downloading'}
    <h2 id="trn-title">Getting {page.targetName} ready</h2>
    <p class="line">A one-time download for translating on this device. The page is translated when it is done.</p>
    <div class="bar" role="progressbar" aria-label="Downloaded" aria-valuemin="0" aria-valuemax="100" aria-valuenow={Math.round(page.progress * 100)}>
      <i style:width={pct(page.progress)}></i>
    </div>
    <div class="acts">
      <button type="button" disabled={busy} onclick={() => run('translate.showOriginal', {}, true)}>Cancel</button>
    </div>
  {:else}
    <h2 id="trn-title">{page.langName ? `This page is in ${page.langName}` : 'Translate page'}</h2>
    {#if page.status === 'error' && page.error}<p class="note warn" role="alert">{page.error}</p>{/if}
    <div class="acts">
      <button type="button" class="primary" disabled={busy} onclick={() => run('translate.translatePage', {}, true)}>Translate to {page.targetName}</button>
    </div>
    {#if page.lang}
      <div class="more" role="group" aria-label="Choices for {page.langName}">
        {#if !page.private}
          <button type="button" disabled={busy} onclick={() => run('translate.alwaysLanguage', { lang: page.lang }, true).then(() => run('translate.translatePage'))}>Always translate {page.langName}</button>
        {/if}
        <button type="button" disabled={busy} onclick={() => run('translate.neverLanguage', { lang: page.lang }, true)}>Never offer for {page.langName}</button>
        <button type="button" disabled={busy} onclick={() => run('translate.neverSite', {}, true)}>Never on this site</button>
      </div>
    {/if}
  {/if}
  {#if message}<p class="note warn" role="alert">{message}</p>{/if}
  <button type="button" class="link" onclick={settings}>
    <span>Translation settings</span>
    <svg class="icon" width="14" height="14" viewBox="0 0 24 24" aria-hidden="true"><path d="M9 6l6 6-6 6" /></svg>
  </button>
</div>

<style>
  .pop {
    position: absolute;
    z-index: 10;
    top: calc(100% + var(--space-1));
    right: var(--space-2);
    left: var(--space-2);
    display: grid;
    grid-template-columns: minmax(0, 1fr);
    gap: var(--space-2);
    max-width: 300px;
    margin-left: auto;
    padding: var(--space-3) var(--space-3) var(--space-1);
    border: var(--border-w) solid var(--border);
    border-radius: var(--radius-lg);
    background: var(--surface-raised);
    box-shadow: var(--rim), var(--shadow-popover);
  }
  .pop:focus-visible {
    outline: none;
  }
  h2 {
    margin: 0;
    padding: 0 2px;
    font-size: var(--text-base);
    font-weight: var(--weight-semibold);
    letter-spacing: -0.005em;
  }
  .line,
  .note,
  .engine {
    margin: 0;
    padding: 0 2px;
    color: var(--text-secondary);
    font-size: var(--text-sm);
    line-height: 1.4;
  }
  .note {
    font-size: var(--text-xs);
  }
  .engine {
    display: flex;
    align-items: center;
    gap: 6px;
    font-size: var(--text-xs);
  }
  .engine::before {
    content: '';
    width: 6px;
    height: 6px;
    border-radius: var(--radius-full);
    background: var(--success, #2f9e6e);
  }
  .engine.remote::before {
    background: var(--warning);
  }
  .warn {
    color: var(--danger);
  }
  .bar {
    height: 4px;
    overflow: hidden;
    border-radius: var(--radius-full);
    background: var(--surface-pressed);
  }
  .bar i {
    display: block;
    height: 100%;
    border-radius: inherit;
    background: var(--accent);
    transition: width var(--motion-standard) var(--ease-standard);
  }
  .acts {
    display: flex;
    flex-wrap: wrap;
    gap: var(--space-1);
  }
  .acts button {
    min-height: 28px;
    padding: 0 10px;
    border: var(--border-w) solid var(--border-strong);
    border-radius: var(--radius-md);
    background: var(--surface-raised);
    font-size: var(--text-sm);
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  .acts button:hover:not(:disabled) {
    background: color-mix(in oklab, var(--surface-raised), var(--text-primary) 5%);
  }
  .acts button:active:not(:disabled) {
    scale: 0.97;
  }
  .acts .primary {
    border-color: transparent;
    background: var(--accent);
    color: var(--accent-text);
    font-weight: var(--weight-medium);
  }
  .acts .primary:hover:not(:disabled) {
    background: var(--accent);
    filter: brightness(1.08);
  }
  .more {
    display: grid;
    margin: 0 calc(-1 * var(--space-2));
    padding-top: var(--space-1);
    border-top: var(--border-w) solid var(--border);
  }
  .more button,
  .link {
    display: flex;
    align-items: center;
    min-height: 30px;
    padding: 0 10px;
    border-radius: var(--radius-md);
    color: var(--text-secondary);
    font-size: var(--text-sm);
    text-align: left;
    transition: background-color var(--motion-micro) var(--ease-standard);
  }
  .more button:hover:not(:disabled),
  .more button:focus-visible,
  .link:hover,
  .link:focus-visible {
    background: var(--surface-hover);
    color: var(--text-primary);
    outline: none;
  }
  .link {
    margin: 0 calc(-1 * var(--space-2));
  }
  .link span {
    flex: 1;
  }
  .link .icon {
    fill: none;
    stroke: currentColor;
    stroke-width: 1.75;
    stroke-linecap: round;
    stroke-linejoin: round;
    color: var(--text-tertiary);
  }
  @media (prefers-reduced-motion: reduce) {
    .acts button,
    .bar i {
      transition: none;
    }
  }
</style>
