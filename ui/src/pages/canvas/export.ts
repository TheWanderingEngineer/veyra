// Export of the canvas (WRK-003, lazy chunk): the selection or everything as an SVG file, or a PNG drawn from that
// SVG (2x). Colors are resolved from the current theme and palette (the file has no CSS variables); text is HTML
// in <foreignObject>, styled like the page. Bundled fonts are not embedded (the page may not read its own font file
// under the CSP), so text uses the system's sans-serif when Inter is not installed.
import { bounds, union, type Lookup } from './geom';
import { hasText, type Obj } from './model';
import { linePaths } from './render';
import { renderRich } from './richdom';
import { smoothPath } from './geom';

const esc = (s: string) => s.replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;').replace(/"/g, '&quot;');

export async function exportImage(objs: Obj[], get: Lookup, format: 'svg' | 'png', name: string): Promise<void> {
  const svg = buildSvg(objs, get);
  if (!svg) return;
  const file = `${name.replace(/[\\/:*?"<>|]+/g, ' ').trim() || 'Canvas'}.${format}`;
  if (format === 'svg') return download(new Blob([svg.text], { type: 'image/svg+xml' }), file);
  const img = new Image();
  img.src = `data:image/svg+xml;charset=utf-8,${encodeURIComponent(svg.text)}`;
  await img.decode();
  const scale = Math.min(2, 8192 / Math.max(svg.w, svg.h), Math.sqrt(32e6 / (svg.w * svg.h)));
  const c = document.createElement('canvas');
  c.width = Math.max(1, Math.round(svg.w * scale));
  c.height = Math.max(1, Math.round(svg.h * scale));
  const ctx = c.getContext('2d')!;
  ctx.drawImage(img, 0, 0, c.width, c.height);
  const blob = await new Promise<Blob | null>((r) => c.toBlob(r, 'image/png'));
  if (!blob) throw new Error('Could not draw the picture');
  download(blob, file);
}

function download(blob: Blob, file: string): void {
  const a = document.createElement('a');
  a.href = URL.createObjectURL(blob);
  a.download = file;
  document.body.append(a);
  a.click();
  a.remove();
  setTimeout(() => URL.revokeObjectURL(a.href), 60_000);
}

/** A color or font expression of the page resolved to a plain value. */
function resolver(): { color: (css: string) => string; font: (css: string) => string; done: () => void } {
  const probe = document.createElement('div');
  probe.hidden = true;
  document.querySelector('.vp')?.append(probe);
  const cs = getComputedStyle(probe);
  return {
    color: (css) => ((probe.style.color = ''), (probe.style.color = css), cs.color),
    font: (css) => ((probe.style.fontFamily = ''), (probe.style.fontFamily = css), cs.fontFamily),
    done: () => probe.remove(),
  };
}

const fill = (c: string | null, kind: 'fl' | 'st') => (c === null ? 'transparent' : c === 'surface' ? 'var(--surface)' : c.startsWith('#') ? c : `var(--${kind}-${c})`);
const stroke = (c: string | null) => (c === null ? 'transparent' : c.startsWith('#') ? c : c === 'surface' ? 'var(--surface)' : `var(--cv-${c})`);

