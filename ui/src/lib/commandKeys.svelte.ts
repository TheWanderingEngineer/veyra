// The current keys of the registry's commands for the sidebar's hints and tooltips (KEY-002: the user may change
// them in Settings > Keyboard shortcuts). Only lazily loaded UI imports this (menus, the rail, the reading list):
// the first read asks `commands.list` once, and again whenever a shortcuts pref changes (settings.changed), so the
// hints update live. Until the answer is in, callers show their built-in default. docs/bridge/commands.md.
import { call, onFeatureEvent } from './store.svelte';

export interface Keys {
  text: string;
  aria: string;
}

const live = $state<{ map: Map<string, Keys | null> | null }>({ map: null });
let started = false;

async function load(): Promise<void> {
  try {
    const r = (await call('commands.list')) as { commands?: unknown };
    const map = new Map<string, Keys | null>();
    for (const c of Array.isArray(r?.commands) ? r.commands.slice(0, 1000) : []) {
      const { id, keys } = (c ?? {}) as { id?: unknown; keys?: unknown };
      const k = (Array.isArray(keys) ? keys[0] : null) as { text?: unknown; aria?: unknown } | null;
      if (typeof id === 'string')
        map.set(id, k && typeof k.text === 'string' ? { text: k.text.slice(0, 40), aria: String(k.aria ?? '').slice(0, 60) } : null);
    }
    live.map = map;
  } catch {
    /* Keep the defaults. */
  }
}

/** |id|'s primary keys now (null: none), or |fallback| until they are known. Reactive. */
export function keysOf(id: string, fallback: Keys | null): Keys | null {
  if (!started) {
    started = true;
    onFeatureEvent('settings.changed', (d) => void (/^shortcuts\./.test(String(d.key)) && load()));
    void load();
  }
  const map = live.map;
  return map?.has(id) ? (map.get(id) ?? null) : fallback;
}
