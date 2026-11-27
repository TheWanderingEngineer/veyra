// State of veyra://vault/: the route, the status, what the current view lists, the search, the selection and the
// transfers, with the loaders and the event handling (the startup part; the operations views and menus share are
// ./ops.ts, lazy). One instance (`vault`) for the page. The browser is the source of truth: every change reloads
// the view from its local index (cheap, VAULT_SPEC §11.3); nothing here edits items optimistically beyond hiding
// what was just trashed or moved (ops.ts).
import type { Component } from 'svelte';
import type { Collection, Crumb, FilterChip, HomeReply, StashItem, TagCount, Transfer, VaultItem, VaultStatus, ViewPrefs } from '../../lib/vault-types';
import { api, categoriesOf } from './api';
import { chipMatches, emptySelection, hashOf, pruneSelection, reasonOf, routeOf, type Route, type Selection } from './core';
import { parseStatus } from './parse';

/** A menu over the page (rendered by the views chunk): rows, where, and what a pick does. */
export interface MenuState {
  x: number;
  y: number;
  rows: ({ id: string; label: string; key?: string; danger?: boolean; disabled?: boolean; checked?: boolean; icon?: string } | 'sep')[];
  label: string;
  pick: (id: string) => void;
}

class VaultPage {
  route: Route = $state(routeOf(location.hash));
  status: VaultStatus | null = $state.raw(null);
  prefs: ViewPrefs = $state.raw({ view: 'grid', sort: 'name', desc: false, details: false });

  /** The listing of the current view (folder, trash, recent, search results). */
  items: VaultItem[] = $state.raw([]);
  total = $state(0);
  path: Crumb[] = $state.raw([]);
  folder: VaultItem | null = $state.raw(null);
  loading = $state(true);
  /** The last load's failure (the views show it in words), or null. */
  failure: unknown = $state.raw(null);
  home: HomeReply | null = $state.raw(null);
  pinned: Collection[] = $state.raw([]);
  tags: TagCount[] = $state.raw([]);

  query = $state('');
  chip: FilterChip = $state('all');
  tagFilters: string[] = $state.raw([]);
  inFolder = $state(false);
  includeStash = $state(false);
  foundStash: StashItem[] = $state.raw([]);

  sel: Selection = $state.raw(emptySelection());
  /** Index of the item with keyboard focus in the current view. */
  focus = $state(-1);
  /** The item whose name is being edited inline (F2). */
  renaming = $state('');
  transfers: Transfer[] = $state.raw([]);
  /** Polite live region text (VAULT_SPEC §12.6). */
  live = $state('');
  menu: MenuState | null = $state.raw(null);
  /** A dialog (lazy component) over the page, or null. */
  modal: { C: Component<any>; props: Record<string, unknown> } | null = $state.raw(null);
  /** The note open in the editor ('' = none). */
  editing = $state('');
  /** Quick look: the index of the item shown (-1 = closed). */
  peek = $state(-1);
  /** Internal clipboard for Ctrl/Cmd+C / X inside the Vault. */
  clip: { ids: string[]; cut: boolean } | null = null;

  /** True while a search (words, tags or a chip outside a folder) replaces the view. */
  get searching(): boolean {
    return this.query.trim() !== '' || this.tagFilters.length > 0 || (this.chip !== 'all' && this.route.view === 'home');
  }
  /** The items shown: a folder listing is filtered by the chip here (folders stay), search results by the browser. */
  get shown(): VaultItem[] {
    if (this.searching || this.route.view !== 'files' || this.chip === 'all') return this.items;
    return this.items.filter((i) => chipMatches(i, this.chip));
  }
  get selected(): VaultItem[] {
    const ids = this.sel.ids;
    return ids.size ? this.shown.filter((i) => ids.has(i.id)) : [];
  }
  get inTrash(): boolean {
    return this.route.view === 'trash';
  }
  /** Where new things go: the open folder, else the Vault root. */
  get target(): string {
    return this.route.view === 'files' ? this.route.folderId : '';
  }
}

export const vault = new VaultPage();

// ------------------------------------------------------------------ navigation

export function go(r: Route): void {
  const hash = hashOf(r);
  if (location.hash !== hash) location.hash = hash;
  else void load();
}
export const openFolder = (id: string) => go({ view: 'files', folderId: id });

addEventListener('hashchange', () => {
  vault.route = routeOf(location.hash);
  vault.sel = emptySelection();
  vault.focus = -1;
  vault.renaming = '';
  if (vault.route.view !== 'files' && vault.route.view !== 'home') vault.chip = 'all';
  void load();
});

// ------------------------------------------------------------------ loading

