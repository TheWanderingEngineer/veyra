// Development stand-in for the shields commands (docs/bridge/shields.md), shared by the sidebar mock (./mock.ts) and
// the settings page dev mock. `npm run dev` only: imported from those lazily loaded mocks, never inside CEF.

/** The active tab as the sidebar mock sees it (the settings page has none). */
export interface MockTabInfo {
  tabId: number;
  url: string;
  private: boolean;
}

const DAY = 86_400_000;
const state = {
  level: 'standard',
  stripTrackingParams: true,
  gpc: true,
  autoUpdate: true,
  fingerprinting: 'standard',
  updating: false,
  lastCheck: Date.now() - 3 * 3_600_000,
  lists: [
    { id: 'easylist', name: 'EasyList', level: 'standard', enabled: true, source: 'downloaded', updated: Date.now() - 3 * 3_600_000 },
    { id: 'easyprivacy', name: 'EasyPrivacy', level: 'standard', enabled: true, source: 'downloaded', updated: Date.now() - 3 * 3_600_000 },
    { id: 'ubo-filters', name: 'uBlock filters', level: 'standard', enabled: true, source: 'bundled', updated: Date.now() - 20 * DAY },
    { id: 'cookies', name: 'EasyList Cookie List', level: 'standard', enabled: true, source: 'bundled', updated: Date.now() - 20 * DAY },
    { id: 'annoyances', name: "Fanboy's Annoyance List", level: 'aggressive', enabled: true, source: 'bundled', updated: Date.now() - 20 * DAY },
  ].map((l) => ({ ...l, homepage: 'https://easylist.to/', license: 'GPL-3.0 / CC BY-SA 3.0', status: 'ok', error: '' })),
  allowlist: ['bank.example'],
  blocklist: ['tracker.example'],
  siteLevels: [{ host: 'news.example', level: 'aggressive' }],
};

