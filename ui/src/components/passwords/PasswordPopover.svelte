<script lang="ts">
  // The key button's account chooser (PWD-004), lazily loaded by control.svelte.ts on its first open: the saved logins
  // the focused frame of the active tab may receive (exact origin first, then same-site ones "from <host>"); a click
  // fills that one login (passwords.fill). On a new-password field (sign-up, change password): a generated strong
  // password to copy or put into the field (passwords.generate / copyGenerated / fillGenerated). Up/Down/Home/End
  // move between the accounts, Esc closes (focus back on the key button when it was inside). Opened by the page's
  // sign-in field, it takes no focus. Contract: docs/bridge/passwords.md.
  import { onMount } from 'svelte';
  import { dismissible } from '../../lib/dismiss';
  import { call, send } from '../../lib/store.svelte';
  import { toast } from '../../lib/toast';
  import type { Account, TabPasswords } from './model';

  interface Props {
    data: TabPasswords;
    /** Take keyboard focus (opened by the user); false when a sign-in field in the page opened it. */
    focus: boolean;
    onclose: (returnFocus: boolean) => void;
    /** A login was filled into the page. */
    onfilled: () => void;
  }
  let { data, focus, onclose, onfilled }: Props = $props();

  let panel: HTMLElement;
  let list: HTMLElement | undefined = $state();
  let busy = $state(false);
  let message = $state('');
  /** The suggested password; gone with this component. */
  let generated = $state('');
  let generating = false;

  const code = (e: unknown) => (e as { code?: unknown } | null)?.code;
  const text = (e: unknown) => (e instanceof Error ? e.message : String(e));
  const rows = () => [...(list?.querySelectorAll<HTMLElement>('button') ?? [])];

  onMount(() => {
    if (focus) (rows()[0] ?? panel).focus();
    return dismissible(() => onclose(false)); // Presses outside the sidebar (lib/dismiss.ts).
  });

  async function fill(a: Account): Promise<void> {
    busy = true;
    message = '';
    try {
      await call('passwords.fill', { tabId: data.tabId, id: a.id });
      onfilled();
      onclose(false);
    } catch (e) {
      message = code(e) === 409 ? 'Click the sign-in field on the page first' : `Could not fill in the password (${text(e)})`;
    } finally {
      busy = false;
    }
  }

  async function generate(): Promise<void> {
    if (generating) return;
    generating = true;
    try {
      const r = (await call('passwords.generate')) as { password?: unknown } | null;
      const p = r?.password;
      if (typeof p !== 'string' || !/^[\x21-\x7e]{8,128}$/.test(p)) throw new Error('unexpected reply');
      generated = p;
    } catch (e) {
      message = `Could not suggest a password (${text(e)})`;
    } finally {
      generating = false;
    }
  }

  // A new-password field: suggest one at once.
  $effect(() => {
    if (data.field === 'new' && !generated) void generate();
  });

  async function copy(): Promise<void> {
    try {
      const r = (await call('passwords.copyGenerated', { password: generated })) as { clearMs?: unknown } | null;
      const s = typeof r?.clearMs === 'number' && r.clearMs > 0 ? Math.round(r.clearMs / 1000) : 30;
      toast(`Password copied. The clipboard is cleared in ${s} seconds.`);
    } catch (e) {
      message = `Could not copy the password (${text(e)})`;
    }
  }

  async function use(): Promise<void> {
    busy = true;
    message = '';
    try {
      await call('passwords.fillGenerated', { tabId: data.tabId, password: generated });
      onfilled();
      onclose(false);
    } catch (e) {
      message = code(e) === 409 ? 'Click the new password field on the page first' : `Could not use the password (${text(e)})`;
    } finally {
      busy = false;
    }
  }

  function manage(): void {
    void send('tabs.new', { url: 'veyra://settings/#passwords' });
    onclose(false);
  }

  function onKeydown(e: KeyboardEvent): void {
    if (e.key === 'Escape') {
      e.preventDefault(); // lib/dismiss.ts leaves it to us.
      onclose(panel.contains(document.activeElement));
      return;
    }
    const all = rows();
    const i = all.indexOf(document.activeElement as HTMLElement);
    let next: number;
    switch (e.key) {
      case 'ArrowDown':
        next = i < 0 ? 0 : Math.min(all.length - 1, i + 1);
        break;
      case 'ArrowUp':
        next = i < 0 ? all.length - 1 : Math.max(0, i - 1);
        break;
      case 'Home':
        next = 0;
        break;
      case 'End':
        next = all.length - 1;
        break;
      default:
        return;
    }
    if (!all.length) return;
    e.preventDefault();
    all[next]?.focus();
  }

  const initial = (a: Account) => ([...a.username.trim()][0] ?? '•').toUpperCase();
