// The sidebar's side of the reading list and reader view (RL-001, PG-006), started by PanelChrome.svelte (itself a
// lazy chunk, so none of this counts against the sidebar's eager budget):
//  - mounts the address field's reader / save buttons (ReaderChip.svelte, lazy) into AddressBar's
//    [data-readinglist-slot] once this window has a tab with a reader view or a page that can be saved; the chip
//    follows readinglist.tab by itself from then on;
//  - opens / closes the reading list sheet (ReadingListPanel.svelte, lazy) for readinglist.showPanel (its command
//    and shortcut) and the `veyra:reading-list` DOM event (main menu, the chip);
//  - confirms pages saved from this window's page context menu or shortcut (readinglist.added names the window).
// Private windows: the reader buttons only (the list is the profile's; readinglist.* answers 403 there).
import { mount, unmount } from 'svelte';
import { call, onFeatureEvent, ui } from '../../lib/store.svelte';
import { toast } from '../../lib/toast';
import { parseTabState, type TabReaderState } from './model';

let aside: HTMLElement | null = null;
let windowId = 0;
let chip: Record<string, unknown> | null = null;
let chipLoading = false;
let panel: Record<string, unknown> | null = null;
let opening = false;
const states = new Map<number, TabReaderState>();

async function mountChip(): Promise<void> {
  const slot = aside?.querySelector<HTMLElement>('[data-readinglist-slot]');
  if (chip || chipLoading || !slot) return;
  chipLoading = true;
  try {
    const { default: Chip } = await import('./ReaderChip.svelte');
    if (!chip && aside && slot.isConnected) chip = mount(Chip, { target: slot, props: { initial: new Map(states) } });
  } finally {
    chipLoading = false;
  }
}

function closePanel(returnFocus: boolean): void {
  if (!panel) return;
  void unmount(panel);
  panel = null;
  if (returnFocus) aside?.querySelector<HTMLElement>('input')?.focus();
}

async function togglePanel(): Promise<void> {
  if (ui.private) return;
  if (panel) return closePanel(true);
  if (opening || !aside) return;
  opening = true;
  try {
    const { default: Panel } = await import('./ReadingListPanel.svelte');
    if (!panel && aside) panel = mount(Panel, { target: aside, props: { onclose: closePanel } });
  } finally {
    opening = false;
  }
}

/** Call once with the sidebar element; returns the cleanup. */
export function startReadingList(el: HTMLElement): () => void {
  aside = el;
  const offs = [
    onFeatureEvent('readinglist.tab', (d) => {
      const s = parseTabState(d);
      if (!s) return;
      if (s.windowId) windowId = s.windowId;
      states.set(s.tabId, s);
      if (!chip && (s.reader || s.readerable || s.canSave)) void mountChip();
    }),
    onFeatureEvent('readinglist.showPanel', (d) => void (d.open && panel ? 0 : togglePanel())),
    onFeatureEvent('readinglist.added', (d) => {
      if (!windowId || d.windowId !== windowId || ui.private) return;
      toast(d.created === false ? 'Already in your reading list' : 'Added to reading list', {
        action: { label: 'Show', run: () => void (panel ? undefined : togglePanel()) },
      });
    }),
  ];
  const onMenu = () => void togglePanel();
  document.addEventListener('veyra:reading-list', onMenu);
  // The active tab's state may have been sent before this chunk loaded.
  if (ui.activeId !== null) {
    call('readinglist.tabState', { tabId: ui.activeId }).then(
      (d) => {
        const s = parseTabState(d);
        if (!s || !aside) return;
        if (s.windowId) windowId = s.windowId;
        if (!states.has(s.tabId)) states.set(s.tabId, s);
        if (!chip && (s.reader || s.readerable || s.canSave)) void mountChip();
      },
      () => {},
    );
  }
  return () => {
    offs.forEach((off) => off());
    document.removeEventListener('veyra:reading-list', onMenu);
    closePanel(false);
    if (chip) void unmount(chip);
    chip = null;
    states.clear();
    aside = null;
  };
}
