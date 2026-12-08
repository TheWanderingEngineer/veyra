// Feeds for the Dashboard's news widget (WRK-005): a small, forgiving XML reader (the page has no network and
// DOMParser's XML mode gives up on the first error, which many real feeds have), RSS 2.0 / RSS 1.0 (RDF) / Atom /
// JSON Feed items, and finding a site's feed in its HTML (<link rel="alternate">). Pure (no DOM), unit tested in
// tests/dashboard.test.mjs; no imports.

export interface XNode {
  name: string;
  attrs: Record<string, string>;
  children: XNode[];
  text: string;
}

const NAMED: Record<string, string> = {
  amp: '&', lt: '<', gt: '>', quot: '"', apos: "'", nbsp: ' ', hellip: '…', mdash: '—', ndash: '–',
  lsquo: '‘', rsquo: '’', ldquo: '“', rdquo: '”', laquo: '«', raquo: '»', copy: '©', reg: '®', trade: '™',
  middot: '·', bull: '•', euro: '€', pound: '£', yen: '¥', cent: '¢', deg: '°', times: '×', eacute: 'é',
  egrave: 'è', aacute: 'á', agrave: 'à', oacute: 'ó', uacute: 'ú', iacute: 'í', ntilde: 'ñ', ccedil: 'ç',
  uuml: 'ü', ouml: 'ö', auml: 'ä', szlig: 'ß',
};

/** Character references decoded (named ones from a common set; unknown ones stay as written). */
export function decodeEntities(s: string): string {
  if (!s.includes('&')) return s;
  return s.replace(/&(#x[0-9a-f]{1,6}|#\d{1,7}|[a-z][a-z0-9]{1,8});/gi, (all, ref: string) => {
    if (ref[0] === '#') {
      const cp = ref[1] === 'x' || ref[1] === 'X' ? parseInt(ref.slice(2), 16) : parseInt(ref.slice(1), 10);
      return cp > 0 && cp <= 0x10ffff && !(cp >= 0xd800 && cp <= 0xdfff) ? String.fromCodePoint(cp) : '';
    }
    return NAMED[ref.toLowerCase()] ?? all;
  });
}

/**
 * Parses XML into a tree (names lowercased, namespace prefixes kept: "media:thumbnail"). Forgiving: unclosed tags
 * close with their parent, stray end tags are ignored, CDATA is text. null if there is no element at all.
 */
export function parseXml(src: string): XNode | null {
  const root: XNode = { name: '#root', attrs: {}, children: [], text: '' };
  const stack: XNode[] = [root];
  const top = () => stack[stack.length - 1]!;
  let i = 0;
  const n = src.length;
  while (i < n) {
    const lt = src.indexOf('<', i);
    if (lt < 0) {
      top().text += decodeEntities(src.slice(i));
      break;
    }
    if (lt > i) top().text += decodeEntities(src.slice(i, lt));
    if (src.startsWith('<!--', lt)) {
      const e = src.indexOf('-->', lt + 4);
      i = e < 0 ? n : e + 3;
    } else if (src.startsWith('<![CDATA[', lt)) {
      const e = src.indexOf(']]>', lt + 9);
      top().text += src.slice(lt + 9, e < 0 ? n : e);
      i = e < 0 ? n : e + 3;
    } else if (src.startsWith('<?', lt)) {
      const e = src.indexOf('?>', lt + 2);
      i = e < 0 ? n : e + 2;
    } else if (src.startsWith('<!', lt)) {
      // DOCTYPE, possibly with an internal subset in brackets.
      let depth = 0;
      let j = lt + 2;
      for (; j < n; j++) {
        if (src[j] === '[') depth++;
        else if (src[j] === ']') depth--;
        else if (src[j] === '>' && depth <= 0) break;
      }
      i = j + 1;
    } else if (src[lt + 1] === '/') {
      const e = src.indexOf('>', lt);
      const name = src.slice(lt + 2, e < 0 ? n : e).trim().toLowerCase();
      i = e < 0 ? n : e + 1;
      const at = stack.map((x) => x.name).lastIndexOf(name);
      if (at > 0) stack.length = at;
    } else {
      // A start tag: find its end outside quotes.
      let j = lt + 1;
      let quote = '';
      for (; j < n; j++) {
        const c = src[j];
        if (quote) {
          if (c === quote) quote = '';
        } else if (c === '"' || c === "'") quote = c;
        else if (c === '>') break;
      }
      const body = src.slice(lt + 1, j);
      i = j + 1;
      const m = /^([^\s/>]+)/.exec(body);
      if (!m) {
        top().text += '<';
        i = lt + 1;
        continue;
      }
      const node: XNode = { name: m[1]!.toLowerCase(), attrs: {}, children: [], text: '' };
      const re = /([^\s=/]+)\s*=\s*("([^"]*)"|'([^']*)'|([^\s"'>]+))/g;
      const rest = body.slice(m[0].length);
      for (let a = re.exec(rest); a; a = re.exec(rest)) {
        node.attrs[a[1]!.toLowerCase()] = decodeEntities(a[3] ?? a[4] ?? a[5] ?? '');
      }
      top().children.push(node);
      if (!/\/\s*$/.test(body)) stack.push(node);
    }
  }
  return root.children.find((c) => c.name) ?? null;
}

