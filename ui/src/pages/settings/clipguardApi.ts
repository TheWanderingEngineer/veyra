// Data layer of the "Clipboard commands" row of veyra://settings/ (SAFE-004, lazily loaded with ClipGuardCard.svelte).
// Contract: docs/bridge/clipguard.md. Every reply and event is untrusted input and is validated here.
import { api } from './api';

export interface ClipGuardStatus {
  /** "Warn when a site copies a command" (default on). */
  enabled: boolean;
  /** Sites whose install commands are not warned about (hidden commands always are). */
  allowedSites: string[];
}

type Obj = Record<string, unknown>;
const isObj = (v: unknown): v is Obj => typeof v === 'object' && v !== null && !Array.isArray(v);
const SITE = /^[a-z0-9._-]{1,253}$|^\[[0-9a-f:.]{2,60}\]$/;

export function parseStatus(v: unknown): ClipGuardStatus {
  if (!isObj(v)) throw new Error('malformed clipguard reply');
  const sites = Array.isArray(v.allowedSites) ? v.allowedSites : [];
  const seen = new Set<string>();
  const allowedSites: string[] = [];
  for (const s of sites.slice(0, 200)) {
    if (typeof s !== 'string' || !SITE.test(s) || seen.has(s)) continue;
    seen.add(s);
    allowedSites.push(s);
  }
  return { enabled: v.enabled !== false, allowedSites };
}

export const clipGuard = {
  get: async () => parseStatus(await api.call('clipguard.get')),
  setEnabled: async (enabled: boolean) => parseStatus(await api.call('clipguard.set', { enabled })),
  removeSite: async (site: string) => parseStatus(await api.call('clipguard.removeSite', { site })),
};
