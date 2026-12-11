// Data layer of the Quick Wheel section of veyra://settings/ (UI-060, lazily loaded with QuickWheelSection.svelte).
// Contract: docs/bridge/wheel.md. Every reply and event is untrusted input and is validated here.
import { api } from './api';

export type WheelContext = 'page' | 'link' | 'image' | 'selection' | 'video' | 'veyra';
export const WHEEL_CONTEXTS: readonly (readonly [WheelContext, string])[] = [
  ['page', 'Page'],
  ['link', 'Link'],
  ['image', 'Image'],
  ['selection', 'Text'],
  ['video', 'Video'],
  ['veyra', 'Veyra pages'],
];
export const MIN_WEDGES = 2;
export const MAX_WEDGES = 8;

export interface WheelAction {
  id: string;
  label: string;
  icon: string;
  on: boolean;
}

export interface WheelSettings {
  enabled: boolean;
  holdMs: number;
  activation: 'release' | 'click';
  labels: boolean;
  size: 'comfortable' | 'compact';
  sync: boolean;
  /** Mac trackpad: two fingers resting (no press) for the hold time open the wheel. */
  fingers: boolean;
  holdChoices: number[];
  contexts: Record<WheelContext, { actions: WheelAction[]; defaults: string[] }>;
}

type Obj = Record<string, unknown>;
const isObj = (v: unknown): v is Obj => typeof v === 'object' && v !== null && !Array.isArray(v);
const str = (v: unknown, max: number): string => (typeof v === 'string' ? v.slice(0, max) : '');
const ID = /^[a-zA-Z]{1,32}$/;

export function parseWheel(v: unknown): WheelSettings {
  if (!isObj(v)) throw new Error('bad reply');
  const holdChoices = Array.isArray(v.holdChoices)
    ? v.holdChoices.filter((n): n is number => typeof n === 'number' && Number.isInteger(n) && n > 0 && n <= 10000).slice(0, 12)
    : [];
  const contexts = {} as WheelSettings['contexts'];
  const raw = isObj(v.contexts) ? v.contexts : {};
  for (const [ctx] of WHEEL_CONTEXTS) {
    const c = isObj(raw[ctx]) ? (raw[ctx] as Obj) : {};
    const seen = new Set<string>();
    const actions: WheelAction[] = [];
    for (const a of Array.isArray(c.actions) ? c.actions.slice(0, 64) : []) {
      if (!isObj(a)) continue;
      const id = str(a.id, 32);
      if (!ID.test(id) || seen.has(id)) continue;
      seen.add(id);
      actions.push({ id, label: str(a.label, 40) || id, icon: str(a.icon, 24), on: a.on === true });
    }
    const defaults = Array.isArray(c.defaults) ? c.defaults.map((d) => str(d, 32)).filter((d) => ID.test(d)).slice(0, 8) : [];
    contexts[ctx] = { actions, defaults };
  }
  return {
    enabled: v.enabled !== false,
    holdMs: typeof v.holdMs === 'number' && Number.isFinite(v.holdMs) ? v.holdMs : 250,
    activation: v.activation === 'click' ? 'click' : 'release',
    labels: v.labels !== false,
    size: v.size === 'compact' ? 'compact' : 'comfortable',
    sync: v.sync !== false,
    fingers: v.fingers !== false,
    holdChoices: holdChoices.length ? holdChoices : [250, 500, 700, 1000, 1500, 2000],
    contexts,
  };
}

/** "250 ms", "1 s", "1.5 s". */
export function holdLabel(ms: number): string {
  return ms < 1000 ? `${ms} ms` : `${String(Math.round(ms / 100) / 10).replace(/\.0$/, '')} s`;
}

/** |list| with the item at |from| moved to |to| (indices clamped). */
export function moveItem<T>(list: readonly T[], from: number, to: number): T[] {
  const out = list.slice();
  if (from < 0 || from >= out.length) return out;
  const [item] = out.splice(from, 1);
  out.splice(Math.max(0, Math.min(out.length, to)), 0, item!);
  return out;
}

export const enabledCount = (actions: readonly WheelAction[]): number => actions.filter((a) => a.on).length;

export const wheelApi = {
  get: async () => parseWheel(await api.call('wheel.get')),
  set: async (patch: Partial<Pick<WheelSettings, 'enabled' | 'holdMs' | 'activation' | 'labels' | 'size' | 'sync' | 'fingers'>>) =>
    parseWheel(await api.call('wheel.set', patch)),
  setActions: async (context: WheelContext, actions: readonly WheelAction[]) =>
    parseWheel(await api.call('wheel.setActions', { context, actions: actions.map((a) => ({ id: a.id, on: a.on })) })),
  reset: async (context: WheelContext) => parseWheel(await api.call('wheel.reset', { context })),
};
