<script lang="ts">
  // "Vault & Stash" of veyra://settings/#vault (VAULT_SPEC §12.5, STH-*, VLT-*), a lazy chunk (sections.ts): the
  // server and connection, the storage meter with its breakdown and the honest backup line, the Stash lifetime
  // (1 hour · 24 hours · 7 days · Custom 10 minutes … 30 days; shortening asks first with the count of items it would
  // delete, decision D-4), the Trash (Empty), and on this device the cache size (D-6), Clear cache and large transfers
  // on metered connections. Signed out: the page's hero. vault.status / stash.changed arrive through onPageEvent.
  import { onMount } from 'svelte';
  import Segmented from '../../lib/controls/Segmented.svelte';
  import Select from '../../lib/controls/Select.svelte';
  import StatePanel from '../../components/feedback/StatePanel.svelte';
  import type { DeviceSettings, VaultStatus } from '../../lib/vault-types';
  import { bytes } from '../../components/stash/bytes';
  import { ttlLabel } from '../../components/stash/format';
  import { connectionLine, storageLine } from '../vault/core';
  import { onPageEvent } from './api';
  import type { SectionProps } from './sections';
  import { CACHE_CHOICES, customSeconds, splitTtl, TTL_PRESETS, UNITS, vaultSettings as v } from './vaultApi';
  import { parseStatus } from '../vault/parse';

  let { say, show }: SectionProps = $props();

  let s = $state.raw<VaultStatus | null>(null);
  let d = $state.raw<DeviceSettings | null>(null);
  let failed = $state(false);
  let custom = $state(false);
  let amount = $state(24);
  let unit = $state(3600);
  /** A shorter lifetime waiting for "Delete them": seconds and how many items it deletes now. */
  let asking = $state.raw<{ seconds: number; n: number } | null>(null);
  let emptying = $state(false);
  const message = (e: unknown) => (e instanceof Error ? e.message.replace(/^.*?\(\d+\): (?:[a-z_]+: )?/, '') : String(e));

  async function load(): Promise<void> {
    try {
      s = await v.status();
      failed = false;
      if (s.state !== 'signed_out' && s.state !== 'private') d = await v.device().catch(() => null);
    } catch {
      failed = true;
    }
  }

  onMount(() => {
    void load();
    return onPageEvent((e) => {
      if (e.event === 'vault.status') {
        try {
          s = parseStatus(e.data);
        } catch {
          /* Keep the last one. */
        }
      } else if (e.event === 'stash.changed' && s && typeof e.data.ttlSeconds === 'number') s = { ...s, ttlSeconds: e.data.ttlSeconds };
    });
  });

  const ttl = $derived(s?.ttlSeconds ?? 86400);
  const preset = $derived(TTL_PRESETS.some(([x]) => x === ttl) && !custom ? ttl : 0);
  const line = $derived(s ? connectionLine(s) : null);
  const meter = $derived(storageLine(s?.usage ?? null));
  const on = $derived(!!s && s.state !== 'signed_out' && s.state !== 'private' && s.state !== 'unavailable');

  async function setTtl(seconds: number): Promise<void> {
    if (seconds === ttl) return;
    try {
      if (seconds < ttl) {
        const n = await v.previewTtl(seconds);
        if (n > 0) {
          asking = { seconds, n };
          return;
        }
      }
      await apply(seconds);
    } catch (e) {
      say(`Could not change the Stash lifetime: ${message(e)}`, true);
    }
  }
  async function apply(seconds: number): Promise<void> {
    asking = null;
    try {
      const got = await v.setTtl(seconds);
      if (s) s = { ...s, ttlSeconds: got || seconds };
      custom = false;
      say(`Stash items are now deleted after ${ttlLabel(got || seconds)}, on every device`);
    } catch (e) {
      say(`Could not change the Stash lifetime: ${message(e)}`, true);
    }
  }
  function choose(value: number): void {
    if (value === 0) {
      custom = true;
      ({ amount, unit } = splitTtl(ttl));
    } else {
      custom = false;
      void setTtl(value);
    }
  }
  const customValue = $derived(customSeconds(amount, unit));

  async function setDevice(p: { cacheLimit?: number; meteredLarge?: 'wait' | 'allow' }): Promise<void> {
    try {
      await v.setDevice(p);
      if (d) d = { ...d, ...p };
    } catch (e) {
      say(`Could not change the setting: ${message(e)}`, true);
    }
  }
  async function clearCache(): Promise<void> {
    try {
      await v.clearCache();
      if (d) d = { ...d, cacheBytes: 0 };
      say('Vault cache cleared on this device');
    } catch (e) {
      say(`Could not clear the cache: ${message(e)}`, true);
    }
  }
  async function emptyTrash(): Promise<void> {
    emptying = false;
    try {
      const n = await v.emptyTrash();
      say(n ? `Trash emptied: ${n} item${n === 1 ? '' : 's'} deleted forever` : 'The Trash was already empty');
      void load();
    } catch (e) {
      say(`Could not empty the Trash: ${message(e)}`, true);
    }
  }
  const openVault = () => v.openVault().catch((e) => say(`Could not open the Vault: ${message(e)}`, true));
