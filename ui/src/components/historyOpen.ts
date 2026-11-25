// Opens the Back / Forward history menu (HistoryMenu.svelte, PG-001). Lazily loaded together with it by
// NavBar.svelte, so the startup bundle holds only the button handlers. The menu is mounted into the navigation row
// (its positioned ancestor), under the button; one at a time.
import { mount, unmount } from 'svelte';
import HistoryMenu from './HistoryMenu.svelte';

let open: { inst: Record<string, unknown>; button: HTMLElement } | null = null;

function close(returnFocus: boolean): void {
  if (!open) return;
  const { inst, button } = open;
  open = null;
  void unmount(inst);
  if (returnFocus) button.focus();
}

/** Opens the menu of |button| (Back or Forward), replacing one already open. */
export function openHistory(button: HTMLElement, forward: boolean): void {
  close(false);
  const target = button.parentElement;
  if (!target) return;
  open = { inst: mount(HistoryMenu, { target, props: { forward, button, onClose: close } }), button };
}
