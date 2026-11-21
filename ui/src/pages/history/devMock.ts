// Development stand-in for the history commands (`npm run dev` only; lazily imported, never loaded inside CEF).
// Imitates docs/bridge/history.md closely enough to exercise the page: paging, search, deletes, excluded hosts.
import type { Visit } from './api';

const SITES: [string, string][] = [
  ['https://en.wikipedia.org/wiki/Chromium_(web_browser)', 'Chromium (web browser) - Wikipedia'],
  ['https://github.com/chromiumembedded/cef', 'chromiumembedded/cef: Chromium Embedded Framework'],
  ['https://developer.mozilla.org/en-US/docs/Web/HTTP/Headers/Content-Security-Policy', 'Content-Security-Policy - HTTP | MDN'],
  ['https://www.sqlite.org/fts5.html', 'SQLite FTS5 Extension'],
  ['https://svelte.dev/docs/svelte/$state', '$state - Svelte docs'],
  ['https://news.ycombinator.com/', 'Hacker News'],
  ['https://search.brave.com/search?q=frecency+algorithm', 'frecency algorithm - Brave Search'],
  ['http://neverssl.com/', 'NeverSSL - helping you get online'],
  ['https://www.rust-lang.org/learn', 'Learn Rust - Rust Programming Language'],
  ['https://example.com/', ''],
];

const HOUR = 3_600_000;
let nextId = 1;
let excluded: string[] = ['bank.example'];
let retentionDays = 365;
let visits: Visit[] = [];
{
  const now = Date.now();
  for (let i = 0; i < 160; i++) {
    const [url, title] = SITES[(i * 7) % SITES.length]!;
    visits.push({ id: nextId++, url, title, time: now - i * 1.7 * HOUR - (i % 3) * 600_000 });
  }
}

const hostOf = (url: string) => {
  try {
    return new URL(url).hostname;
  } catch {
    return '';
  }
};
const matchesHost = (host: string, pattern: string) => host === pattern || host.endsWith(`.${pattern}`);
const words = (q: string) => q.toLowerCase().split(/[^\p{L}\p{N}]+/u).filter(Boolean);
const delay = () => new Promise((r) => setTimeout(r, 60));

export async function devMock(cmd: string, args: Record<string, unknown>): Promise<unknown> {
  await delay();
  switch (cmd) {
    case 'history.search': {
      const ws = words(String(args.query ?? ''));
      const before = typeof args.before === 'number' ? args.before : Infinity;
      const beforeId = typeof args.beforeId === 'number' ? args.beforeId : 0;
      const limit = typeof args.limit === 'number' ? args.limit : 100;
      const all = visits
        .filter((v) => v.time < before || (v.time === before && v.id < beforeId))
        .filter((v) => {
          const hay = words(`${v.title} ${v.url}`);
          return ws.every((w) => hay.some((h) => h.startsWith(w)));
        })
        .sort((a, b) => b.time - a.time || b.id - a.id);
      const items = all.slice(0, limit);
      const last = items[items.length - 1];
      return { items, next: all.length > limit && last ? { before: last.time, beforeId: last.id } : null };
    }
    case 'history.deleteVisits':
      visits = visits.filter((v) => !(args.ids as number[]).includes(v.id));
      return { ok: true };
    case 'history.delete':
      visits = visits.filter((v) => v.url !== args.url);
      return { ok: true };
    case 'history.deleteRange':
      visits = visits.filter((v) => v.time < (args.from as number) || v.time > (args.to as number));
      return { ok: true };
    case 'history.deleteHost':
      visits = visits.filter((v) => !matchesHost(hostOf(v.url), String(args.host)));
      return { ok: true };
    case 'history.clearAll':
      visits = [];
      return { ok: true };
    case 'history.getSettings':
      return { retentionDays, excludedHosts: [...excluded].sort() };
    case 'history.setRetention':
      retentionDays = Number(args.days);
      return { ok: true };
    case 'history.addExcludedHost':
      if (!excluded.includes(String(args.host))) excluded.push(String(args.host));
      return { ok: true };
    case 'history.removeExcludedHost':
      excluded = excluded.filter((h) => h !== args.host);
      return { ok: true };
    case 'nav.go':
    case 'tabs.new':
      console.info('[dev mock]', cmd, args);
      return { ok: true };
    default:
      throw new Error(`dev mock: unknown command ${cmd}`);
  }
}
