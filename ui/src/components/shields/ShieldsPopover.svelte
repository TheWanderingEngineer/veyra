<script lang="ts">
  // The Shields indicator's popover (lazily loaded by ShieldsButton, SHLD-008/SHLD-011): Shields on/off and the
  // level for the active tab's site, its blocked count, a one-click "site broken" escape hatch and a link to the
  // settings. Changes go through shields.setSite (docs/bridge/shields.md); the button keeps the returned state.
  import { onMount } from 'svelte';
  import { dismissible } from '../../lib/dismiss';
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

  async function setLevel(select: HTMLSelectElement): Promise<void> {
    // No automatic reload: arrow keys on a closed <select> fire a change per step.
    if (await set({ level: select.value as SiteLevel })) needsReload = true;
    else select.value = data.siteLevel;
  }

  function reload(): void {
    needsReload = false;
    void send('nav.reload', {});
  }

  function settings(): void {
    void send('tabs.new', { url: 'veyra://settings/#shields' });
    onclose();
  }
</script>

<div class="pop" role="dialog" aria-labelledby="shields-host" tabindex="-1" bind:this={panel}>
  <h2 id="shields-host" title={data.host}>{data.host}</h2>
  <label class="line">
    <span>Shields for this site</span>
    <input class="switch" type="checkbox" role="switch" checked={data.siteEnabled} disabled={busy} onchange={(e) => toggle(e.currentTarget)} />
  </label>
  <p class="count" aria-live="polite">
    {#if data.level === 'off'}
      {data.siteEnabled ? 'Shields are off (global setting)' : 'Shields are off for this site'}
    {:else}
      <strong>{data.blocked}</strong> blocked on this page
    {/if}
  </p>
  <label class="line">
    <span>Level</span>
    <select disabled={busy || !data.siteEnabled} onchange={(e) => setLevel(e.currentTarget)}>
      <option value="default" selected={data.siteLevel === 'default'}>Default ({NAMES[data.globalLevel]})</option>
      <option value="standard" selected={data.siteLevel === 'standard'}>Standard</option>
      <option value="aggressive" selected={data.siteLevel === 'aggressive'}>Aggressive</option>
    </select>
  </label>
  {#if needsReload}
    <button type="button" class="link" onclick={reload}>Reload the page to apply</button>
  {/if}
  {#if data.private}<p class="note">Private window: changes are not saved.</p>{/if}
  {#if message}<p class="note warn" role="alert">{message}</p>{/if}
  {#if data.siteEnabled}
    <button type="button" class="broken" disabled={busy} onclick={broken}>Site broken? Turn Shields off for this site</button>
  {/if}
  <button type="button" class="link" onclick={settings}>Shields settings</button>
</div>

<style>
  .pop {
    position: absolute;
    z-index: 10;
    top: calc(100% + var(--space-1));
    right: var(--space-2);
    left: var(--space-2);
    display: grid;
    /* minmax(0, ...): children shrink to the panel instead of growing it past its edges (a long <select> option
       or button label in the narrow sidebar). */
    grid-template-columns: minmax(0, 1fr);
    gap: var(--space-2);
    max-width: 320px;
    margin-left: auto;
    padding: var(--space-3);
    border: var(--border-w) solid var(--border-strong);
    border-radius: var(--radius-lg);
    background: var(--surface);
    box-shadow: var(--shadow-popover);
  }
  .pop:focus-visible {
    outline: none; /* The panel itself takes focus on open; its controls show the ring. */
  }
  h2 {
    margin: 0;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
    font-size: var(--text-md);
    font-weight: var(--weight-semibold);
  }
  .line {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: var(--space-2);
    font-size: var(--text-sm);
  }
  .count,
  .note {
    margin: 0;
    color: var(--text-secondary);
    font-size: var(--text-sm);
  }
  .count strong {
    color: var(--text-primary);
    font-weight: var(--weight-semibold);
  }
  .note {
    font-size: var(--text-xs);
  }
  .warn {
    color: var(--warning);
  }
  select {
    flex: 0 1 auto;
    min-width: 0;
    max-width: 100%;
    text-overflow: ellipsis;
    height: 26px;
    padding: 0 var(--space-1);
    border: var(--border-w) solid var(--border-strong);
    border-radius: var(--radius-md);
    background: var(--surface);
    font-size: var(--text-sm);
  }
  select:disabled {
    color: var(--text-disabled);
  }
  button {
    min-height: 26px;
    padding: var(--space-1) var(--space-2);
    overflow-wrap: anywhere;
    border-radius: var(--radius-md);
    font-size: var(--text-sm);
    text-align: left;
  }
  button:hover:not(:disabled) {
    background: var(--surface-pressed);
  }
  .broken {
    border: var(--border-w) solid var(--border-strong);
  }
  .broken:disabled {
    color: var(--text-disabled);
  }
  .link {
    color: var(--accent);
  }
  .switch {
    appearance: none;
    position: relative;
    flex: none;
    width: 32px;
    height: 18px;
    margin: 0;
    border-radius: var(--radius-full);
    background: var(--border-strong);
    transition: background-color var(--motion-micro) var(--ease-standard);
  }
  .switch::after {
    content: '';
    position: absolute;
    top: 2px;
    left: 2px;
    width: 14px;
    height: 14px;
    border-radius: 50%;
    background: var(--surface);
    box-shadow: 0 1px 2px rgb(0 0 0 / 0.25);
    transition: transform var(--motion-standard) var(--ease-standard);
  }
  .switch:checked {
    background: var(--accent);
  }
  .switch:checked::after {
    transform: translateX(14px);
  }
  .switch:disabled {
    opacity: 0.5;
  }
</style>
