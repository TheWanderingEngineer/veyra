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

// search.* (docs/bridge/search.md), roughly: built-in engines, custom engines, keywords, suggestion switches.
const b = (id: string, name: string, keyword: string, url: string, suggestUrl = '', siteSearch = false) => ({
  id, name, keyword, url, suggestUrl, builtin: true, siteSearch,
});
const searchState = {
  defaultId: 'brave',
  suggest: { enabled: true, private: false },
  engines: [
    b('brave', 'Brave Search', 'b', 'https://search.brave.com/search?q={q}', 'https://search.brave.com/api/suggest?q={q}'),
    b('duckduckgo', 'DuckDuckGo', 'd', 'https://duckduckgo.com/?q={q}', 'https://duckduckgo.com/ac/?q={q}&type=list'),
    b('google', 'Google', 'g', 'https://www.google.com/search?q={q}', 'https://www.google.com/complete/search?client=firefox&q={q}'),
    b('youtube', 'YouTube', 'yt', 'https://www.youtube.com/results?search_query={q}', '', true),
    b('wikipedia', 'Wikipedia', 'w', 'https://en.wikipedia.org/wiki/Special:Search?search={q}', '', true),
    { id: 'custom-1', name: 'MDN', keyword: 'mdn', url: 'https://developer.mozilla.org/search?q=%s', suggestUrl: '', builtin: false, siteSearch: false },
  ],
};
function searchMock(cmd: string, args: Record<string, unknown>): unknown {
  const s = searchState;
  const reply = () => ({ ...s, maxCustom: 50, engines: s.engines.map((e) => ({ ...e, isDefault: e.id === s.defaultId })) });
  const find = (id: unknown) => s.engines.find((e) => e.id === id);
  const keywordOk = (k: unknown, id: unknown) => {
    if (typeof k !== 'string' || (k && !/^[a-z0-9._-]{1,32}$/.test(k))) throw fail(400, 'keyword: invalid');
    if (k && s.engines.some((e) => e.keyword === k && e.id !== id)) throw fail(400, 'keyword: already used by another search engine');
  };
  switch (cmd) {
    case 'search.getEngines':
      return reply();
    case 'search.setDefault':
      if (!find(args.id)) throw fail(400, 'id: unknown engine');
      s.defaultId = String(args.id);
      return reply();
    case 'search.setKeyword': {
      const e = find(args.id);
      if (!e) throw fail(400, 'id: unknown engine');
      keywordOk(args.keyword, args.id);
      e.keyword = String(args.keyword);
      return reply();
    }
    case 'search.setSuggest':
      if (typeof args.enabled === 'boolean') s.suggest.enabled = args.enabled;
      if (typeof args.private === 'boolean') s.suggest.private = args.private;
      return reply();
    case 'search.addEngine':
    case 'search.updateEngine': {
      keywordOk(args.keyword ?? '', args.id);
      if (!String(args.url).includes('%s')) throw fail(400, 'url: an http(s) address with %s where the search terms go');
      const fields = { name: String(args.name), keyword: String(args.keyword ?? ''), url: String(args.url), suggestUrl: String(args.suggestUrl ?? '') };
      const e = cmd === 'search.updateEngine' ? find(args.id) : undefined;
      if (e) Object.assign(e, fields);
      else s.engines.push({ id: `custom-${s.engines.length}`, builtin: false, siteSearch: false, ...fields });
      return { engine: fields };
    }
    case 'search.removeEngine':
      s.engines = s.engines.filter((e) => e.builtin || e.id !== args.id);
      if (!find(s.defaultId)) s.defaultId = 'brave';
      return reply();
    default:
      throw fail(404, `dev mock: unknown command ${cmd}`);
  }
}

