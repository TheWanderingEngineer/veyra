// Data layer of the Search section of veyra://settings/ (lazily loaded with SearchSection.svelte). Contract:
// docs/bridge/search.md (OMN-005, OMN-006, OMN-007). Every reply is untrusted input and is validated here; the
// browser process validates every argument again (app/features/search/core/search_engines.h).
import { api } from './api';

export interface Engine {
  id: string;
  name: string;
  keyword: string;
  url: string;
  suggestUrl: string;
  builtin: boolean;
  siteSearch: boolean;
  isDefault: boolean;
}

export interface SearchSettings {
  defaultId: string;
  engines: Engine[];
  suggest: { enabled: boolean; private: boolean };
  maxCustom: number;
}

export interface EngineInput {
  name: string;
  keyword: string;
  url: string;
  suggestUrl: string;
}

type Obj = Record<string, unknown>;
const isObj = (v: unknown): v is Obj => typeof v === 'object' && v !== null && !Array.isArray(v);
const str = (v: unknown, max: number): string => (typeof v === 'string' ? v.slice(0, max) : '');

function parseEngine(v: unknown): Engine | null {
  if (!isObj(v) || typeof v.id !== 'string' || !v.id || typeof v.name !== 'string' || typeof v.url !== 'string') return null;
  return {
    id: v.id.slice(0, 64),
    name: v.name.slice(0, 64),
    keyword: str(v.keyword, 32),
    url: v.url.slice(0, 2048),
    suggestUrl: str(v.suggestUrl, 2048),
    builtin: v.builtin === true,
    siteSearch: v.siteSearch === true,
    isDefault: v.isDefault === true,
  };
}

export function parseSettings(reply: unknown): SearchSettings {
  if (!isObj(reply) || !Array.isArray(reply.engines) || !isObj(reply.suggest)) {
    throw new Error('malformed search.getEngines reply');
  }
  const engines = reply.engines.map(parseEngine).filter((e): e is Engine => e !== null);
  return {
    defaultId: str(reply.defaultId, 64),
    engines,
    suggest: { enabled: reply.suggest.enabled === true, private: reply.suggest.private === true },
    maxCustom: typeof reply.maxCustom === 'number' ? reply.maxCustom : 50,
  };
}

/** Same rules as the browser (url_input.h): shown before saving; the browser has the final word. */
export const KEYWORD_RULE = /^[a-z0-9._-]{1,32}$/;

/** Why |url| is not a usable search address ("" if it is). |optional|: empty is fine. */
export function urlProblem(url: string, optional = false): string {
  const u = url.trim();
  if (!u) return optional ? '' : 'Enter the search address.';
  if (!/^https?:\/\/[^/?#\s%{@]+/i.test(u)) return 'Use an http:// or https:// address.';
  if (/\s/.test(u)) return 'The address cannot contain spaces.';
  if (!u.includes('%s')) return 'Put %s where the search words go.';
  return '';
}

const settings = async (reply: Promise<unknown>) => parseSettings(await reply);

export const search = {
  get: () => settings(api.call('search.getEngines')),
  setDefault: (id: string) => settings(api.call('search.setDefault', { id })),
  setKeyword: (id: string, keyword: string) => settings(api.call('search.setKeyword', { id, keyword })),
  setSuggest: (change: { enabled?: boolean; private?: boolean }) => settings(api.call('search.setSuggest', change)),
  remove: (id: string) => settings(api.call('search.removeEngine', { id })),
  add: (e: EngineInput) => api.call('search.addEngine', { ...e }),
  update: (id: string, e: EngineInput) => api.call('search.updateEngine', { id, ...e }),
};
