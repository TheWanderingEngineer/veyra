// The sidebar's side of "Tabs from other devices" and "Send tab to device" (SYNC-011, SYNC-012), started by
// PanelChrome.svelte (a lazy chunk mounted right after the bridge connects, so none of this counts against the
// sidebar's eager budget). It learns this window's id from synctabs.received, then:
//  - mounts IncomingTab.svelte (loaded with the first tab sent to this device) when this window is the profile's
//    active one; the card follows synctabs.received by itself from then on;
//  - opens / closes the "Tabs from other devices" sheet (SyncedTabsPanel.svelte, loaded on first use) for the
//    synctabs.show event of this window (command palette, the command's shortcut) and for the main menu's
//    `veyra:synced-tabs` DOM event;
//  - confirms sends made from the command palette or the page context menu of this window (synctabs.sent);
//  - mounts the sidebar section with other devices' tabs (SidebarSynced.svelte, loaded once synctabs.list has some
//    to show) into the slot under this window's tabs (TabList.svelte, [data-synctabs-slot]); the section follows
//    synctabs.changed by itself from then on (and draws nothing while there is nothing to show).
// Private windows: nothing (sync data is not shown there; synctabs.* answers 403, so they never learn their id).
import { mount, unmount } from 'svelte';
import { call, onFeatureEvent, ui } from '../../lib/store.svelte';
import { toast } from '../../lib/toast';
import { parseList, parseReceived, showsReceived, sidebarDevices } from './model';

let aside: HTMLElement | null = null;
let windowId = 0;
let panel: Record<string, unknown> | null = null;
let opening = false;
let notice: Record<string, unknown> | null = null;
let mounting = false;
let section: Record<string, unknown> | null = null;
let checking = false;
let checkTimer: ReturnType<typeof setTimeout> | undefined;

/** Mounts the sidebar section once there are other devices' tabs to show (until then: one list call per change). */
async function checkSection(): Promise<void> {
  const slot = aside?.querySelector<HTMLElement>('[data-synctabs-slot]');
  if (section || checking || !slot) return;
  checking = true;
  try {
    const initial = parseList(await call('synctabs.list'));
    if (!sidebarDevices(initial).length || section || !aside) return;
    const { default: Section } = await import('./SidebarSynced.svelte');
    if (!section && aside && slot.isConnected) section = mount(Section, { target: slot, props: { initial } });
  } catch {
    /* Sync not running: nothing to show. */
  } finally {
    checking = false;
  }
}

function scheduleCheck(): void {
  if (section) return;
  clearTimeout(checkTimer);
  checkTimer = setTimeout(() => void checkSection(), 250);
}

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
    onFeatureEvent('synctabs.changed', scheduleCheck),
    onFeatureEvent('sync.changed', scheduleCheck),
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
  void checkSection();
  return () => {
    clearTimeout(checkTimer);
    if (section) void unmount(section);
    section = null;
    offs.forEach((off) => off());
    document.removeEventListener('veyra:synced-tabs', onMenu);
    closePanel(false);
    if (notice) void unmount(notice);
    notice = null;
    aside = null;
  };
}
