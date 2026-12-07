// Tabs pack 2 in the sidebar (lazy, loaded by PanelChrome on the first "tabs.undo" event): the undo notice of
// TAB-016. After each undoable tab change the browser sends "tabs.undo" {canUndo, text, label, toast, toastMs};
// with toast: true the sidebar shows one toast ("Tab closed" / Undo), replaced by the next one (same key), never
// stacked. Ctrl/Cmd+Z and the menus' "Undo …" entry undo in the browser process; an event without toast (the stack
// changed by an undo) takes the notice down.
import { parseUndo } from '../components/ghostModel';
import { send } from './store.svelte';
import { toast, toasts } from './toast';

let shown = 0;

export function showUndo(data: Record<string, unknown>): void {
  const n = parseUndo(data);
  if (!n) return;
  if (!n.toast || !n.canUndo || !n.text) {
    if (shown) toasts.dismiss(shown);
    shown = 0;
    return;
  }
  // The same key replaces a shown notice in place.
  shown = toast(n.text, {
    key: 'tabs.undo',
    duration: n.toastMs,
    action: { label: 'Undo', run: () => send('tabs.undo', {}) },
  });
}
