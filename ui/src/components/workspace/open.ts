// The sidebar "new" menu's lazy entry (WRK-001): TabList asks for this chunk on a right-click in the tab list's
// empty space or on the New tab row (or the context-menu key there), so the sidebar's eager bundle only knows when.
// One menu at a time; opening it again moves it to the new point. After Esc the focus returns to |returnTo|.
import { mount, unmount } from 'svelte';
import { call } from '../../lib/store.svelte';
import NewMenu from './NewMenu.svelte';
import { DEFAULT_MENU } from './menuModel';

let current: ReturnType<typeof mount> | null = null;
let host: HTMLElement | null = null;
// The last pref seen: the menu shows it at once and takes a newer one when its own workspace.menu answers.
let known: string | null = null;

function close(returnTo: HTMLElement | null | undefined, returnFocus: boolean): void {
  if (current) void unmount(current);
  current = null;
  host?.remove();
  host = null;
  if (returnFocus) returnTo?.focus();
}

export async function openNewMenu(x: number, y: number, returnTo?: HTMLElement | null): Promise<void> {
  if (known === null) {
    // First time: wait briefly for the user's order so the menu does not reshuffle in front of them.
    known = await Promise.race([
      call('workspace.menu').then(
        (r) => {
          const items = (r as { items?: unknown } | null)?.items;
          return typeof items === 'string' ? items : DEFAULT_MENU;
        },
        () => DEFAULT_MENU,
      ),
      new Promise<string>((r) => setTimeout(() => r(DEFAULT_MENU), 250)),
    ]);
  }
  close(null, false);
  host = document.createElement('div');
  document.body.append(host);
  current = mount(NewMenu, {
    target: host,
    props: {
      x,
      y,
      initial: known,
      onClose: (returnFocus: boolean) => close(returnTo, returnFocus),
      onPref: (items: string) => (known = items),
    },
  });
}

export function closeNewMenu(): void {
  close(null, false);
}
