<script lang="ts">
  // The Shields indicator's popover (lazily loaded by ShieldsButton, SHLD-008/SHLD-011): Shields on/off and the
  // level for the active tab's site, its blocked count, a one-click "site broken" escape hatch and a link to the
  // settings, and the site's fingerprint protection switch (PRIV-018). Changes go through shields.setSite and
  // shields.setFingerprint (docs/bridge/shields.md); the button keeps the returned state.
  import { onMount } from 'svelte';
  import { dismissible } from '../../lib/dismiss';
  import Select from '../../lib/controls/Select.svelte';
  import Switch from '../../lib/controls/Switch.svelte';
  import { call, send } from '../../lib/store.svelte';
  import { parseTab, type Level, type SiteLevel, type TabShields } from './model';

  interface Props {
    data: TabShields;
    onchange: (next: TabShields) => void;
    onclose: () => void;
  }
  let { data, onchange, onclose }: Props = $props();

  const NAMES: Record<Level, string> = { off: 'Off', standard: 'Standard', aggressive: 'Aggressive' };
  let busy = $state(false);
  let message = $state('');
  let needsReload = $state(false);
  let panel: HTMLElement;

  $effect(() => panel.focus());
  onMount(() => dismissible(() => onclose())); // Presses outside the sidebar (lib/dismiss.ts).

  async function set(args: { enabled?: boolean; level?: SiteLevel }): Promise<boolean> {
    busy = true;
    message = '';
    try {
      const next = parseTab(await call('shields.setSite', { tabId: data.tabId, ...args }));
      if (!next) throw new Error('unexpected reply');
      onchange(next);
      return true;
    } catch (e) {
      message = `Could not change Shields (${String(e)})`;
      return false;
    } finally {
      busy = false;
    }
  }

  async function toggle(input: HTMLInputElement): Promise<void> {
    if (await set({ enabled: input.checked })) {
      needsReload = false;
      void send('nav.reload', {});
    } else input.checked = data.siteEnabled;
  }

  async function broken(): Promise<void> {
    if (await set({ enabled: false })) {
      void send('nav.reload', {});
      onclose();
    }
  }

  const levels: { value: SiteLevel; label: string }[] = $derived([
    { value: 'default', label: `Default (${NAMES[data.globalLevel]})` },
    { value: 'standard', label: 'Standard' },
    { value: 'aggressive', label: 'Aggressive' },
  ]);

  /** False (the Select shows the site's level again) when it failed. No automatic reload: the reload button. */
  async function setLevel(level: SiteLevel): Promise<boolean> {
    const ok = await set({ level });
    if (ok) needsReload = true;
    return ok;
  }

  function reload(): void {
    needsReload = false;
    void send('nav.reload', {});
  }

  /** SHLD-007: the element picker in the page; this popover closes so the page gets the focus. */
  async function pick(): Promise<void> {
    busy = true;
    message = '';
    try {
      await call('shields.startPicker', { tabId: data.tabId });
      onclose();
    } catch (e) {
      message = `Could not start the element picker (${String(e)})`;
    } finally {
      busy = false;
    }
  }

  /** SEC-023: the pop-up guard off (or on again) for this site; pages already open keep their guard until reloaded. */
  async function popups(allow: boolean): Promise<void> {
    busy = true;
    message = '';
    try {
      const next = parseTab(await call('shields.setPopups', { tabId: data.tabId, allow }));
      if (!next) throw new Error('unexpected reply');
      onchange(next);
      needsReload = true;
    } catch (e) {
      message = `Could not change pop-ups (${String(e)})`;
    } finally {
      busy = false;
    }
  }

  /** PRIV-018: fingerprint protection off (or on again) for this site; the page reloads so its readouts change now. */
  async function fingerprint(input: HTMLInputElement): Promise<void> {
    busy = true;
    message = '';
    try {
      const next = parseTab(await call('shields.setFingerprint', { tabId: data.tabId, protect: input.checked }));
      if (!next) throw new Error('unexpected reply');
      onchange(next);
      needsReload = false;
      void send('nav.reload', {});
    } catch (e) {
      input.checked = data.fingerprint === 1;
      message = `Could not change fingerprint protection (${String(e)})`;
    } finally {
      busy = false;
    }
  }

  function settings(): void {
    void send('tabs.new', { url: 'veyra://settings/#shields' });
    onclose();
  }
