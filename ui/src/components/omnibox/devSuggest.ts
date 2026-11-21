// Development stand-in for `history.suggest` / `history.delete` (`npm run dev` only; lazily imported, never
// fetched inside CEF). Imitates the native ranking roughly: URL prefix matches first, then word matches.

let rows = [
  { url: 'https://github.com/chromiumembedded/cef', title: 'chromiumembedded/cef: Chromium Embedded Framework', visits: 9 },
  { url: 'https://github.com/', title: 'GitHub', visits: 6 },
  { url: 'https://en.wikipedia.org/wiki/Chromium_(web_browser)', title: 'Chromium (web browser) - Wikipedia', visits: 4 },
  { url: 'https://developer.mozilla.org/en-US/docs/Web/HTTP/Headers/Content-Security-Policy', title: 'Content-Security-Policy - HTTP | MDN', visits: 5 },
  { url: 'https://www.sqlite.org/fts5.html', title: 'SQLite FTS5 Extension', visits: 3 },
  { url: 'https://svelte.dev/docs/svelte/$state', title: '$state - Svelte docs', visits: 7 },
  { url: 'https://news.ycombinator.com/', title: 'Hacker News', visits: 12 },
  { url: 'http://neverssl.com/', title: 'NeverSSL - helping you get online', visits: 2 },
];

const key = (url: string) => url.replace(/^https?:\/\/(www\.)?/i, '');

export function devSuggest(text: string, limit: number): unknown {
  const typed = text.replace(/^\s+/, '').replace(/^https?:\/\//i, '').replace(/^www\./i, '');
  const t = typed.trim().toLowerCase();
  if (!t) return { items: [], inline: null };
  const words = t.split(/[^\p{L}\p{N}]+/u).filter(Boolean);
  const scored = rows
    .map((r) => {
      const prefix = key(r.url).toLowerCase().startsWith(t);
      const hay = `${r.title} ${r.url}`.toLowerCase().split(/[^\p{L}\p{N}]+/u);
      const word = words.length > 0 && words.every((w) => hay.some((h) => h.startsWith(w)));
      return { r, score: prefix ? r.visits * 4 : word ? r.visits : 0, prefix };
    })
    .filter((s) => s.score > 0)
    .sort((a, b) => b.score - a.score);
  const best = scored.find((s) => s.prefix);
  let inline = null;
  if (best && !/\s/.test(typed)) {
    const k = key(best.r.url);
    const target = t.includes('/') ? k : k.split('/')[0]!;
    if (target.length > typed.length) {
      const root = best.r.url.slice(0, best.r.url.indexOf('/', best.r.url.indexOf('://') + 3) + 1) || best.r.url;
      inline = { completion: target.slice(typed.length), url: t.includes('/') ? best.r.url : root };
    }
  }
  return {
    items: scored.slice(0, limit).map((s) => ({ url: s.r.url, title: s.r.title, visitCount: s.r.visits, typedCount: 0, lastVisit: Date.now() })),
    inline,
  };
}

export function devDelete(url: string): void {
  rows = rows.filter((r) => r.url !== url);
}
