// Data layer of the Shields section of veyra://settings/ (lazily loaded with ShieldsSection.svelte). Contract:
// docs/bridge/shields.md. Every reply and event is untrusted input and is validated here.
import { api } from './api';

export type Level = 'off' | 'standard' | 'aggressive';

export interface FilterList {
  id: string;
  name: string;
  homepage: string;
  license: string;
  level: 'standard' | 'aggressive';
  enabled: boolean;
  source: 'bundled' | 'downloaded';
  updated: number;
  status: 'ok' | 'updating' | 'error';
  error: string;
}

export interface ShieldsSettings {
  level: Level;
  stripTrackingParams: boolean;
  gpc: boolean;
  autoUpdate: boolean;
  updating: boolean;
  lastCheck: number;
  lists: FilterList[];
  allowlist: string[];
  blocklist: string[];
  siteLevels: { host: string; level: 'standard' | 'aggressive' }[];
}

export type Toggle = 'stripTrackingParams' | 'gpc' | 'autoUpdate';

type Obj = Record<string, unknown>;
const isObj = (v: unknown): v is Obj => typeof v === 'object' && v !== null && !Array.isArray(v);
const str = (v: unknown, max: number): string => (typeof v === 'string' ? v.slice(0, max) : '');
const time = (v: unknown): number => (typeof v === 'number' && Number.isFinite(v) && v > 0 ? v : 0);
const hosts = (v: unknown): string[] =>
  Array.isArray(v) ? v.filter((h): h is string => typeof h === 'string' && h.length > 0 && h.length <= 253).slice(0, 5000) : [];
const listLevel = (v: unknown): 'standard' | 'aggressive' => (v === 'aggressive' ? 'aggressive' : 'standard');

function parseList(v: unknown): FilterList | null {
  if (!isObj(v) || typeof v.id !== 'string' || !v.id || typeof v.enabled !== 'boolean') return null;
  return {
    id: v.id.slice(0, 64),
    name: str(v.name, 128) || v.id.slice(0, 64),
    homepage: /^https:\/\//.test(str(v.homepage, 2048)) ? str(v.homepage, 2048) : '',
    license: str(v.license, 128),
    level: listLevel(v.level),
    enabled: v.enabled,
    source: v.source === 'downloaded' ? 'downloaded' : 'bundled',
    updated: time(v.updated),
    status: v.status === 'updating' || v.status === 'error' ? v.status : 'ok',
    error: str(v.error, 500),
  };
}

export function parseSettings(v: unknown): ShieldsSettings {
  if (!isObj(v) || !Array.isArray(v.lists)) throw new Error('malformed shields settings');
  const lists: FilterList[] = [];
  for (const raw of v.lists.slice(0, 100)) {
    const l = parseList(raw);
    if (l && !lists.some((x) => x.id === l.id)) lists.push(l);
  }
  const siteLevels = (Array.isArray(v.siteLevels) ? v.siteLevels : [])
    .filter((s): s is Obj => isObj(s) && typeof s.host === 'string' && s.host.length > 0 && s.host.length <= 253)
    .slice(0, 5000)
    .map((s) => ({ host: s.host as string, level: listLevel(s.level) }));
  return {
    level: v.level === 'off' || v.level === 'aggressive' ? v.level : 'standard',
    stripTrackingParams: v.stripTrackingParams !== false,
    gpc: v.gpc !== false,
    autoUpdate: v.autoUpdate !== false,
    updating: v.updating === true,
    lastCheck: time(v.lastCheck),
    lists,
    allowlist: hosts(v.allowlist),
    blocklist: hosts(v.blocklist),
    siteLevels,
  };
}

const rejected = (v: unknown): string[] => (isObj(v) ? hosts(v.rejected).slice(0, 100) : []);

function parseImported(v: unknown): { allow: number; block: number; sites: number } {
  const o = isObj(v) && isObj(v.imported) ? v.imported : {};
  const n = (x: unknown) => (typeof x === 'number' && x >= 0 ? Math.floor(x) : 0);
  return { allow: n(o.allow), block: n(o.block), sites: n(o.sites) };
}

const settings = async (cmd: string, args: Record<string, unknown> = {}) => parseSettings(await api.call(cmd, args));

export const shields = {
  get: () => settings('shields.getSettings'),
  setLevel: (level: Level) => settings('shields.setSettings', { level }),
  setToggle: (key: Toggle, value: boolean) => settings('shields.setSettings', { [key]: value }),
  setList: (id: string, enabled: boolean) => settings('shields.setList', { id, enabled }),
  updateLists: () => api.call('shields.updateLists'),
  /** Replaces the allow- or blocklist; `rejected` lists the entries that are not host names. */
  async setSiteList(list: 'allow' | 'block', entries: string[]) {
    const reply = await api.call('shields.setSiteList', { list, hosts: entries });
    return { settings: parseSettings(reply), rejected: rejected(reply) };
  },
  /** Site settings by host: `enabled: true` removes it from the allowlist, `level: 'default'` its own level. */
  setSite: (host: string, change: { enabled?: boolean; level?: 'default' }) => settings('shields.setSite', { host, ...change }),
  async exportText(): Promise<string> {
    const reply = await api.call('shields.export');
    if (!isObj(reply) || typeof reply.text !== 'string') throw new Error('malformed shields.export reply');
    return reply.text.slice(0, 1_048_576);
  },
  async importText(text: string) {
    const reply = await api.call('shields.import', { text });
    return { settings: parseSettings(reply), imported: parseImported(reply) };
  },
};
