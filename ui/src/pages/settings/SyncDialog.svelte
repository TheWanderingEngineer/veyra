<script lang="ts">
  // Dialogs of the Sync section: create account, sign in, forgot password (recovery key), change password,
  // add a device (show a code), join with a code, delete account, remove a device (optionally locking it out with new
  // keys), rotate the encryption keys, and the recovery kit. The form starts an account flow in the browser
  // (docs/bridge/sync.md); afterwards the dialog follows `status.flow` (Argon2id progress, recovery kit, pairing code,
  // 6-digit comparison, done or error). Loaded on first use with ./dialog.css.
  import { onMount, untrack } from 'svelte';
  import Checkbox from '../../lib/controls/Checkbox.svelte';
  import PasswordInput from './PasswordInput.svelte';
  import './dialog.css';
  import { passwordHint, reason, sync, type DialogMode as Mode, type SyncStatus } from './syncApi';

  interface Props {
    mode: Mode;
    status: SyncStatus;
    /** Mode 'remove': the device to remove. */
    device?: { id: string; name: string } | null;
    /** Called once when the dialog closes; |message| is a toast for a finished flow. */
    onclose: (message: string | null) => void;
    onstatus: (s: SyncStatus) => void;
  }
  let { mode, status, device = null, onclose, onstatus }: Props = $props();

  const KIND: Record<Mode, string> = {
    register: 'register',
    signin: 'signin',
    recover: 'recover',
    change: 'change_password',
    pairShow: 'pair_show',
    pairJoin: 'pair_join',
    delete: 'delete',
    kit: '',
    remove: 'rotate', // Only when "Also lock the removed device out" is checked; a plain removal has no flow.
    rotate: 'rotate',
  };
  const TITLE: Record<Mode, string> = {
    register: 'Create a sync account',
    signin: 'Sign in to sync',
    recover: 'Forgot password',
    change: 'Change password',
    pairShow: 'Add a device',
    pairJoin: 'Join with a code',
    delete: 'Delete sync account',
    kit: 'Recovery kit',
    remove: 'Remove device',
    rotate: 'Rotate encryption keys',
  };
  const DONE: Record<Mode, string> = {
    register: 'Sync account created',
    signin: 'Signed in to sync',
    recover: 'Signed in with your recovery key',
    change: 'Password changed',
    pairShow: 'Device added',
    pairJoin: 'This device joined your sync account',
    delete: 'Sync account deleted',
    kit: '',
    remove: 'Device removed and encryption keys rotated',
    rotate: 'Encryption keys rotated',
  };
  const LOCK_OUT_TEXT =
    "New encryption keys: your other devices get them automatically; the removed device can't read anything synced from now on. You get a new recovery kit.";

  let dialog: HTMLDialogElement;
  let server = $state(untrack(() => status.server)); // Initial values only: the fields are the user's afterwards.
  let username = $state(untrack(() => status.username));
  let password = $state('');
  let password2 = $state('');
  let current = $state('');
  let who = $state('');
  let recoveryKey = $state('');
  let code = $state('');
  let mapping = $state(''); // Where the Default profile goes at the first sync: '' first account profile, 'new', 'none'.
  let saved = $state(false);
  let formError = $state('');
  let started = $state(false);
  let kitText = $state('');
  let copied = $state(false);
  let lockOut = $state(false); // Mode 'remove': also rotate the keys.
  let pending = $state(false); // Mode 'remove' without a flow: the removal is running.

  const flow = $derived(status.flow);
  // The flow this dialog started (or a recovery kit / new-password step that is still open).
  const mine = $derived(started && flow.kind === KIND[mode] && flow.kind !== '');
  const step = $derived(mine ? flow.step : '');
  const hint = $derived(passwordHint(password, username));
  const needsPw2 = $derived(mode === 'register' || mode === 'change' || step === 'new_password');

  onMount(() => {
    dialog.showModal();
    if (mode === 'kit') void sync.recoveryKit().then((t) => (kitText = t));
    // A flow already waiting for this dialog (recovery kit after a restart of the page, new password).
    if (flow.kind === KIND[mode] && flow.step !== 'done' && flow.step !== 'error' && flow.kind !== '') started = true;
  });

  function wipe(): void {
    password = '';
    password2 = '';
    current = '';
    recoveryKey = '';
  }

  async function start(e: SubmitEvent): Promise<void> {
    e.preventDefault();
    formError = '';
    try {
      let s: SyncStatus;
      if (step === 'new_password') s = await sync.setNewPassword(password, password2);
      else if (mode === 'register') s = await sync.register(server.trim(), username.trim(), password, password2);
      else if (mode === 'signin') s = await sync.signIn(server.trim(), username.trim(), password, mapping);
      else if (mode === 'recover') s = await sync.recover(server.trim(), who.trim(), recoveryKey);
      else if (mode === 'change') s = await sync.changePassword(current, password, password2);
      else if (mode === 'pairShow') s = await sync.startPairing();
      else if (mode === 'pairJoin') s = await sync.joinPairing(server.trim(), code.trim());
      else if (mode === 'delete') s = await sync.deleteAccount(password);
      else if (mode === 'rotate') s = await sync.rotateKeys(status.username ? password : '');
      else if (mode === 'remove' && device && lockOut) s = await sync.rotateKeys(status.username ? password : '', device.id);
      else if (mode === 'remove' && device) {
        pending = true;
        try {
          await sync.removeDevice(device.id);
        } finally {
          pending = false;
        }
        dialog.close();
        onclose(`${device.name} removed`);
        return;
      } else return;
      started = true;
      wipe();
      onstatus(s);
    } catch (err) {
      formError = reason(err);
    }
  }

  async function act(run: () => Promise<SyncStatus>): Promise<void> {
    try {
      onstatus(await run());
    } catch (err) {
      formError = reason(err);
    }
  }

  async function close(): Promise<void> {
    if (mine && step === 'recovery_kit') return; // Confirm first.
    const finished = mine && step === 'done';
    if (mine && step !== 'done' && step !== 'error') await act(sync.cancelFlow);
    else if (mine) await act(sync.dismissFlow);
    wipe();
    dialog.close();
    onclose(finished ? DONE[mode] : null);
  }

  function onCancel(e: Event): void {
    e.preventDefault(); // Escape: same as the close button (a recovery kit must be confirmed).
    void close();
  }

  const text = $derived(mode === 'kit' ? kitText : flow.kitText);
  const key = $derived(mode === 'kit' ? (kitText.match(/Recovery key:\s+(\S+)/)?.[1] ?? '') : flow.recoveryKey);

  async function copyKit(): Promise<void> {
    try {
      await navigator.clipboard.writeText(text);
      copied = true;
    } catch {
      formError = 'Could not copy. Select the text and copy it yourself.';
    }
  }

  function saveKit(): void {
    const url = URL.createObjectURL(new Blob([text], { type: 'text/plain' }));
    const a = document.createElement('a');
    a.href = url;
    a.download = 'Veyra Sync recovery kit.txt';
    document.body.append(a);
    a.click();
    a.remove();
    setTimeout(() => URL.revokeObjectURL(url), 10_000);
  }

  async function confirmKit(): Promise<void> {
    if (mode === 'kit') {
      await act(sync.confirmKit);
      dialog.close();
      onclose('Recovery kit confirmed');
      return;
    }
    await act(sync.confirmKit);
  }
