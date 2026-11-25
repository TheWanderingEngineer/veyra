// The stored values of a finish's adjustments (THM-013), from the settings page's prefs (the integer prefs
// appearance.<finish>.<param>). Its own small module: prefs.svelte.ts (eager) needs it, the labels in finishes.ts
// belong to the lazily loaded Appearance section.
import type { FinishName, FinishParams } from '../../lib/theme';
import type { Pref } from './api';

export const paramPrefix = (finish: FinishName) => `appearance.${finish}.`;

/** {param: value} of |finish| from |prefs|. */
export function paramValues(prefs: Map<string, Pref>, finish: FinishName): FinishParams {
  const prefix = paramPrefix(finish);
  const out: FinishParams = {};
  for (const p of prefs.values()) {
    if (p.key.startsWith(prefix) && typeof p.value === 'number') out[p.key.slice(prefix.length)] = p.value;
  }
  return out;
}
