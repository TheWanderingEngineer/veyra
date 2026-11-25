// The tab list's rarely used parts in one lazy chunk (TabList.svelte loads it on the first press or right click):
// drag and drop (TAB-001, GRP-003), the tab / group menu (TAB-006, GRP-005) and the tab name field (TAB-014).
import { mount, unmount } from 'svelte';
import TabRename from '../components/TabRename.svelte';
import { ui } from './store.svelte';

export { startDrag } from './tabDrag';
export { default as TabMenu } from '../components/TabMenu.svelte';

/**
 * TAB-014: renames tab |id| of the list in |scroller| (F2, a double-click on the title, the menu's "Rename tab…"):
 * the name field takes the place of its row's title, mounted here rather than in TabList's markup so the sidebar's
 * eager chunk only knows when to ask for it. The title comes back when the field closes; after Enter or Esc the focus
 * returns to the row. A pinned tile has no room for it: |openMenu| opens its menu on the field.
 */
export function renameTab(
  scroller: HTMLElement | undefined,
  id: number,
  openMenu: (kind: 'tab', id: number, x: number, y: number, rename: boolean) => unknown,
): void {
  const row = scroller?.querySelector<HTMLElement>(`[data-key="t${id}"]`);
  const tab = ui.tabs.find((t) => t.id === id);
  const title = row?.querySelector<HTMLElement>('.title');
  if (!row || !tab || !title || row.querySelector('[data-act="edit"]')) return;
  if (tab.pinned) {
    const r = row.getBoundingClientRect();
    void openMenu('tab', id, r.left + 4, r.bottom, true);
    return;
  }
  title.hidden = true;
  const field = mount(TabRename, {
    target: row,
    anchor: title,
    props: {
      tab,
      onDone: (key: boolean) => {
        void unmount(field);
        title.hidden = false;
        if (key) row.focus();
      },
    },
  });
}