const kids = (n: XNode | undefined, name: string) => (n ? n.children.filter((c) => c.name === name) : []);
const kid = (n: XNode | undefined, ...names: string[]) => {
  for (const name of names) {
    const k = n?.children.find((c) => c.name === name);
    if (k) return k;
  }
  return undefined;
};
/** All text inside |n| (its own and its children's). */
export function textOf(n: XNode | undefined): string {
  if (!n) return '';
  return n.text + n.children.map(textOf).join('');
}

/** Text of HTML markup (tags removed, entities decoded, whitespace collapsed), at most |max| characters. */
export function htmlToText(html: string, max = 300): string {
  const t = decodeEntities(
    html
      .replace(/<(script|style)[\s\S]*?<\/\1>/gi, ' ')
      .replace(/<br\s*\/?>|<\/p>|<\/div>|<\/li>/gi, ' ')
      .replace(/<[^>]*>/g, ''),
  )
    .replace(/\s+/g, ' ')
    .trim();
  return t.length > max ? `${t.slice(0, max - 1)}…` : t;
}

/** An absolute http(s) address for |href| relative to |base|, or "". */
export function absoluteUrl(href: string, base: string): string {
  try {
    const u = new URL(href.trim(), base || undefined);
    return u.protocol === 'http:' || u.protocol === 'https:' ? u.href : '';
  } catch {
    return '';
  }
}

export interface FeedItem {
  title: string;
  link: string;
  /** ms since epoch, 0 when unknown. */
  date: number;
  summary: string;
  image: string;
}
export interface Feed {
  title: string;
  link: string;
  items: FeedItem[];
}

const date = (s: string): number => {
  const t = Date.parse(s.trim());
  return Number.isFinite(t) ? t : 0;
};

