// What the "Tabs from other devices" sheet (SyncedTabsPanel.svelte) and the sidebar section (SidebarSynced.svelte)
// share beyond the data model (model.ts): favicons borrowed from tabs open here, and opening a copy of a tab.
import { call } from '../../lib/store.svelte';
import { toast } from '../../lib/toast';
import { isImageDataUrl } from '../../lib/url';
import { hostOf, type RemoteTab } from './model';

/** Synced tabs carry no icons: the favicon of a tab open here on the same site, by host. */
export function iconsByHost(tabs: readonly { url: string; favicon: string | null }[]): Map<string, string> {
  const m = new Map<string, string>();
  for (const t of tabs) {
    const host = hostOf(t.url);
    if (host && !m.has(host) && isImageDataUrl(t.favicon)) m.set(host, t.favicon);
  }
  return m;
}

export const letterOf = (t: RemoteTab): string => [...(hostOf(t.url) || t.title.trim() || '·')][0]!.toUpperCase();

/**
 * Opens copies of |urls| here (synctabs.open): a click in front, Ctrl/Cmd or middle click in the background,
 * Shift in a new window. Nothing changes on the other device. Resolves to whether it opened in the foreground
 * (the sheet closes then), null if it failed (a toast says why).
 */
export async function openTabs(urls: string[], e?: MouseEvent | KeyboardEvent): Promise<boolean | null> {
  if (!urls.length) return null;
  const newWindow = !!e?.shiftKey;
  const background = !newWindow && !!e && (e.ctrlKey || e.metaKey || ('button' in e && e.button === 1));
  try {
    await call('synctabs.open', { urls: urls.slice(0, 100), background, newWindow });
    if (urls.length > 1) toast(`Opened ${Math.min(urls.length, 100)} tabs`);
    return !background;
  } catch (err) {
    toast(`Could not open ${urls.length > 1 ? 'the tabs' : 'the tab'} (${err instanceof Error ? err.message : String(err)})`, { kind: 'error' });
    return null;
  }
}
