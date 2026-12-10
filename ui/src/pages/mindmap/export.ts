// Mind map export (lazy chunk): the visible map (folded branches stay folded) as an SVG or PNG file, with the colors
// the page shows right now (read from the rendered nodes and connectors, so the theme, finish and palette carry
// over). Both are drawn from one scene: the PNG with Canvas2D (the page's Inter font is loaded there), the SVG as
// plain shapes and text (the font falls back to the viewer's sans-serif when Inter is not installed).
import { edgeWidth, metrics, type Layout, type NodeStyle } from './layout';

const PAD = 48;

export interface SceneNode {
  x: number;
  y: number;
  w: number;
  h: number;
  r: number;
  fill: string;
  stroke: string;
  strokeWidth: number;
  ink: string;
  faded: boolean;
  lines: string[];
  font: string;
  size: number;
  weight: number;
  px: number;
  py: number;
  lh: number;
  rtl: boolean;
  /** Underline style: the line's color (no box). */
  under: string;
}
export interface SceneLink {
  d: string;
  color: string;
  width: number;
}
export interface Scene {
  w: number;
  h: number;
  bg: string;
  links: SceneLink[];
  nodes: SceneNode[];
}

const RTL = /^[^A-Za-zÀ-ɏ]*[֐-ࣿיִ-﷿ﹰ-﻿]/;
const RADIUS = [16, 10, 8];

/** The scene of a layout, in pixels from the top left of the image (map units, padded). */
export function scene(lay: Layout, empty: (id: string) => boolean, colors: (id: string) => { fill: string; ink: string; link: string }, bg: string, style: NodeStyle = 'rounded'): Scene {
  const b = lay.bounds;
  const ox = PAD - b.x;
  const oy = PAD - b.y;
  const links: SceneLink[] = [];
  const nodes: SceneNode[] = [];
  for (const id of lay.order) {
    const p = lay.nodes.get(id)!;
    const c = colors(id);
    if (p.parent) links.push({ d: movePath(p.edge, ox, oy), color: c.link, width: edgeWidth(p.depth) });
    const s = metrics(p.depth, p.fs);
    const d = Math.min(p.depth, 2);
    const under = style === 'line' && d > 0;
    nodes.push({
      x: p.x + ox - p.w / 2,
      y: p.y + oy - p.h / 2,
      w: p.w,
      h: p.h,
      r: style === 'pill' ? p.h / 2 : under ? 0 : RADIUS[d]!,
      fill: under ? 'transparent' : c.fill,
      stroke: d === 0 || under ? '' : c.link,
      strokeWidth: d === 1 ? 1.5 : 1,
      ink: c.ink,
      faded: empty(id),
      lines: p.lines,
      font: s.font,
      size: s.size,
      weight: s.weight,
      px: s.px,
      py: s.py,
      lh: s.lh,
      rtl: RTL.test(p.lines.join(' ')),
      under: under ? c.link : '',
    });
  }
  return { w: Math.ceil(b.w + PAD * 2), h: Math.ceil(b.h + PAD * 2), bg, links, nodes };
}

/** The scene with the colors of the rendered page (`stage` holds the nodes and connectors). */
export function sceneFromPage(lay: Layout, empty: (id: string) => boolean, stage: HTMLElement, style: NodeStyle = 'rounded'): Scene {
  const css = (el: Element | null, prop: 'backgroundColor' | 'color' | 'stroke') => (el ? getComputedStyle(el)[prop] : '');
  const accent = getComputedStyle(document.documentElement).getPropertyValue('--accent').trim() || '#4f7cff';
  const opaque = (c: string) => !!c && c !== 'transparent' && !/rgba\(.*,\s*0\)$/.test(c);
  const bg = [css(document.body, 'backgroundColor'), css(document.documentElement, 'backgroundColor')].find(opaque) ?? '#ffffff';
  return scene(
    lay,
    empty,
    (id) => {
      const node = stage.querySelector(`.node[data-id="${id}"]`);
      return {
        fill: css(node, 'backgroundColor') || bg,
        ink: css(node, 'color') || '#1b1a24',
        link: css(stage.querySelector(`.link[data-for="${id}"]`), 'stroke') || accent,
      };
    },
    bg,
    style,
  );
}

/** A path of absolute coordinate pairs (layout.ts toPath) moved by (dx, dy). */
export const movePath = (d: string, dx: number, dy: number) => {
  let i = 0;
  return d.replace(/-?[\d.]+/g, (n) => String(Math.round((Number(n) + (i++ % 2 ? dy : dx)) * 10) / 10));
};

