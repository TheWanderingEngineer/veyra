// Data layer of the "Dangerous sites" row of veyra://settings/ (SAFE-001..003, lazily loaded with
// SafeBrowsingCard.svelte). Contract: docs/bridge/safebrowsing.md. Every reply and event is untrusted input and is
// validated here.
import { api } from './api';

export interface SafeList {
  id: string;
  name: string;
  threat: 'phishing' | 'malware';
  homepage: string;
  license: string;
  sources: string;
  /** A copy is on this computer and in use. */
  present: boolean;
  entries: number;
  /** ms since the epoch, 0 = unknown. */
  updated: number;
  error: string;
}

export interface SafeBrowsingStatus {
  enabled: boolean;
  loaded: boolean;
  updating: boolean;
  lastCheck: number;
  lastAttempt: number;
  lists: SafeList[];
}

type Obj = Record<string, unknown>;
const isObj = (v: unknown): v is Obj => typeof v === 'object' && v !== null && !Array.isArray(v);
const str = (v: unknown, max: number): string => (typeof v === 'string' ? v.slice(0, max) : '');
const num = (v: unknown): number => (typeof v === 'number' && Number.isFinite(v) && v > 0 ? v : 0);
const https = (v: unknown): string => {
  const s = str(v, 300);
  return s.startsWith('https://') ? s : '';
};

export function parseStatus(v: unknown): SafeBrowsingStatus {
  if (!isObj(v)) throw new Error('malformed safebrowsing reply');
  const lists = Array.isArray(v.lists) ? v.lists : [];
  return {
    enabled: v.enabled === true,
    loaded: v.loaded === true,
    updating: v.updating === true,
    lastCheck: num(v.lastCheck),
    lastAttempt: num(v.lastAttempt),
    lists: lists.filter(isObj).slice(0, 10).map((l) => ({
      id: str(l.id, 32),
      name: str(l.name, 80),
      threat: l.threat === 'malware' ? 'malware' : 'phishing',
      homepage: https(l.homepage),
      license: str(l.license, 80),
      sources: str(l.sources, 200),
      present: l.present === true,
      entries: Math.floor(num(l.entries)),
      updated: num(l.updated),
      error: str(l.error, 200),
    })),
  };
}

export const safeBrowsing = {
  get: async () => parseStatus(await api.call('safebrowsing.get')),
  setEnabled: async (enabled: boolean) => parseStatus(await api.call('safebrowsing.set', { enabled })),
  update: () => api.call('safebrowsing.update'),
};

/** "just now", "5 minutes ago", "3 hours ago", "2 days ago" (|now| for tests). */
export function ago(ms: number, now = Date.now()): string {
  const s = Math.max(0, Math.round((now - ms) / 1000));
  if (s < 60) return 'just now';
  const m = Math.round(s / 60);
  if (m < 60) return m === 1 ? '1 minute ago' : `${m} minutes ago`;
  const h = Math.round(m / 60);
  if (h < 48) return h === 1 ? '1 hour ago' : `${h} hours ago`;
  const d = Math.round(h / 24);
  return `${d} days ago`;
}

/** One line about a list for the settings row. */
export function listLine(l: SafeList, now = Date.now()): string {
  if (!l.present) return l.error ? `Not downloaded yet (${l.error})` : 'Not downloaded yet';
  const count = `${l.entries.toLocaleString('en-US')} entries`;
  const when = l.updated ? `updated ${ago(l.updated, now)}` : 'update time unknown';
  return l.error ? `${count}, ${when}. Last update failed: ${l.error}` : `${count}, ${when}`;
}
