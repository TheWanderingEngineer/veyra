// Operations every lazy part of veyra://vault/ shares (views, menus, the details pane, dialogs): open, download,
// move to Trash (with Undo), move / copy, reveal an item, and the browser's notices as toasts.
import type { Transfer, VaultItem } from '../../lib/vault-types';
import { toast } from '../../lib/toast';
import { ops } from './api2';
import { bulkSentence, errorText, reasonOf } from './model';
import { parseNotice, parseTransfers } from './parse2';
import { fail, load, openFolder, go, run, say, vault } from './store.svelte';

export async function open(item: VaultItem, background = false): Promise<void> {
  if (item.kind === 'folder') return vault.inTrash ? go({ view: 'trash', folderId: item.id }) : openFolder(item.id);
  if (item.state === 'uploading') return;
  if (item.state === 'damaged') return say(errorText('damaged: '), true);
  try {
    await ops.open(item.id, background);
  } catch (e) {
    if (reasonOf(e) === 'not_viewable') toast("This file can't be shown in a tab", { action: { label: 'Download', run: () => download([item.id]) } });
    else fail(e);
  }
}

export async function download(ids: string[], saveAs = false): Promise<void> {
  // Damaged items have nothing to download (VAULT_SPEC §17a).
  const damaged = new Set(vault.items.filter((i) => i.state === 'damaged').map((i) => i.id));
  ids = ids.filter((id) => !damaged.has(id));
  if (!ids.length) return say(errorText('damaged: '), true);
  if (await run(() => ops.download(ids, saveAs))) say(ids.length === 1 ? 'Downloading to your Downloads folder' : `Downloading ${ids.length} files`);
}

/** Hides items at once (trash, move away); the next reload is the truth. */
function hide(ids: string[]): void {
  if (!ids.length) return;
  const gone = new Set(ids);
  vault.items = vault.items.filter((i) => !gone.has(i.id));
  vault.sel = { ids: new Set(), anchor: -1 };
}

export async function trash(items: VaultItem[]): Promise<void> {
  if (!items.length) return;
  const ids = items.map((i) => i.id);
  hide(ids);
  const r = await run(() => ops.trash(ids));
  if (!r) return void load(true);
  const text = items.length === 1 ? `“${items[0]!.name}” moved to Trash` : bulkSentence('moved to Trash', r.done, r.failed.length);
  vault.live = text;
  toast(text, { action: { label: 'Undo', run: () => ops.restore(ids).then(() => load(true), fail) } });
}

export async function move(ids: string[], folderId: string, copy = false): Promise<void> {
  if (!ids.length) return;
  if (!copy && folderId !== vault.target) hide(ids);
  const r = await run(() => (copy ? ops.copy(ids, folderId) : ops.move(ids, folderId)));
  if (!r) return void load(true);
  let text = bulkSentence(copy ? 'copied' : 'moved', r.done, r.failed.length);
  if (r.renamed.length) text += ` · ${r.renamed.length} renamed to keep both`;
  if (r.failed.some((f) => f.reason === 'cycle')) text = "A folder can't be moved into itself";
  say(text, r.done === 0);
  void load(true);
}

/** Opens the folder of |ids|' first item and selects them (conflict notices: "Show"). */
export async function reveal(ids: string[]): Promise<void> {
  try {
    const g = await ops.get(ids[0]!);
    openFolder(g.item.parentId);
    const started = Date.now();
    const t = setInterval(() => {
      if (vault.loading && Date.now() - started < 3000) return;
      clearInterval(t);
      vault.sel = { ids: new Set(ids), anchor: vault.shown.findIndex((i) => i.id === ids[0]) };
      vault.focus = vault.sel.anchor;
    }, 50);
  } catch (e) {
    say(errorText(e), true);
  }
}

type TransferHook = (t: Transfer) => void;
const transferHooks = new Set<TransferHook>();
/** Every transfer update (thumbnails of dropped files wait for their upload). */
export const onTransfer = (fn: TransferHook) => (transferHooks.add(fn), () => transferHooks.delete(fn));

/** vault.transfers → the page's transfer list (by id; removed ones dropped; the tray hides finished ones). */
export function mergeTransfers(data: Record<string, unknown>): void {
  const by = new Map(vault.transfers.map((t) => [t.id, t]));
  if (Array.isArray(data.removed)) for (const id of data.removed) by.delete(String(id));
  for (const t of parseTransfers(data.items)) {
    by.set(t.id, t);
    transferHooks.forEach((h) => h(t));
  }
  vault.transfers = [...by.values()].slice(-300);
}

/** vault.notice → a toast (conflicts: "Show" opens the folder with both items selected). */
export function notice(data: Record<string, unknown>): void {
  const n = parseNotice(data);
  if (!n) return;
  const ids = n.ids ?? [];
  vault.live = n.message;
  toast(n.message, {
    kind: n.kind === 'error' || n.kind === 'integrity' || n.kind === 'quota' || n.kind === 'disk_full' ? 'error' : 'info',
    action: ids.length && n.kind === 'conflict' ? { label: 'Show', run: () => reveal(ids) } : undefined,
  });
}
