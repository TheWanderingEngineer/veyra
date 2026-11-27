// Getting bytes in from the page side (VAULT_SPEC §11.6, §11.7; docs/bridge/vault.md "Behaviour notes"), shared by
// the Stash popover and veyra://vault/ (a lazy chunk of both):
//  - grab(): what a drop carried, read synchronously inside the drop event (DataTransfer empties afterwards);
//  - sliceUpload(): the fallback when the browser has no matching drag data (`accepted: false`): the File in 1 MiB
//    base64 slices through vault.uploadBegin / uploadChunk / uploadEnd, at most two files at a time;
//  - thumbnail(): a WebP of at most 320 px and 64 KiB from an image File, a video File (frame at 1 s) or a
//    veyra://vault-file URL (crossorigin image), for vault.setThumbnail / stash.setThumbnail.
// Bytes never travel through the bridge otherwise: drops, pastes and pickers are read by the browser itself.

type Call = (cmd: string, args?: Record<string, unknown>) => Promise<unknown>;

export interface Dropped {
  files: File[];
  /** Directory entries (webkitGetAsEntry) for folder drops, in the order of |files|; null when none is a folder. */
  entries: (FileSystemEntry | null)[] | null;
  /** First http(s) URL of text/uri-list ('' if none). */
  url: string;
  /** text/plain when it is not just the URL. */
  text: string;
  /** Vault item IDs dragged inside the page (application/x-veyra-vault). */
  internal: string[];
}

export const VAULT_MIME = 'application/x-veyra-vault';

