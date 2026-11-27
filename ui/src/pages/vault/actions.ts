// What the menus, the keys and drops of veyra://vault/ do beyond opening and selecting (a lazy chunk): rename,
// move / copy to, tags, pin, copy to the clipboard, restore and delete forever (with confirmation), new folder /
// note / link, uploads (picker, paste, drops with the slice fallback and folder trees), the internal clipboard
// (Ctrl/Cmd+C / X / V) and the dialogs (each its own lazy chunk).
import type { Component } from 'svelte';
import type { VaultItem } from '../../lib/vault-types';
import { limited, sliceUpload, walk, type Dropped } from '../../components/stash/upload';
import { api as reads, call } from './api';
import { ops as api } from './api2';
import { bulkSentence, errorText, freeName, keepBothName, reasonOf, selectAll, type MenuId } from './model';
import { fail, go, load, run, say, vault } from './store.svelte';
import { download, move, open, trash } from './ops';
import { expectThumb } from './thumbs';

/** Shows a dialog component (lazy) over the page; it closes itself through `onclose`. */
export async function dialog(load: () => Promise<{ default: Component<any> }>, props: Record<string, unknown> = {}): Promise<void> {
  const C = (await load()).default;
  vault.modal = { C, props: { ...props, onclose: () => (vault.modal = null) } };
}

const confirm = (props: { title: string; text: string; action: string; danger?: boolean; run: () => unknown }) =>
  dialog(() => import('./dialogs/Confirm.svelte'), props);

export async function runMenu(id: MenuId | string, items: VaultItem[]): Promise<void> {
  const one = items[0];
  const ids = items.map((i) => i.id);
  switch (id) {
    case 'open':
      if (one) void open(one);
      return;
    case 'openTab':
      if (one) void open(one, true);
      return;
    case 'download':
      return download(items.filter((i) => i.kind === 'file').map((i) => i.id));
    case 'saveAs':
      return download(ids, true);
    case 'rename':
      if (one) vault.renaming = one.id;
      return;
    case 'move':
    case 'copyTo':
      return dialog(() => import('./dialogs/MoveDialog.svelte'), { items, copy: id === 'copyTo' });
    case 'tags':
      return dialog(() => import('./dialogs/TagsDialog.svelte'), { items });
    case 'pin':
    case 'unpin':
      if (!one) return;
      if (await run(() => api.pin({ kind: 'folder', id: one.id }, id === 'pin'))) say(id === 'pin' ? `“${one.name}” pinned to Home` : `“${one.name}” unpinned`);
      return void load(true);
    case 'copyText':
    case 'copyLink':
    case 'copyImage': {
      if (!one) return;
      const kind = await run(() => api.copyToClipboard(one.id));
      if (kind) say(kind === 'link' ? 'Link copied' : kind === 'image' ? 'Image copied' : 'Copied');
      return;
    }
    case 'properties':
      vault.prefs = { ...vault.prefs, details: true };
      void reads.setViewPrefs({ details: true }).catch(() => {});
      return;
    case 'trash':
      return trash(items);
    case 'restore':
      return restore(items);
    case 'purge':
      return purge(items);
    case 'emptyTrash':
      return emptyTrash();
    case 'newFolder':
      return newFolder();
    case 'newNote':
      return newNote();
    case 'newLink':
      return dialog(() => import('./dialogs/LinkDialog.svelte'), { folderId: vault.target });
    case 'upload':
      return pick(false);
    case 'uploadFolder':
      return pick(true);
    case 'paste':
      return paste();
    case 'selectAll':
      vault.sel = selectAll(vault.shown.map((i) => i.id));
      return;
  }
}

// ------------------------------------------------------------------ trash

export async function restore(items: VaultItem[]): Promise<void> {
  const r = await run(() => api.restore(items.map((i) => i.id)));
  if (!r) return;
  let text = items.length === 1 && r.done === 1 ? `“${items[0]!.name}” restored` : bulkSentence('restored', r.done, r.failed.length);
  if (r.movedToRoot.length) text += ` · ${r.movedToRoot.length} to the Vault root (their folder is gone)`;
  else if (r.renamed.length) text += ` · ${r.renamed.length} renamed to keep both`;
  say(text);
  void load(true);
}

export function purge(items: VaultItem[]): Promise<void> {
  const n = items.length;
  return confirm({
    title: 'Delete forever?',
    text: n === 1 ? `“${items[0]!.name}” will be deleted forever. This can't be undone.` : `${n} items will be deleted forever. This can't be undone.`,
    action: 'Delete forever',
    danger: true,
    run: async () => {
      const r = await run(() => api.purge(items.map((i) => i.id)));
      if (r) say(bulkSentence('deleted forever', r.done, r.failed.length));
      void load(true);
    },
  });
}

export function emptyTrash(): Promise<void> {
  const n = vault.status?.trashCount ?? vault.items.length;
  return confirm({
    title: 'Empty the Trash?',
    text: `${n === 1 ? '1 item' : `All ${n} items`} in the Trash will be deleted forever, on every device. This can't be undone.`,
    action: 'Empty Trash',
    danger: true,
    run: async () => {
      const r = await run(() => api.emptyTrash());
      if (r) say(r.done ? `Trash emptied · ${bulkSentence('deleted', r.done, r.failed.length)}` : 'The Trash was already empty');
      void load(true);
    },
  });
}

// ------------------------------------------------------------------ new things

export async function newFolder(): Promise<void> {
  const name = freeName('New folder', vault.items.filter((i) => i.parentId === vault.target).map((i) => i.name));
  const item = await run(() => api.createFolder(vault.target, name));
  if (!item) return;
  if (vault.route.view !== 'files') go({ view: 'files', folderId: vault.target });
  await load(true);
  const i = vault.shown.findIndex((x) => x.id === item.id);
  vault.sel = { ids: new Set([item.id]), anchor: i };
  vault.focus = i;
  vault.renaming = item.id;
}