const prefs: Record<string, MockPref> = {
  'appearance.theme': { value: 'system', default: 'system', choices: ['system', 'light', 'dark'], editable: true },
  'appearance.finish': { value: 'matte', default: 'matte', choices: ['matte', 'glossy', 'frosted', 'satin', 'paper', 'aurora'], editable: true },
  // THM-013: each finish's adjustments (defaults of app/features/settings/core/settings_schema.cc).
  ...Object.fromEntries(
    Object.entries({
      matte: { grain: 30, tint: 15, edges: 50, corners: 50 },
      glossy: { sheen: 70, depth: 60, glass: 50, blur: 50, corners: 60 },
      frosted: { frost: 60, clarity: 50, tint: 50, grain: 40, corners: 60 },
      satin: { luster: 55, depth: 45, pearl: 35, corners: 70 },
      paper: { grain: 55, warmth: 60, lift: 40, corners: 30 },
      aurora: { glow: 60, hue: 50, glass: 55, corners: 60 },
    }).flatMap(([f, params]) =>
      Object.entries(params).map(([p, v]) => [`appearance.${f}.${p}`, { value: v, default: v, editable: true }]),
    ),
  ),
  'appearance.groupTitleSize': { value: 'default', default: 'default', choices: ['small', 'default', 'large', 'larger'], editable: true },
  'appearance.groupTitleWeight': { value: 'semibold', default: 'semibold', choices: ['regular', 'semibold', 'bold'], editable: true },
  'appearance.stickyNewTab': { value: true, default: true, editable: true },
  'tabs.linkClick': { value: 'new-tab', default: 'new-tab', choices: ['new-tab', 'same-tab', 'other-sites'], editable: true },
  'tabs.linkPreview': { value: 'shift', default: 'shift', choices: ['shift', 'alt', 'longpress', 'off'], editable: true },
  'tabs.afterClose': { value: 'recent', default: 'recent', choices: ['recent', 'next'], editable: true },
  'appearance.autoHideSidebar': { value: false, default: false, editable: true },
  'appearance.autoHideReveal': { value: 'quick', default: 'quick', choices: ['instant', 'quick', 'normal', 'relaxed'], editable: true },
  'appearance.autoHideEdge': { value: 4, default: 4, editable: true },
  'appearance.autoHideLinger': { value: '300', default: '300', choices: ['150', '300', '600', '1000'], editable: true },
  'tabs.hoverCards': { value: true, default: true, editable: true },
  'tabs.hoverThumbnails': { value: true, default: true, editable: true },
  'tabs.duplicateNotice': { value: true, default: true, editable: true },
  'downloads.askWhere': { value: false, default: false, editable: true },
  'downloads.warnRisky': { value: true, default: true, editable: true },
  'security.httpsOnly': { value: false, default: false, editable: true },
  'bookmarks.showBar': { value: false, default: false, editable: true },
  'downloads.directory': { value: '', default: '', editable: true },
};

let startup = { mode: 'restore', pages: ['https://example.com/'] };
let history = { retentionDays: 365, excludedHosts: ['bank.example'] };
// docs/bridge/memory.md (MEM-001, MEM-002): a 16 GB machine.
const memory = { sleepAfter: 'auto', autoMinutes: 30, ramGb: 16, sleepPinned: false, neverSleepSites: ['mail.example'] };
const SLEEP_AFTER = ['auto', 'off', '5', '15', '30', '60', '120'];
const ntp = {
  style: 'search',
  clock24h: true,
  greetingName: '',
  recentlyClosed: false,
  syncBackground: true,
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
  if (typeof value === 'number' && String(key).startsWith('appearance.') && (value < 0 || value > 100 || !Number.isInteger(value))) {
    throw fail(400, `${String(key)}: out of range`);
  }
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
  if (cmd.startsWith('search.')) return searchMock(cmd, args);
  if (cmd.startsWith('memory.')) return memoryMock(cmd, args);
  if (cmd.startsWith('wheel.')) return (await import('./wheelMock')).wheelMock(cmd, args);
  // docs/bridge/passwords.md; forTab / fill / fillGenerated are sidebar-only (403 here, like the browser).
  if (cmd.startsWith('passwords.')) {
    if (cmd === 'passwords.forTab' || cmd === 'passwords.fill' || cmd === 'passwords.fillGenerated') throw fail(403, 'sidebar only');
    return (await import('../../lib/passwordsMock')).passwordsMock(cmd, args);
  }
  switch (cmd) {
    // docs/bridge/defaultbrowser.md: an installed copy that is not the default yet.
    case 'defaultbrowser.getState':
      return { supported: true, installed: true, registered: true, state: 'other', isDefault: false };
    case 'defaultbrowser.openSettings':
      return { ok: true };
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
      };
    case 'settings.set':
      return setPref(args.key, args.value);
    case 'settings.reset': {
      const p = typeof args.key === 'string' ? prefs[args.key] : undefined;
      if (!p) throw fail(400, 'unknown setting');
      return setPref(args.key, p.default);
    }
    case 'settings.getTheme':
    {
      const finish = prefs['appearance.finish']!.value;
      const prefix = `appearance.${finish}.`;
      const params = Object.fromEntries(
        Object.entries(prefs).filter(([k]) => k.startsWith(prefix)).map(([k, p]) => [k.slice(prefix.length), p.value]),
      );
      return {
        theme: prefs['appearance.theme']!.value,
        finish,
        params,
        groupTitleSize: prefs['appearance.groupTitleSize']!.value,
        groupTitleWeight: prefs['appearance.groupTitleWeight']!.value,
        stickyNewTab: prefs['appearance.stickyNewTab']!.value,
      };
    }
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
