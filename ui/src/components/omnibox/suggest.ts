// Omnibox suggestion sources (OMN-002/003/009): local history via `history.suggest` (docs/bridge/history.md) and
// open tabs of this window ("Switch to tab"). Remote search suggestions, keywords and quick answers come from the
// dropdown's lazy chunk (Suggestions.svelte, local.ts; docs/bridge/search.md). Replies are untrusted: validated
// here, malformed rows dropped.
import { call, ui } from '../../lib/store.svelte';
import type { Tab } from '../../lib/types';

export interface HistoryRow {
  kind: 'history';
  url: string;
  title: string;
}

export interface TabRow {
  kind: 'tab';
  tab: Tab;
}

/** A search suggestion from the engine (OMN-003/007): picking it searches for |text|. */
export interface SearchRow {
  kind: 'search';
  text: string;
}

/** "Search YouTube" (OMN-006): picking it (or Tab) enters keyword mode. */
export interface KeywordRow {
  kind: 'keyword';
  keyword: string;
  name: string;
}

/** A quick answer computed locally (OMN-010): "= 1024". */
export interface AnswerRow {
  kind: 'answer';
  answer: string;
}

/** A command or a Settings row (OMN-011): picking it runs it. |first|: the first row of the "Actions" section. */
export interface ActionRow {
  kind: 'action';
  target: import('./commandMatch').Target;
  first: boolean;
}

export type Row = HistoryRow | TabRow | SearchRow | KeywordRow | AnswerRow | ActionRow;

export interface Inline {
  /** Text appended to what was typed ("hub.com" for "git"). */
  completion: string;
  /** What Enter opens while the completion is shown. */
  url: string;
}

export interface Suggestions {
  history: HistoryRow[];
  inline: Inline | null;
}

const MAX_URL = 8192;
const isObj = (v: unknown): v is Record<string, unknown> => typeof v === 'object' && v !== null && !Array.isArray(v);
/** Only URLs the native side would accept as navigations; never javascript: or data:. */
const isNavigable = (url: string) => url.length > 0 && url.length <= MAX_URL && /^(https?|file):/i.test(url);
// eslint-disable-next-line no-control-regex
const hasControl = (s: string) => /[\u0000-\u001f\u007f]/.test(s);

export function parseSuggestions(reply: unknown): Suggestions {
  if (!isObj(reply) || !Array.isArray(reply.items)) throw new Error('malformed history.suggest reply');
  const history: HistoryRow[] = [];
  for (const item of reply.items) {
    if (!isObj(item) || typeof item.url !== 'string' || typeof item.title !== 'string') continue;
    if (!isNavigable(item.url)) continue;
    history.push({ kind: 'history', url: item.url, title: item.title.slice(0, 300) });
  }
  let inline: Inline | null = null;
  const i = reply.inline;
  if (isObj(i) && typeof i.completion === 'string' && typeof i.url === 'string') {
    if (i.completion.length > 0 && i.completion.length <= MAX_URL && !hasControl(i.completion) && isNavigable(i.url)) {
      inline = { completion: i.completion, url: i.url };
    }
  }
  return { history: history.slice(0, 20), inline };
}

/** Local history suggestions for |text|. Rejects on bridge failure. */
export async function fetchSuggestions(text: string, limit = 8): Promise<Suggestions> {
  if (ui.mock) {
    // `npm run dev` only: a lazily loaded fake history (never fetched inside CEF).
    const { devSuggest } = await import('./devSuggest');
    return parseSuggestions(devSuggest(text, limit));
  }
  return parseSuggestions(await call('history.suggest', { text, limit }));
}

/** Removes a history suggestion everywhere (OMN-009, Shift+Delete). */
export async function deleteHistoryUrl(url: string): Promise<void> {
  if (ui.mock) {
    const { devDelete } = await import('./devSuggest');
    devDelete(url);
    return;
  }
  await call('history.delete', { url });
}

/** Other tabs of this window whose title or URL contains |text| (case-insensitive), at most |max|. */
export function matchTabs(text: string, max = 3): TabRow[] {
  const needle = text.trim().toLowerCase();
  if (needle.length < 2) return [];
  const out: TabRow[] = [];
  for (const tab of ui.tabs) {
    if (tab.id === ui.activeId || tab.url === '' || tab.url.startsWith('veyra://newtab')) continue;
    // A renamed tab (TAB-014) matches its name and its page title.
    if ([tab.title, tab.pageTitle ?? '', tab.url].some((s) => s.toLowerCase().includes(needle))) {
      out.push({ kind: 'tab', tab });
      if (out.length >= max) break;
    }
  }
  return out;
}

/** "github.com/chromiumembedded/cef" for display (scheme and "www." dropped). */
export function displayUrl(url: string): string {
  return url.replace(/^https?:\/\/(www\.)?/i, '').replace(/\/$/, '');
}
