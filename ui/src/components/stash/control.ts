// Behavior of the footer's Stash button (VAULT_SPEC §12.4), lazily loaded right after the sidebar mounts so the
// startup bundle holds only the button's markup and one listener (Footer.svelte), like the ambient button:
//   - the count badge from stash.changed (the browser sends it once after ui.ready and on every change; the one
//     that may arrive before this chunk is handed over as |first|), "Stash, 3 items" as the accessible name;
//   - click and stash.show (Ctrl/Cmd+Shift+S, the palette's "Open Stash"): the popover (./open.ts, its own lazy chunk);
//   - a drop target: dragging files, images, links or text over it highlights it; a drop opens the popover and
//     stashes what was dropped.
import './button.css';
import { onFeatureEvent } from '../../lib/store.svelte';
import type { RawDrop } from './open';

const open = (btn: HTMLElement, d?: RawDrop) => import('./open').then((m) => m.toggle(btn, d));

/** "99+" above 99, '' for none (the badge hides). */
export const badgeText = (n: number): string => (n > 99 ? '99+' : n > 0 ? String(n) : '');
export const stashLabel = (n: number): string => (n > 0 ? `Stash, ${n} item${n === 1 ? '' : 's'}` : 'Stash');

export function attach(btn: HTMLElement | null, first?: Record<string, unknown>): void {
  if (!btn) return;
  const mac = /Mac/.test(navigator.platform);
  btn.title = `Stash (${mac ? '⌘⇧S' : 'Ctrl+Shift+S'})`;
  btn.setAttribute('aria-haspopup', 'dialog');
  btn.setAttribute('aria-expanded', 'false');
  btn.classList.add('stash-btn');
  const paint = (d?: Record<string, unknown>) => {
    const n = Math.max(0, Math.floor(Number(d?.count) || 0));
    btn.dataset.n = badgeText(n);
    btn.setAttribute('aria-label', stashLabel(n));
  };
  paint(first);
  onFeatureEvent('stash.changed', paint);
  onFeatureEvent('stash.show', () => void open(btn));

  btn.addEventListener('click', () => void open(btn));
  const external = (e: DragEvent) => {
    const t = e.dataTransfer;
    if (!t || t.types.includes('application/x-veyra-vault')) return null;
    if (!t.types.includes('Files') && !t.types.includes('text/uri-list') && !t.types.includes('text/plain')) return null;
    e.preventDefault();
    e.stopPropagation(); // Not the sidebar's own drop handling (text opens a tab there).
    return t;
  };
  btn.addEventListener('dragover', (e) => {
    const t = external(e);
    if (!t) return;
    t.dropEffect = 'copy';
    btn.classList.add('over');
  });
  btn.addEventListener('dragleave', () => btn.classList.remove('over'));
  btn.addEventListener('drop', (e) => {
    btn.classList.remove('over');
    const t = external(e);
    // Read now: the DataTransfer is empty once the event ends.
    if (t) void open(btn, { files: [...t.files], url: t.getData('text/uri-list'), text: t.getData('text/plain') });
  });
}