</script>

<div class="pop" role="dialog" aria-labelledby="shields-host" tabindex="-1" bind:this={panel}>
  <div class="head">
    <span class="badge" class:off={data.level === 'off'} aria-hidden="true">
      <svg width="18" height="18" viewBox="0 0 20 20"><path d="M10 2.8l6 2.4v4.3c0 3.7-2.6 6.5-6 7.7c-3.4-1.2-6-4-6-7.7V5.2z" />{#if data.level === 'off'}<path d="M4 16L16 4" />{/if}</svg>
    </span>
    <div class="titles">
      <h2 id="shields-host" title={data.host}>{data.host}</h2>
      <p class="count" aria-live="polite">
        {#if data.level === 'off'}
          {data.siteEnabled ? 'Shields are off (global setting)' : 'Shields are off for this site'}
        {:else}
          <strong>{data.blocked}</strong> blocked on this page
        {/if}
      </p>
    </div>
  </div>
  <div class="rows">
    <label class="line">
      <span>Shields for this site</span>
      <Switch small checked={data.siteEnabled} disabled={busy} onchange={(e) => toggle(e.currentTarget)} />
    </label>
    <div class="line">
      <span id="shields-level">Level</span>
      <Select small labelledby="shields-level" value={data.siteLevel} options={levels} disabled={busy || !data.siteEnabled} onchange={setLevel} />
    </div>
    {#if data.fingerprint && data.siteEnabled && !data.private}
      <label class="line">
        <span>Fingerprint protection</span>
        <Switch small checked={data.fingerprint === 1} disabled={busy} onchange={(e) => fingerprint(e.currentTarget)} />
      </label>
    {/if}
  </div>
  {#if (data.popups > 0 || data.popupsAllowed) && data.siteEnabled && data.level !== 'off' && !data.private}
    <p class="pops">
      {#if data.popupsAllowed}
        <span>Pop-ups allowed on this site</span>
        <button type="button" class="inline" disabled={busy} onclick={() => popups(false)}>Block again</button>
      {:else}
        <span>Pop-ups blocked: <strong>{data.popups}</strong></span>
        <span class="dot" aria-hidden="true">·</span>
        <button type="button" class="inline" disabled={busy} onclick={() => popups(true)}>Allow on this site</button>
      {/if}
    </p>
  {/if}
  {#if needsReload}
    <button type="button" class="reload" onclick={reload}>
      <svg class="icon" width="14" height="14" viewBox="0 0 24 24" aria-hidden="true"><path d="M20 12a8 8 0 1 1-2.34-5.66L20 8.5" /><path d="M20 3.5v5h-5" /></svg>
      Reload the page to apply
    </button>
  {/if}
  {#if data.private}<p class="note">Private window: changes are not saved.</p>{/if}
  {#if message}<p class="note warn" role="alert">{message}</p>{/if}
  {#if data.siteEnabled && data.level !== 'off' && !data.private}
    <button type="button" class="broken" disabled={busy} onclick={pick}>Hide an element on this page…</button>
  {/if}
  {#if data.siteEnabled}
    <button type="button" class="broken" disabled={busy} onclick={broken}>Site broken? Turn Shields off for this site</button>
  {/if}
  <button type="button" class="link" onclick={settings}>
    <span>Shields settings</span>
    <svg class="icon" width="14" height="14" viewBox="0 0 24 24" aria-hidden="true"><path d="M9 6l6 6-6 6" /></svg>
  </button>
</div>

<style>
  /* A raised sheet under the navigation row, growing from the Shields button: a header (shield badge, site, what
     was blocked), the two settings as rows, then the escape hatch and a quiet link to the settings. */
  .pop {
    position: absolute;
    z-index: 10;
    top: calc(100% + var(--space-1));
    right: var(--space-2);
    left: var(--space-2);
    display: grid;
    /* minmax(0, ...): children shrink to the panel instead of growing it past its edges (a long option or
       button label in the narrow sidebar). */
    grid-template-columns: minmax(0, 1fr);
    gap: var(--space-2);
    max-width: 320px;
    margin-left: auto;
    padding: var(--space-3) var(--space-3) var(--space-1);
    border: var(--border-w) solid var(--border);
    border-radius: var(--radius-lg);
    background: var(--surface-raised);
    box-shadow: var(--rim), var(--shadow-popover);
    transform-origin: calc(100% - 124px) 0;
  }
  .pop:focus-visible {
    outline: none; /* The panel itself takes focus on open; its controls show the ring. */
  }
  .head {
    display: flex;
    align-items: center;
    gap: 10px;
    min-width: 0;
    padding-bottom: var(--space-1);
  }
  .badge {
    display: grid;
    flex: none;
    place-items: center;
    width: 32px;
    height: 32px;
    border-radius: var(--radius-full);
    background: var(--accent-soft);
    color: var(--accent);
  }
  .badge.off {
    background: var(--surface-pressed);
    color: var(--text-secondary);
  }
  .badge svg {
    fill: none;
    stroke: currentColor;
    stroke-width: 1.6;
    stroke-linecap: round;
    stroke-linejoin: round;
  }
  .titles {
    display: grid;
    gap: 1px;
    min-width: 0;
  }
  h2 {
    margin: 0;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
    font-size: var(--text-base);
    font-weight: var(--weight-semibold);
    letter-spacing: -0.005em;
  }
  .count,
  .note {
    margin: 0;
    color: var(--text-secondary);
    font-size: var(--text-xs);
  }
  .count strong {
    color: var(--text-primary);
    font-weight: var(--weight-semibold);
    font-variant-numeric: tabular-nums;
  }
  /* The settings: rows on a quiet well, like a settings card. */
  .rows {
    display: grid;
    padding: 2px 10px;
    border-radius: var(--radius-md);
    background: light-dark(rgb(19 18 26 / 0.03), rgb(247 247 250 / 0.04));
    box-shadow: inset 0 0 0 var(--border-w) var(--border);
  }
  .line {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: var(--space-2);
    min-height: 36px;
    font-size: var(--text-sm);
  }
  .line + .line {
    border-top: var(--border-w) solid var(--border);
  }
  .note {
    padding: 0 2px;
  }
  /* SEC-023: one quiet line, only when the guard did something here (or is off for the site). */
  .pops {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: 2px var(--space-1);
    margin: 0;
    padding: 0 2px;
    color: var(--text-secondary);
    font-size: var(--text-xs);
  }
  .pops strong {
    color: var(--text-primary);
    font-weight: var(--weight-semibold);
    font-variant-numeric: tabular-nums;
  }
  .pops .dot {
    color: var(--text-tertiary);
  }
  .pops .inline {
    min-height: 24px;
    margin-inline-start: -4px;
    padding: 0 6px;
    color: var(--accent);
    font-size: var(--text-xs);
    font-weight: var(--weight-medium);
  }
  .warn {
    color: var(--danger);
  }
  button {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    min-height: 30px;
    padding: var(--space-1) 10px;
    overflow-wrap: anywhere;
    border-radius: var(--radius-md);
    font-size: var(--text-sm);
    text-align: left;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  button:hover:not(:disabled) {
    background: var(--surface-hover);
    transition-duration: var(--motion-instant), var(--motion-standard);
  }
  button:active:not(:disabled) {
    background: var(--surface-pressed);
    scale: 0.98;
  }
  .reload {
    color: var(--accent);
    font-weight: var(--weight-medium);
  }
  .broken {
    justify-content: center;
    border: var(--border-w) solid var(--border-strong);
    background: var(--surface-raised);
    box-shadow: 0 1px 2px light-dark(rgb(19 18 26 / 0.05), rgb(0 0 0 / 0.25));
    text-align: center;
  }
  .broken:disabled {
    color: var(--text-disabled);
  }
  /* The footer link: a full-width quiet row with a chevron, separated by a hairline. */
  .link {
    margin: 0 calc(-1 * var(--space-2));
    color: var(--text-secondary);
  }
  .link span {
    flex: 1;
  }
  .link .icon {
    color: var(--text-tertiary);
  }
  .link:hover {
    color: var(--text-primary);
  }
  @media (forced-colors: active) {
    .rows {
      border: 1px solid CanvasText;
    }
  }
  /* The button that opened this, while it is open (in this lazy chunk, so it costs the startup CSS nothing). */
  :global(.sh > .icon-button[aria-expanded='true']) {
    background: var(--surface-pressed);
    color: var(--text-primary);
  }
</style>