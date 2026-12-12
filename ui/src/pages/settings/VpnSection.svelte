<script lang="ts">
  // VPN section of veyra://settings/#vpn (VPN-001..VPN-012, docs/bridge/vpn.md): on/off and the connection, the
  // imported WireGuard locations (import by file, zip, drop or paste; rename, country, favorite, replace, remove),
  // where Veyra uses the VPN (normal / private windows) and the sites that always go direct. A lazy chunk
  // (sections.ts); the shared VPN model and flags live in lib/vpn/.
  import { onMount } from 'svelte';
  import type { SectionProps } from './sections';
  import { api, onPageEvent } from './api';
  import StatePanel from '../../components/feedback/StatePanel.svelte';
  import Segmented from '../../lib/controls/Segmented.svelte';
  import Select from '../../lib/controls/Select.svelte';
  import Switch from '../../lib/controls/Switch.svelte';
  import Flag from '../../lib/vpn/Flag.svelte';
  import { countryName, countryOptions } from '../../lib/vpn/countries';
  import {
    bytesText,
    durationText,
    parseImport,
    parseList,
    parseLocation,
    parseStatus,
    placeText,
    readConfigFiles,
    stateText,
    type Location,
    type LocationList,
    type Scope,
    type Status,
  } from '../../lib/vpn/model';

  let { say }: SectionProps = $props();

  let status = $state.raw<Status | null>(null);
  let list = $state.raw<LocationList | null>(null);
  let failed = $state(false);
  let busy = $state(false);
  let dragging = $state(false);
  let pasting = $state(false);
  let pasteText = $state('');
  let problems = $state.raw<{ file: string; error: string }[]>([]);
  let editing = $state<string | null>(null);
  let draftName = $state('');
  let draftCity = $state('');
  let confirmRemove = $state<string | null>(null);
  let bypassInput = $state('');
  let bypassError = $state('');
  let now = $state(Date.now());
  let filePicker: HTMLInputElement;
  let replacePicker: HTMLInputElement;
  let replaceId = '';
  const message = (e: unknown) => (e instanceof Error ? e.message : String(e));
  const isMac = typeof navigator !== 'undefined' && /Mac/.test(navigator.platform);
  const COUNTRIES = [{ value: '', label: 'Not set' }, ...countryOptions()];

  async function load(): Promise<void> {
    try {
      const [s, l] = await Promise.all([api.call('vpn.status'), api.call('vpn.list')]);
      status = parseStatus(s);
      list = parseList(l);
      failed = false;
    } catch {
      failed = true;
    }
  }

  onMount(() => {
    void load();
    const watch = () => {
      if (document.visibilityState === 'visible') void api.call('vpn.watch').catch(() => {});
      now = Date.now();
    };
    watch();
    const timer = setInterval(watch, 10000);
    const off = onPageEvent((e) => {
      if (e.event === 'vpn.changed') {
        try {
          status = parseStatus(e.data);
        } catch {
          /* keep */
        }
        if (list && status && (status.count !== list.locations.length || status.enabled !== list.enabled)) void reloadList();
      } else if (e.event === 'vpn.stats' && status) {
        const id = typeof e.data.location === 'string' ? e.data.location : '';
        const rx = Number(e.data.rx) || 0;
        const tx = Number(e.data.tx) || 0;
        if (status.normal.location === id) status = { ...status, normal: { ...status.normal, rx, tx } };
        now = Date.now();
      }
    });
    return () => {
      clearInterval(timer);
      off();
    };
  });

  async function reloadList(): Promise<void> {
    try {
      list = parseList(await api.call('vpn.list'));
    } catch {
      /* the next change tries again */
    }
  }

  async function set(args: Record<string, unknown>): Promise<boolean> {
    try {
      status = parseStatus(await api.call('vpn.set', args));
      await reloadList();
      return true;
    } catch (e) {
      say(`Could not change the VPN: ${message(e)}`, true);
      return false;
    }
  }

  async function importFiles(files: { name: string; text: string }[]): Promise<void> {
    if (!files.length) {
      say('No WireGuard files found (.conf, or a .zip of them).', true);
      return;
    }
    busy = true;
    try {
      const r = parseImport(await api.call('vpn.import', { files }));
      problems = r.results.filter((x) => !x.ok).map((x) => ({ file: x.file, error: x.error }));
      if (r.added) say(r.added === 1 ? 'Location added.' : `${r.added} locations added.`);
      else if (problems.length) say('Nothing was imported.', true);
      await load();
      // A location Veyra could not place: open it, so its country can be chosen right away.
      const unplaced = r.results.find((x) => x.ok && x.location && !x.location.country);
      if (unplaced?.location && r.added === 1) startEdit(unplaced.location);
    } catch (e) {
      say(`Import failed: ${message(e)}`, true);
    } finally {
      busy = false;
    }
  }

  async function onPick(e: Event): Promise<void> {
    const input = e.currentTarget as HTMLInputElement;
    const files = Array.from(input.files ?? []);
    input.value = '';
    try {
      await importFiles(await readConfigFiles(files));
    } catch (err) {
      say(message(err), true);
    }
  }

  async function onDrop(e: DragEvent): Promise<void> {
    e.preventDefault();
    dragging = false;
    const files = Array.from(e.dataTransfer?.files ?? []);
    if (files.length) {
      try {
        await importFiles(await readConfigFiles(files));
      } catch (err) {
        say(message(err), true);
      }
      return;
    }
    const text = e.dataTransfer?.getData('text/plain') ?? '';
    if (text.includes('[Interface]')) await importFiles([{ name: 'pasted', text }]);
  }

  async function submitPaste(): Promise<void> {
    if (!pasteText.trim()) return;
    await importFiles([{ name: 'pasted', text: pasteText }]);
    if (!problems.length) {
      pasteText = '';
      pasting = false;
    }
  }

  function startEdit(l: Location): void {
    editing = l.id;
    draftName = l.name;
    draftCity = l.city;
    confirmRemove = null;
  }

  async function update(id: string, patch: Record<string, unknown>): Promise<boolean> {
    try {
      const l = parseLocation(await api.call('vpn.update', { id, ...patch }));
      if (l && list) list = { ...list, locations: list.locations.map((x) => (x.id === id ? l : x)) };
      return true;
    } catch (e) {
      say(`Could not change the location: ${message(e)}`, true);
      return false;
    }
  }

  async function saveText(l: Location): Promise<void> {
    const patch: Record<string, unknown> = {};
    if (draftName.trim() && draftName.trim() !== l.name) patch.name = draftName.trim();
    if (draftCity.trim() !== l.city) patch.city = draftCity.trim();
    if (Object.keys(patch).length) await update(l.id, patch);
  }

  async function remove(l: Location): Promise<void> {
    try {
      list = parseList(await api.call('vpn.remove', { id: l.id }));
      editing = null;
      confirmRemove = null;
      say(`${l.name} removed. Its keys were deleted from this device.`);
      status = parseStatus(await api.call('vpn.status'));
    } catch (e) {
      say(`Could not remove it: ${message(e)}`, true);
    }
  }

  function replace(l: Location): void {
    replaceId = l.id;
    replacePicker.click();
  }

  async function onReplace(e: Event): Promise<void> {
    const input = e.currentTarget as HTMLInputElement;
    const file = input.files?.[0];
    input.value = '';
    if (!file || !replaceId) return;
    try {
      const [conf] = await readConfigFiles([file]);
      if (!conf) throw new Error('Not a WireGuard file.');
      const l = parseLocation(await api.call('vpn.replace', { id: replaceId, text: conf.text }));
      if (l && list) list = { ...list, locations: list.locations.map((x) => (x.id === l.id ? l : x)) };
      say('New keys saved. The old ones were replaced.');
    } catch (err) {
      say(`Could not replace it: ${message(err)}`, true);
    }
  }

  async function setBypass(entries: string[]): Promise<void> {
    try {
      const r = (await api.call('vpn.setBypass', { entries })) as { entries?: unknown; rejected?: unknown };
      const rejected = Array.isArray(r.rejected) ? r.rejected : [];
      bypassError = rejected.length ? String((rejected[0] as { error?: unknown }).error ?? 'Not a site name or address.') : '';
      await reloadList();
      if (!rejected.length) bypassInput = '';
    } catch (e) {
      say(`Could not save the list: ${message(e)}`, true);
    }
  }

  const locations = $derived(
    [...(list?.locations ?? [])].sort(
      (a, b) =>
        Number(b.favorite) - Number(a.favorite) ||
        countryName(a.country || 'ZZ').localeCompare(countryName(b.country || 'ZZ')) ||
        a.name.localeCompare(b.name, undefined, { numeric: true }),
    ),
  );
  const normal = $derived(status?.normal);
  const place = (c: string, city: string, name: string) => placeText(c, city, name, countryName);
  const summary = $derived.by(() => {
    if (!status || !normal) return '';
    if (!status.enabled) return list?.locations.length ? 'Off. Pages load directly.' : 'Import a WireGuard file to start.';
    if (!normal.on) return status.scope === 'private' ? 'On for private windows only.' : 'On.';
    const bits = [stateText(normal), place(normal.country, normal.city, normal.name)];
    if (normal.state === 'connected' && normal.rtt) bits.push(`${normal.rtt} ms`);
    return bits.join(' · ');
  });
  const SCOPES: readonly (readonly [Scope, string])[] = [
    ['normal', 'Normal windows'],
    ['private', 'Private windows'],
    ['all', 'Both'],
  ];
  const locationOptions = $derived(
    locations.map((l) => ({ value: l.id, label: `${l.name} (${place(l.country, l.city, '') || 'no country'})` })),
  );
  const privateOptions = $derived([{ value: '', label: 'Same as normal windows' }, ...locationOptions]);
