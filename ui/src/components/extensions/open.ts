// Opens an extension button's menu (ExtensionMenu.svelte, EXT-011), one at a time. Loaded lazily with it by hook.ts.
import { mount, unmount } from 'svelte';
import ExtensionMenu from './ExtensionMenu.svelte';
import type { Extension } from '../../lib/types';

let open: { inst: Record<string, unknown>; button: HTMLElement } | null = null;

function close(returnFocus: boolean): void {
  if (!open) return;
  const { inst, button } = open;
  open = null;
  void unmount(inst);
  if (returnFocus && button.isConnected) button.focus();
}

/** Opens the menu of |ext| under its |button|, replacing one already open. */
export function openExtensionMenu(button: HTMLElement, ext: Extension): void {
  close(false);
  const target = button.closest<HTMLElement>('.sidebar') ?? document.body;
  open = { inst: mount(ExtensionMenu, { target, props: { ext, button, onClose: close } }), button };
}
