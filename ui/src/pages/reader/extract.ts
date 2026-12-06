// Turns a page snapshot into the reader's article (PG-006). Everything happens on inert documents made by
// DOMParser: their scripts never run, their images and styles are never fetched, and nothing in them can reach this
// page. Mozilla Readability (ui/src/vendor/readability, a lazy chunk) finds the article; then only an allowlist of
// elements and attributes (model.ts) is copied into this page's document. The page's own CSP (no inline scripts or
// styles, https images only) is the second fence.
import { attrValue, bestFromSrcset, detectDir, imageSrc, stripSiteName, tagRule } from './model';

export interface Article {
  title: string;
  byline: string;
  siteName: string;
  excerpt: string;
  lang: string;
  dir: 'ltr' | 'rtl';
  /** Characters of article text (reading time). */
  length: number;
  /** The cleaned article, ready to be adopted by this document. */
  content: DocumentFragment;
  /** The first words of the text (script detection). */
  sample: string;
}

/**
 * The snapshot as an inert document whose links and images are already absolute. Readability resolves them against
 * the document's base URL, but this page's CSP (base-uri 'none') makes DOMParser documents ignore <base>, so their
 * base URL would be veyra://reader/. The page's own <base href> is honoured.
 */
function inert(html: string, pageUrl: string): { doc: Document; base: string } {
  const doc = new DOMParser().parseFromString(html, 'text/html');
  const own = doc.querySelector('base[href]')?.getAttribute('href') ?? '';
  const base = own ? absolute(own, pageUrl) : pageUrl;
  for (const b of [...doc.querySelectorAll('base')]) b.remove();
  for (const el of doc.querySelectorAll('[href], [src], [cite]')) {
    for (const name of ['href', 'src', 'cite']) {
      const v = el.getAttribute(name);
      if (v !== null && !v.trim().startsWith('#')) el.setAttribute(name, absolute(v, base));
    }
  }
  for (const el of doc.querySelectorAll('[srcset]')) {
    const set = (el.getAttribute('srcset') ?? '')
      .split(/,\s+/)
      .map((part) => {
        const [url = '', ...rest] = part.trim().split(/\s+/);
        return [absolute(url, base), ...rest].join(' ');
      })
      .join(', ');
    el.setAttribute('srcset', set);
  }
  return { doc, base };
}

/** |value| made absolute against |base| (data: URLs and unparsable values stay as they are). */
function absolute(value: string, base: string): string {
  const v = value.trim();
  if (!v || /^data:/i.test(v)) return v;
  try {
    return new URL(v, base).href;
  } catch {
    return v;
  }
}

const URL_ATTRS = new Set(['href', 'src', 'cite']);

/** Copies |from|'s children into |to| through the allowlist; links and images resolve against |base|. */
function copyClean(from: Node, to: Node, doc: Document, depth: number, base: string): void {
  if (depth > 64) return;
  for (const child of [...from.childNodes]) {
    if (child.nodeType === Node.TEXT_NODE) {
      to.appendChild(doc.createTextNode(child.textContent ?? ''));
      continue;
    }
    if (child.nodeType !== Node.ELEMENT_NODE) continue;
    const el = child as Element;
    const tag = el.localName;
    const rule = tagRule(tag);
    if (rule === 'drop') continue;
    if (rule === 'unwrap') {
      copyClean(el, to, doc, depth + 1, base);
      continue;
    }
    // Inline links without a usable target keep only their text.
    if (tag === 'a' && attrValue('a', 'href', absolute(el.getAttribute('href') ?? '', base)) === null) {
      copyClean(el, to, doc, depth + 1, base);
      continue;
    }
    if (tag === 'img') {
      const src = imageSrc(absolute(el.getAttribute('src') ?? '', base)) ?? bestFromSrcset(el.getAttribute('srcset') ?? '', base);
      if (!src) continue;
      const img = doc.createElement('img');
      img.src = src;
      for (const name of ['alt', 'title', 'width', 'height']) {
        const v = el.getAttribute(name);
        const clean = v === null ? null : attrValue('img', name, v);
        if (clean !== null) img.setAttribute(name, clean);
      }
      img.loading = 'lazy';
      img.decoding = 'async';
      img.referrerPolicy = 'no-referrer';
      to.appendChild(img);
      continue;
    }
    const out = doc.createElement(tag === 'center' || tag === 'font' ? 'div' : tag === 'big' ? 'span' : tag === 'tt' ? 'code' : tag === 'strike' ? 's' : tag);
    for (const a of [...el.attributes]) {
      const clean = attrValue(tag, a.name, URL_ATTRS.has(a.name.toLowerCase()) ? absolute(a.value, base) : a.value);
      if (clean !== null) out.setAttribute(a.name, clean);
    }
    copyClean(el, out, doc, depth + 1, base);
    // Wide content scrolls on its own instead of widening the page.
    if (tag === 'table') {
      const wrap = doc.createElement('div');
      wrap.className = 'table-wrap';
      wrap.appendChild(out);
      to.appendChild(wrap);
    } else {
      to.appendChild(out);
    }
  }
}

/** Readability's article from a snapshot, or null when it found none. */
export async function extract(html: string, url: string, fallbackTitle: string): Promise<Article | null> {
  if (!html) return null;
  const { doc, base } = inert(html, url);
  const lang = doc.documentElement.getAttribute('lang') ?? '';
  const { default: Readability } = await import('../../vendor/readability/Readability.js');
  const parsed = new Readability(doc, { charThreshold: 400, keepClasses: false }).parse();
  if (!parsed || !parsed.content) return null;
  const articleDoc = new DOMParser().parseFromString(parsed.content, 'text/html');
  const content = document.createDocumentFragment();
  copyClean(articleDoc.body, content, document, 0, base);
  const text = (parsed.textContent ?? '').replace(/\s+/g, ' ').trim();
  if (text.length < 80) return null;
  const sample = text.slice(0, 4000);
  const dir = parsed.dir === 'rtl' || parsed.dir === 'ltr' ? parsed.dir : detectDir(sample);
  const siteName = (parsed.siteName ?? '').trim().slice(0, 128);
  const title = stripSiteName((parsed.title || fallbackTitle).trim(), siteName, url).trim().slice(0, 512);
  // The page's own heading repeats the title shown above the article.
  const first = content.querySelector('h1, h2');
  if (first && first.textContent?.replace(/\s+/g, ' ').trim() === title) first.remove();
  return {
    title,
    byline: (parsed.byline ?? '').trim().slice(0, 256),
    siteName,
    excerpt: (parsed.excerpt ?? '').replace(/\s+/g, ' ').trim().slice(0, 600),
    lang: parsed.lang || lang,
    dir: detectDir(sample) === 'rtl' ? 'rtl' : dir,
    length: text.length,
    content,
    sample,
  };
}