let gen = 0;
/** Loads the current view (and nothing else); answers of an older load are dropped. */
export async function load(quiet = false): Promise<void> {
  const mine = ++gen;
  const v = vault;
  if (!quiet) v.loading = true;
  try {
    const r = v.route;
    const trash = r.view === 'trash';
    if (v.searching) {
      const res = await api.search({
        query: v.query.trim(),
        categories: categoriesOf(v.chip),
        tags: v.tagFilters,
        folderId: v.inFolder && r.view === 'files' ? r.folderId : undefined,
        includeStash: v.includeStash,
        includeTrash: trash,
        limit: 500,
      });
      if (mine !== gen) return;
      v.items = res.items;
      v.total = res.total;
      v.foundStash = res.stash;
    } else if (r.view === 'home') {
      const h = await api.home();
      if (mine !== gen) return;
      v.home = h;
      v.status = h.status;
      v.pinned = h.pinned;
      v.tags = h.tags;
      v.items = h.recent;
    } else if (r.view === 'files' || trash) {
      const page = (offset: number) => api.list(r.folderId, { trash, sort: v.prefs.sort, desc: v.prefs.desc, offset, limit: 1000 });
      const res = await page(0);
      if (mine !== gen) return;
      v.items = res.items;
      v.total = res.total;
      v.path = res.path;
      v.folder = res.folder;
      // Big folders: the rest in pages of 1000 (the grid is virtualized; the order is the browser's).
      for (let offset = res.items.length; offset < res.total && offset < 100_000; ) {
        const more = await page(offset);
        if (mine !== gen || !more.items.length) break;
        v.items = [...v.items, ...more.items];
        offset += more.items.length;
      }
    } else if (r.view === 'recent') {
      const items = await api.recent(categoriesOf(v.chip));
      if (mine !== gen) return;
      v.items = items;
    } else {
      if (r.view === 'collections') {
        const c = await api.collections();
        if (mine !== gen) return;
        v.pinned = c.pinned;
        v.tags = c.tags;
      }
      v.items = [];
    }
    v.failure = null;
    v.sel = pruneSelection(v.sel, v.shown.map((i) => i.id));
  } catch (e) {
    if (mine !== gen) return;
    const reason = reasonOf(e);
    // States the status explains (signed out, no Vault on the server, private) show their own screen.
    if (reason === 'signed_out' || reason === 'unavailable' || reason === 'forbidden') void loadStatus();
    else if (reason === 'not_found' && v.route.folderId) {
      say('That folder no longer exists', true);
      go({ view: v.route.view === 'trash' ? 'trash' : 'files', folderId: '' });
    }
    v.failure = e;
  } finally {
    if (mine === gen) v.loading = false;
  }
}

export async function loadStatus(): Promise<void> {
  try {
    vault.status = await api.status();
  } catch {
    /* The view shows the load failure. */
  }
}

let reloadTimer: ReturnType<typeof setTimeout> | undefined;
/** A reload soon (events arrive in bursts). */
export function reloadSoon(ms = 150): void {
  clearTimeout(reloadTimer);
  reloadTimer = setTimeout(() => void load(true), ms);
}

let searchTimer: ReturnType<typeof setTimeout> | undefined;
export function searchSoon(): void {
  clearTimeout(searchTimer);
  searchTimer = setTimeout(() => {
    vault.sel = emptySelection();
    vault.focus = -1;
    void load(true);
  }, 120);
}

type Listener = (name: string, data: Record<string, unknown>) => void;
const listeners = new Set<Listener>();
/** Every page event, for parts with their own handling (the Stash panel). Returns the unsubscribe function. */
export function listen(fn: Listener): () => void {
  listeners.add(fn);
  return () => listeners.delete(fn);
}

export async function start(): Promise<void> {
  try {
    vault.prefs = await api.viewPrefs();
  } catch {
    /* Defaults. */
  }
  await Promise.all([loadStatus(), load()]);
  api.subscribe((e) => {
    // Transfers and notices: the views chunk (ops.ts) through listen().
    for (const l of listeners) l(e.event, e.data);
    if (e.event === 'vault.changed') reloadSoon();
    else if (e.event === 'vault.status') {
      try {
        const wasOffline = vault.status?.state === 'offline';
        vault.status = parseStatus(e.data);
        if (wasOffline && vault.status.state !== 'offline') reloadSoon(0);
      } catch {
        /* Malformed: keep the last one. */
      }
    } else if (e.event === 'stash.changed' && vault.route.view === 'home') reloadSoon(300);
  });
}

// ------------------------------------------------------------------ shared basics

/** A result or failure in words: the live region and a toast (lib/toast.ts, loaded on first use). */
export function say(text: string, error = false): void {
  vault.live = text;
  void import('../../lib/toast').then((t) => t.toast(text, error ? { kind: 'error' } : undefined));
}
export const fail = (e: unknown) => void import('./model').then((m) => say(m.errorText(e), true));

/** Runs a bridge call; a failure is a toast. Returns the result or null. */
export async function run<T>(f: () => Promise<T>): Promise<T | null> {
  try {
    return await f();
  } catch (e) {
    fail(e);
    return null;
  }
}

export async function setPrefs(p: Partial<ViewPrefs>): Promise<void> {
  const sortChanged = (p.sort && p.sort !== vault.prefs.sort) || (p.desc !== undefined && p.desc !== vault.prefs.desc);
  vault.prefs = { ...vault.prefs, ...p };
  void api.setViewPrefs(p).catch(() => {});
  if (sortChanged && vault.route.view !== 'home') void load(true);
}
