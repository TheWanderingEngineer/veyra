// The sidebar's "new" menu (WRK-001): what it lists and how the user's choice is stored. The pref
// appearance.workspaceMenu (workspace.menu / workspace.setMenu, docs/bridge/workspace.md) is the item IDs in order,
// comma-separated, a hidden one prefixed with "!"; the browser normalizes it the same way
// (app/features/workspace/core/workspace_menu.cc). "New browser tab" and "Customize menu" are always there.
import type { WsIconName } from '../../lib/workspaceIcons';

export type MenuItemId = 'kanban' | 'canvas' | 'mindmap' | 'dashboard' | 'pomodoro' | 'vault' | 'stash';
export type Section = 'workspace' | 'utilities';

export interface MenuItemDef {
  id: MenuItemId;
  label: string;
  section: Section;
  icon: WsIconName;
}

export const MENU_ITEMS: readonly MenuItemDef[] = [
  { id: 'kanban', label: 'Kanban Board', section: 'workspace', icon: 'kanban' },
  { id: 'canvas', label: 'Canvas', section: 'workspace', icon: 'canvas' },
  { id: 'mindmap', label: 'Mind Map', section: 'workspace', icon: 'mindmap' },
  { id: 'dashboard', label: 'Dashboard', section: 'workspace', icon: 'dashboard' },
  { id: 'pomodoro', label: 'Pomodoro', section: 'workspace', icon: 'pomodoro' },
  { id: 'vault', label: 'Vault', section: 'utilities', icon: 'vault' },
  { id: 'stash', label: 'Stash', section: 'utilities', icon: 'stash' },
];

export const SECTION_LABEL: Record<Section, string> = { workspace: 'Workspace', utilities: 'Utilities' };

export interface MenuEntry {
  id: MenuItemId;
  shown: boolean;
}

const byId = new Map(MENU_ITEMS.map((d) => [d.id, d]));
export const itemDef = (id: MenuItemId): MenuItemDef => byId.get(id)!;

/** The stored pref as a complete list: unknown and repeated IDs dropped, missing ones added (shown) at the end. */
export function parseMenuPref(stored: unknown): MenuEntry[] {
  const out: MenuEntry[] = [];
  const seen = new Set<string>();
  const text = typeof stored === 'string' ? stored.slice(0, 512) : '';
  for (const raw of text.split(',')) {
    const hidden = raw.startsWith('!');
    const id = hidden ? raw.slice(1) : raw;
    if (byId.has(id as MenuItemId) && !seen.has(id)) {
      seen.add(id);
      out.push({ id: id as MenuItemId, shown: !hidden });
    }
  }
  for (const d of MENU_ITEMS) if (!seen.has(d.id)) out.push({ id: d.id, shown: true });
  return out;
}

export const menuPrefText = (entries: readonly MenuEntry[]): string =>
  entries.map((e) => (e.shown ? e.id : `!${e.id}`)).join(',');

export const DEFAULT_MENU = menuPrefText(MENU_ITEMS.map((d) => ({ id: d.id, shown: true })));

/** Entries of one section, in the user's order. */
export const sectionEntries = (entries: readonly MenuEntry[], section: Section): MenuEntry[] =>
  entries.filter((e) => itemDef(e.id).section === section);

/**
 * Moves |id| one place up (-1) or down (+1) among the entries of its own section (items never change section).
 * Returns a new list; unchanged at the ends.
 */
export function moveEntry(entries: readonly MenuEntry[], id: MenuItemId, step: -1 | 1): MenuEntry[] {
  const section = itemDef(id).section;
  const idx = entries.map((e, i) => [e, i] as const).filter(([e]) => itemDef(e.id).section === section);
  const at = idx.findIndex(([e]) => e.id === id);
  const to = at + step;
  if (at < 0 || to < 0 || to >= idx.length) return [...entries];
  const out = [...entries];
  const a = idx[at][1];
  const b = idx[to][1];
  [out[a], out[b]] = [out[b], out[a]];
  return out;
}

/** Moves |id| to position |index| among its section's entries (drag and drop). */
export function placeEntry(entries: readonly MenuEntry[], id: MenuItemId, index: number): MenuEntry[] {
  const section = itemDef(id).section;
  const own = sectionEntries(entries, section);
  const from = own.findIndex((e) => e.id === id);
  if (from < 0) return [...entries];
  const [moved] = own.splice(from, 1);
  own.splice(Math.max(0, Math.min(index, own.length)), 0, moved);
  // Put the section's entries back into the places its entries held.
  let k = 0;
  return entries.map((e) => (itemDef(e.id).section === section ? own[k++] : e));
}

export const toggleEntry = (entries: readonly MenuEntry[], id: MenuItemId): MenuEntry[] =>
  entries.map((e) => (e.id === id ? { ...e, shown: !e.shown } : e));

/** "Ctrl+T" / "⌘T" and its aria-keyshortcuts form. */
export function newTabKeys(mac: boolean): { text: string; aria: string } {
  return mac ? { text: '⌘T', aria: 'Meta+T' } : { text: 'Ctrl+T', aria: 'Control+T' };
}
