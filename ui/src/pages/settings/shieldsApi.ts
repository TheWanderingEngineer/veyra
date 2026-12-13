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

/** A filter list the user added by address (SHLD-002). */
export interface UserList {
  id: string;
  url: string;
  title: string;
  enabled: boolean;
  updated: number;
  rules: number;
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
  userLists: UserList[];
  maxUserLists: number;
  /** SEC-023: sites where pages may open pop-ups. */
  popupAllow: string[];
  /** PRIV-018: fingerprint protection and the sites excepted from it. */
  fingerprinting: FingerprintLevel;
  fingerprintAllow: string[];
}

export type FingerprintLevel = 'standard' | 'off';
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

function parseUserList(v: unknown): UserList | null {
  if (!isObj(v) || typeof v.id !== 'string' || !/^user-[0-9a-f]{16}$/.test(v.id)) return null;
  const url = str(v.url, 2048);
  if (!/^https?:\/\//.test(url)) return null;
  return {
    id: v.id,
    url,
    title: str(v.title, 120),
    enabled: v.enabled !== false,
    updated: time(v.updated),
    rules: typeof v.rules === 'number' && v.rules > 0 ? Math.floor(v.rules) : 0,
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
    userLists: (Array.isArray(v.userLists) ? v.userLists.slice(0, 50) : [])
      .map(parseUserList)
      .filter((l, i, all): l is UserList => l !== null && all.findIndex((x) => x?.id === l.id) === i),
    maxUserLists: typeof v.maxUserLists === 'number' && v.maxUserLists > 0 ? Math.floor(v.maxUserLists) : 20,
    popupAllow: hosts(v.popupAllow),
    fingerprinting: v.fingerprinting === 'off' ? 'off' : 'standard',
    fingerprintAllow: hosts(v.fingerprintAllow),
  };
}

const rejected = (v: unknown): string[] => (isObj(v) ? hosts(v.rejected).slice(0, 100) : []);

function parseImported(v: unknown): { allow: number; block: number; sites: number } {
  const o = isObj(v) && isObj(v.imported) ? v.imported : {};
  const n = (x: unknown) => (typeof x === 'number' && x >= 0 ? Math.floor(x) : 0);
  return { allow: n(o.allow), block: n(o.block), sites: n(o.sites) };
}

const settings = async (cmd: string, args: Record<string, unknown> = {}) => parseSettings(await api.call(cmd, args));

/** A custom rules line the engine cannot use (1-based line number). */
export interface RuleError {
  line: number;
  text: string;
  message: string;
}

/** An element hidden with the element picker: `<site>##<selector>`. */
export interface PickerRule {
  rule: string;
  site: string;
  selector: string;
}

export interface ShieldsRules {
  customRules: string;
  errors: RuleError[];
  pickerRules: PickerRule[];
  maxCustomBytes: number;
}

export function parseRuleErrors(v: unknown): RuleError[] {
  if (!Array.isArray(v)) return [];
  return v
    .filter((e): e is Obj => isObj(e) && typeof e.line === 'number' && Number.isInteger(e.line) && e.line > 0)
    .slice(0, 200)
    .map((e) => ({ line: e.line as number, text: str(e.text, 200), message: str(e.message, 300) || 'not a valid rule' }));
}

export function parseRules(v: unknown): ShieldsRules {
  if (!isObj(v) || typeof v.customRules !== 'string') throw new Error('malformed shields rules');
  const pickerRules: PickerRule[] = [];
  for (const r of Array.isArray(v.pickerRules) ? v.pickerRules.slice(0, 5000) : []) {
    if (!isObj(r) || typeof r.rule !== 'string' || typeof r.site !== 'string' || typeof r.selector !== 'string') continue;
    if (!r.rule || r.rule.length > 4096 || !r.site || r.site.length > 253 || !r.selector) continue;
    if (!pickerRules.some((x) => x.rule === r.rule)) pickerRules.push({ rule: r.rule, site: r.site, selector: r.selector.slice(0, 4096) });
  }
  const max = typeof v.maxCustomBytes === 'number' && v.maxCustomBytes > 0 ? Math.floor(v.maxCustomBytes) : 131_072;
  return { customRules: v.customRules.slice(0, max), errors: parseRuleErrors(v.errors), pickerRules, maxCustomBytes: max };
}

/** Picker rules grouped by site, sites sorted. */
export function rulesBySite(rules: PickerRule[]): { site: string; rules: PickerRule[] }[] {
  const by = new Map<string, PickerRule[]>();
  for (const r of rules) by.set(r.site, [...(by.get(r.site) ?? []), r]);
  return [...by.keys()].sort().map((site) => ({ site, rules: by.get(site) ?? [] }));
}

export const shieldsRules = {
  get: async () => parseRules(await api.call('shields.getRules')),
  set: async (text: string) => parseRules(await api.call('shields.setCustomRules', { text })),
  validate: async (text: string) => {
    const reply = await api.call('shields.validateRules', { text });
    return parseRuleErrors(isObj(reply) ? reply.errors : null);
  },
  removePicked: async (rule: string) => parseRules(await api.call('shields.removePickerRule', { rule })),
};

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
  /** SHLD-002: adds a list by its address; the browser downloads it right away (progress: shields.settingsChanged). */
  async addList(url: string) {
    const reply = await api.call('shields.addList', { url });
    return { settings: parseSettings(reply), added: isObj(reply) ? str(reply.added, 64) : '' };
  },
  removeList: (id: string) => settings('shields.removeList', { id }),
  refreshList: (id: string) => settings('shields.refreshList', { id }),
  /** SEC-023: pop-ups on a site allowed (or blocked again). */
  setPopups: (host: string, allow: boolean) => settings('shields.setPopups', { host, allow }),
  /** PRIV-018: fingerprint protection (Standard or Off), and a site taken out of it (or back in). */
  setFingerprinting: (fingerprinting: FingerprintLevel) => settings('shields.setSettings', { fingerprinting }),
  setFingerprintSite: (host: string, protect: boolean) => settings('shields.setFingerprint', { host, protect }),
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
