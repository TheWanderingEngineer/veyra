// veyra://preview/ (WS-001): the DOM-free part of the link preview's card. The browser owns the preview
// (app/core/link_preview.h) and sends its state in "preview.state" events; the card draws the dimmed page behind it,
// its frame and header, animates in and out and says when it is done (docs/bridge/splitview.md). Tested in
// tests/preview.test.mjs.

/** loading: the card is not on screen yet; opening: it animates in; open: the page shows; closing: it animates out. */
export type Phase = 'loading' | 'opening' | 'open' | 'closing';

export interface Card {
  x: number;
  y: number;
  width: number;
  height: number;
  /** The header's height; the page lies below it. */
  header: number;
}

/** One "preview.state" event. */
export interface PreviewState {
  seq: number;
  phase: Phase;
  url: string;
  site: string;
  title: string;
  loading: boolean;
  /** The page under the card as it was when the preview opened (a JPEG data URL), or "". */
  snapshot: string;
  card: Card;
  canSplit: boolean;
  theme: string;
  finish: string;
  params: Record<string, number>;
  private: boolean;
}

const isObj = (v: unknown): v is Record<string, unknown> => typeof v === 'object' && v !== null && !Array.isArray(v);
const PHASES: readonly Phase[] = ['loading', 'opening', 'open', 'closing'];
const num = (v: unknown): v is number => typeof v === 'number' && Number.isFinite(v);

/** A "preview.state" event's data, or null if malformed. */
export function parseState(data: unknown): PreviewState | null {
  if (!isObj(data)) return null;
  const { seq, phase, url, site, title, loading, snapshot, card, params } = data;
  if (!num(seq) || typeof phase !== 'string' || !PHASES.includes(phase as Phase)) return null;
  if (typeof url !== 'string' || !isObj(card)) return null;
  const { x, y, width, height, header } = card;
  if (!num(x) || !num(y) || !num(width) || !num(height) || !num(header) || width <= 0 || height <= 0) return null;
  const numbers: Record<string, number> = {};
  if (isObj(params)) {
    for (const [k, v] of Object.entries(params)) if (num(v)) numbers[k] = v;
  }
  return {
    seq,
    phase: phase as Phase,
    url,
    site: typeof site === 'string' ? site : '',
    title: typeof title === 'string' ? title : '',
    loading: loading === true,
    snapshot: typeof snapshot === 'string' && snapshot.startsWith('data:image/') ? snapshot : '',
    card: { x, y, width, height, header },
    canSplit: data.canSplit === true,
    theme: typeof data.theme === 'string' ? data.theme : 'system',
    finish: typeof data.finish === 'string' ? data.finish : 'matte',
    params: numbers,
    private: data.private === true,
  };
}

/** The header's main line: the page's title, else its site, else the address. */
export function headerTitle(state: Pick<PreviewState, 'title' | 'site' | 'url'>): string {
  return state.title.trim() || state.site || state.url;
}

/** Where the card grows from and shrinks to: the middle of the area, a little lower (it rises into place). */
export const OPEN_FROM = { scale: 0.94, dy: 12 } as const;

/** A key that closes the preview from its card: Esc alone. */
export function closesOnKey(e: { key: string; altKey: boolean; ctrlKey: boolean; metaKey: boolean; shiftKey: boolean }): boolean {
  return e.key === 'Escape' && !e.altKey && !e.ctrlKey && !e.metaKey && !e.shiftKey;
}

/** Whether a point (CSS px of the page) lies outside the card: a click there closes the preview. */
export function outsideCard(card: Card, x: number, y: number): boolean {
  return x < card.x || y < card.y || x >= card.x + card.width || y >= card.y + card.height;
}