</script>

<dialog class="st-dialog sync-dialog" bind:this={dialog} aria-labelledby="sync-dialog-title" oncancel={onCancel}>
  <!-- svelte-ignore a11y_autofocus -->
  <h2 id="sync-dialog-title" tabindex="-1" autofocus>{mode === 'remove' && device ? `Remove ${device.name}` : TITLE[mode]}</h2>

  {#if mode === 'kit' || step === 'recovery_kit'}
    {#if flow.kind === 'rotate' && mode !== 'kit'}
      <p class="hint">Your encryption keys are new, and so is your recovery kit: <b>the old recovery key no longer works.</b></p>
    {/if}
    <p class="hint">
      This key resets a forgotten password and lets a new device join without another one. Save it somewhere safe and offline:
      if you lose every device and this key, nobody can recover your synced data.
    </p>
    <div class="key mono" aria-label="Recovery key">{key}</div>
    <pre class="kit">{text}</pre>
    <div class="buttons">
      <button class="button" type="button" onclick={copyKit}>{copied ? 'Copied' : 'Copy'}</button>
      <button class="button" type="button" onclick={saveKit}>Save as text file</button>
    </div>
    <label class="radio confirm"><Checkbox checked={saved} onchange={(e) => (saved = e.currentTarget.checked)} /> I saved my recovery key</label>
    {#if formError}<p class="hint error" role="alert">{formError}</p>{/if}
    <div class="actions">
      {#if mode === 'kit'}<button class="button" type="button" onclick={() => { dialog.close(); onclose(null); }}>Later</button>{/if}
      <button class="button primary" type="button" disabled={!saved} onclick={confirmKit}>Continue</button>
    </div>
  {:else if step === 'working' || step === 'deriving'}
    <div class="progress" role="status" aria-live="polite">
      <span class="spinner" aria-hidden="true"></span>
      <span>
        {step === 'deriving'
          ? 'Securing your keys… this takes a few seconds.'
          : flow.kind === 'rotate'
            ? 'Encrypting your data with the new keys…'
            : 'Talking to the sync server…'}
      </span>
    </div>
    <progress max="1" value={flow.progress} aria-label="Progress"></progress>
    <div class="actions"><button class="button" type="button" onclick={close}>Cancel</button></div>
  {:else if step === 'show_code'}
    <p class="hint">On the new device, open Settings → Sync, choose <b>Join with a code</b> and enter:</p>
    <div class="code mono" aria-label="Pairing code">{flow.code}</div>
    <p class="hint">The code works once, for 10 minutes.</p>
    <div class="actions"><button class="button" type="button" onclick={close}>Cancel</button></div>
  {:else if step === 'waiting'}
    <div class="progress" role="status" aria-live="polite">
      <span class="spinner" aria-hidden="true"></span>
      <span>{mode === 'pairShow' ? `Connecting to ${flow.peerName || 'the new device'}…` : 'Waiting for your other device…'}</span>
    </div>
    <div class="actions"><button class="button" type="button" onclick={close}>Cancel</button></div>
  {:else if step === 'compare'}
    <div class="code mono sas" aria-label="Comparison number">{flow.sas}</div>
    {#if mode === 'pairShow'}
      <p class="hint">Does <b>{flow.peerName || 'the new device'}</b> show the same number? Only confirm if it matches exactly.</p>
      {#if formError}<p class="hint error" role="alert">{formError}</p>{/if}
      <div class="actions">
        <button class="button" type="button" onclick={close}>They differ</button>
        <button class="button primary" type="button" onclick={() => act(sync.confirmPairing)}>Numbers match</button>
      </div>
    {:else}
      <p class="hint">Check that your other device shows this number, then confirm there. If the numbers differ, cancel.</p>
      <div class="actions"><button class="button" type="button" onclick={close}>Cancel</button></div>
    {/if}
  {:else if step === 'done'}
    <p class="hint">{DONE[mode]}.{mode === 'register' || mode === 'signin' || mode === 'recover' || mode === 'pairJoin' ? ' Choose below which profiles and data to sync.' : ''}</p>
    <div class="actions"><button class="button primary" type="button" onclick={close}>Done</button></div>
  {:else if step === 'error'}
    <p class="hint error" role="alert">{flow.error}</p>
    <div class="actions">
      <button class="button" type="button" onclick={close}>Close</button>
      <button class="button primary" type="button" onclick={async () => { await act(sync.dismissFlow); started = false; }}>Try again</button>
    </div>
  {:else}
    <form novalidate onsubmit={start}>
      {#if step === 'new_password'}
        <p class="hint">You're signed in with your recovery key. Choose a new password for <b>{status.username}</b>.</p>
      {:else if mode === 'register' || mode === 'signin' || mode === 'recover' || mode === 'pairJoin'}
        <label class="field-label" for="sync-server">Sync server</label>
        <input id="sync-server" class="field" type="url" bind:value={server} maxlength="512" spellcheck="false" autocomplete="off" placeholder="http://100.74.232.97:8788/" />
      {/if}
      {#if mode === 'register' || mode === 'signin'}
        <label class="field-label" for="sync-user">Username</label>
        <input id="sync-user" class="field" bind:value={username} maxlength="32" spellcheck="false" autocomplete="username" autocapitalize="off" />
        {#if mode === 'register'}<span class="hint small">3–32 characters: letters, digits, “.”, “_” or “-”. Visible to the server.</span>{/if}
      {/if}
      {#if mode === 'recover'}
        <label class="field-label" for="sync-who">Username (or account ID from the kit)</label>
        <input id="sync-who" class="field" bind:value={who} maxlength="64" spellcheck="false" autocomplete="username" />
        <label class="field-label" for="sync-rk">Recovery key</label>
        <input id="sync-rk" class="field mono" bind:value={recoveryKey} maxlength="64" spellcheck="false" autocomplete="off" placeholder="XXXX-XXXX-XXXX-XXXX-XXXX-XXXX-XXXX-XXXX" />
      {/if}
      {#if mode === 'change'}
        <label class="field-label" for="sync-cur">Current password</label>
        <input id="sync-cur" class="field" type="password" bind:value={current} autocomplete="current-password" />
      {/if}
      {#if mode === 'register' || mode === 'signin' || mode === 'change' || mode === 'delete' || step === 'new_password'}
        <label class="field-label" for="sync-pw">{mode === 'change' || step === 'new_password' ? 'New password' : 'Password'}</label>
        <input id="sync-pw" class="field" type="password" bind:value={password} autocomplete={needsPw2 ? 'new-password' : 'current-password'} />
        {#if needsPw2 && password}
          <span class="meter" data-score={hint.score} aria-live="polite"><span></span>{hint.text}</span>
        {/if}
      {/if}
      {#if needsPw2}
        <label class="field-label" for="sync-pw2">Password again</label>
        <input id="sync-pw2" class="field" type="password" bind:value={password2} autocomplete="new-password" />
        <span class="hint small">The password never leaves this device; the server can't reset it. Use the recovery key if you forget it.</span>
      {/if}
      {#if mode === 'signin'}
        <label class="field-label" for="sync-map">This computer's Default profile</label>
        <select id="sync-map" class="field" bind:value={mapping}>
          <option value="">Merge with the account's first profile</option>
          <option value="new">Keep it separate (a new profile in the account)</option>
          <option value="none">Don't sync it</option>
        </select>
        <span class="hint small">Profiles of the account that this computer doesn't have yet are created.</span>
      {/if}
      {#if mode === 'pairJoin'}
        <label class="field-label" for="sync-code">Code shown on your other device</label>
        <input id="sync-code" class="field mono" bind:value={code} maxlength="12" spellcheck="false" autocomplete="off" placeholder="K7Q2-9XMD" />
      {/if}
      {#if mode === 'pairShow'}
        <p class="hint">Veyra shows a code to type on the new device. Both devices then show a 6-digit number to compare.</p>
      {/if}
      {#if mode === 'delete'}
        <p class="hint">This deletes the account, its devices and all synced data from the server. Data on your devices stays. This can't be undone.</p>
      {/if}
      {#if mode === 'remove'}
        <p class="hint">
          <b>{device?.name ?? 'The device'}</b> stops syncing and is signed out of your account. Its data stays on it.
        </p>
        <label class="radio confirm"><Checkbox checked={lockOut} onchange={(e) => (lockOut = e.currentTarget.checked)} /> Also lock the removed device out of future data</label>
        <span class="hint small">{LOCK_OUT_TEXT}</span>
      {/if}
      {#if mode === 'rotate'}
        <p class="hint">
          {status.rotationPending ? 'A key rotation was interrupted. ' : ''}New encryption keys: your other devices get them automatically;
          removed devices can't read anything synced from now on. You get a new recovery kit.
        </p>
      {/if}
      {#if (mode === 'rotate' || (mode === 'remove' && lockOut)) && status.username}
        <label class="field-label" for="sync-rotate-pw">Password</label>
        <PasswordInput id="sync-rotate-pw" value={password} oninput={(v) => (password = v)} generate={false} autocomplete="current-password" />
      {/if}
      {#if formError}<p class="hint error" role="alert">{formError}</p>{/if}
      <div class="actions">
        <button class="button" type="button" onclick={close}>Cancel</button>
        <button class="button {mode === 'delete' || mode === 'remove' ? 'danger' : 'primary'}" type="submit" disabled={pending}>
          {step === 'new_password'
            ? 'Set password'
            : mode === 'rotate' && status.rotationPending
              ? 'Finish'
              : {
                  register: 'Create account',
                  signin: 'Sign in',
                  recover: 'Continue',
                  change: 'Change password',
                  pairShow: 'Show code',
                  pairJoin: 'Join',
                  delete: 'Delete account',
                  kit: '',
                  remove: lockOut ? 'Remove and rotate keys' : 'Remove device',
                  rotate: 'Rotate keys',
                }[mode]}
        </button>
      </div>
    </form>
  {/if}
</dialog>

<style>
  .sync-dialog {
    width: min(480px, calc(100vw - 32px));
  }
  form {
    display: flex;
    flex-direction: column;
    gap: var(--space-1);
  }
  .field-label {
    margin-top: var(--space-3);
    font-size: var(--text-md);
    font-weight: var(--weight-medium);
  }
  .field {
    width: 100%;
    box-sizing: border-box;
  }
  .small {
    font-size: var(--text-sm);
  }
  .code {
    margin: var(--space-4) 0;
    font-size: 2rem;
    font-variant-numeric: tabular-nums;
    letter-spacing: 0.12em;
    text-align: center;
    font-weight: var(--weight-semibold);
  }
  .key {
    margin: var(--space-3) 0;
    padding: var(--space-3);
    border-radius: var(--st-radius-inner);
    background: var(--st-inset);
    font-size: var(--text-lg);
    text-align: center;
    overflow-wrap: anywhere;
    user-select: all;
  }
  .kit {
    max-height: 9em;
    overflow: auto;
    margin: 0;
    padding: var(--space-2) var(--space-3);
    border-radius: var(--st-radius-inner);
    background: var(--st-inset);
    font-size: var(--text-xs);
    white-space: pre-wrap;
  }
  .buttons {
    display: flex;
    gap: var(--space-2);
    margin-top: var(--space-3);
  }
  .confirm {
    margin-top: var(--space-4);
  }
  .progress {
    display: flex;
    align-items: center;
    gap: var(--space-3);
    margin: var(--space-4) 0 var(--space-2);
  }
  progress {
    width: 100%;
    height: 6px;
    accent-color: var(--accent);
  }
  .spinner {
    width: 18px;
    height: 18px;
    border: 2px solid var(--border-strong);
    border-top-color: var(--accent);
    border-radius: 50%;
    animation: spin 0.8s linear infinite;
  }
  @keyframes spin {
    to {
      transform: rotate(1turn);
    }
  }
  @media (prefers-reduced-motion: reduce) {
    .spinner {
      animation-duration: 2.4s;
    }
  }
  .meter {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    font-size: var(--text-xs);
    color: var(--text-secondary);
  }
  .meter > span {
    width: 80px;
    height: 4px;
    border-radius: 2px;
    background: linear-gradient(to right, var(--meter) var(--fill), var(--border) var(--fill));
  }
  .meter[data-score='0'] { --meter: var(--danger, #c33); --fill: 10%; }
  .meter[data-score='1'] { --meter: var(--danger, #c33); --fill: 25%; }
  .meter[data-score='2'] { --meter: var(--warning); --fill: 50%; }
  .meter[data-score='3'] { --meter: var(--accent); --fill: 75%; }
  .meter[data-score='4'] { --meter: var(--success, #2a8); --fill: 100%; }
</style>
