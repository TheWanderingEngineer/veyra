// Profile pictures (PRF-003): the pure parts of the picture editor (components/profiles/PictureEditor.svelte):
// checking a chosen file by its signature, the crop geometry (zoom, position, the square that becomes the
// picture) and the size rules of the result. No DOM here, so tests/picture.test.mjs runs it in Node.
//
// The browser stores and syncs only what comes out of the editor: a square of OUTPUT_SIZE pixels re-encoded on a
// canvas (WebP, else JPEG), so no metadata (EXIF, location, camera) and never the original file leave the page.
// Limits: docs/bridge/profiles.md (profiles.setPicture) and app/services/profiles/profile_store.h.

/** Largest file the editor opens. */
export const MAX_INPUT_BYTES = 15 * 1024 * 1024;
/** Largest image (in pixels) the editor decodes; bigger ones are refused before they use much memory. */
export const MAX_INPUT_PIXELS = 100_000_000;
/** The editor keeps at most this many pixels on the longest side of the decoded image (enough for 8x zoom). */
export const WORK_SIZE = 2048;
/** Width and height of the saved picture. */
export const OUTPUT_SIZE = 256;
/** The encoder steps the quality down until the picture is at most this big... */
export const TARGET_BYTES = 24 * 1024;
/** ...and never saves one bigger than this (profiles::kMaxPictureBytes). */
export const MAX_PICTURE_BYTES = 40 * 1024;
/** Longest data URL the browser accepts: "data:image/jpeg;base64," + base64 of MAX_PICTURE_BYTES. */
export const MAX_PICTURE_URL = 23 + 4 * Math.ceil(MAX_PICTURE_BYTES / 3);

export type ImageKind = 'png' | 'jpeg' | 'webp' | 'gif';

/** The image format of a file from its first bytes (at least 12), not its name or declared type. */
export function sniffImage(head: Uint8Array): ImageKind | null {
  const at = (i: number, ...bytes: number[]) => bytes.every((b, k) => head[i + k] === b);
  if (head.length >= 8 && at(0, 0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a)) return 'png';
  if (head.length >= 3 && at(0, 0xff, 0xd8, 0xff)) return 'jpeg';
  if (head.length >= 12 && at(0, 0x52, 0x49, 0x46, 0x46) && at(8, 0x57, 0x45, 0x42, 0x50)) return 'webp';
  if (head.length >= 6 && (at(0, 0x47, 0x49, 0x46, 0x38, 0x37, 0x61) || at(0, 0x47, 0x49, 0x46, 0x38, 0x39, 0x61))) return 'gif';
  return null;
}

/**
 * Width and height from the image's header, without decoding it (so a huge image is refused before it takes
 * memory). Null when the header does not say (an unusual JPEG): the decoder then decides.
 */
export function imageSize(b: Uint8Array): { w: number; h: number } | null {
  const be16 = (i: number) => (b[i]! << 8) | b[i + 1]!;
  const le16 = (i: number) => b[i]! | (b[i + 1]! << 8);
  const le24 = (i: number) => b[i]! | (b[i + 1]! << 8) | (b[i + 2]! << 16);
  const be32 = (i: number) => ((b[i]! << 24) >>> 0) + ((b[i + 1]! << 16) | (b[i + 2]! << 8) | b[i + 3]!);
  const kind = sniffImage(b);
  if (kind === 'png' && b.length >= 24) return { w: be32(16), h: be32(20) };
  if (kind === 'gif' && b.length >= 10) return { w: le16(6), h: le16(8) };
  if (kind === 'webp' && b.length >= 30) {
    const chunk = String.fromCharCode(b[12]!, b[13]!, b[14]!, b[15]!);
    if (chunk === 'VP8 ') return { w: le16(26) & 0x3fff, h: le16(28) & 0x3fff };
    if (chunk === 'VP8L') return { w: 1 + (((b[22]! & 0x3f) << 8) | b[21]!), h: 1 + (((b[24]! & 0xf) << 10) | (b[23]! << 2) | ((b[22]! & 0xc0) >> 6)) };
    if (chunk === 'VP8X') return { w: 1 + le24(24), h: 1 + le24(27) };
    return null;
  }
  if (kind === 'jpeg') {
    let i = 2;
    while (i + 9 < b.length) {
      if (b[i] !== 0xff) return null;
      const m = b[i + 1]!;
      if (m === 0xff) {
        i += 1; // fill byte
        continue;
      }
      if (m === 0xd8 || m === 0x01 || (m >= 0xd0 && m <= 0xd7)) {
        i += 2;
        continue;
      }
      if (m === 0xda || m === 0xd9) return null; // image data before any frame header
      const sof = m >= 0xc0 && m <= 0xcf && m !== 0xc4 && m !== 0xc8 && m !== 0xcc;
      if (sof) return { w: be16(i + 7), h: be16(i + 5) };
      i += 2 + be16(i + 2);
    }
  }
  return null;
}

/** Why a chosen file cannot be used (words for the user), or null. |bytes|: the file (or at least its header). */
export function fileProblem(size: number, bytes: Uint8Array): string | null {
  if (size === 0) return 'That file is empty.';
  if (size > MAX_INPUT_BYTES) return 'That image is larger than 15 MB. Choose a smaller one.';
  if (!sniffImage(bytes)) return 'That file is not a PNG, JPEG, WebP or GIF image.';
  const dims = imageSize(bytes);
  if (dims && (dims.w === 0 || dims.h === 0)) return 'That image looks damaged.';
  if (dims && dims.w * dims.h > MAX_INPUT_PIXELS) return 'That image has too many pixels (over 100 megapixels).';
  return null;
}

