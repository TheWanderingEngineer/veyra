// Behavior of the sidebar's key button (PasswordButton.svelte), lazily loaded right after the sidebar mounts so the
// startup bundle holds only its markup (PWD-004, docs/bridge/passwords.md):
//   - shown for http(s) pages only: passwords.forTab for the active tab, again when its URL changes, the vault
//     changes (passwords.changed) or a sign-in field of the tab gets or loses focus (passwords.field); hidden when
//     forTab fails (no password feature, the tab is gone);
//   - a badge with the number of saved accounts for the page;
//   - click: the account chooser (PasswordPopover.svelte, its own lazy chunk, loaded on first open);
//   - a focused sign-in field ('login') with saved accounts opens the chooser by itself, without taking keyboard
//     focus (the user is typing in the page). 'none' does not close it (the user may be on the way to click it);
//     presses in the page close it through lib/dismiss.ts as for every sidebar popover. After the user filled a
//     login, it stays closed for that page until its URL changes (filling moves focus in the page again).
import { mount, unmount, untrack } from 'svelte';
import './passwords.css';
import { call, onFeatureEvent, ui } from '../../lib/store.svelte';
import { parseFieldEvent, parseTab, type Field, type TabPasswords } from './model';

type Popover = typeof import('./PasswordPopover.svelte').default;

/** Wires the key button in |root| (the .pw-key wrapper); returns the function that undoes it. */
export function attach(root: HTMLElement): () => void {
  const btn = root.querySelector('button')!;
  const badge = root.querySelector<HTMLElement>('.pw-n')!;
  let data = $state.raw<TabPasswords | null>(null);
  let popup: Record<string, unknown> | null = null;
  let Pop: Popover | null = null;
  let seq = 0;
  /** "tabId url" of the page where the user filled a login: no automatic opening there. */
  let quiet = '';
  const page = () => `${ui.activeId} ${ui.nav.url}`;
  let field: { page: string; field: Field } = { page: '', field: 'none' };

  function apply(t: TabPasswords | null): void {
    // A press in the sidebar takes focus from the page, so the field reported then is 'none': the chooser keeps
    // showing what the field focused last on this page needs (the generated password for a new-password field).
    if (t?.field !== 'none') field = { page: page(), field: t?.field ?? 'none' };
    else if (field.page === page()) t = { ...t, field: field.field };
    data = t?.applicable ? t : null;
    root.hidden = !data;
    const n = data?.accounts.length ?? 0;
    badge.textContent = n ? (n > 99 ? '99+' : String(n)) : '';
    const label = data
      ? n
        ? `Saved passwords: ${n} for ${data.host}`
        : `Saved passwords: none for ${data.host}`
      : 'Saved passwords';
    btn.setAttribute('aria-label', label);
    btn.title = label;
    if (!data) close(false);
  }

  async function load(): Promise<TabPasswords | null> {
    const id = ui.activeId;
    const mine = ++seq;
    if (id === null) {
      apply(null);
      return null;
    }
    try {
      const t = parseTab(await call('passwords.forTab', { tabId: id }));
      if (mine === seq) apply(t?.tabId === id ? t : null);
    } catch {
      if (mine === seq) apply(null); // No password feature (dev mock without it) or the tab is gone: hidden.
    }
    return data;
  }

  async function open(focus: boolean): Promise<void> {
    if (popup || !data) return;
    Pop ??= (await import('./PasswordPopover.svelte')).default;
    if (popup || !data) return;
    popup = mount(Pop, {
      target: root,
      props: {
        get data() {
          return data!;
        },
        focus,
        onclose: close,
        onfilled: () => (quiet = page()),
      },
    });
    btn.setAttribute('aria-expanded', 'true');
  }

  function close(returnFocus: boolean): void {
    if (!popup) return;
    const inst = popup;
    popup = null;
    void unmount(inst);
    btn.setAttribute('aria-expanded', 'false');
    if (returnFocus) btn.focus();
  }

  const onClick = () => (popup ? close(false) : void open(true));
  // Focus leaving the button and its chooser (Tab onwards), or a press elsewhere in the sidebar (the chooser may
  // have opened without focus, so no focusout comes then).
  const onFocusOut = (e: FocusEvent) => {
    if (popup && !(e.relatedTarget instanceof Node && root.contains(e.relatedTarget))) close(false);
  };
  const onPress = (e: PointerEvent) => {
    if (popup && !(e.target instanceof Node && root.contains(e.target))) close(false);
  };
  btn.addEventListener('click', onClick);
  root.addEventListener('focusout', onFocusOut);
  document.addEventListener('pointerdown', onPress, true);

  let timer: ReturnType<typeof setTimeout> | undefined;
  const later = () => {
    clearTimeout(timer);
    timer = setTimeout(() => void load(), 100);
  };
  const offs = [
    onFeatureEvent('passwords.changed', later),
    onFeatureEvent('passwords.field', (d) => {
      const f = parseFieldEvent(d);
      if (!f || f.tabId !== ui.activeId) return;
      // The browser filled the login picked on the identifier step into this password step: no chooser.
      if (f.filled) quiet = page();
      void load().then((t) => {
        if (f.field === 'login' && f.accounts > 0 && t?.accounts.length && t.tabId === ui.activeId && quiet !== page()) {
          void open(false);
        }
      });
    }),
    $effect.root(() => {
      // Every snapshot replaces ui.nav: the derived string changes only with the tab or its URL.
      const where = $derived(ui.connected ? page() : '');
      $effect(() => {
        if (where) untrack(load);
      });
      // Another tab or another page: the chooser belonged to the previous one.
      $effect(() => {
        void where;
        untrack(() => close(false));
      });
    }),
  ];

  return () => {
    close(false);
    clearTimeout(timer);
    btn.removeEventListener('click', onClick);
    root.removeEventListener('focusout', onFocusOut);
    document.removeEventListener('pointerdown', onPress, true);
    for (const off of offs) off();
  };
}
