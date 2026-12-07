// EXT-011: a right click, the context menu key or Shift+F10 on an extension button (ExtensionBar.svelte) opens its
// menu (ExtensionMenu.svelte, mounted by open.ts: one lazy chunk). Started by PanelChrome (itself lazy), so the
// sidebar's startup bundle does not grow. App.svelte already keeps the page's own context menu away.
import { ui } from '../../lib/store.svelte';

export function startExtensionMenu(aside: HTMLElement): () => void {
  const on = (e: MouseEvent) => {
    const button = (e.target as Element | null)?.closest<HTMLElement>('[role="toolbar"][aria-label="Extensions"] > button');
    if (!button?.parentElement) return;
    // The buttons are the enabled extensions in order, then "Manage extensions".
    const ext = ui.extensions.filter((x) => x.enabled)[[...button.parentElement.children].indexOf(button)];
    if (!ext || !button.getAttribute('aria-label')?.startsWith(ext.name)) return;
    e.preventDefault();
    void import('./open').then((m) => m.openExtensionMenu(button, ext));
  };
  aside.addEventListener('contextmenu', on);
  return () => aside.removeEventListener('contextmenu', on);
}