</script>

<!-- svelte-ignore a11y_no_noninteractive_element_interactions -->
<div class="pop" role="dialog" aria-labelledby="pw-title" tabindex="-1" bind:this={panel} onkeydown={onKeydown}>
  <h2 id="pw-title" title={data.host}>Sign in to {data.host}</h2>
  {#if data.accounts.length}
    <ul bind:this={list} aria-label="Saved accounts">
      {#each data.accounts as a (a.id)}
        <li>
          <button
            type="button"
            class="acct"
            class:picked={a.id === data.preselect}
            aria-current={a.id === data.preselect ? 'true' : undefined}
            disabled={busy}
            title={a.exact ? a.username : `${a.username}\nfrom ${a.host}`}
            onclick={() => fill(a)}
          >
            <span class="avatar" aria-hidden="true">{initial(a)}</span>
            <span class="txt">
              <span class="user">{a.username || 'No username'}</span>
              {#if !a.exact}<span class="from">from {a.host}</span>{/if}
              {#if a.id === data.preselect}<span class="from">Used on the previous step</span>{/if}
            </span>
          </button>
        </li>
      {/each}
    </ul>
    {#if data.step === 'identifier'}<p class="note">Fills in the username here; the password follows on the next step.</p>{/if}
  {:else}
    <div class="empty">
      <span class="disc" aria-hidden="true">
        <svg width="18" height="18" viewBox="0 0 20 20"><path d="M6.5 10a3.5 3.5 0 1 0 0 7a3.5 3.5 0 0 0 0-7zM9 11.5L16.5 4M14 6.5l2 2M11.8 8.7l1.6 1.6" /></svg>
      </span>
      <p>No saved passwords for this site</p>
    </div>
  {/if}
  {#if data.field === 'new'}
    <div class="gen" role="group" aria-labelledby="pw-gen">
      <p class="label" id="pw-gen">Use a strong password</p>
      {#if generated}
        <code class="pw" aria-label="Suggested password">{generated}</code>
        <div class="acts">
          <button type="button" class="primary" disabled={busy} onclick={use}>Use password</button>
          <button type="button" onclick={copy}>Copy</button>
          <button type="button" onclick={() => ((generated = ''), generate())}>Regenerate</button>
        </div>
      {/if}
    </div>
  {/if}
  {#if data.private}<p class="note">Private window: nothing you type here is saved.</p>{/if}
  {#if message}<p class="note warn" role="alert">{message}</p>{/if}
  <button type="button" class="link" onclick={manage}>
    <span>Manage passwords</span>
    <svg class="icon" width="14" height="14" viewBox="0 0 24 24" aria-hidden="true"><path d="M9 6l6 6-6 6" /></svg>
  </button>
</div>

<style>
  /* A raised sheet under the navigation row, growing from the key button: a title, accounts as rows like tab rows
     (avatar, name, where it is from), the strong-password offer, and a quiet link to the settings. */
  .pop {
    position: absolute;
    z-index: 10;
    top: calc(100% + var(--space-1));
    right: var(--space-2);
    left: var(--space-2);
    display: grid;
    grid-template-columns: minmax(0, 1fr);
    gap: var(--space-2);
    max-width: 320px;
    max-height: min(480px, calc(100vh - 56px));
    overflow-y: auto;
    margin-left: auto;
    padding: var(--space-3) var(--space-3) var(--space-1);
    border: var(--border-w) solid var(--border);
    border-radius: var(--radius-lg);
    background: var(--surface-raised);
    box-shadow: var(--rim), var(--shadow-popover);
    transform-origin: calc(100% - 156px) 0;
    scrollbar-width: thin;
    scrollbar-color: var(--border-strong) transparent;
  }
  .pop:focus-visible {
    outline: none;
  }
  h2 {
    margin: 0;
    padding: 0 2px;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
    font-size: var(--text-base);
    font-weight: var(--weight-semibold);
    letter-spacing: -0.005em;
  }
  ul {
    display: grid;
    gap: 2px;
    margin: 0 calc(-1 * var(--space-2));
    padding: 0;
    list-style: none;
  }
  .acct {
    display: flex;
    align-items: center;
    gap: 10px;
    width: 100%;
    min-height: 36px;
    padding: var(--space-1) var(--space-2);
    border-radius: var(--radius-md);
    text-align: left;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  .acct:hover:not(:disabled),
  .acct:focus-visible {
    background: var(--surface-hover);
    transition-duration: var(--motion-instant), var(--motion-standard);
  }
  .acct:active:not(:disabled) {
    background: var(--surface-pressed);
    scale: 0.985;
  }
  .acct:focus-visible {
    outline: none;
    box-shadow: inset 0 0 0 var(--focus-w) var(--focus-ring);
  }
  /* The account used on the previous step: a sheet with the accent marker, like the active tab. */
  .acct.picked {
    background: var(--accent-soft);
  }
  .acct.picked .avatar {
    background: var(--accent);
    color: var(--accent-text);
  }
  .avatar {
    display: grid;
    flex: none;
    place-items: center;
    width: 24px;
    height: 24px;
    border-radius: var(--radius-full);
    background: var(--surface-pressed);
    color: var(--text-secondary);
    font-size: var(--text-xs);
    font-weight: var(--weight-semibold);
  }
  .txt {
    display: grid;
    min-width: 0;
    line-height: 1.3;
  }
  .user,
  .from {
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .user {
    font-size: var(--text-md);
    font-weight: var(--weight-medium);
  }
  .from,
  .note {
    margin: 0;
    color: var(--text-secondary);
    font-size: var(--text-xs);
  }
  .note {
    padding: 0 2px;
  }
  /* Nothing saved: a quiet icon and one line. */
  .empty {
    display: flex;
    align-items: center;
    gap: 10px;
    padding: var(--space-1) 2px;
    color: var(--text-secondary);
    font-size: var(--text-sm);
  }
  .empty p {
    margin: 0;
  }
  .disc {
    display: grid;
    flex: none;
    place-items: center;
    width: 32px;
    height: 32px;
    border-radius: var(--radius-full);
    background: color-mix(in oklab, var(--text-primary) 5%, transparent);
  }
  .disc svg {
    fill: none;
    stroke: currentColor;
    stroke-width: 1.6;
    stroke-linecap: round;
    stroke-linejoin: round;
  }
  .warn {
    color: var(--danger);
  }
  .gen {
    display: grid;
    gap: var(--space-2);
    padding-top: var(--space-3);
    border-top: var(--border-w) solid var(--border);
  }
  .label {
    margin: 0;
    color: var(--text-secondary);
    font-size: var(--text-xs);
    font-weight: var(--weight-medium);
  }
  .pw {
    padding: var(--space-2) 10px;
    border-radius: var(--radius-md);
    background: light-dark(rgb(19 18 26 / 0.04), rgb(247 247 250 / 0.05));
    box-shadow: inset 0 0 0 var(--border-w) var(--border);
    font-family: var(--font-mono);
    font-size: var(--text-sm);
    letter-spacing: 0.02em;
    overflow-wrap: anywhere;
    user-select: all;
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
  /* The footer link: a full-width quiet row with a chevron. */
  .link {
    display: flex;
    align-items: center;
    min-height: 30px;
    margin: 0 calc(-1 * var(--space-2));
    padding: 0 10px;
    border-radius: var(--radius-md);
    color: var(--text-secondary);
    font-size: var(--text-sm);
    transition: background-color var(--motion-micro) var(--ease-standard);
  }
  .link span {
    flex: 1;
    text-align: left;
  }
  .link .icon {
    color: var(--text-tertiary);
  }
  .link:hover {
    background: var(--surface-hover);
    color: var(--text-primary);
  }
</style>