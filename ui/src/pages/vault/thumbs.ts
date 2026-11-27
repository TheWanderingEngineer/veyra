// Thumbnails made by the page (VAULT_SPEC §11.7), a lazy chunk:
//  - backfill(): items shown without a thumbnail (small images opened from their veyra://vault-file URL): one WebP
//    each, at most two at a time, once per item and page load;
//  - watchUploads(): files dropped or streamed from this page get theirs from the dropped File as soon as their
//    upload commits (vault.transfers with itemId), matched by transfer ID (slice path) or by name and size.
// The browser uploads and attaches them (vault.setThumbnail); it ignores one for an item that changed meanwhile.
import type { Transfer, VaultItem } from '../../lib/vault-types';
import { thumbnail } from '../../components/stash/upload';
import { ops as api } from './api2';
import { onTransfer } from './ops';

const tried = new Set<string>();
const queue: (() => Promise<void>)[] = [];
let running = 0;

function pump(): void {
  while (running < 2 && queue.length) {
    const job = queue.shift()!;
    running++;
    void job().finally(() => {
      running--;
      pump();
    });
  }
}

export function backfill(item: VaultItem): void {
  if (tried.has(item.id) || !item.fileUrl || item.thumb) return;
  tried.add(item.id);
  queue.push(async () => {
    const t = await thumbnail(item.fileUrl!);
    if (t) await api.setThumbnail(item.id, item.version, t.data, t.width, t.height).catch(() => {});
  });
  pump();
}

const byTransfer = new Map<string, File>();
const byNameSize: { name: string; size: number; file: File }[] = [];
let watching = false;

/** Remembers |file| (images and videos only) until its upload is done. */
export function expectThumb(file: File, transferId?: string): void {
  if (!file.type.startsWith('image/') && !file.type.startsWith('video/')) return;
  if (transferId) byTransfer.set(transferId, file);
  else byNameSize.push({ name: file.name, size: file.size, file });
  if (watching) return;
  watching = true;
  onTransfer(done);
}

function done(t: Transfer): void {
  if (t.direction !== 'up' || t.area !== 'vault' || t.state !== 'done' || !t.itemId) return;
  let file = byTransfer.get(t.id);
  if (file) byTransfer.delete(t.id);
  else {
    const i = byNameSize.findIndex((x) => x.size === t.size && x.name === t.name);
    if (i >= 0) file = byNameSize.splice(i, 1)[0]!.file;
  }
  if (!file) return;
  const f = file;
  const id = t.itemId;
  tried.add(id);
  queue.push(async () => {
    const thumb = await thumbnail(f);
    if (!thumb) return;
    const g = await api.get(id).catch(() => null);
    if (g) await api.setThumbnail(id, g.item.version, thumb.data, thumb.width, thumb.height).catch(() => {});
  });
  pump();
}
