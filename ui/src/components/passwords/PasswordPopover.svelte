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
    <p class="empty">No saved passwords for this site</p>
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
  <button type="button" class="link" onclick={manage}>Manage passwords</button>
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
    max-width: 320px;
    max-height: min(480px, calc(100vh - 56px));
    overflow-y: auto;
    margin-left: auto;
    padding: var(--space-3);
    border: var(--border-w) solid var(--border-strong);
    border-radius: var(--radius-lg);
    background: var(--surface);
    box-shadow: var(--shadow-popover);
  }
  .pop:focus-visible {
    outline: none;
  }
  h2 {
    margin: 0;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
    font-size: var(--text-md);
    font-weight: var(--weight-semibold);
  }
  ul {
    margin: 0 calc(-1 * var(--space-1));
    padding: 0;
    list-style: none;
  }
  .acct {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    width: 100%;
    min-height: var(--row-h);
    padding: var(--space-1);
    border-radius: var(--radius-md);
    text-align: left;
  }
  .acct:hover:not(:disabled),
  .acct:focus-visible {
    background: var(--surface-hover);
  }
  .acct.picked {
    box-shadow: inset 0 0 0 var(--border-w) var(--border-strong);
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
  }
  .user,
  .from {
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .user {
    font-size: var(--text-sm);
  }
  .from,
  .empty,
  .note {
    margin: 0;
    color: var(--text-secondary);
    font-size: var(--text-xs);
  }
  .empty {
    font-size: var(--text-sm);
  }
  .warn {
    color: var(--warning);
  }
  .gen {
    display: grid;
    gap: var(--space-2);
    padding-top: var(--space-2);
    border-top: var(--border-w) solid var(--border);
  }
  .label {
    margin: 0;
    font-size: var(--text-sm);
    font-weight: var(--weight-medium);
  }
  .pw {
    padding: var(--space-2);
    border-radius: var(--radius-md);
    background: var(--surface-hover);
    font-family: var(--font-mono);
    font-size: var(--text-sm);
    overflow-wrap: anywhere;
    user-select: all;
  }
  .acts {
    display: flex;
    flex-wrap: wrap;
    gap: var(--space-1);
  }
  .acts button {
    min-height: 26px;
    padding: 0 var(--space-2);
    border: var(--border-w) solid var(--border-strong);
    border-radius: var(--radius-md);
    font-size: var(--text-sm);
  }
  .acts button:hover:not(:disabled) {
    background: var(--surface-hover);
  }
  .acts .primary {
    border-color: transparent;
    background: var(--accent);
    color: var(--accent-text);
  }
  .acts .primary:hover:not(:disabled) {
    background: color-mix(in oklab, var(--accent) 88%, var(--text-primary));
  }
  .link {
    justify-self: start;
    min-height: 26px;
    padding: var(--space-1) var(--space-2);
    margin-left: calc(-1 * var(--space-2));
    border-radius: var(--radius-md);
    color: var(--accent);
    font-size: var(--text-sm);
  }
  .link:hover {
    background: var(--surface-pressed);
  }
</style>
