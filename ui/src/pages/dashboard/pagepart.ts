// "Watch a page" (WRK-005): the part of a fetched web page a widget shows. The browser fetches the page's HTML
// (dashboard.fetch, no scripts run, no cookies); here DOMParser turns it into an inert document (no scripts, no
// images or styles load), a CSS selector finds the part, and only its text (or one picture's address) is kept.
// The picker shows the same document, rebuilt from plain elements without any of the page's attributes, so what is
// picked is exactly what the widget will see on its next check.
import { cleanText, parseNumber, selectorFor } from './extract';
import { absoluteUrl } from './feed';

export type Mode = 'text' | 'number' | 'image';

export function parseHtml(html: string): Document {
  return new DOMParser().parseFromString(html, 'text/html');
}

const SKIP = new Set(['SCRIPT', 'STYLE', 'NOSCRIPT', 'TEMPLATE', 'LINK', 'META', 'IFRAME', 'OBJECT', 'EMBED', 'CANVAS', 'VIDEO', 'AUDIO', 'SOURCE', 'TRACK', 'SVG', 'MATH', 'HEAD', 'TITLE', 'BASE']);

/** The visible text of |el| (scripts, styles and hidden templates left out), whitespace collapsed. */
export function textOf(el: Element): string {
  if (el.tagName === 'META') return cleanText(el.getAttribute('content') ?? '');
  if (el.tagName === 'INPUT') return cleanText(el.getAttribute('value') ?? '');
  if (el.tagName === 'IMG') return cleanText(el.getAttribute('alt') ?? '');
  let out = '';
  const walk = (n: Node) => {
    for (const c of Array.from(n.childNodes)) {
      if (c.nodeType === Node.TEXT_NODE) out += c.nodeValue ?? '';
      else if (c.nodeType === Node.ELEMENT_NODE && !SKIP.has((c as Element).tagName.toUpperCase())) {
        const tag = (c as Element).tagName;
        if (tag === 'BR' || tag === 'P' || tag === 'DIV' || tag === 'LI') out += ' ';
        walk(c);
      }
    }
  };
  walk(el);
  return cleanText(out, 1000);
}

/** The picture of |el| (itself or the first one inside): its address, absolute, or "". */
export function imageOf(el: Element, base: string): string {
  const img = el.tagName === 'IMG' ? el : el.querySelector('img');
  if (img) {
    const srcset = img.getAttribute('srcset') ?? img.getAttribute('data-srcset') ?? '';
    const fromSet = srcset.split(',').map((s) => s.trim().split(/\s+/)[0]).filter(Boolean).pop() ?? '';
    const src = img.getAttribute('src') || img.getAttribute('data-src') || img.getAttribute('data-lazy-src') || fromSet;
    if (src && !src.startsWith('data:')) return absoluteUrl(src, base);
  }
  const og = el.tagName === 'META' ? el.getAttribute('content') ?? '' : '';
  return og ? absoluteUrl(og, base) : '';
}

export interface Extracted {
  /** What the widget shows (text, the number as written, or a picture's address). */
  value: string;
  count: number;
}

