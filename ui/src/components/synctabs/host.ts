// The sidebar's side of "Tabs from other devices" and "Send tab to device" (SYNC-011, SYNC-012), started by
// PanelChrome.svelte (a lazy chunk mounted right after the bridge connects, so none of this counts against the
// sidebar's eager budget). It learns this window's id from synctabs.received, then:
//  - mounts IncomingTab.svelte (loaded with the first tab sent to this device) when this window is the profile's
//    active one; the card follows synctabs.received by itself from then on;
//  - opens / closes the "Tabs from other devices" sheet (SyncedTabsPanel.svelte, loaded on first use) for the
//    synctabs.show event of this window (command palette, the command's shortcut) and for the main menu's
//    `veyra:synced-tabs` DOM event;
//  - confirms sends made from the command palette or the page context menu of this window (synctabs.sent).
// Private windows: nothing (sync data is not shown there; synctabs.* answers 403, so they never learn their id).
import { mount, unmount } from 'svelte';
import { call, onFeatureEvent, ui } from '../../lib/store.svelte';
import { toast } from '../../lib/toast';
import { parseReceived, showsReceived } from './model';

let aside: HTMLElement | null = null;
let windowId = 0;
let panel: Record<string, unknown> | null = null;
let opening = false;
let notice: Record<string, unknown> | null = null;
let mounting = false;

async function refresh(): Promise<void> {
  if (notice || mounting) return;  // The card keeps itself up to date.
  try {
    const r = parseReceived(await call('synctabs.received'));
    windowId = r.windowId;
    if (!showsReceived(r) || notice || mounting || !aside) return;
    mounting = true;
    const { default: IncomingTab } = await import('./IncomingTab.svelte');
    if (!notice && aside) notice = mount(IncomingTab, { target: aside, props: { initial: r.items } });
  } catch {
    /* Signed out, private, or sync not running: nothing to show. */
  } finally {
    mounting = false;
  }
}

function closePanel(returnFocus: boolean): void {
  if (!panel) return;
  void unmount(panel);
  panel = null;
  if (returnFocus) aside?.querySelector<HTMLElement>('input')?.focus();
}

async function togglePanel(): Promise<void> {
  if (panel) return closePanel(true);
  if (opening || !aside) return;
  opening = true;
  try {
    const { default: Panel } = await import('./SyncedTabsPanel.svelte');
    if (!panel && aside) panel = mount(Panel, { target: aside, props: { onclose: closePanel } });
  } finally {
    opening = false;
  }
}

/** Call once with the sidebar element; returns the cleanup. */
export function startSyncTabs(el: HTMLElement): () => void {
  if (ui.private) return () => {};
  aside = el;
  const offs = [
    onFeatureEvent('synctabs.received', () => void refresh()),
    onFeatureEvent('synctabs.show', (d) => {
      if (windowId && d.windowId === windowId) void togglePanel();
    }),
    onFeatureEvent('synctabs.sent', (d) => {
      if (!windowId || d.windowId !== windowId) return;
      const device = typeof d.device === 'string' ? d.device : '';
      const error = typeof d.error === 'string' ? d.error : '';
      if (device) toast(`Sent to ${device}`);
      else toast(error || 'Could not send the tab', { kind: 'error' });
    }),
  ];
  const onMenu = () => void togglePanel();
  document.addEventListener('veyra:synced-tabs', onMenu);
  void refresh();
  return () => {
    offs.forEach((off) => off());
    document.removeEventListener('veyra:synced-tabs', onMenu);
    closePanel(false);
    if (notice) void unmount(notice);
    notice = null;
    aside = null;
  };
}
