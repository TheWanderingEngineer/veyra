// Behavior of the vault page's frame that the first paint does not need (a lazy chunk fetched at startup with the
// views): the Sort and New menus, drops onto breadcrumbs and the navigation, and the search field's keys (tag
// suggestions, Enter / Down into the results, Esc clears then leaves). The frame calls these once loaded.
import { tick } from 'svelte';
import type { SortKey } from '../../lib/vault-types';
import { SORT_LABELS, VAULT_MIME, type View } from './core';
import { completeTag, defaultDesc, suggestTags, tagPrefix } from './model';
import { SORTS } from './parse';
import { searchSoon, setPrefs, vault } from './store.svelte';

const mac = /Mac/.test(navigator.platform);
const below = (e: MouseEvent) => (e.currentTarget as HTMLElement).getBoundingClientRect();

export function sortMenu(e: MouseEvent): void {
  const r = below(e);
  const alpha = vault.prefs.sort === 'name' || vault.prefs.sort === 'kind';
  vault.menu = {
    x: r.right - 220,
    y: r.bottom + 6,
    label: 'Sort by',
    rows: [
      ...SORTS.map((s) => ({ id: s, label: SORT_LABELS[s], checked: vault.prefs.sort === s })),
      'sep',
      { id: 'asc', label: alpha ? 'A to Z' : 'Oldest / smallest first', checked: !vault.prefs.desc },
      { id: 'desc', label: alpha ? 'Z to A' : 'Newest / largest first', checked: vault.prefs.desc },
    ],
    pick: (id) => void setPrefs(id === 'asc' || id === 'desc' ? { desc: id === 'desc' } : { sort: id as SortKey, desc: defaultDesc(id as SortKey) }),
  };
}

export function newMenu(e: MouseEvent): void {
  const r = below(e);
  vault.menu = {
    x: r.right - 220,
    y: r.bottom + 6,
    label: 'New',
    rows: [
      { id: 'newFolder', label: 'Folder', icon: 'folder', key: mac ? '⇧⌘N' : 'Ctrl+Shift+N' },
      { id: 'newNote', label: 'Note', icon: 'note' },
      { id: 'newLink', label: 'Link…', icon: 'link' },
      'sep',
      { id: 'upload', label: 'Upload files…', icon: 'upload' },
      { id: 'uploadFolder', label: 'Upload folder…', icon: 'folder' },
    ],
    pick: (id) => void import('./actions').then((m) => m.runMenu(id, [])),
  };
}

// ------------------------------------------------------------------ drops onto breadcrumbs and the navigation

/** dragover on a breadcrumb: takes Vault items (move) and outside drops (upload). True while it is a target. */
export function crumbOver(e: DragEvent, id: string): boolean {
  if (!e.dataTransfer || id === vault.route.folderId) return false;
  e.preventDefault();
  e.stopPropagation();
  e.dataTransfer.dropEffect = e.dataTransfer.types.includes(VAULT_MIME) ? 'move' : 'copy';
  return true;
}
export function crumbDrop(e: DragEvent, id: string): void {
  if (!e.dataTransfer || id === vault.route.folderId) return;
  e.preventDefault();
  e.stopPropagation();
  const internal = e.dataTransfer.getData(VAULT_MIME);
  if (internal) return void import('./ops').then((m) => m.move(internal.split(','), id));
  void import('./dragtypes').then((d) => {
    const dropped = d.snapshot(e.dataTransfer!);
    void import('./actions').then((m) => m.dropInto(id, dropped));
  });
}

const takes = (v: View) => v === 'files' || v === 'trash';
/** dragover on a navigation item: "All files" (move to the root) and Trash take dragged Vault items. */
export function navOver(e: DragEvent, v: View): boolean {
  if (!takes(v) || !e.dataTransfer?.types.includes(VAULT_MIME)) return false;
  e.preventDefault();
  e.dataTransfer.dropEffect = 'move';
  return true;
}
export function navDrop(e: DragEvent, v: View): void {
  const ids = e.dataTransfer?.getData(VAULT_MIME);
  if (!ids || !takes(v)) return;
  e.preventDefault();
  const list = ids.split(',');
  void import('./ops').then((m) => (v === 'files' ? m.move(list, '') : m.trash(vault.items.filter((i) => list.includes(i.id)))));
}

// ------------------------------------------------------------------ the search field

/** Tag suggestions for a "#ta" being typed at the end of the query. */
export function suggestionsFor(query: string, tags: { tag: string; count: number }[]): string[] {
  const p = tagPrefix(query);
  return p === null ? [] : suggestTags(p, tags);
}

/** Keys in the search field; |state| holds the highlighted tag suggestion. */
export function searchKey(e: KeyboardEvent, field: HTMLInputElement, suggestions: string[], state: { index: number }): void {
  if (suggestions.length && (e.key === 'ArrowDown' || e.key === 'ArrowUp')) {
    e.preventDefault();
    state.index = (state.index + (e.key === 'ArrowDown' ? 1 : -1) + suggestions.length) % suggestions.length;
  } else if (e.key === 'Enter' && suggestions[state.index]) {
    e.preventDefault();
    pickTag(field, suggestions[state.index]!, state);
  } else if ((e.key === 'Enter' || e.key === 'ArrowDown') && vault.shown.length) {
    // Into the results.
    e.preventDefault();
    vault.focus = 0;
    vault.sel = { ids: new Set([vault.shown[0]!.id]), anchor: 0 };
    void tick().then(() => document.querySelector<HTMLElement>('.vitems [data-i="0"]')?.focus());
  } else if (e.key === 'Escape') {
    e.preventDefault();
    e.stopPropagation();
    if (vault.query || vault.tagFilters.length) clearSearch();
    else field.blur();
  }
}

export function pickTag(field: HTMLInputElement, tag: string, state: { index: number }): void {
  vault.query = completeTag(vault.query, tag);
  state.index = -1;
  field.focus();
  searchSoon();
}

export function clearSearch(): void {
  vault.query = '';
  vault.tagFilters = [];
  searchSoon();
}

// ------------------------------------------------------------------ filter chips (drawn by Views.svelte)

export function setChip(c: import('../../lib/vault-types').FilterChip): void {
  vault.chip = c;
  // A folder listing is filtered on the page; everything else asks again.
  if (vault.route.view !== 'files' || vault.searching) searchSoon();
}