</script>

<input bind:this={filePicker} type="file" accept=".conf,.zip,text/plain,application/zip" multiple hidden onchange={onPick} />
<input bind:this={replacePicker} type="file" accept=".conf,text/plain" hidden onchange={onReplace} />

{#if failed}
  <div class="card"><div class="row"><StatePanel compact kind="error" title="VPN settings are not available." action={{ label: 'Try again', run: load }} /></div></div>
{:else if !status || !list}
  <div class="card"><div class="row"><StatePanel compact kind="loading" /></div></div>
{:else}
  <div class="card vpn-main" id="vpn-on" data-state={status.enabled && normal?.on ? normal.state : 'off'}>
    <div class="row">
      <span class="vpn-flag"><Flag code={status.enabled && normal?.on ? normal.country : ''} size={30} /></span>
      <div class="text">
        <label class="label" for="vpn-switch">Use the VPN</label>
        <span class="hint vpn-state" aria-live="polite"><i class="dot" aria-hidden="true"></i>{summary}</span>
      </div>
      <Switch
        id="vpn-switch"
        checked={status.enabled}
        disabled={!list.locations.length || busy}
        onchange={(on) => void set({ enabled: on })}
      />
    </div>
    {#if status.enabled && normal?.on && normal.state === 'connected'}
      <div class="row vpn-stats">
        <span><b>{bytesText(normal.rx)}</b> down</span>
        <span><b>{bytesText(normal.tx)}</b> up</span>
        {#if normal.since}<span>for <b>{durationText(now - normal.since)}</b></span>{/if}
      </div>
    {/if}
    {#if status.enabled && normal?.on && (normal.state === 'failed' || normal.state === 'reconnecting') && normal.error}
      <div class="row">
        <span class="hint error">{normal.error} While the VPN is on, nothing loads outside it.</span>
        <button class="button small" type="button" onclick={() => void api.call('vpn.reconnect').catch(() => {})}>Try again</button>
      </div>
    {/if}
    {#if !status.available}
      <div class="row"><span class="hint warn">The VPN engine is missing from this copy of Veyra. Reinstall Veyra to use the VPN.</span></div>
    {/if}
  </div>

  <h3>Locations</h3>
  <div
    class="card vpn-drop"
    class:dragging
    id="vpn-locations"
    role="group"
    aria-label="Locations"
    ondragover={(e) => {
      e.preventDefault();
      dragging = true;
    }}
    ondragleave={(e) => {
      if (!(e.relatedTarget instanceof Node && e.currentTarget.contains(e.relatedTarget))) dragging = false;
    }}
    ondrop={onDrop}
  >
    {#if !locations.length}
      <div class="row column vpn-empty">
        <span class="label">Bring your own VPN</span>
        <span class="hint">
          Import the WireGuard files from your VPN provider (Mullvad, Proton VPN, IVPN, AirVPN, Windscribe) or your own
          server. Veyra places each file by its name and keeps its keys in {isMac ? 'the macOS Keychain' : 'the Windows Credential Manager'}.
        </span>
      </div>
    {:else}
      <ul class="vpn-list" aria-label="Imported locations">
        {#each locations as l (l.id)}
          {@const active = list.location === l.id}
          <li class:active class:open={editing === l.id}>
            <div class="vpn-loc">
              <Flag code={l.country} size={24} />
              <div class="text">
                <span class="label">{l.name}</span>
                <span class="hint">
                  {place(l.country, l.city, '') || 'Country not set'}{l.rtt ? ` · ${l.rtt} ms` : ''}
                </span>
              </div>
              <button
                class="icon-btn star"
                class:on={l.favorite}
                type="button"
                aria-pressed={l.favorite}
                aria-label="Favorite"
                title={l.favorite ? 'Remove from favorites' : 'Add to favorites'}
                onclick={() => void update(l.id, { favorite: !l.favorite })}
              >
                <svg viewBox="0 0 24 24" width="16" height="16" aria-hidden="true"><path d="m12 4 2.4 5 5.4.6-4 3.7 1.1 5.3L12 16l-4.9 2.6 1.1-5.3-4-3.7 5.4-.6z" /></svg>
              </button>
              {#if active}
                <span class="badge">In use</span>
              {:else}
                <button class="button small" type="button" onclick={() => void set({ location: l.id })}>Use</button>
              {/if}
              <button
                class="icon-btn"
                type="button"
                aria-expanded={editing === l.id}
                aria-label="Edit {l.name}"
                title="Edit"
                onclick={() => (editing === l.id ? (editing = null) : startEdit(l))}
              >
                <svg viewBox="0 0 24 24" width="16" height="16" aria-hidden="true"><path d="M6 12h.01M12 12h.01M18 12h.01" /></svg>
              </button>
            </div>
            {#if editing === l.id}
              <div class="vpn-edit">
                <label class="f">
                  <span>Name</span>
                  <input class="field" maxlength="60" bind:value={draftName} onblur={() => void saveText(l)} onkeydown={(e) => e.key === 'Enter' && void saveText(l)} />
                </label>
                <div class="f">
                  <span id="vpn-c-{l.id}">Country</span>
                  <Select labelledby="vpn-c-{l.id}" value={l.country} options={COUNTRIES} onchange={(c) => update(l.id, { country: c })} />
                </div>
                <label class="f">
                  <span>City</span>
                  <input class="field" maxlength="40" placeholder="Optional" bind:value={draftCity} onblur={() => void saveText(l)} onkeydown={(e) => e.key === 'Enter' && void saveText(l)} />
                </label>
                <dl class="vpn-facts">
                  <dt>Server</dt><dd class="mono">{l.host}:{l.port}</dd>
                  <dt>Addresses</dt><dd class="mono">{l.addresses.join(', ')}</dd>
                  <dt>DNS</dt><dd class="mono">{l.dns.join(', ')}</dd>
                  <dt>Keys</dt><dd>In the system keystore{l.presharedKey ? ', with a preshared key' : ''}</dd>
                </dl>
                <div class="vpn-acts">
                  <button class="button small" type="button" onclick={() => replace(l)}>Replace file…</button>
                  {#if confirmRemove === l.id}
                    <span class="hint">Remove {l.name} and delete its keys?</span>
                    <button class="button small danger" type="button" onclick={() => void remove(l)}>Remove</button>
                    <button class="button small" type="button" onclick={() => (confirmRemove = null)}>Cancel</button>
                  {:else}
                    <button class="button small" type="button" onclick={() => (confirmRemove = l.id)}>Remove…</button>
                  {/if}
                </div>
              </div>
            {/if}
          </li>
        {/each}
      </ul>
    {/if}
    {#if pasting}
      <div class="row column">
        <label class="label" for="vpn-paste">Paste a WireGuard configuration</label>
        <textarea
          id="vpn-paste"
          class="field mono"
          rows="7"
          spellcheck="false"
          autocomplete="off"
          placeholder={'[Interface]\nPrivateKey = …\nAddress = …\nDNS = …\n\n[Peer]\nPublicKey = …\nEndpoint = …\nAllowedIPs = 0.0.0.0/0, ::/0'}
          bind:value={pasteText}
        ></textarea>
        <div class="vpn-acts">
          <button class="button small primary" type="button" disabled={!pasteText.trim() || busy} onclick={submitPaste}>Import</button>
          <button class="button small" type="button" onclick={() => ((pasting = false), (pasteText = ''))}>Cancel</button>
        </div>
      </div>
    {/if}
    <div class="row vpn-import">
      <div class="vpn-acts">
        <button class="button small" class:primary={!locations.length} type="button" disabled={busy} onclick={() => filePicker.click()}>Import files…</button>
        {#if !pasting}<button class="button small" type="button" disabled={busy} onclick={() => (pasting = true)}>Paste…</button>{/if}
      </div>
      <span class="hint">{busy ? 'Importing…' : 'or drop .conf and .zip files here'}</span>
    </div>
    {#if problems.length}
      <div class="row column" role="alert">
        {#each problems as p (p.file + p.error)}
          <span class="hint error"><b>{p.file}</b>: {p.error}</span>
        {/each}
      </div>
    {/if}
  </div>

  <h3>Where Veyra uses it</h3>
  <div class="card" id="vpn-scope">
    <div class="row column">
      <div class="text">
        <span class="label" id="vpn-scope-label">Windows that use the VPN</span>
        <span class="hint">
          {#if status.defaultProfile}
            Private windows of every profile follow this choice.
          {:else}
            For this profile's windows. Private windows follow your Default profile's VPN settings.
          {/if}
        </span>
      </div>
      <Segmented name="vpn-scope" labelledby="vpn-scope-label" options={SCOPES} value={list.scope} onchange={(v) => void set({ scope: v })} />
    </div>
    {#if status.defaultProfile && list.scope !== 'normal' && locations.length > 1}
      <div class="row">
        <div class="text">
          <span class="label" id="vpn-private-label">Private windows' location</span>
          <span class="hint">Private windows can appear somewhere else than your normal ones.</span>
        </div>
        <Select labelledby="vpn-private-label" value={list.privateLocation} options={privateOptions} onchange={(v) => set({ privateLocation: v })} />
      </div>
    {/if}
  </div>

  <h3>Always direct</h3>
  <div class="card" id="vpn-bypass">
    <div class="row column">
      <span class="hint">
        This device, your local network (router, printers, NAS) and Tailscale (100.64.0.0/10, *.ts.net) never go
        through the VPN, so Veyra's own sync and updates keep working. Add sites that should not use it either.
      </span>
      {#if list.bypass.length}
        <ul class="list">
          {#each list.bypass as entry (entry)}
            <li>
              <span class="mono">{entry}</span>
              <button class="link-button" type="button" aria-label="Remove {entry}" onclick={() => void setBypass(list!.bypass.filter((x) => x !== entry))}>Remove</button>
            </li>
          {/each}
        </ul>
      {/if}
      <form
        class="add"
        onsubmit={(e) => {
          e.preventDefault();
          if (bypassInput.trim()) void setBypass([...list!.bypass, bypassInput.trim()]);
        }}
      >
        <input
          class="field"
          placeholder="example.com, *.corp.example or 192.0.2.0/24"
          aria-label="Site or address that skips the VPN"
          aria-invalid={bypassError ? 'true' : undefined}
          bind:value={bypassInput}
          oninput={() => (bypassError = '')}
        />
        <button class="button" type="submit" disabled={!bypassInput.trim() || list.bypass.length >= 50}>Add</button>
      </form>
      {#if bypassError}<span class="hint error" role="alert">{bypassError}</span>{/if}
    </div>
  </div>

  <div class="card vpn-note">
    <div class="row">
      <svg class="icon" viewBox="0 0 24 24" width="18" height="18" aria-hidden="true"><path d="M12 3.5 5.5 6v5.2c0 4 2.7 7.6 6.5 9.3 3.8-1.7 6.5-5.3 6.5-9.3V6z" /><path d="m9.2 12.2 1.9 1.9 3.8-3.9" /></svg>
      <span class="hint">
        Only Veyra's own traffic uses the VPN; other apps are not affected. While it is on, pages never load outside it
        (if the connection drops, they wait). Keys never leave this device and are never shown again. Claude and
        other agents can't use or change the VPN.
      </span>
    </div>
  </div>
{/if}

<style>
  .vpn-main .row:first-child {
    gap: var(--space-4);
  }
  .vpn-flag {
    display: grid;
    flex: none;
  }
  .vpn-state {
    display: inline-flex;
    align-items: center;
    gap: 6px;
  }
  .dot {
    flex: none;
    width: 7px;
    height: 7px;
    border-radius: var(--radius-full);
    background: var(--text-tertiary, var(--text-secondary));
    opacity: 0.6;
    transition: background-color var(--motion-standard) var(--ease-standard);
  }
  [data-state='connected'] .dot {
    background: var(--success, #2f9e6e);
    opacity: 1;
  }
  [data-state='connecting'] .dot,
  [data-state='reconnecting'] .dot {
    background: var(--warning);
    opacity: 1;
    animation: vpn-pulse 1.1s var(--ease-standard) infinite alternate;
  }
  [data-state='failed'] .dot {
    background: var(--danger);
    opacity: 1;
  }
  @keyframes vpn-pulse {
    to {
      opacity: 0.35;
    }
  }
  .vpn-stats {
    justify-content: flex-start;
    gap: var(--space-5);
    color: var(--text-secondary);
    font-size: var(--text-sm);
    font-variant-numeric: tabular-nums;
  }
  .vpn-stats b {
    color: var(--text-primary);
    font-weight: var(--weight-medium);
  }
  .vpn-drop {
    transition:
      box-shadow var(--motion-standard) var(--ease-standard),
      background-color var(--motion-standard) var(--ease-standard);
  }
  .vpn-drop.dragging {
    box-shadow: var(--rim), 0 0 0 2px var(--accent);
    background: color-mix(in oklab, var(--surface), var(--accent) 6%);
  }
  .vpn-empty {
    gap: var(--space-1);
  }
  .vpn-list {
    margin: 0;
    padding: 0;
    list-style: none;
  }
  .vpn-list li + li {
    border-top: var(--border-w) solid var(--border);
  }
  .vpn-list li.active {
    background: color-mix(in oklab, transparent, var(--accent) 5%);
  }
  .vpn-loc {
    display: flex;
    align-items: center;
    gap: var(--space-3);
    min-height: 52px;
    padding: var(--space-2) var(--st-pad);
  }
  .vpn-loc .text {
    flex: 1;
    min-width: 0;
  }
  .vpn-loc .label,
  .vpn-loc .hint {
    display: block;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .icon-btn {
    display: grid;
    flex: none;
    place-items: center;
    width: 28px;
    height: 28px;
    padding: 0;
    border: 0;
    border-radius: var(--radius-md);
    background: transparent;
    color: var(--text-secondary);
    cursor: pointer;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      color var(--motion-micro) var(--ease-standard);
  }
  .icon-btn:hover {
    background: var(--surface-pressed);
    color: var(--text-primary);
  }
  .icon-btn svg {
    fill: none;
    stroke: currentColor;
    stroke-width: 1.7;
    stroke-linecap: round;
    stroke-linejoin: round;
  }
  .icon-btn[aria-label^='Edit'] svg {
    stroke-width: 3;
  }
  .star.on {
    color: var(--warning, #c98a00);
  }
  .star.on svg {
    fill: currentColor;
  }
  .vpn-edit {
    display: grid;
    grid-template-columns: repeat(auto-fit, minmax(180px, 1fr));
    gap: var(--space-3);
    padding: 0 var(--st-pad) var(--space-4) calc(var(--st-pad) + 24px + var(--space-3));
  }
  .f {
    display: grid;
    gap: 4px;
    min-width: 0;
    font-size: var(--text-sm);
  }
  .f > span {
    color: var(--text-secondary);
  }
  .vpn-facts {
    display: grid;
    grid-column: 1 / -1;
    grid-template-columns: max-content 1fr;
    gap: 4px var(--space-4);
    margin: 0;
    padding: var(--space-3);
    border-radius: var(--st-radius-inner);
    background: var(--st-inset);
    font-size: var(--text-sm);
  }
  .vpn-facts dt {
    color: var(--text-secondary);
  }
  .vpn-facts dd {
    min-width: 0;
    margin: 0;
    overflow-wrap: anywhere;
  }
  .vpn-acts {
    display: flex;
    flex-wrap: wrap;
    grid-column: 1 / -1;
    align-items: center;
    gap: var(--space-2);
  }
  .vpn-import {
    flex-wrap: wrap;
    justify-content: flex-start;
    gap: var(--space-3);
  }
  textarea.mono {
    resize: vertical;
    font-size: var(--text-sm);
    line-height: 1.5;
  }
  .vpn-note .row {
    align-items: flex-start;
    gap: var(--space-3);
  }
  .vpn-note .icon {
    margin-top: 1px;
    color: var(--accent);
  }
  @media (prefers-reduced-motion: reduce) {
    .dot,
    .vpn-drop {
      animation: none;
      transition: none;
    }
  }
</style>