export async function newNote(): Promise<void> {
  const item = await run(() => api.createNote(vault.target, '', ''));
  if (item) vault.editing = item.id;
}

async function pick(folders: boolean): Promise<void> {
  const n = await run(() => api.pick(vault.target, folders));
  if (n) say(`Uploading ${n === 1 ? '1 file' : `${n} files`}`);
}

export async function paste(): Promise<void> {
  if (vault.clip) return pasteClip();
  const r = await run(() => api.paste(vault.target));
  if (!r) return;
  if (r.kind === 'none') say('Nothing to paste');
  else if (r.kind === 'text') say('Pasted text saved as a note');
  else if (r.kind === 'link') say('Link saved');
  else say(`Uploading ${r.queued === 1 ? (r.kind === 'image' ? 'the pasted image' : '1 file') : `${r.queued} files`}`);
}

// ------------------------------------------------------------------ the internal clipboard

export function copyCut(cut: boolean): void {
  const items = vault.selected;
  if (!items.length) return;
  vault.clip = { ids: items.map((i) => i.id), cut };
  say(`${cut ? 'Cut' : 'Copied'} ${items.length === 1 ? `“${items[0]!.name}”` : `${items.length} items`} · paste into a folder with ${/Mac/.test(navigator.platform) ? '⌘' : 'Ctrl+'}V`);
  // An OS clipboard copy elsewhere wins afterwards: the page cannot see it, so the Vault one ends when the window does.
  addEventListener('blur', () => (vault.clip = null), { once: true });
}

async function pasteClip(): Promise<void> {
  const c = vault.clip!;
  if (c.cut) vault.clip = null;
  await move(c.ids, vault.target, !c.cut);
}

// ------------------------------------------------------------------ drops and uploads

/** Something dropped onto the page, a folder card or a breadcrumb (VAULT_SPEC §11.6, §12.1 drop zone). */
export async function dropInto(folderId: string, d: Dropped): Promise<void> {
  if (d.internal.length) return move(d.internal.filter((id) => id !== folderId), folderId);
  const files = d.files;
  try {
    const r = await api.drop(folderId, files.map((f) => ({ name: f.name, size: f.size })), !!d.url, !!d.text);
    if (r.accepted) {
      files.forEach((f) => expectThumb(f));
      if (r.queued) say(`Uploading ${r.queued === 1 ? (files[0]?.name ?? '1 item') : `${r.queued} items`}`);
      return;
    }
  } catch (e) {
    if (reasonOf(e) !== 'no_drop') return fail(e);
  }
  // The browser has no drag data for this drop (Chrome-style tabs): stream the files, make links and notes here.
  if (files.length) return streamFiles(folderId, files, d.entries);
  if (d.url) {
    const it = await run(() => api.createLink(folderId, d.url));
    if (it) say(`Link “${it.name}” saved`);
  } else if (d.text) {
    const it = await run(() => api.createNote(folderId, '', d.text));
    if (it) say(`Note “${it.name}” saved`);
  }
}

async function streamFiles(folderId: string, files: File[], entries: (FileSystemEntry | null)[] | null): Promise<void> {
  const jobs: { folder: string; file: File }[] = [];
  let skipped = 0;
  if (entries) {
    const dirs = new Map<string, string>([['', folderId]]);
    for (let i = 0; i < files.length; i++) {
      const entry = entries[i];
      if (!entry?.isDirectory) {
        jobs.push({ folder: folderId, file: files[i]! });
        continue;
      }
      const tree = await walk(entry).catch(() => []);
      for (const node of tree) {
        if (node.file) {
          const parent = dirs.get(node.dir);
          if (parent !== undefined) jobs.push({ folder: parent, file: node.file });
          else skipped++;
          continue;
        }
        const cut = node.dir.lastIndexOf('/');
        const parent = dirs.get(cut < 0 ? '' : node.dir.slice(0, cut));
        if (parent === undefined) continue;
        const name = node.dir.slice(cut + 1);
        const made = await createFolderKeepBoth(parent, name);
        if (made) dirs.set(node.dir, made);
      }
    }
  } else files.forEach((file) => jobs.push({ folder: folderId, file }));

  const big = jobs.filter((j) => j.file.size > 2 * 1024 ** 3);
  const ok = jobs.filter((j) => j.file.size <= 2 * 1024 ** 3);
  if (ok.length) say(`Uploading ${ok.length === 1 ? ok[0]!.file.name : `${ok.length} files`}`);
  for (const j of ok) expectThumb(j.file);
  const results = await limited(ok.map((j) => () => sliceUpload(call, { area: 'vault', folderId: j.folder }, j.file)));
  const failed = results.filter((r) => r.status === 'rejected');
  if (failed.length || big.length || skipped) {
    const parts: string[] = [];
    if (failed.length) parts.push(`${failed.length} couldn't be uploaded (${errorText((failed[0] as PromiseRejectedResult).reason)})`);
    if (big.length) parts.push(`${big.length} larger than 2 GB need Upload files…`);
    if (skipped) parts.push(`${skipped} skipped`);
    say(parts.join(' · '), true);
  }
}

/** Creates |name| in |parent|; a name already taken becomes "name (2)" (VAULT_SPEC §7.1, folders from the OS). */
async function createFolderKeepBoth(parent: string, name: string): Promise<string | null> {
  for (let n = 1; n <= 99; n++) {
    try {
      return (await api.createFolder(parent, n === 1 ? name : keepBothName(name, n))).id;
    } catch (e) {
      if (reasonOf(e) !== 'name_taken') {
        fail(e);
        return null;
      }
    }
  }
  return null;
}