const PICTURE_URL = /^data:image\/(webp|png|jpeg);base64,[A-Za-z0-9+/]+={0,2}$/;

/** A picture as the browser accepts it: a WebP, PNG or JPEG data URL of at most MAX_PICTURE_BYTES. */
export function isPictureUrl(v: unknown): v is string {
  return typeof v === 'string' && v.length <= MAX_PICTURE_URL && v.length % 4 === (v.indexOf(',') + 1) % 4 && PICTURE_URL.test(v);
}

/** Bytes of image data in a base64 data URL. */
export function dataUrlBytes(url: string): number {
  const b64 = url.slice(url.indexOf(',') + 1);
  return Math.floor((b64.length * 3) / 4) - (b64.endsWith('==') ? 2 : b64.endsWith('=') ? 1 : 0);
}

// ------------------------------------------------------------------ crop geometry
//
// The editor shows the image under a round window of |crop| CSS pixels in the middle of the stage. At zoom 1 the
// image just covers that window's square (its short side fits); zoom multiplies that. The offset is where the
// image's centre is, relative to the window's centre, in CSS pixels. The image always covers the whole window.

export interface Crop {
  zoom: number;
  x: number;
  y: number;
}

export interface Frame {
  /** Image size in pixels. */
  w: number;
  h: number;
  /** Diameter of the round window in CSS pixels. */
  crop: number;
}

export const MAX_ZOOM = 8;

/** Highest zoom for this image: up to 8x, while the saved square still spans at least 64 image pixels. */
export function maxZoom(f: Frame): number {
  return Math.max(1, Math.min(MAX_ZOOM, Math.min(f.w, f.h) / 64));
}

/** CSS pixels per image pixel at |zoom|. */
export function scaleOf(f: Frame, zoom: number): number {
  return (f.crop / Math.min(f.w, f.h)) * zoom;
}

const clampNum = (v: number, lo: number, hi: number) => Math.min(hi, Math.max(lo, v));

/** |c| with the zoom in range and the offset moved back so the image covers the window. */
export function clampCrop(f: Frame, c: Crop): Crop {
  const zoom = clampNum(Number.isFinite(c.zoom) ? c.zoom : 1, 1, maxZoom(f));
  const s = scaleOf(f, zoom);
  const mx = Math.max(0, (f.w * s - f.crop) / 2);
  const my = Math.max(0, (f.h * s - f.crop) / 2);
  return { zoom, x: clampNum(Number.isFinite(c.x) ? c.x : 0, -mx, mx), y: clampNum(Number.isFinite(c.y) ? c.y : 0, -my, my) };
}

/** Zooms to |zoom| keeping the image point under |ax|, |ay| (relative to the window's centre) where it is. */
export function zoomAt(f: Frame, c: Crop, zoom: number, ax = 0, ay = 0): Crop {
  const target = clampNum(zoom, 1, maxZoom(f));
  const k = target / c.zoom;
  return clampCrop(f, { zoom: target, x: ax - (ax - c.x) * k, y: ay - (ay - c.y) * k });
}

/** Moves the image by |dx|, |dy| CSS pixels. */
export function moveBy(f: Frame, c: Crop, dx: number, dy: number): Crop {
  return clampCrop(f, { zoom: c.zoom, x: c.x + dx, y: c.y + dy });
}

/** The square of the image (in image pixels) that becomes the picture. */
export function sourceSquare(f: Frame, c: Crop): { sx: number; sy: number; side: number } {
  const s = scaleOf(f, c.zoom);
  const side = f.crop / s;
  return { sx: f.w / 2 - c.x / s - side / 2, sy: f.h / 2 - c.y / s - side / 2, side };
}

/** Where to draw the whole image on a stage of |stage| CSS pixels (the window is centred on it). */
export function drawRect(f: Frame, c: Crop, stage: number): { dx: number; dy: number; dw: number; dh: number } {
  const s = scaleOf(f, c.zoom);
  const dw = f.w * s;
  const dh = f.h * s;
  return { dx: stage / 2 + c.x - dw / 2, dy: stage / 2 + c.y - dh / 2, dw, dh };
}

// ------------------------------------------------------------------ encoding

/** Encodes the canvas as |type| at |quality|; null if the browser cannot. */
export type Encoder = (type: string, quality: number) => Promise<Blob | null>;

/**
 * The smallest good-looking encoding: WebP from quality 0.9 down until it is at most TARGET_BYTES (JPEG where the
 * browser cannot write WebP), never above MAX_PICTURE_BYTES. Null if nothing fits (cannot happen for 256 x 256).
 */
export async function encodePicture(encode: Encoder): Promise<Blob | null> {
  for (const type of ['image/webp', 'image/jpeg']) {
    let best: Blob | null = null;
    for (const quality of [0.9, 0.84, 0.76, 0.66, 0.55, 0.45]) {
      const blob = await encode(type, quality);
      if (!blob || blob.type !== type) break; // this format is not supported here
      if (blob.size <= MAX_PICTURE_BYTES && (!best || blob.size < best.size)) best = blob;
      if (blob.size <= TARGET_BYTES) return blob;
    }
    if (best) return best;
  }
  return null;
}
