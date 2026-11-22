// Development stand-in for the commands veyra://settings/ uses (`npm run dev` only; lazily imported, never
// loaded inside CEF). Imitates docs/bridge/settings.md and the other features' docs closely enough to exercise
// the page, including validation errors.
import { shieldsMock } from '../../lib/shieldsMock';
import { applyTheme } from '../../lib/theme';

type Value = boolean | number | string;
interface MockPref {
  value: Value;
  default: Value;
  choices?: string[];
  editable: boolean;
}

const ENGINES = [
  { id: 'brave', name: 'Brave Search', template: 'https://search.brave.com/search?q={q}' },
  { id: 'duckduckgo', name: 'DuckDuckGo', template: 'https://duckduckgo.com/?q={q}' },
  { id: 'startpage', name: 'Startpage', template: 'https://www.startpage.com/sp/search?query={q}' },
  { id: 'ecosia', name: 'Ecosia', template: 'https://www.ecosia.org/search?q={q}' },
  { id: 'google', name: 'Google', template: 'https://www.google.com/search?q={q}' },
  { id: 'bing', name: 'Bing', template: 'https://www.bing.com/search?q={q}' },
];

const prefs: Record<string, MockPref> = {
  'appearance.theme': { value: 'system', default: 'system', choices: ['system', 'light', 'dark'], editable: true },
  'downloads.askWhere': { value: false, default: false, editable: true },
  'downloads.directory': { value: '', default: '', editable: true },
  'search.engine': { value: 'brave', default: 'brave', choices: ENGINES.map((e) => e.id), editable: true },
};

let startup = { mode: 'newtab', pages: ['https://example.com/'] };
let history = { retentionDays: 365, excludedHosts: ['bank.example'] };
// docs/bridge/memory.md (MEM-001, MEM-002): a 16 GB machine.
const memory = { sleepAfter: 'auto', autoMinutes: 30, ramGb: 16, sleepPinned: false, neverSleepSites: ['mail.example'] };
const SLEEP_AFTER = ['auto', 'off', '5', '15', '30', '60', '120'];
const ntp = {
  style: 'search',
  clock24h: true,
  greetingName: '',
  recentlyClosed: false,
  search: { rows: 2, density: 'comfortable', shortcuts: true, topSites: true, background: 'none' },
  minimal: { background: 'none' },
  clock: { rows: 1, density: 'comfortable', shortcuts: true, topSites: true, background: 'dusk', seconds: false, greeting: true },
};

const delay = () => new Promise((r) => setTimeout(r, 40));
const fail = (code: number, message: string) => Object.assign(new Error(`${message} (${code})`), { code });

function setPref(key: unknown, value: unknown): { key: string; value: Value } {
  const p = typeof key === 'string' ? prefs[key] : undefined;
  if (!p || !p.editable) throw fail(400, 'unknown setting');
  if (typeof value !== typeof p.value) throw fail(400, `${String(key)}: wrong type`);
  if (p.choices && !p.choices.includes(String(value))) throw fail(400, `${String(key)}: not one of the choices`);
  p.value = value as Value;
  if (key === 'appearance.theme') applyTheme(value);
  return { key: key as string, value: p.value };
}

export async function devMock(cmd: string, args: Record<string, unknown>): Promise<unknown> {
  await delay();
  // No events in the page dev mock: the Shields section polls while a list update runs.
  if (cmd.startsWith('shields.')) return shieldsMock(cmd, args, null);
  // Same for updates: the Updates section polls while a check or download runs.
  if (cmd.startsWith('update.')) return (await import('../../lib/updateMock')).updateMock(cmd, args);
  if (cmd.startsWith('memory.')) return memoryMock(cmd, args);
  switch (cmd) {
    case 'settings.getAll':
      return {
        items: Object.entries(prefs).map(([key, p]) => ({
          key,
          value: p.value,
          default: p.default,
          type: typeof p.value === 'boolean' ? 'bool' : typeof p.value === 'number' ? 'int' : 'string',
          editable: p.editable,
          ...(p.choices ? { choices: p.choices } : {}),
        })),
        searchEngines: ENGINES,
      };
    case 'settings.set':
      return setPref(args.key, args.value);
    case 'settings.reset': {
      const p = typeof args.key === 'string' ? prefs[args.key] : undefined;
      if (!p) throw fail(400, 'unknown setting');
      return setPref(args.key, p.default);
    }
    case 'settings.getTheme':
      return { theme: prefs['appearance.theme']!.value };
    case 'settings.clearBrowsingData':
      return { ok: true, cookiesDeleted: args.cookies ? 12 : undefined };
    case 'session.getStartup':
      return startup;
    case 'session.setStartup':
      startup = { mode: String(args.mode), pages: Array.isArray(args.pages) ? (args.pages as string[]) : startup.pages };
      return { ok: true };
    case 'history.getSettings':
      return { ...history, excludedHosts: [...history.excludedHosts].sort() };
    case 'history.setRetention':
      history = { ...history, retentionDays: Number(args.days) };
      return { ok: true };
    case 'history.addExcludedHost': {
      const host = String(args.host).toLowerCase();
      if (!/^[a-z0-9.-]+(:\d+)?$/.test(host)) throw fail(400, 'invalid host');
      if (!history.excludedHosts.includes(host)) history.excludedHosts.push(host);
      return { ok: true };
    }
    case 'history.removeExcludedHost':
      history.excludedHosts = history.excludedHosts.filter((h) => h !== args.host);
      return { ok: true };
    case 'history.clearAll':
    case 'history.deleteRange':
      console.info('[dev mock]', cmd, args);
      return { ok: true };
    case 'newtab.getConfig':
      return ntp;
    case 'newtab.setConfig':
      for (const [k, v] of Object.entries(args)) {
        const target = ntp as unknown as Record<string, unknown>;
        if (typeof v === 'object' && v !== null) Object.assign(target[k] as object, v);
        else target[k] = v;
      }
      return ntp;
    case 'about.version':
      return { veyra: '0.1.0', cef: '158.0.3+g8c29be2+chromium-158.0.8127.18', chromium: '158.0.8127.18' };
    default:
      if (cmd.startsWith('profiles.')) return (await import('../../lib/profiles-mock')).profilesMock(cmd, args);
      throw fail(404, `dev mock: unknown command ${cmd}`);
  }
}

function memoryMock(cmd: string, args: Record<string, unknown>): unknown {
  if (cmd === 'memory.setSettings') {
    if (args.sleepAfter !== undefined) {
      if (!SLEEP_AFTER.includes(String(args.sleepAfter))) throw fail(400, 'sleepAfter: one of auto, off, 5, 15, 30, 60, 120');
      memory.sleepAfter = String(args.sleepAfter);
    }
    if (typeof args.sleepPinned === 'boolean') memory.sleepPinned = args.sleepPinned;
  } else if (cmd === 'memory.addSite' || cmd === 'memory.removeSite') {
    const site = String(args.site ?? '').trim().toLowerCase().replace(/^\w+:\/\//, '').split(/[/:?#]/)[0] ?? '';
    if (!/^[a-z0-9.-]+$/.test(site)) throw fail(400, 'not a valid site (e.g. example.com)');
    const rest = memory.neverSleepSites.filter((s) => s !== site);
    memory.neverSleepSites = cmd === 'memory.addSite' ? [...rest, site] : rest;
  } else if (cmd !== 'memory.getSettings') {
    throw fail(404, 'unknown command');
  }
  return { ...memory, neverSleepSites: [...memory.neverSleepSites] };
}