const esc = (s: string) => s.replace(/[&<>"]/g, (c) => `&${{ '&': 'amp', '<': 'lt', '>': 'gt', '"': 'quot' }[c]};`);

/** An SVG document of the scene. */
export function toSvg(s: Scene, title: string): string {
  const out = [
    `<svg xmlns="http://www.w3.org/2000/svg" width="${s.w}" height="${s.h}" viewBox="0 0 ${s.w} ${s.h}" font-family="Inter, system-ui, -apple-system, 'Segoe UI', sans-serif">`,
    `<title>${esc(title)}</title>`,
    `<rect width="100%" height="100%" fill="${s.bg}"/>`,
    `<g fill="none" stroke-linecap="round" opacity="0.85">`,
    ...s.links.map((l) => `<path d="${l.d}" stroke="${l.color}" stroke-width="${l.width}"/>`),
    `</g>`,
  ];
  for (const n of s.nodes) {
    const stroke = n.stroke ? ` stroke="${n.stroke}" stroke-width="${n.strokeWidth}" stroke-opacity="${n.strokeWidth > 1 ? 0.75 : 0.4}"` : '';
    out.push(`<rect x="${n.x}" y="${n.y}" width="${n.w}" height="${n.h}" rx="${n.r}" fill="${n.fill}"${stroke}/>`);
    if (n.under) out.push(`<line x1="${n.x}" y1="${n.y + n.h - 1}" x2="${n.x + n.w}" y2="${n.y + n.h - 1}" stroke="${n.under}" stroke-width="2"/>`);
    const tx = n.rtl ? n.x + n.w - n.px : n.x + n.px;
    const anchor = n.rtl ? ' text-anchor="end" direction="rtl"' : '';
    const op = n.faded ? ' fill-opacity="0.5"' : '';
    out.push(`<text font-size="${n.size}" font-weight="${n.weight}" fill="${n.ink}"${op}${anchor} xml:space="preserve">`);
    n.lines.forEach((line, i) => {
      out.push(`<tspan x="${tx}" y="${n.y + n.py + n.lh * i + n.lh / 2}" dominant-baseline="central">${esc(line)}</tspan>`);
    });
    out.push('</text>');
  }
  out.push('</svg>');
  return out.join('\n');
}

/** A PNG of the scene, at `ratio` pixels per unit (less for very large maps: Chromium's canvas limits). */
export function toPng(s: Scene, ratio = 2): Promise<Blob> {
  const k = Math.max(0.25, Math.min(ratio, 16000 / s.w, 16000 / s.h, Math.sqrt(120e6 / (s.w * s.h))));
  const canvas = document.createElement('canvas');
  canvas.width = Math.round(s.w * k);
  canvas.height = Math.round(s.h * k);
  const ctx = canvas.getContext('2d')!;
  ctx.scale(k, k);
  ctx.fillStyle = s.bg;
  ctx.fillRect(0, 0, s.w, s.h);
  ctx.lineCap = 'round';
  ctx.globalAlpha = 0.85;
  for (const l of s.links) {
    ctx.strokeStyle = l.color;
    ctx.lineWidth = l.width;
    ctx.stroke(new Path2D(l.d));
  }
  ctx.textBaseline = 'middle';
  for (const n of s.nodes) {
    ctx.globalAlpha = 1;
    ctx.beginPath();
    ctx.roundRect(n.x, n.y, n.w, n.h, n.r);
    ctx.fillStyle = n.fill;
    ctx.fill();
    if (n.stroke) {
      ctx.globalAlpha = n.strokeWidth > 1 ? 0.75 : 0.4;
      ctx.strokeStyle = n.stroke;
      ctx.lineWidth = n.strokeWidth;
      ctx.stroke();
    }
    if (n.under) {
      ctx.globalAlpha = 1;
      ctx.fillStyle = n.under;
      ctx.fillRect(n.x, n.y + n.h - 2, n.w, 2);
    }
    ctx.globalAlpha = n.faded ? 0.5 : 1;
    ctx.fillStyle = n.ink;
    ctx.font = n.font;
    ctx.direction = n.rtl ? 'rtl' : 'ltr';
    ctx.textAlign = n.rtl ? 'right' : 'left';
    const tx = n.rtl ? n.x + n.w - n.px : n.x + n.px;
    n.lines.forEach((line, i) => ctx.fillText(line, tx, n.y + n.py + n.lh * i + n.lh / 2));
  }
  return new Promise((ok, fail) => canvas.toBlob((b) => (b ? ok(b) : fail(new Error('The image is too large.'))), 'image/png'));
}

/** A file name from the map's name (no characters file systems refuse). */
export const fileName = (title: string, ext: string) => `${title.replace(/[\\/:*?"<>|\u0000-\u001f]+/g, ' ').replace(/\s+/g, ' ').trim().slice(0, 80) || 'Mind map'}.${ext}`;

/** Saves a file through the browser's normal download path. */
export function save(blob: Blob, name: string): void {
  const url = URL.createObjectURL(blob);
  const a = document.createElement('a');
  a.href = url;
  a.download = name;
  document.body.append(a);
  a.click();
  a.remove();
  setTimeout(() => URL.revokeObjectURL(url), 60_000);
}