/** Runs |selector| on the page and reads the part in |mode|. null when nothing matches (or the selector is bad). */
export function extract(doc: Document, selector: string, mode: Mode, base: string): Extracted | null {
  let all: NodeListOf<Element>;
  try {
    all = doc.querySelectorAll(selector);
  } catch {
    return null;
  }
  const el = all[0];
  if (!el) return null;
  if (mode === 'image') {
    const src = imageOf(el, base);
    return src ? { value: src, count: all.length } : null;
  }
  const text = textOf(el);
  if (mode === 'number') {
    const n = parseNumber(text);
    if (n === null) return null;
    // The number as the page writes it ("1.299,00 €" -> "1.299,00").
    const m = /[-−–]?\s*\d+(?:[.,]\d+|[ '  ]\d{3}(?!\d))*/.exec(text);
    return { value: m ? m[0].replace(/\s+/g, '') : String(n), count: all.length };
  }
  return text ? { value: text, count: all.length } : null;
}

/** The selector for an element of |doc| picked by the user (unique in the document). */
export function selectorIn(doc: Document, el: Element): string {
  return selectorFor(el, (s) => {
    try {
      return doc.querySelectorAll(s).length;
    } catch {
      return 0;
    }
  });
}

/** The innermost elements whose text contains |query| (case-insensitive), at most |max|. */
export function findByText(doc: Document, query: string, max = 8): Element[] {
  const q = cleanText(query).toLowerCase();
  if (!q || !doc.body) return [];
  const hits: Element[] = [];
  const visit = (el: Element): boolean => {
    if (SKIP.has(el.tagName.toUpperCase())) return false;
    if (!(el.textContent ?? '').toLowerCase().replace(/[\s ]+/g, ' ').includes(q)) return false;
    let inner = false;
    for (const c of Array.from(el.children)) inner = visit(c) || inner;
    if (!inner && hits.length < max && textOf(el).toLowerCase().includes(q)) hits.push(el);
    return true;
  };
  visit(doc.body);
  return hits;
}

const BLOCK = new Set(['P', 'DIV', 'SECTION', 'ARTICLE', 'MAIN', 'HEADER', 'FOOTER', 'NAV', 'ASIDE', 'UL', 'OL', 'LI', 'TABLE', 'THEAD', 'TBODY', 'TFOOT', 'TR', 'TD', 'TH', 'H1', 'H2', 'H3', 'H4', 'H5', 'H6', 'FIGURE', 'FIGCAPTION', 'BLOCKQUOTE', 'PRE', 'DL', 'DT', 'DD', 'FORM', 'FIELDSET', 'ADDRESS', 'HR', 'BR', 'CAPTION']);
const KEEP = new Set([...BLOCK, 'SPAN', 'STRONG', 'B', 'EM', 'I', 'SMALL', 'SUP', 'SUB', 'MARK', 'DEL', 'INS', 'S', 'U', 'CODE', 'TIME', 'ABBR', 'CITE', 'Q', 'LABEL']);
const MAX_PREVIEW = 6000;

/**
 * A copy of |doc|'s body for the picker, built from plain elements of this page (no attributes, no scripts, no
 * styles, no images: a picture is a labelled box). |map| receives copy -> original for every element.
 */
export function previewOf(doc: Document, map: WeakMap<Element, Element>): DocumentFragment {
  const frag = document.createDocumentFragment();
  let budget = MAX_PREVIEW;
  const copy = (src: Element, into: Node) => {
    for (const c of Array.from(src.childNodes)) {
      if (budget <= 0) return;
      if (c.nodeType === Node.TEXT_NODE) {
        into.appendChild(document.createTextNode(c.nodeValue ?? ''));
        continue;
      }
      if (c.nodeType !== Node.ELEMENT_NODE) continue;
      const el = c as Element;
      const tag = el.tagName.toUpperCase();
      if (SKIP.has(tag)) continue;
      budget--;
      let out: Element;
      if (tag === 'IMG') {
        out = document.createElement('span');
        out.className = 'pv-img';
        out.textContent = el.getAttribute('alt') || 'Picture';
      } else if (tag === 'INPUT' || tag === 'SELECT' || tag === 'TEXTAREA' || tag === 'BUTTON' || tag === 'A') {
        out = document.createElement('span');
        if (tag === 'A') out.className = 'pv-a';
        if (tag === 'INPUT') out.textContent = el.getAttribute('value') ?? '';
      } else {
        out = document.createElement(KEEP.has(tag) ? tag.toLowerCase() : BLOCK.has(tag) ? 'div' : 'span');
      }
      map.set(out, el);
      into.appendChild(out);
      if (tag !== 'IMG' && tag !== 'INPUT') copy(el, out);
    }
  };
  if (doc.body) copy(doc.body, frag);
  return frag;
}