/** Reads a DataTransfer during its drop event. */
export function grab(dt: DataTransfer | null): Dropped {
  const out: Dropped = { files: [], entries: null, url: '', text: '', internal: [] };
  if (!dt) return out;
  const internal = dt.getData(VAULT_MIME);
  if (internal) {
    out.internal = internal.split(',').filter((id) => /^[A-Za-z0-9_-]{22}$/.test(id));
    return out;
  }
  out.files = [...dt.files];
  if (out.files.length && dt.items) {
    const entries = [...dt.items].filter((i) => i.kind === 'file').map((i) => i.webkitGetAsEntry?.() ?? null);
    if (entries.some((e) => e?.isDirectory)) out.entries = entries;
  }
  const uris = (dt.getData('text/uri-list') || '').split(/\r?\n/).filter((l) => l && !l.startsWith('#'));
  out.url = uris.find((u) => /^https?:\/\//i.test(u)) ?? '';
  const text = (dt.getData('text/plain') || '').trim();
  out.text = text && text !== out.url ? text.slice(0, 4 * 1024 * 1024) : '';
  return out;
}

/** Whether a drag carries something the Vault can take (files, links, text), as opposed to an internal move. */
export const isExternalDrag = (dt: DataTransfer | null): boolean =>
  !!dt && !dt.types.includes(VAULT_MIME) && (dt.types.includes('Files') || dt.types.includes('text/uri-list') || dt.types.includes('text/plain'));

const SLICE = 1024 * 1024;

function base64(buf: ArrayBuffer): string {
  const bytes = new Uint8Array(buf);
  let bin = '';
  for (let i = 0; i < bytes.length; i += 0x8000) bin += String.fromCharCode(...bytes.subarray(i, i + 0x8000));
  return btoa(bin);
}

export type Target = { area: 'vault'; folderId: string } | { area: 'stash' };

/** Streams one File (≤ 2 GiB) through the slice path; resolves with the transfer ID. |onSlice| gets bytes sent. */
export async function sliceUpload(call: Call, target: Target, file: File, onSlice?: (sent: number) => void, signal?: AbortSignal): Promise<string> {
  const begin = (await call('vault.uploadBegin', { target, name: file.name, size: file.size, mime: file.type, lastModified: file.lastModified })) as { transferId?: unknown };
  const id = typeof begin?.transferId === 'string' ? begin.transferId : '';
  if (!id) throw new Error('malformed vault.uploadBegin reply');
  try {
    for (let offset = 0; offset < file.size; offset += SLICE) {
      if (signal?.aborted) throw new DOMException('cancelled', 'AbortError');
      const data = base64(await file.slice(offset, offset + SLICE).arrayBuffer());
      await call('vault.uploadChunk', { transferId: id, offset, data });
      onSlice?.(Math.min(file.size, offset + SLICE));
    }
    await call('vault.uploadEnd', { transferId: id });
  } catch (e) {
    void call('vault.uploadCancel', { transferId: id }).catch(() => {});
    throw e;
  }
  return id;
}

/** Runs |jobs| with at most |n| at a time; resolves with each result or error. */
export async function limited<T>(jobs: (() => Promise<T>)[], n = 2): Promise<PromiseSettledResult<T>[]> {
  const out: PromiseSettledResult<T>[] = new Array(jobs.length);
  let next = 0;
  const worker = async () => {
    while (next < jobs.length) {
      const i = next++;
      try {
        out[i] = { status: 'fulfilled', value: await jobs[i]!() };
      } catch (reason) {
        out[i] = { status: 'rejected', reason };
      }
    }
  };
  await Promise.all(Array.from({ length: Math.min(n, jobs.length) }, worker));
  return out;
}

/** Folder drops on the slice path: every folder (file null, parents first) and file below |entry| with its folder path ("Trip/Day 1"). */
export async function walk(entry: FileSystemEntry, path = ''): Promise<{ dir: string; file: File | null }[]> {
  if (entry.isFile) {
    const f = await new Promise<File>((res, rej) => (entry as FileSystemFileEntry).file(res, rej));
    return /^(desktop\.ini|thumbs\.db|\.ds_store)$/i.test(f.name) ? [] : [{ dir: path, file: f }];
  }
  if (!entry.isDirectory) return [];
  const reader = (entry as FileSystemDirectoryEntry).createReader();
  const children: FileSystemEntry[] = [];
  for (;;) {
    const batch = await new Promise<FileSystemEntry[]>((res, rej) => reader.readEntries(res, rej));
    if (!batch.length) break;
    children.push(...batch);
  }
  const here = path ? `${path}/${entry.name}` : entry.name;
  const out: { dir: string; file: File | null }[] = [{ dir: here, file: null }];
  for (const c of children) out.push(...(await walk(c, here)));
  return out;
}

// ------------------------------------------------------------------ thumbnails

export const THUMB_MAX = 320;
export const THUMB_BYTES = 64 * 1024;

/** Width and height that fit |w|×|h| into |max| px on the longest side (never upscaled). */
export function fit(w: number, h: number, max = THUMB_MAX): [number, number] {
  if (w <= 0 || h <= 0) return [0, 0];
  const k = Math.min(1, max / Math.max(w, h));
  return [Math.max(1, Math.round(w * k)), Math.max(1, Math.round(h * k))];
}

async function encode(source: CanvasImageSource, w: number, h: number): Promise<{ data: string; width: number; height: number } | null> {
  const [tw, th] = fit(w, h);
  if (!tw) return null;
  const canvas = new OffscreenCanvas(tw, th);
  const ctx = canvas.getContext('2d');
  if (!ctx) return null;
  ctx.drawImage(source, 0, 0, tw, th);
  for (const q of [0.8, 0.62, 0.45]) {
    const blob = await canvas.convertToBlob({ type: 'image/webp', quality: q });
    if (blob.type === 'image/webp' && blob.size <= THUMB_BYTES) return { data: base64(await blob.arrayBuffer()), width: tw, height: th };
  }
  return null;
}

/** A WebP thumbnail of an image or video File, or of an image URL (veyra://vault-file with CORS). Null if not possible. */
export async function thumbnail(src: File | string): Promise<{ data: string; width: number; height: number } | null> {
  try {
    if (typeof src === 'string') {
      const img = new Image();
      img.crossOrigin = 'anonymous';
      img.decoding = 'async';
      img.src = src;
      await img.decode();
      return await encode(img, img.naturalWidth, img.naturalHeight);
    }
    if (src.type.startsWith('image/')) {
      const bmp = await createImageBitmap(src);
      try {
        return await encode(bmp, bmp.width, bmp.height);
      } finally {
        bmp.close();
      }
    }
    if (src.type.startsWith('video/')) {
      const url = URL.createObjectURL(src);
      try {
        const v = document.createElement('video');
        v.muted = true;
        v.preload = 'auto';
        v.src = url;
        await new Promise<void>((res, rej) => {
          v.onloadeddata = () => res();
          v.onerror = () => rej(new Error('video'));
        });
        v.currentTime = Math.min(1, v.duration / 2 || 0);
        await new Promise<void>((res) => (v.onseeked = () => res()));
        return await encode(v, v.videoWidth, v.videoHeight);
      } finally {
        URL.revokeObjectURL(url);
      }
    }
  } catch {
    /* Undecodable or blocked: thumbnails are optional. */
  }
  return null;
}
