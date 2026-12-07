<script lang="ts">
  // The Sync section of veyra://settings/ (SYNC-*, docs/SYNC_ACCOUNTS_SPEC.md): account card and status ("Synced 2
  // min ago", errors), Sync now, per-profile "Sync this profile" with per-type switches, devices (add, remove),
  // account actions (change password, rotate keys, recovery kit, sign out, delete), metered networks, and a link to
  // veyra://sync-internals/ (sync details).
  // Lazily loaded (sections.ts); sync.changed arrives through onPageEvent. Dialogs: SyncDialog.svelte (lazy).
  import Switch from '../../lib/controls/Switch.svelte';
  import Checkbox from '../../lib/controls/Checkbox.svelte';
  import Radio from '../../lib/controls/Radio.svelte';
  import { onMount, type Component } from 'svelte';
  import type { SectionProps } from './sections';
  import { api, onPageEvent } from './api';
  import { prefs } from './prefs.svelte';
  import StatePanel from '../../components/feedback/StatePanel.svelte';
  import {
    ago,
    parseStatus,
    platformName as platform,
    reason,
    sync,
    TYPES,
    type Device,
    type DialogMode,
    type MeteredMode,
    type SyncProfile,
    type SyncStatus,
  } from './syncApi';

  let { say }: SectionProps = $props();

  let s = $state.raw<SyncStatus | null>(null);
  let failed = $state(false);
  let devices = $state.raw<Device[] | null>(null);
  let devicesError = $state('');
  /** The device the 'remove' dialog is about. */
  let removing = $state.raw<Device | null>(null);
  let serverDraft: string | null = $state(null);
  let busy = $state(false);
  let dialogMode: DialogMode | null = $state(null);
  let Dialog: Component<any> | null = $state(null);
  let confirmSignOut = $state(false);
  let now = $state(Date.now());

  async function load(): Promise<void> {
    try {
      s = await sync.get();
      failed = false;
    } catch {
      failed = s === null;
    }
  }

  async function loadDevices(): Promise<void> {
    if (!s || !s.deviceId) return;
    try {
      devices = await sync.devices();
      devicesError = '';
    } catch (e) {
      devicesError = reason(e);
    }
  }

  onMount(() => {
    void load().then(() => {
      void loadDevices();
      // A recovery kit that was never confirmed (the page closed or Veyra restarted) comes back.
      if (s?.recoveryKitPending && s.flow.step !== 'recovery_kit') void open('kit');
      else if (s && s.flow.kind && s.flow.step !== 'done' && s.flow.step !== 'error') resume(s);
    });
    const tick = setInterval(() => (now = Date.now()), 30_000);
    const off = onPageEvent((e) => {
      if (e.event === 'sync.changed') {
        try {
          const before = s;
          s = parseStatus(e.data);
          if (before && !before.deviceId && s.deviceId) void loadDevices();
          if (before && before.deviceId && !s.deviceId) devices = null;
        } catch {
          /* Malformed event: keep the current state. */
        }
      } else if (e.event === 'sync.devicesChanged') {
        void loadDevices();
      }
    });
    return () => {
      off();
      clearInterval(tick);
    };
  });

  /** Reopens the dialog of a flow that runs in the browser (page reloaded). */
  function resume(st: SyncStatus): void {
    const map: Record<string, DialogMode> = {
      register: 'register',
      signin: 'signin',
      recover: 'recover',
      change_password: 'change',
      pair_show: 'pairShow',
      pair_join: 'pairJoin',
      delete: 'delete',
      rotate: 'rotate',
    };
    const m = map[st.flow.kind];
    if (m) void open(m);
  }

  async function open(mode: DialogMode): Promise<void> {
    if (!Dialog) Dialog = (await import('./SyncDialog.svelte')).default as Component<any>;
    dialogMode = mode;
  }

  function onDialogClose(message: string | null): void {
    dialogMode = null;
    removing = null;
    if (message) say(message);
    void load().then(loadDevices);
  }

  async function run<T>(f: () => Promise<T>, failure: string): Promise<T | null> {
    busy = true;
    try {
      return await f();
    } catch (e) {
      say(`${failure}: ${reason(e)}`, true);
      return null;
    } finally {
      busy = false;
    }
  }

  async function syncNow(): Promise<void> {
    const r = await run(sync.syncNow, 'Could not sync');
    if (r) s = r;
  }

  async function saveServer(e: SubmitEvent): Promise<void> {
    e.preventDefault();
    const url = (serverDraft ?? '').trim();
    const r = await run(() => sync.setServer(url), 'Could not save the server');
    if (r) {
      s = r;
      serverDraft = null;
      say('Sync server saved');
    }
  }

  async function setProfile(p: SyncProfile, enabled: boolean, types: string[], revert?: () => void): Promise<void> {
    const r = await run(() => sync.setProfileSync(p.dir, enabled, types), `Could not change ${p.name}`);
    if (r) s = r;
    else revert?.();
  }

  // SYNC-011: other devices' tabs under this window's tabs (pref synctabs.sidebar, docs/bridge/synctabs.md).
  const sidebarPref = $derived(prefs.get('synctabs.sidebar'));
  async function setSidebar(input: HTMLInputElement): Promise<void> {
    const on = input.checked;
    try {
      await api.call('synctabs.setSidebar', { show: on });
      prefs.apply('synctabs.sidebar', on);
    } catch (e) {
      input.checked = !on;
      say(`Could not change the setting: ${reason(e)}`, true);
    }
  }

  // SYNC-019: the universal clipboard also shares copies made in other apps (pref clipshare.otherApps,
  // docs/bridge/clipshare.md).
  const otherAppsPref = $derived(prefs.get('clipshare.otherApps'));
  async function setOtherApps(input: HTMLInputElement): Promise<void> {
    const on = input.checked;
    try {
      await api.call('clipshare.setOtherApps', { on });
      prefs.apply('clipshare.otherApps', on);
    } catch (e) {
      input.checked = !on;
      say(`Could not change the setting: ${reason(e)}`, true);
    }
  }

  function toggleType(p: SyncProfile, type: string, on: boolean, input: HTMLInputElement): void {
    const types = on ? [...new Set([...p.types, type])] : p.types.filter((t) => t !== type);
    void setProfile(p, p.enabled, types, () => (input.checked = !on));
  }

  async function signOut(): Promise<void> {
    confirmSignOut = false;
    const serverError = await run(sync.signOut, 'Could not sign out');
    if (serverError === null) return;
    say(serverError ? `Signed out on this device (the server was not told: ${serverError})` : 'Signed out of sync');
    devices = null;
    void load();
  }

  /** Asks first (SyncDialog 'remove'): remove only, or remove and rotate the keys (lock the device out). */
  function remove(d: Device): void {
    removing = d;
    void open('remove');
  }

  async function setMetered(mode: MeteredMode): Promise<void> {
    const r = await run(() => sync.setMeteredMode(mode), 'Could not change the setting');
    if (r) s = r;
  }

  const METERED: [MeteredMode, string][] = [
    ['all', 'Everything'],
    ['except_history', 'Everything except history (default)'],
    ['none', 'Nothing'],
  ];

  const signedIn = $derived(!!s?.deviceId);
  const statusLine = $derived.by(() => {
    if (!s) return '';
    void now;
    switch (s.state) {
      case 'syncing':
        return 'Syncing…';
      case 'ok':
        return s.lastSync ? `Synced ${ago(s.lastSync)}` : 'Up to date';
      case 'offline':
        return 'Offline: changes are kept and sent later';
      case 'error':
        return s.message || 'Sync stopped because of an error';
      case 'removed':
        return 'This device was removed from sync';
      case 'loading':
        return 'Starting…';
      default:
        return 'Not signed in';
    }
  });
