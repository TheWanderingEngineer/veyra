/**
 * Sidebar page basics, part of the lazy PanelChrome chunk (nothing here counts against the sidebar's eager budget;
 * PanelChrome mounts right after the bridge connects).
 *
 * DND-001: text dropped onto the sidebar opens a tab, like text typed into the address field (a URL opens, anything
 * else searches with the profile's engine; the native side decides, ui/BRIDGE.md `tabs.new`). Links and files need
 * nothing here: Chromium navigates the drop target to them and the native side turns that into a new tab
 * (app/core/veyra_window_page.cc), so their drops are left alone.
 *
 * TAB-007: in a long tab list the active tab is scrolled into view whenever it changes (a click, Ctrl+Tab,
 * Ctrl+1..9, tab search, a new tab), never while the user scrolls on their own.
 */
import { send, ui } from './store.svelte';

const MAX_TEXT = 32 * 1024; // tabs.new's length cap.

function droppedText(e: DragEvent): boolean {
  const types = e.dataTransfer?.types ?? [];
  return types.includes('text/plain') && !types.includes('text/uri-list') && !types.includes('Files');
}

/** Drops into text fields keep their default (the text is inserted). */
function intoField(e: DragEvent): boolean {
  return !!(e.target as Element | null)?.closest?.('input, textarea, [contenteditable]');
}

/** Starts both behaviours for the sidebar element; returns the cleanup. */
export function startSidebarBasics(aside: HTMLElement): () => void {
  const over = (e: DragEvent) => {
    if (!droppedText(e) || intoField(e)) return;
    e.preventDefault(); // Accept the drop.
    if (e.dataTransfer) e.dataTransfer.dropEffect = 'copy';
  };
  const drop = (e: DragEvent) => {
    if (!droppedText(e) || intoField(e)) return;
    e.preventDefault();
    const text = (e.dataTransfer?.getData('text/plain') ?? '').trim().slice(0, MAX_TEXT);
    if (text) void send('tabs.new', { url: text });
  };
  aside.addEventListener('dragover', over);
  aside.addEventListener('drop', drop);

  let shown = 0;
  const follow = () => {
    const id = ui.activeId;
    if (!id || id === shown) return;
    const row = aside.querySelector<HTMLElement>(`[data-key="t${id}"]`);
    if (!row) return; // Not rendered yet (the next mutation tries again).
    shown = id;
    row.scrollIntoView({ block: 'nearest' });
  };
  const observer = new MutationObserver(follow);
  observer.observe(aside, { subtree: true, childList: true, attributes: true, attributeFilter: ['aria-selected'] });
  follow();

  return () => {
    aside.removeEventListener('dragover', over);
    aside.removeEventListener('drop', drop);
    observer.disconnect();
  };
}