function imageIn(item: XNode, base: string, html: string): string {
  const media = (n: XNode | undefined): string => {
    if (!n) return '';
    for (const c of n.children) {
      if (c.name === 'media:thumbnail' && c.attrs.url) return c.attrs.url;
      if (c.name === 'media:content' && c.attrs.url && (c.attrs.medium === 'image' || /^image\//.test(c.attrs.type ?? '') || /\.(jpe?g|png|webp|gif)(\?|$)/i.test(c.attrs.url))) {
        return c.attrs.url;
      }
      if (c.name === 'enclosure' && c.attrs.url && /^image\//.test(c.attrs.type ?? '')) return c.attrs.url;
      if (c.name === 'media:group') {
        const g = media(c);
        if (g) return g;
      }
    }
    return '';
  };
  const found = media(item) || /<img[^>]+src\s*=\s*["']([^"']+)["']/i.exec(html)?.[1] || '';
  return found ? absoluteUrl(decodeEntities(found), base) : '';
}

function rssItem(it: XNode, base: string): FeedItem {
  const desc = textOf(kid(it, 'description', 'content:encoded', 'summary'));
  const guid = kid(it, 'guid');
  let link = textOf(kid(it, 'link')).trim() || kid(it, 'link')?.attrs.href || '';
  if (!link && guid && guid.attrs.ispermalink !== 'false') link = textOf(guid).trim();
  return {
    title: htmlToText(textOf(kid(it, 'title')), 300) || htmlToText(desc, 120),
    link: absoluteUrl(link, base),
    date: date(textOf(kid(it, 'pubdate', 'dc:date', 'published', 'updated'))),
    summary: htmlToText(desc, 240),
    image: imageIn(it, base, desc),
  };
}

function atomLink(n: XNode, base: string): string {
  const links = kids(n, 'link');
  const alt = links.find((l) => !l.attrs.rel || l.attrs.rel === 'alternate') ?? links[0];
  return absoluteUrl(alt?.attrs.href ?? '', base);
}

function atomItem(e: XNode, base: string): FeedItem {
  const content = textOf(kid(e, 'summary', 'content'));
  const group = kid(e, 'media:group');
  return {
    title: htmlToText(textOf(kid(e, 'title')), 300),
    link: atomLink(e, base),
    date: date(textOf(kid(e, 'published', 'updated', 'issued'))),
    summary: htmlToText(content || textOf(kid(group, 'media:description')), 240),
    image: imageIn(e, base, content),
  };
}

/** The items of a feed document (RSS 2.0, RSS 1.0, Atom or JSON Feed) fetched from |base|, or null if it is none. */
export function parseFeed(body: string, base = ''): Feed | null {
  const text = body.replace(/^﻿/, '').trimStart();
  if (text.startsWith('{')) {
    try {
      const j = JSON.parse(text) as Record<string, unknown>;
      if (typeof j.version !== 'string' || !j.version.includes('jsonfeed') || !Array.isArray(j.items)) return null;
      const s = (v: unknown) => (typeof v === 'string' ? v : '');
      return {
        title: htmlToText(s(j.title), 120),
        link: absoluteUrl(s(j.home_page_url), base),
        items: j.items.map((raw) => {
          const i = (typeof raw === 'object' && raw ? raw : {}) as Record<string, unknown>;
          const html = s(i.content_html);
          return {
            title: htmlToText(s(i.title) || s(i.summary) || s(i.content_text) || html, 300),
            link: absoluteUrl(s(i.url) || s(i.external_url), base),
            date: date(s(i.date_published) || s(i.date_modified)),
            summary: htmlToText(s(i.summary) || s(i.content_text) || html, 240),
            image: absoluteUrl(s(i.image) || s(i.banner_image), base),
          };
        }),
      };
    } catch {
      return null;
    }
  }
  if (!text.startsWith('<')) return null;
  const root = parseXml(text);
  if (!root) return null;
  if (root.name === 'rss') {
    const ch = kid(root, 'channel');
    return { title: htmlToText(textOf(kid(ch, 'title')), 120), link: absoluteUrl(textOf(kid(ch, 'link')).trim(), base), items: kids(ch, 'item').map((i) => rssItem(i, base)) };
  }
  if (root.name === 'rdf:rdf') {
    const ch = kid(root, 'channel');
    return { title: htmlToText(textOf(kid(ch, 'title')), 120), link: absoluteUrl(textOf(kid(ch, 'link')).trim(), base), items: kids(root, 'item').map((i) => rssItem(i, base)) };
  }
  if (root.name === 'feed') {
    return { title: htmlToText(textOf(kid(root, 'title')), 120), link: atomLink(root, base), items: kids(root, 'entry').map((e) => atomItem(e, base)) };
  }
  return null;
}

/** The feeds a web page names in its <link rel="alternate" type="application/rss+xml|atom+xml|feed+json"> tags. */
export function discoverFeeds(html: string, base: string): { url: string; title: string }[] {
  const out: { url: string; title: string }[] = [];
  const head = html.slice(0, 256 * 1024);
  for (const m of head.matchAll(/<link\b([^>]*)>/gi)) {
    const attrs: Record<string, string> = {};
    for (const a of m[1]!.matchAll(/([a-z-]+)\s*=\s*("([^"]*)"|'([^']*)'|([^\s"'>]+))/gi)) {
      attrs[a[1]!.toLowerCase()] = decodeEntities(a[3] ?? a[4] ?? a[5] ?? '');
    }
    const rel = (attrs.rel ?? '').toLowerCase().split(/\s+/);
    const type = (attrs.type ?? '').toLowerCase();
    if (!rel.includes('alternate') || !/^application\/(rss\+xml|atom\+xml|feed\+json|json)$/.test(type)) continue;
    if (type === 'application/json' && !/feed/i.test(attrs.title ?? '')) continue;
    const url = absoluteUrl(attrs.href ?? '', base);
    if (url && !out.some((f) => f.url === url)) out.push({ url, title: attrs.title ?? '' });
  }
  return out;
}

/** "Hacker News", "r/<name>", a YouTube channel or a GitHub repository's releases as a feed address. */
export const FEED_PRESETS = {
  subreddit: (name: string) => `https://www.reddit.com/r/${encodeURIComponent(name.replace(/^\/?r\//i, '').trim())}/top/.rss?t=day`,
  youtube: (channelId: string) => `https://www.youtube.com/feeds/videos.xml?channel_id=${encodeURIComponent(channelId.trim())}`,
  github: (repo: string) => `https://github.com/${repo.trim().replace(/^https?:\/\/github\.com\//i, '').replace(/\/+$/, '')}/releases.atom`,
};