</script>

{#if !s}
  <div class="card">
    <div class="row">
      {#if failed}
        <StatePanel compact kind="error" title="Sync is not available in this build." />
      {:else}
        <StatePanel compact kind="loading" />
      {/if}
    </div>
  </div>
{:else if !signedIn}
  <div class="card">
    <div class="row" id="sync-account">
      <div class="text">
        <span class="label" class:warning={s.state === 'removed'}>{s.state === 'removed' ? 'This device was removed from sync' : 'Sync is off'}</span>
        <span class="hint">
          Sync your profiles, bookmarks, history, open tabs, settings, passwords and reading list between your devices through your own
          server. Everything is end-to-end encrypted: the server never sees your data or your password.
        </span>
        {#if s.message && s.state !== 'removed'}<span class="hint warning">{s.message}</span>{/if}
      </div>
    </div>
    <div class="row">
      <div class="text"><span class="label">New to sync?</span><span class="hint">Create an account with a username and password.</span></div>
      <button class="button primary" type="button" onclick={() => open('register')}>Create account</button>
    </div>
    <div class="row">
      <div class="text"><span class="label">Already have an account?</span><span class="hint">Sign in on this device, or use a code from a device that is already signed in.</span></div>
      <div class="buttons">
        <button class="button" type="button" onclick={() => open('pairJoin')}>Join with a code</button>
        <button class="button primary" type="button" onclick={() => open('signin')}>Sign in</button>
      </div>
    </div>
    <div class="row">
      <div class="text"><span class="label">Forgot your password?</span><span class="hint">Sign in with the recovery key from your recovery kit and set a new password.</span></div>
      <button class="button" type="button" onclick={() => open('recover')}>Use recovery key</button>
    </div>
    <form class="row column" novalidate onsubmit={saveServer} id="sync-server-row">
      <div class="text">
        <label class="label" for="sync-server-url">Sync server</label>
        <span class="hint">Your Veyra Sync server, reachable inside your Tailscale network.</span>
      </div>
      <div class="add">
        <input class="field" id="sync-server-url" type="url" value={serverDraft ?? s.server} maxlength="512" spellcheck="false" autocomplete="off"
          placeholder="http://100.74.232.97:8788/" oninput={(e) => (serverDraft = e.currentTarget.value)} />
        <button class="button" type="submit" disabled={busy || serverDraft === null || serverDraft.trim() === s.server}>Save</button>
      </div>
    </form>
  </div>
{:else}
  {@const st = s}
  <div class="card">
    <div class="row" id="sync-account">
      <span class="avatar" aria-hidden="true">{(st.username || st.deviceName || '?').slice(0, 1).toUpperCase()}</span>
      <div class="text">
        <span class="label">{st.username || 'Sync account'}</span>
        <span class="hint mono">{st.server}</span>
      </div>
    </div>
    <div class="row" id="sync-status">
      <div class="text">
        <span class="label" class:warning={st.state === 'error' || st.state === 'offline'} aria-live="polite">
          <span class="dot {st.state}" aria-hidden="true"></span>{statusLine}
        </span>
        <span class="hint">
          {st.collections.length
            ? `${st.collections.length} collection${st.collections.length === 1 ? '' : 's'}`
            : 'Nothing to sync yet: turn on a profile below'}{st.pendingChanges ? ` · ${st.pendingChanges} change${st.pendingChanges === 1 ? '' : 's'} waiting` : ''}{st.connected ? ' · live' : ''}
        </span>
        {#if st.rollbackWarning}
          <span class="hint warning">The server presented older data than before (a restored backup?). Your devices re-upload what it lacks.</span>
        {/if}
      </div>
      <!-- Keys refused by the OS keystore: the same command reads them again. -->
      <button class="button" class:primary={st.keysLocked} type="button" disabled={busy || st.state === 'syncing'} onclick={syncNow}>{st.keysLocked ? 'Try again' : 'Sync now'}</button>
    </div>
    {#if st.rotationPending}
      <div class="row" id="sync-rotation-pending">
        <div class="text"><span class="label warning">Key rotation not finished</span><span class="hint">New encryption keys were started but not finished. Enter your password again to finish.</span></div>
        <button class="button primary" type="button" onclick={() => open('rotate')}>Finish</button>
      </div>
    {/if}
    {#if st.recoveryKitPending}
      <div class="row">
        <div class="text"><span class="label warning">Save your recovery kit</span><span class="hint">You haven't confirmed that you saved your recovery key yet.</span></div>
        <button class="button primary" type="button" onclick={() => open('kit')}>Show recovery kit</button>
      </div>
    {/if}
  </div>

  <h3 id="sync-profiles">Profiles</h3>
  <div class="card">
    {#each st.profiles as p (p.dir)}
      <div class="row column profile">
        <div class="row-head">
          <div class="text">
            <label class="label" for="sync-p-{p.dir}">Sync “{p.name}”{p.current ? ' (this window)' : ''}</label>
            <span class="hint">{p.enabled && p.syncId ? 'Synced with your account' : p.enabled && p.dir === 'Default' ? 'Joins your account at the first sync' : 'Not synced'}</span>
          </div>
          <Switch id="sync-p-{p.dir}" checked={p.enabled && (!!p.syncId || p.dir === 'Default')} disabled={busy}
            onchange={(e) => { const input = e.currentTarget; void setProfile(p, input.checked, p.types, () => (input.checked = !input.checked)); }} />
        </div>
        {#if p.enabled && (!!p.syncId || p.dir === 'Default')}
          <div class="types" role="group" aria-label="Data to sync for {p.name}">
            {#each TYPES as t (t.id)}
              <label class="radio"><Checkbox checked={p.types.includes(t.id)} disabled={busy}
                onchange={(e) => toggleType(p, t.id, e.currentTarget.checked, e.currentTarget)} /> {t.label}</label>
            {/each}
          </div>
          {#if p.current && p.types.includes('tabs') && sidebarPref}
            <label class="radio" id="sync-tabs-sidebar"><Checkbox checked={sidebarPref.value === true} disabled={busy}
              onchange={(e) => setSidebar(e.currentTarget)} /> Show other devices' open tabs in the sidebar</label>
          {/if}
          {#if p.current && p.types.includes('clipboard') && otherAppsPref}
            <label class="radio" id="sync-clipboard-apps"><Checkbox checked={otherAppsPref.value === true} disabled={busy}
              onchange={(e) => setOtherApps(e.currentTarget)} /> Also share copies from other apps while Veyra is open</label>
          {/if}
        {/if}
      </div>
    {/each}
  </div>

  <h3 id="sync-devices">Devices</h3>
  <div class="card">
    {#if devicesError}
      <div class="row"><span class="hint error">{devicesError}</span><button class="button" type="button" onclick={loadDevices}>Try again</button></div>
    {:else if !devices}
      <div class="row"><StatePanel compact kind="loading" /></div>
    {:else}
      {#each devices.filter((d) => !d.revoked) as d (d.id)}
        {@const oldOfThis = !!d.replacedBy && devices.some((o) => o.id === d.replacedBy && o.current)}
        <div class="row">
          <div class="text">
            <span class="label">{d.name}{d.current ? ' (this device)' : oldOfThis ? ' (old copy of this device)' : d.replacedBy ? ' (old copy)' : ''}</span>
            <span class="hint">
              {platform(d.platform)} · added {new Date(d.created).toLocaleDateString()}{d.lastSeen ? ` · active ${ago(d.lastSeen)}` : ''}
            </span>
            {#if d.replacedBy}<span class="hint warning">Not used since {oldOfThis ? 'this device' : 'the same device'} signed in again. Safe to remove.</span>{/if}
            {#if !d.verified}<span class="hint warning">Unverified device: not added by one of your devices</span>{/if}
          </div>
          {#if !d.current}<button class="button" type="button" disabled={busy} onclick={() => remove(d)}>Remove</button>{/if}
        </div>
      {/each}
    {/if}
    <div class="row">
      <div class="text"><span class="label">Add a device</span><span class="hint">Show a code here and type it on the new device. Or sign in there with your username and password.</span></div>
      <button class="button" type="button" onclick={() => open('pairShow')}>Show code</button>
    </div>
  </div>

  <h3>Account</h3>
  <div class="card">
    {#if st.username}
      <div class="row">
        <div class="text"><span class="label">Password</span><span class="hint">Used to sign in on new devices. It never leaves your devices.</span></div>
        <button class="button" type="button" onclick={() => open('change')}>Change password</button>
      </div>
    {/if}
    <div class="row" id="sync-rotate">
      <div class="text"><span class="label">Encryption keys</span><span class="hint">New keys lock removed devices out of everything synced from now on. You get a new recovery kit.{st.epoch ? ` Key version ${st.epoch}.` : ''}</span></div>
      <button class="button" type="button" disabled={st.rotationPending} onclick={() => open('rotate')}>Rotate encryption keys</button>
    </div>
    <div class="row">
      <div class="text"><span class="label">Sign out</span><span class="hint">Removes this device from the account and deletes its sync keys. Your data stays on this device.</span></div>
      {#if confirmSignOut}
        <div class="buttons">
          <button class="button" type="button" onclick={() => (confirmSignOut = false)}>Cancel</button>
          <button class="button danger" type="button" disabled={busy} onclick={signOut}>Sign out</button>
        </div>
      {:else}
        <button class="button" type="button" onclick={() => (confirmSignOut = true)}>Sign out</button>
      {/if}
    </div>
    {#if st.username}
      <div class="row">
        <div class="text"><span class="label">Delete account</span><span class="hint">Deletes the account and all synced data from the server. Asks for your password.</span></div>
        <button class="button danger" type="button" onclick={() => open('delete')}>Delete account</button>
      </div>
    {/if}
  </div>

  <h3 id="sync-metered">Metered connections</h3>
  <div class="card">
    <fieldset>
      <legend class="sr-only">Sync on metered connections</legend>
      <div class="row">
        <div class="text">
          <span class="label">Sync on metered connections</span>
          <span class="hint" aria-live="polite">
            {st.onMetered ? 'This device is on a metered connection now.' : 'Mobile hotspots and networks marked as metered.'}{st.deferred.length
              ? ` ${st.deferred.length} collection${st.deferred.length === 1 ? ' waits' : 's wait'} for an unmetered network.`
              : ''}
          </span>
        </div>
      </div>
      {#each METERED as [mode, label] (mode)}
        <label class="row choice">
          <Radio name="sync-metered" checked={st.meteredMode === mode} disabled={busy} onchange={() => setMetered(mode)} />
          <span class="label">{label}</span>
        </label>
      {/each}
    </fieldset>
  </div>

  <h3>Details</h3>
  <div class="card">
    <div class="row" id="sync-details">
      <div class="text"><span class="label">Sync details</span><span class="hint">Collections, devices, the event stream and the sync log, in a new tab.</span></div>
      <button class="button" type="button" onclick={() => run(sync.openInternals, 'Could not open the sync details')}>Show sync details</button>
    </div>
  </div>
{/if}

{#if Dialog && dialogMode && s}
  <Dialog mode={dialogMode} status={s} device={dialogMode === 'remove' ? removing : null} onclose={onDialogClose} onstatus={(n: SyncStatus) => (s = n)} />
{/if}

<style>
  .warning {
    color: var(--warning);
  }
  .buttons {
    display: flex;
    gap: var(--space-2);
    flex-wrap: wrap;
  }
  .avatar {
    display: grid;
    place-items: center;
    flex: none;
    width: 36px;
    height: 36px;
    border-radius: 50%;
    background: var(--accent);
    color: var(--surface);
    font-weight: var(--weight-semibold);
  }
  .dot {
    display: inline-block;
    width: 8px;
    height: 8px;
    margin-right: var(--space-2);
    border-radius: 50%;
    background: var(--text-secondary);
    vertical-align: middle;
  }
  .dot.ok {
    background: var(--success, #2a8);
  }
  .dot.syncing {
    background: var(--accent);
  }
  .dot.error,
  .dot.offline {
    background: var(--warning);
  }
  .row-head {
    display: flex;
    align-items: center;
    gap: var(--space-4);
    width: 100%;
  }
  .row-head .text {
    flex: 1;
  }
  .types {
    display: flex;
    flex-wrap: wrap;
    gap: var(--space-2) var(--space-5);
  }
</style>
