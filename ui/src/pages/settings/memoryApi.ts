// Data layer of the Memory section of veyra://settings/ (lazily loaded with MemorySection.svelte). Contract:
// docs/bridge/memory.md (MEM-001, MEM-002, PERF-044). Every reply and event is untrusted input and is validated here.
import { api } from './api';

export type SleepAfter = 'auto' | 'off' | '5' | '15' | '30' | '60' | '120';
export const SLEEP_AFTER: readonly SleepAfter[] = ['auto', 'off', '5', '15', '30', '60', '120'];

export interface MemorySettings {
  sleepAfter: SleepAfter;
  /** The automatic timeout for this machine's RAM (minutes). */
  autoMinutes: number;
  /** Installed RAM, whole GB (0 if unknown). */
  ramGb: number;
  sleepPinned: boolean;
  neverSleepSites: string[];
}

/** Longest site the bridge accepts. */
export const SITE_MAX = 2048;

type Obj = Record<string, unknown>;
const isObj = (v: unknown): v is Obj => typeof v === 'object' && v !== null && !Array.isArray(v);
const count = (v: unknown, max: number): number =>
  typeof v === 'number' && Number.isInteger(v) && v >= 0 && v <= max ? v : 0;

export function parseMemory(v: unknown): MemorySettings {
  if (!isObj(v) || !SLEEP_AFTER.includes(v.sleepAfter as SleepAfter)) throw new Error('malformed memory settings');
  const sites = Array.isArray(v.neverSleepSites) ? v.neverSleepSites : [];
  return {
    sleepAfter: v.sleepAfter as SleepAfter,
    autoMinutes: count(v.autoMinutes, 24 * 60),
    ramGb: count(v.ramGb, 1 << 20),
    sleepPinned: v.sleepPinned === true,
    neverSleepSites: sites.filter((s): s is string => typeof s === 'string' && s.length > 0 && s.length <= 253).slice(0, 200),
  };
}

export const memory = {
  get: async () => parseMemory(await api.call('memory.getSettings')),
  set: async (patch: { sleepAfter?: SleepAfter; sleepPinned?: boolean }) =>
    parseMemory(await api.call('memory.setSettings', patch)),
  addSite: async (site: string) => parseMemory(await api.call('memory.addSite', { site })),
  removeSite: async (site: string) => parseMemory(await api.call('memory.removeSite', { site })),
};

/** "30 minutes", "1 hour", "2 hours". */
export function duration(minutes: number): string {
  if (minutes >= 60 && minutes % 60 === 0) return minutes === 60 ? '1 hour' : `${minutes / 60} hours`;
  return `${minutes} minutes`;
}
