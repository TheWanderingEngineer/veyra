// Data layer of Settings > Keyboard shortcuts (KEY-002; lazily loaded with ShortcutsSection.svelte). Contract:
// docs/bridge/commands.md. Every reply is untrusted input and is validated here.
import { api } from './api';

export interface Key {
  /** Key string ("Ctrl+Shift+T"): what shortcuts.set takes. */
  spec: string;
  /** Display text in the platform's style ("Ctrl+Shift+T", "⇧⌘T"). */
  text: string;
  /** aria-keyshortcuts form. */
  aria: string;
}

export interface ShortcutCommand {
  id: string;
  title: string;
  category: string;
  keywords: string;
  keys: Key[];
  defaults: Key[];
  custom: boolean;
  /** Listed in the command palette (false: "Go to tab 3", "Exit full screen"). */
  palette: boolean;
}

export interface ShortcutList {
  platform: 'win' | 'mac';
  commands: ShortcutCommand[];
}

export type Problem = '' | 'unsupported' | 'needsModifier' | 'reserved';

/** A recorded or checked key combination. */
export interface Check extends Key {
  problem: Problem;
  /** Why a reserved key is reserved ("the system switches apps with it"). */
  reason: string;
  /** Another command that has it now. */
  conflict: { id: string; title: string } | null;
}

type Obj = Record<string, unknown>;
const isObj = (v: unknown): v is Obj => typeof v === 'object' && v !== null && !Array.isArray(v);
const str = (v: unknown, max = 200): string => (typeof v === 'string' ? v.slice(0, max) : '');
const arr = (v: unknown): unknown[] => (Array.isArray(v) ? v.slice(0, 1000) : []);

const parseKey = (v: unknown): Key | null =>
  isObj(v) && str(v.spec) && str(v.text) ? { spec: str(v.spec, 40), text: str(v.text, 40), aria: str(v.aria, 60) } : null;
const keys = (v: unknown): Key[] => arr(v).map(parseKey).filter((k): k is Key => !!k).slice(0, 8);

export function parseList(r: unknown): ShortcutList {
  if (!isObj(r)) throw new Error('malformed shortcuts.list reply');
  const commands: ShortcutCommand[] = [];
  for (const c of arr(r.commands)) {
    if (!isObj(c) || !str(c.id) || !str(c.title)) continue;
    commands.push({
      id: str(c.id, 64),
      title: str(c.title),
      category: str(c.category, 60) || 'Other',
      keywords: str(c.keywords, 400),
      keys: keys(c.keys),
      defaults: keys(c.defaults),
      custom: c.custom === true,
      palette: c.palette !== false,
    });
  }
  return { platform: r.platform === 'mac' ? 'mac' : 'win', commands };
}

const PROBLEMS: readonly Problem[] = ['', 'unsupported', 'needsModifier', 'reserved'];

/** A record / check reply, or null for a cancelled recording. */
export function parseCheck(r: unknown): Check | null {
  if (!isObj(r) || r.cancelled === true) return null;
  const problem = PROBLEMS.includes(r.problem as Problem) ? (r.problem as Problem) : 'unsupported';
  const c = isObj(r.conflict) && str(r.conflict.id) ? { id: str(r.conflict.id, 64), title: str(r.conflict.title) } : null;
  return { spec: str(r.spec, 40), text: str(r.text, 40), aria: str(r.aria, 60), problem, reason: str(r.reason), conflict: c };
}

export const shortcutsApi = {
  list: async () => parseList(await api.call('shortcuts.list')),
  /** Waits for the next key combination pressed in this page (the browser holds the keys meanwhile). */
  record: async (id: string) => parseCheck(await api.call('shortcuts.record', { id })),
  cancel: () => api.call('shortcuts.cancel'),
  check: async (id: string, key: string) => parseCheck(await api.call('shortcuts.check', { id, key })),
  set: (id: string, keys: string[], resolve?: 'replace' | 'swap') =>
    api.call('shortcuts.set', resolve ? { id, keys, resolve } : { id, keys }),
  reset: (id: string) => api.call('shortcuts.reset', { id }),
  resetAll: () => api.call('shortcuts.resetAll'),
};

/** What a refused key combination means, in plain words. */
export function problemText(c: Check, mac: boolean): string {
  switch (c.problem) {
    case 'unsupported':
      return 'That key can’t be part of a shortcut. Try a letter, a number or an F key.';
    case 'needsModifier':
      return mac
        ? 'Add ⌘ or ⌃: a key on its own (or with ⌥ or ⇧) would type into text fields.'
        : 'Add Ctrl or Alt: a key on its own (or with Shift) would type into text fields.';
    case 'reserved':
      return `${c.text} is reserved: ${c.reason || 'the system uses it'}.`;
    default:
      return '';
  }
}

/** Groups |commands| by category (registry order), filtered by |q| (title, keywords, category, keys). */
export function groupShortcuts(commands: ShortcutCommand[], q: string): { category: string; rows: ShortcutCommand[] }[] {
  const words = q.toLowerCase().split(/\s+/).filter(Boolean);
  const groups = new Map<string, ShortcutCommand[]>();
  for (const c of commands) {
    const hay = `${c.title} ${c.keywords} ${c.category} ${c.keys.map((k) => `${k.text} ${k.spec}`).join(' ')}`.toLowerCase();
    if (words.length && !words.every((w) => hay.includes(w))) continue;
    const g = groups.get(c.category) ?? [];
    g.push(c);
    groups.set(c.category, g);
  }
  return [...groups].map(([category, rows]) => ({ category, rows }));
}
