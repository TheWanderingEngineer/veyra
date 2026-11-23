// "Your own image" background (lazy, used by the Customize panel). The picked file never leaves the machine: it is
// decoded here, scaled down to at most 2560 px on the long side, re-encoded (which also drops EXIF data such as
// GPS location), and stored in the profile through newtab.setWallpaper in chunks (the bridge takes at most 64 KB
// per message). Its average brightness decides the text color in "auto" mode. Contract: docs/bridge/newtab.md.
import { call } from './api';

/** Larger files are refused before decoding (a 25 MB photo is already far more than a background needs). */
export const MAX_INPUT_BYTES = 25 * 1024 * 1024;
/** What the browser accepts after encoding (base64 of it is sent). Mirrors kMaxWallpaperBytes. */
export const MAX_STORED_BYTES = 3 * 1024 * 1024;
const LONG_EDGE = 2560;
const CHUNK = 48 * 1024; // base64 characters per message (a multiple of 4)
export const ACCEPT = 'image/jpeg,image/png,image/webp,image/avif,image/gif,image/bmp';

export interface Processed {
  dataUrl: string;
  tone: 'dark' | 'light';
  bytes: number;
}

async function encode(canvas: OffscreenCanvas, quality: number): Promise<Blob> {
  return canvas.convertToBlob({ type: 'image/webp', quality });
}

/** Average luminance of the image (0..1), from a 24x24 downscale. */
function luminance(bitmap: ImageBitmap): number {
  const c = new OffscreenCanvas(24, 24);
  const ctx = c.getContext('2d');
  if (!ctx) return 0.3;
  ctx.drawImage(bitmap, 0, 0, 24, 24);
  const d = ctx.getImageData(0, 0, 24, 24).data;
  let sum = 0;
  for (let i = 0; i < d.length; i += 4) {
    // Weighted towards the middle and top, where the page's text sits.
    const y = Math.floor(i / 4 / 24);
    const w = y < 16 ? 1.5 : 0.5;
    sum += w * ((0.2126 * d[i]! + 0.7152 * d[i + 1]! + 0.0722 * d[i + 2]!) / 255);
  }
  return sum / (24 * 16 * 1.5 + 24 * 8 * 0.5);
}

function base64(bytes: Uint8Array): string {
  let s = '';
  for (let i = 0; i < bytes.length; i += 0x8000) s += String.fromCharCode(...bytes.subarray(i, i + 0x8000));
  return btoa(s);
}

/** Decodes, scales and re-encodes |file|. Throws an Error with a user-facing message. */
export async function processImage(file: File): Promise<Processed> {
  if (file.size > MAX_INPUT_BYTES) throw new Error('That image is larger than 25 MB.');
  let bitmap: ImageBitmap;
  try {
    bitmap = await createImageBitmap(file);
  } catch {
    throw new Error('That file is not an image Veyra can read.');
  }
  try {
    const scale = Math.min(1, LONG_EDGE / Math.max(bitmap.width, bitmap.height));
    const w = Math.max(1, Math.round(bitmap.width * scale));
    const h = Math.max(1, Math.round(bitmap.height * scale));
    const canvas = new OffscreenCanvas(w, h);
    const ctx = canvas.getContext('2d');
    if (!ctx) throw new Error('Could not prepare the image.');
    ctx.imageSmoothingQuality = 'high';
    ctx.drawImage(bitmap, 0, 0, w, h);
    let blob = await encode(canvas, 0.86);
    if (blob.size > MAX_STORED_BYTES) blob = await encode(canvas, 0.72);
    if (blob.size > MAX_STORED_BYTES) throw new Error('That image is too detailed to store; try a smaller one.');
    const data = base64(new Uint8Array(await blob.arrayBuffer()));
    return { dataUrl: `data:image/webp;base64,${data}`, tone: luminance(bitmap) > 0.55 ? 'light' : 'dark', bytes: blob.size };
  } finally {
    bitmap.close();
  }
}

/** Stores |image| (from processImage) in the profile. */
export async function uploadImage(image: Processed): Promise<void> {
  const data = image.dataUrl.slice(image.dataUrl.indexOf(',') + 1);
  const parts = Math.ceil(data.length / CHUNK);
  const token = Math.random().toString(36).slice(2, 12);
  for (let part = 0; part < parts; part++) {
    await call('newtab.setWallpaper', {
      token,
      part,
      parts,
      mime: 'image/webp',
      data: data.slice(part * CHUNK, (part + 1) * CHUNK),
    });
  }
}

export const removeImage = () => call('newtab.clearWallpaper');