</script>

{#if failed}
  <div class="card"><div class="row"><StatePanel compact kind="error" title="Vault settings are not available in this build." action={{ label: 'Try again', run: load }} /></div></div>
{:else if !s}
  <div class="card"><div class="row"><StatePanel compact kind="loading" /></div></div>
{:else if s.state === 'signed_out' || s.state === 'private'}
  <div class="card">
    <div class="row hero">
      <svg viewBox="0 -5 177 150" width="40" height="34" aria-hidden="true"><path class="fb" d="M125.5-5h50.6l-58.4 139.4-25.2-60.4z" /><path class="ff" d="M0-5h50.5l62.8 150H62.8z" /></svg>
      <div class="text">
        <span class="label">{s.state === 'private' ? "The Vault isn't available in private windows" : 'Your Vault lives on your own server'}</span>
        <span class="hint">{s.state === 'private' ? 'Open settings from a normal window.' : 'Sign in to Veyra Sync to use the Vault and the Stash.'}</span>
      </div>
      {#if s.state === 'signed_out'}<a class="button primary" href="#sync">Open Sync settings</a>{/if}
    </div>
  </div>
{:else}
  <div class="card">
    {#if show('vault-server')}
      <div class="row" id="vault-server">
        <div class="text">
          <span class="label">Server</span>
          <span class="hint conn {line?.tone}"><span class="dot" aria-hidden="true"></span>{s.state === 'unavailable' ? "Your server doesn't have the Vault yet (veyra-sync 0.3.0 or newer)" : (line?.text ?? '')}</span>
        </div>
        {#if on}<button class="button" type="button" onclick={() => v.syncNow().then(() => say('Syncing the Vault'), (e) => say(message(e), true))}>Sync now</button>{/if}
        <button class="button" type="button" onclick={openVault}>Open Vault</button>
      </div>
    {/if}
    {#if on && s.usage && show('vault-storage')}
      <div class="row column" id="vault-storage">
        <div class="meter-head">
          <span class="label">Storage</span>
          <span class="hint" title={meter.hint}>{meter.text}</span>
        </div>
        <div class="bar" class:warn={meter.warn} role="meter" aria-label="Server storage used" aria-valuemin="0" aria-valuemax="100" aria-valuenow={Math.round(meter.ratio * 100)} aria-valuetext={meter.text}>
          {#each [['f', s.usage.vaultBytes], ['t', s.usage.trashBytes], ['v', s.usage.versionsBytes], ['s', s.usage.stashBytes]] as [k, n] (k)}
            <span class="seg-{k}" style:width="{s.usage.capacityBytes ? (Number(n) / s.usage.capacityBytes) * 100 : 0}%"></span>
          {/each}
        </div>
        <ul class="legend">
          <li><span class="sw seg-f"></span>Files {bytes(s.usage.vaultBytes)}</li>
          <li><span class="sw seg-t"></span>Trash {bytes(s.usage.trashBytes)}</li>
          <li><span class="sw seg-v"></span>Earlier versions {bytes(s.usage.versionsBytes)}</li>
          <li><span class="sw seg-s"></span>Stash {bytes(s.usage.stashBytes)}</li>
        </ul>
        <p class="hint">{meter.hint} Server backup: database only (files are not backed up yet).</p>
        {#if s.storageFull}<p class="hint warn">Server storage is full: uploads wait. Empty the Trash or raise the limit.</p>{/if}
      </div>
    {/if}
  </div>

  {#if on}
    <h3>Stash</h3>
    <div class="card">
      {#if show('stash-lifetime')}
        <div class="row column" id="stash-lifetime">
          <div class="line">
            <div class="text">
              <span class="label" id="ttl-l">Delete items after</span>
              <span class="hint">For every device of your account. Changing it applies to the items already there.</span>
            </div>
            <Segmented name="stash-ttl" labelledby="ttl-l" options={[...TTL_PRESETS, [0, 'Custom…']]} value={custom || !preset ? 0 : preset} onchange={choose} />
          </div>
          {#if custom || !preset}
            <div class="custom">
              <input class="field num" type="number" min="1" max="720" step="1" bind:value={amount} aria-label="Amount" aria-invalid={customValue === null} />
              <Select label="Unit" value={unit} options={UNITS.map(([value, label]) => ({ value, label }))} onchange={(u) => (unit = u)} />
              <button class="button" type="button" disabled={customValue === null || customValue === ttl} onclick={() => customValue && setTtl(customValue)}>Apply</button>
              <span class="hint" class:warn={customValue === null}>{customValue === null ? 'Between 10 minutes and 30 days.' : `Now: ${ttlLabel(ttl)}`}</span>
            </div>
          {/if}
          {#if asking}
            <div class="ask" role="alert">
              <span>{asking.n === 1 ? '1 item is' : `${asking.n} items are`} older than {ttlLabel(asking.seconds)} and will be deleted now, on every device.</span>
              <button class="button danger" type="button" onclick={() => apply(asking!.seconds)}>Delete {asking.n === 1 ? 'it' : 'them'}</button>
              <button class="button" type="button" onclick={() => (asking = null)}>Cancel</button>
            </div>
          {/if}
        </div>
      {/if}
    </div>

    <h3>Trash</h3>
    <div class="card">
      <div class="row" id="vault-trash">
        <div class="text">
          <span class="label">Deleted forever after 30 days</span>
          <span class="hint">{s.trashCount ? `${s.trashCount} item${s.trashCount === 1 ? '' : 's'} in the Trash.` : 'The Trash is empty.'}</span>
        </div>
        {#if emptying}
          <button class="button danger" type="button" onclick={emptyTrash}>Delete forever</button>
          <button class="button" type="button" onclick={() => (emptying = false)}>Cancel</button>
        {:else}
          <button class="button" type="button" disabled={!s.trashCount} onclick={() => (emptying = true)}>Empty Trash…</button>
        {/if}
      </div>
    </div>

    <h3>On this device</h3>
    <div class="card">
      {#if d && show('vault-cache')}
        <div class="row" id="vault-cache">
          <div class="text">
            <span class="label" id="cache-l">Cache size</span>
            <span class="hint">Encrypted copies of what you opened, so it opens fast and offline. {bytes(d.cacheBytes)} used.</span>
          </div>
          <Segmented name="vault-cache" labelledby="cache-l" options={CACHE_CHOICES} value={d.cacheLimit as (typeof CACHE_CHOICES)[number][0]} onchange={(c) => setDevice({ cacheLimit: c })} />
          <button class="button" type="button" disabled={!d.cacheBytes} onclick={clearCache}>Clear</button>
        </div>
      {/if}
      {#if d && show('vault-metered')}
        <div class="row" id="vault-metered">
          <div class="text">
            <span class="label" id="met-l">Large transfers on metered connections</span>
            <span class="hint">Files over 50 MB wait for a connection that isn't metered, unless allowed.</span>
          </div>
          <Segmented name="vault-metered" labelledby="met-l" options={[['wait', 'Wait'], ['allow', 'Allow']]} value={d.meteredLarge} onchange={(m) => setDevice({ meteredLarge: m })} />
        </div>
      {/if}
      {#if d}
        <div class="row">
          <div class="text">
            <span class="label">Downloads</span>
            <span class="hint mono">{d.downloadsDir || 'The Downloads folder'}</span>
          </div>
          <a class="link-button" href="#download-folder">Change</a>
        </div>
      {/if}
    </div>
  {/if}
{/if}

<style>
  .hero svg .fb {
    fill: var(--fold-back);
  }
  .hero svg .ff {
    fill: var(--fold-front);
  }
  .conn {
    display: inline-flex;
    align-items: center;
    gap: var(--space-2);
  }
  .dot {
    width: 7px;
    height: 7px;
    border-radius: var(--radius-full);
    background: var(--group-green);
  }
  .busy .dot {
    background: var(--accent);
  }
  .off .dot {
    background: transparent;
    box-shadow: inset 0 0 0 1.5px var(--text-secondary);
  }
  .warn .dot {
    background: var(--warning);
  }
  .meter-head,
  .line {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: var(--space-4);
  }
  .bar {
    display: flex;
    height: 8px;
    border-radius: var(--radius-full);
    background: var(--skeleton);
    overflow: hidden;
  }
  .bar span {
    min-width: 0;
    height: 100%;
  }
  .seg-f {
    background: var(--accent);
  }
  .seg-t {
    background: var(--fold-back);
  }
  .seg-v {
    background: color-mix(in oklab, var(--accent) 45%, var(--surface));
  }
  .seg-s {
    background: var(--group-cyan);
  }
  .bar.warn .seg-f {
    background: var(--warning);
  }
  .legend {
    display: flex;
    flex-wrap: wrap;
    gap: var(--space-1) var(--space-4);
    margin: 0;
    padding: 0;
    color: var(--text-secondary);
    font-size: var(--text-sm);
    list-style: none;
  }
  .legend li {
    display: inline-flex;
    align-items: center;
    gap: 6px;
  }
  .sw {
    width: 10px;
    height: 10px;
    border-radius: 3px;
  }
  .custom,
  .ask {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: var(--space-2);
  }
  .num {
    width: 84px;
  }
  .ask {
    padding: var(--space-3);
    border-radius: var(--st-radius-inner);
    background: color-mix(in oklab, var(--warning) 10%, transparent);
  }
  .ask span {
    flex: 1 1 260px;
  }
  @media (forced-colors: active) {
    .bar span,
    .sw,
    .dot {
      forced-color-adjust: none;
      background: Highlight;
    }
  }
</style>
