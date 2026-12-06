// The reader page's bridge commands (docs/bridge/readinglist.md). Replies are untrusted: model.ts validates them.
import { connectPage, type PageBridge } from '../../lib/page-bridge';
import { parseArticle, parsePrefs, type ArticleReply, type ReaderPrefs } from './model';

// The dev mock is a separate chunk, only fetched outside CEF (`npm run dev`).
const bridge: PageBridge = connectPage(async (cmd, args) => (await import('./devMock')).devMock(cmd, args));

export const isMock = bridge.mock;

export const api = {
  article: async (q: { t?: string; id?: string }): Promise<ArticleReply> => parseArticle(await bridge.call('readinglist.article', q)),
  prefs: async (): Promise<ReaderPrefs> => parsePrefs(await bridge.call('readinglist.prefs')),
  setPrefs: async (p: Partial<ReaderPrefs>): Promise<ReaderPrefs> => parsePrefs(await bridge.call('readinglist.setPrefs', p)),
  setProgress: (id: string, permille: number) => bridge.call('readinglist.setProgress', { id, permille }),
  setRead: (id: string, read: boolean) => bridge.call('readinglist.setRead', { id, read }),
  setInfo: (id: string, info: Record<string, unknown>) => bridge.call('readinglist.setInfo', { id, ...info }),
  save: (t: string) => bridge.call('readinglist.saveReader', { t }),
  openLink: (url: string, disposition: string) => bridge.call('readinglist.openLink', { url, disposition }),
  exit: () => bridge.call('readinglist.exit'),
  subscribe: (fn: (event: string, data: Record<string, unknown>) => void) => bridge.subscribe((e) => fn(e.event, e.data)),
};