export function buildSvg(objs: Obj[], get: Lookup): { text: string; w: number; h: number } | null {
  const r = union(objs.map((o) => bounds(o, get)));
  if (!r) return null;
  const pad = 32;
  const x0 = r.x - pad;
  const y0 = r.y - pad;
  const w = Math.ceil(r.w + pad * 2);
  const h = Math.ceil(r.h + pad * 2);
  const R = resolver();
  const text = R.color('var(--text-primary)');
  const sans = R.font('var(--cf-sans)');
  const parts: string[] = [];
  const ser = new XMLSerializer();
  const textBlock = (o: Extract<Obj, { text: unknown }>, x: number, y: number, bw: number, bh: number, cls: string) => {
    const div = document.createElement('div');
    div.setAttribute('xmlns', 'http://www.w3.org/1999/xhtml');
    div.className = `rt ${cls}`;
    renderRich(div, o.text);
    for (const el of div.querySelectorAll<HTMLElement>('span, p, li, h1, h2, h3')) {
      const s = el.style;
      if (s.color) s.color = R.color(s.color);
      if (s.backgroundColor) s.backgroundColor = R.color(s.backgroundColor);
      if (s.fontFamily) s.fontFamily = R.font(s.fontFamily);
    }
    parts.push(`<foreignObject x="${x}" y="${y}" width="${bw}" height="${bh}">${ser.serializeToString(div)}</foreignObject>`);
  };
  for (const o of objs) {
    const ox = 'x' in o ? o.x - x0 : 0;
    const oy = 'y' in o ? o.y - y0 : 0;
    switch (o.type) {
      case 'line': {
        const p = linePaths(o, get, { x: x0, y: y0 });
        const dash = o.dash ? ` stroke-dasharray="${o.sw * 3} ${o.sw * 2.5}"` : '';
        const c = R.color(stroke(o.stroke));
        parts.push(`<path d="${p.body}${p.heads}" fill="none" stroke="${c}" stroke-width="${o.sw}" stroke-linecap="round" stroke-linejoin="round"${dash}/>`);
        if (p.dots) parts.push(`<path d="${p.dots}" fill="${c}"/>`);
        break;
      }
      case 'pen':
        parts.push(`<path transform="translate(${ox} ${oy})" d="${smoothPath(o.pts, o.w / o.pw, o.h / o.ph)}" fill="none" stroke="${R.color(stroke(o.stroke))}" stroke-width="${o.sw}" stroke-linecap="round" stroke-linejoin="round"/>`);
        break;
      case 'image':
        parts.push(`<image x="${ox}" y="${oy}" width="${o.w}" height="${o.h}" preserveAspectRatio="none" href="${esc(o.src)}"/>`);
        break;
      case 'sticky':
        parts.push(`<rect x="${ox}" y="${oy}" width="${o.w}" height="${o.h}" rx="4" fill="${R.color(fill(o.fill, 'st'))}"/>`);
        textBlock(o, ox, oy, o.w, o.h, 'sticky');
        break;
      case 'text':
        textBlock(o, ox, oy, o.w + 2, o.h + 2, 'text');
        break;
      default: {
        const i = o.sw / 2;
        const f = R.color(fill(o.fill, 'fl'));
        const s = R.color(stroke(o.stroke));
        const dash = o.dash ? ` stroke-dasharray="${o.sw * 3} ${o.sw * 2.5}"` : '';
        const attrs = `fill="${f}" stroke="${s}" stroke-width="${o.stroke ? o.sw : 0}" stroke-linejoin="round"${dash}`;
        const iw = Math.max(0, o.w - o.sw);
        const ih = Math.max(0, o.h - o.sw);
        if (o.type === 'rect') parts.push(`<rect x="${ox + i}" y="${oy + i}" width="${iw}" height="${ih}" rx="${Math.min(12, iw / 4, ih / 4)}" ${attrs}/>`);
        else if (o.type === 'ellipse') parts.push(`<ellipse cx="${ox + o.w / 2}" cy="${oy + o.h / 2}" rx="${iw / 2}" ry="${ih / 2}" ${attrs}/>`);
        else parts.push(`<path d="M${ox + o.w / 2} ${oy + i}L${ox + o.w - i} ${oy + o.h / 2}L${ox + o.w / 2} ${oy + o.h - i}L${ox + i} ${oy + o.h / 2}Z" ${attrs}/>`);
        if (hasText(o)) {
          const inset = o.type === 'diamond' ? 0.25 : o.type === 'ellipse' ? 0.15 : 0;
          textBlock(o, ox + o.w * inset, oy + o.h * inset, o.w * (1 - 2 * inset), o.h * (1 - 2 * inset), 'shape');
        }
      }
    }
  }
  const css = `.rt{font-family:${esc(sans)};color:${text};line-height:1.4;overflow-wrap:anywhere;box-sizing:border-box;height:100%}
.rt.text{font-size:20px;white-space:pre-wrap}.rt.sticky{font-size:17px;padding:16px}.rt.shape{font-size:16px;display:flex;flex-direction:column;justify-content:center;text-align:center;padding:8px}
.rt p,.rt h1,.rt h2,.rt h3,.rt ul,.rt ol{margin:0}.rt h1{font-size:1.9em;font-weight:650;line-height:1.2}.rt h2{font-size:1.5em;font-weight:650;line-height:1.25}.rt h3{font-size:1.25em;font-weight:650}
.rt ul,.rt ol{padding-inline-start:1.4em}`;
  R.done();
  const bg = getComputedStyle(document.body).backgroundColor;
  return {
    w,
    h,
    text: `<svg xmlns="http://www.w3.org/2000/svg" width="${w}" height="${h}" viewBox="0 0 ${w} ${h}"><style>${css}</style><rect width="100%" height="100%" fill="${bg}"/>${parts.join('')}</svg>`,
  };
}
