// Display helpers only. The UI never decides whether typed text is a URL or a search (native side does).

export interface UrlParts {
  /** Host (with port) for http(s) URLs, emphasized in the address field. Empty for other schemes. */
  host: string;
  /** Path + query + fragment for http(s); the full text otherwise. */
  rest: string;
}

function parse(raw: string): URL | null {
  try {
    return new URL(raw);
  } catch {
    return null;
  }
}

export function splitUrl(raw: string): UrlParts {
  const u = parse(raw);
  if (u && (u.protocol === 'https:' || u.protocol === 'http:')) {
    const rest = u.pathname + u.search + u.hash;
    return { host: u.host, rest: rest === '/' ? '' : rest };
  }
  return { host: '', rest: raw };
}

/** Hostname of an http(s) URL, else ''. */
export function hostOf(raw: string): string {
  const u = parse(raw);
  return u && (u.protocol === 'https:' || u.protocol === 'http:') ? u.hostname : '';
}

export function isHttp(raw: string): boolean {
  return parse(raw)?.protocol === 'http:';
}

/** First letter of the host (without "www."), else of the title. */
export function monogram(url: string, title: string): string {
  const source = hostOf(url).replace(/^www\./, '') || title.trim();
  return source ? [...source][0]!.toUpperCase() : '·';
}

/**
 * [letter, tint bucket] of a tab without a favicon. Both come from the page (host, else its own title), never from a
 * custom tab name (TAB-014): renaming a tab keeps its icon. A tuple like bookmarks/model.ts (sidebar JS budget).
 */
export function tabMonogram(tab: { url: string; title: string; pageTitle?: string }): [string, number] {
  const title = tab.pageTitle ?? tab.title;
  return [monogram(tab.url, title), hueBucket(hostOf(tab.url) || title)];
}

/** Stable 0..5 bucket used to pick a muted placeholder tint. */
export function hueBucket(key: string): number {
  let h = 0;
  for (let i = 0; i < key.length; i++) h = (h * 31 + key.charCodeAt(i)) | 0;
  return Math.abs(h) % 6;
}

export function isImageDataUrl(v: string | null): v is string {
  return v !== null && /^data:image\/[a-z0-9.+-]+[;,]/i.test(v);
}
