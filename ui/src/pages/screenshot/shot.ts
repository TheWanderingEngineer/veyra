// The screenshot tool's arithmetic (PG-007), without the DOM: regions, the mapping between the overlay (CSS px, the
// size of the page area) and the picture (device px), the size readout, the editor's steps and how they combine.
// The browser side has the same region maths in C++ (app/features/screenshot/core/screenshot_core.h).

export interface Rect {
  x: number;
  y: number;
  width: number;
  height: number;
}

/** The smallest region worth keeping (overlay CSS px): a click without a drag is not a region. */
export const MIN_REGION = 4;

/** The rectangle spanned by two points, in any drag direction. */
export function fromPoints(x0: number, y0: number, x1: number, y1: number): Rect {
  return { x: Math.min(x0, x1), y: Math.min(y0, y1), width: Math.abs(x1 - x0), height: Math.abs(y1 - y0) };
}

/** |r| clipped to 0..w x 0..h (an empty rectangle at the nearest edge when it lies outside). */
export function clip(r: Rect, w: number, h: number): Rect {
  const x0 = Math.min(Math.max(r.x, 0), w);
  const y0 = Math.min(Math.max(r.y, 0), h);
  const x1 = Math.min(Math.max(r.x + r.width, 0), w);
  const y1 = Math.min(Math.max(r.y + r.height, 0), h);
  return { x: x0, y: y0, width: Math.max(0, x1 - x0), height: Math.max(0, y1 - y0) };
}

/** Same rectangle scaled by |s|. */
export const scaleRect = (r: Rect, s: number): Rect => ({ x: r.x * s, y: r.y * s, width: r.width * s, height: r.height * s });

/**
 * The whole device pixels of a picture (imgW x imgH) that a region of the view (viewW x viewH CSS px) covers:
 * rounded outwards so a selected edge is never cut, clipped to the picture.
 */
export function toImagePixels(r: Rect, viewW: number, viewH: number, imgW: number, imgH: number): Rect {
  if (viewW <= 0 || viewH <= 0) return { x: 0, y: 0, width: 0, height: 0 };
  const sx = imgW / viewW;
  const sy = imgH / viewH;
  const x0 = Math.max(0, Math.floor(r.x * sx + 1e-6));
  const y0 = Math.max(0, Math.floor(r.y * sy + 1e-6));
  const x1 = Math.min(imgW, Math.ceil((r.x + r.width) * sx - 1e-6));
  const y1 = Math.min(imgH, Math.ceil((r.y + r.height) * sy - 1e-6));
  return { x: x0, y: y0, width: Math.max(0, x1 - x0), height: Math.max(0, y1 - y0) };
}

/** "1280 × 720": the size readout (device pixels, what the picture will have). */
export const sizeLabel = (w: number, h: number): string => `${Math.round(w)} × ${Math.round(h)}`;

/** True when |inner| lies inside 0..w x 0..h (an element fully on screen can be cut from the frozen picture). */
export const inside = (inner: Rect, w: number, h: number): boolean =>
  inner.x >= -0.5 && inner.y >= -0.5 && inner.x + inner.width <= w + 0.5 && inner.y + inner.height <= h + 0.5;

// ---------------------------------------------------------------------------------------------------- the editor

export type Tool = 'crop' | 'redact' | 'box' | 'arrow';
export const TOOLS: readonly Tool[] = ['crop', 'redact', 'box', 'arrow'];

/** One editing step, in the picture's own pixels (never in screen pixels). */
export type Step =
  | { tool: 'crop'; rect: Rect }
  | { tool: 'redact'; rect: Rect }
  | { tool: 'box'; rect: Rect }
  | { tool: 'arrow'; x0: number; y0: number; x1: number; y1: number };

/** The part of the picture that is kept after |steps| (every crop narrows the previous one). */
export function cropOf(steps: readonly Step[], w: number, h: number): Rect {
  let r: Rect = { x: 0, y: 0, width: w, height: h };
  for (const s of steps) {
    if (s.tool !== 'crop') continue;
    const x0 = Math.max(r.x, Math.round(s.rect.x));
    const y0 = Math.max(r.y, Math.round(s.rect.y));
    const x1 = Math.min(r.x + r.width, Math.round(s.rect.x + s.rect.width));
    const y1 = Math.min(r.y + r.height, Math.round(s.rect.y + s.rect.height));
    if (x1 - x0 >= 1 && y1 - y0 >= 1) r = { x: x0, y: y0, width: x1 - x0, height: y1 - y0 };
  }
  return r;
}

/** Whether a drag of the given size (picture px) makes a step: tiny drags are clicks. */
export function stepFrom(tool: Tool, x0: number, y0: number, x1: number, y1: number, minSize: number): Step | null {
  if (tool === 'arrow') return Math.hypot(x1 - x0, y1 - y0) >= minSize ? { tool, x0, y0, x1, y1 } : null;
  const rect = fromPoints(x0, y0, x1, y1);
  return rect.width >= minSize && rect.height >= minSize ? { tool, rect } : null;
}

/** The pixel block size that redacts: large enough that text cannot be read back (12 CSS px on that screen). */
export const redactBlock = (scale: number): number => Math.max(12, Math.round(12 * scale));

/** The three corners of an arrow head at (x1, y1), pointing away from (x0, y0). */
export function arrowHead(x0: number, y0: number, x1: number, y1: number, size: number): [number, number][] {
  const a = Math.atan2(y1 - y0, x1 - x0);
  const spread = Math.PI / 7;
  return [
    [x1, y1],
    [x1 - size * Math.cos(a - spread), y1 - size * Math.sin(a - spread)],
    [x1 - size * Math.cos(a + spread), y1 - size * Math.sin(a + spread)],
  ];
}

/** Line width of the annotations (picture px): 3 CSS px on the screen it was taken on. */
export const strokeWidth = (scale: number): number => Math.max(2, Math.round(3 * scale));

// ------------------------------------------------------------------------------------------- bytes for the bridge

/** Base64 of |bytes| (in slices: a single String.fromCharCode call overflows the stack on large pictures). */
export function toBase64(bytes: Uint8Array): string {
  let out = '';
  const slice = 0x8000;
  for (let i = 0; i < bytes.length; i += slice) {
    out += String.fromCharCode(...bytes.subarray(i, i + slice));
  }
  return btoa(out);
}

export function fromBase64(text: string): Uint8Array {
  const raw = atob(text);
  const out = new Uint8Array(raw.length);
  for (let i = 0; i < raw.length; i++) out[i] = raw.charCodeAt(i);
  return out;
}

/** What the browser's screenshot.init returns, checked. */
export interface InitReply {
  png: string;
  width: number;
  height: number;
  viewWidth: number;
  viewHeight: number;
  zoom: number;
  name: string;
  vault: boolean;
  private: boolean;
}

const num = (v: unknown, min: number): number | null => (typeof v === 'number' && Number.isFinite(v) && v >= min ? v : null);

export function parseInit(v: unknown): InitReply | null {
  if (typeof v !== 'object' || v === null) return null;
  const o = v as Record<string, unknown>;
  const width = num(o.width, 1), height = num(o.height, 1), viewWidth = num(o.viewWidth, 1), viewHeight = num(o.viewHeight, 1);
  if (typeof o.png !== 'string' || !o.png || !width || !height || !viewWidth || !viewHeight) return null;
  return {
    png: o.png,
    width,
    height,
    viewWidth,
    viewHeight,
    zoom: num(o.zoom, 0.01) ?? 1,
    name: typeof o.name === 'string' ? o.name : 'Screenshot',
    vault: o.vault === true,
    private: o.private === true,
  };
}