const rules = {
  customRules: '! My rules\n||ads.example^\nexample.com##.promo\nnot a rule ##[',
  pickerRules: ['news.example##.newsletter-popup', 'news.example##div.sticky-video', 'recipes.example##aside.ad-rail'],
};
const ruleErrors = (text: string) =>
  text
    .split('\n')
    .map((t, i) => ({ line: i + 1, text: t, message: /##\[/.test(t) ? 'invalid CSS selector' : '' }))
    .filter((e) => e.message);
const rulesReply = () => ({
  customRules: rules.customRules,
  errors: ruleErrors(rules.customRules),
  pickerRules: rules.pickerRules.map((rule) => ({ rule, site: rule.slice(0, rule.indexOf('##')), selector: rule.slice(rule.indexOf('##') + 2) })),
  maxCustomBytes: 131072,
});

const HOST = /^(?=.{1,253}$)([a-z0-9-]{1,63}\.)*[a-z0-9-]{1,63}$/;
const fail = (code: number, message: string) => Object.assign(new Error(`${message} (${code})`), { code });
const settings = () => ({ ...state, lists: state.lists.map((l) => ({ ...l })), siteLevels: [...state.siteLevels] });
const siteKey = (url: string) => {
  try {
    const u = new URL(url);
    return /^https?:$/.test(u.protocol) ? u.hostname.replace(/^www\./, '') : '';
  } catch {
    return '';
  }
};

function tab(t: MockTabInfo) {
  const host = siteKey(t.url);
  const siteEnabled = !state.allowlist.includes(host);
  const siteLevel = state.siteLevels.find((s) => s.host === host)?.level ?? 'default';
  let level = siteLevel === 'default' ? state.level : siteLevel;
  if (t.private && level === 'off') level = 'standard';
  return {
    tabId: t.tabId,
    host,
    applicable: host !== '',
    // A stable fake count per site.
    blocked: siteEnabled && level !== 'off' ? [...host].reduce((n, c) => n + c.charCodeAt(0), 0) % 140 : 0,
    siteEnabled,
    siteLevel,
    level: siteEnabled ? level : 'off',
    globalLevel: state.level,
    private: t.private,
    fingerprint: state.fingerprinting === 'off' || !host ? 0 : 1,
    fingerprintOn: state.fingerprinting !== 'off' && siteEnabled && host !== '',
  };
}

function cleanHosts(v: unknown): { ok: string[]; rejected: string[] } {
  const ok: string[] = [];
  const rejected: string[] = [];
  for (const h of Array.isArray(v) ? v : []) {
    const s = String(h).trim().toLowerCase().replace(/^www\./, '');
    if (HOST.test(s) && s.includes('.')) {
      if (!ok.includes(s)) ok.push(s);
    } else rejected.push(String(h));
  }
  return { ok: ok.sort(), rejected };
}

/** Answers one shields command or throws an error with a `code`. `onChange` is called after every settings change. */
export function shieldsMock(cmd: string, args: Record<string, unknown>, active: MockTabInfo | null, onChange?: () => void): unknown {
  const changed = (reply: unknown = settings()) => {
    onChange?.();
    return reply;
  };
  switch (cmd) {
    case 'shields.get':
      if (!active) throw fail(404, 'no tab');
      return tab(active);
    case 'shields.getSettings':
      return settings();
    case 'shields.setSettings':
      for (const k of ['level', 'stripTrackingParams', 'gpc', 'autoUpdate', 'fingerprinting'] as const) {
        if (args[k] !== undefined) (state as Record<string, unknown>)[k] = args[k];
      }
      return changed();
    case 'shields.setList': {
      const l = state.lists.find((x) => x.id === args.id);
      if (!l) throw fail(404, 'unknown list');
      l.enabled = args.enabled === true;
      return changed();
    }
    case 'shields.updateLists':
      state.updating = true;
      state.lists.forEach((l) => (l.status = 'updating'));
      setTimeout(() => {
        state.updating = false;
        state.lastCheck = Date.now();
        for (const l of state.lists) {
          l.status = l.id === 'annoyances' ? 'error' : 'ok';
          l.error = l.id === 'annoyances' ? 'HTTP 503' : '';
          if (l.status === 'ok') Object.assign(l, { source: 'downloaded', updated: Date.now() });
        }
        onChange?.();
      }, 2000);
      return changed({ ok: true });
    case 'shields.setSiteList': {
      const { ok, rejected } = cleanHosts(args.hosts);
      if (args.list === 'allow') state.allowlist = ok;
      else if (args.list === 'block') state.blocklist = ok;
      else throw fail(400, 'list must be "allow" or "block"');
      return changed({ ...settings(), rejected });
    }
    case 'shields.setSite': {
      const host = typeof args.host === 'string' ? args.host : active ? siteKey(active.url) : '';
      if (!host) throw fail(409, 'not a web page');
      if (args.enabled === false && !state.allowlist.includes(host)) state.allowlist = [...state.allowlist, host].sort();
      if (args.enabled === true) state.allowlist = state.allowlist.filter((h) => h !== host);
      if (typeof args.level === 'string') {
        state.siteLevels = state.siteLevels.filter((s) => s.host !== host);
        if (args.level !== 'default') state.siteLevels.push({ host, level: args.level });
      }
      return changed(typeof args.host === 'string' || !active ? settings() : tab(active));
    }
    case 'shields.export':
      return {
        text: JSON.stringify({ format: 'veyra-shields', version: 1, allowlist: state.allowlist, blocklist: state.blocklist, siteLevels: state.siteLevels }),
      };
    case 'shields.import': {
      let data: Record<string, unknown>;
      try {
        data = JSON.parse(String(args.text)) as Record<string, unknown>;
      } catch {
        throw fail(400, 'not a Shields export');
      }
      if (data?.format !== 'veyra-shields') throw fail(400, 'not a Shields export');
      const allow = cleanHosts(data.allowlist).ok.filter((h) => !state.allowlist.includes(h));
      const block = cleanHosts(data.blocklist).ok.filter((h) => !state.blocklist.includes(h));
      state.allowlist = [...state.allowlist, ...allow].sort();
      state.blocklist = [...state.blocklist, ...block].sort();
      return changed({ ...settings(), imported: { allow: allow.length, block: block.length, sites: 0 } });
    }
    case 'shields.getRules':
      return rulesReply();
    case 'shields.validateRules':
      return { errors: ruleErrors(String(args.text ?? '')) };
    case 'shields.setCustomRules':
      rules.customRules = String(args.text ?? '');
      return rulesReply();
    case 'shields.removePickerRule':
      if (!rules.pickerRules.includes(String(args.rule))) throw fail(404, 'no such rule');
      rules.pickerRules = rules.pickerRules.filter((r) => r !== args.rule);
      return rulesReply();
    case 'shields.startPicker':
      if (!active) throw fail(404, 'no tab');
      return { ok: true };
    default:
      throw fail(404, `unknown command ${cmd}`);
  }
}

export const shieldsSettings = settings;
