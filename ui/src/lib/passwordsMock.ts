// Development stand-in for the passwords.* commands (docs/bridge/passwords.md), shared by the sidebar mock (mock.ts)
// and the settings page's dev mock (pages/settings/devMock.ts). `npm run dev` only; never loaded inside CEF. A few
// saved logins (weak, reused, a same-site one), re-authentication that fails on every third try (401) so the calm
// message can be seen, and an Undo window for deletes.

type Obj = Record<string, unknown>;

interface MockEntry {
  id: string;
  origin: string;
  username: string;
  password: string;
  notes: string;
  history: { password: string; replacedMs: number }[];
  createdMs: number;
  modifiedMs: number;
  usedMs: number;
  timesUsed: number;
}

const DAY = 86_400_000;
const now = Date.now();
let nextId = 1;
const newId = () => (nextId++).toString(16).padStart(32, 'a');

const entries: MockEntry[] = [
  ['https://github.com', 'octo-dev', 'correct-horse-battery-staple-91', 'Recovery codes are in the safe.'],
  ['https://github.com', 'work@example.com', 'Sunshine2024!', ''],
  ['https://www.example.com', 'alice', 'Sunshine2024!', ''],
  ['https://login.example.com', 'alice@example.com', 'q9#Lk2!vRt7$wPz', ''],
  ['https://news.ycombinator.com', 'pg_fan', '123456', ''],
  ['http://localhost:8080', 'admin', 'admin', 'Local test server'],
].map(([origin, username, password, notes], i) => ({
  id: newId(),
  origin: origin!,
  username: username!,
  password: password!,
  notes: notes!,
  history: i === 0 ? [{ password: 'old-github-password', replacedMs: now - 40 * DAY }] : [],
  createdMs: now - (200 - i * 20) * DAY,
  modifiedMs: now - (30 - i) * DAY,
  usedMs: i === 5 ? 0 : now - i * DAY,
  timesUsed: i === 5 ? 0 : 12 - i,
}));
const deleted = new Map<string, { entry: MockEntry; at: number }>();
let never = ['https://bank.example', 'https://forum.example.org'];
const settings = { offerToSave: true, generatorLength: 20, generatorSymbols: true };
let reauthTries = 0;
let reauthUntil = 0;
let imports = 0;

const fail = (code: number, message: string) => Object.assign(new Error(`${message} (${code})`), { code });
const hostOf = (origin: string) => origin.replace(/^https?:\/\//, '');
const site = (host: string) => host.split(':')[0]!.split('.').slice(-2).join('.');
const weak = (p: string) => p.length < 10 || /^(123456|password|admin|qwerty)/i.test(p);
const reused = (e: MockEntry) => entries.some((o) => o !== e && o.password === e.password);

function entryOf(e: MockEntry): Obj {
  return {
    id: e.id,
    origin: e.origin,
    host: hostOf(e.origin),
    username: e.username,
    createdMs: e.createdMs,
    modifiedMs: e.modifiedMs,
    usedMs: e.usedMs,
    timesUsed: e.timesUsed,
    hasNotes: e.notes.length > 0,
    weak: weak(e.password),
    reused: reused(e),
  };
}

function status(): Obj {
  return {
    state: 'ok',
    count: entries.length,
    neverCount: never.length,
    ...settings,
    reauth: 'windows',
    reauthUntilMs: reauthUntil > Date.now() ? reauthUntil : 0,
  };
}

/** The OS prompt: confirmed for 60 s; every third prompt is "cancelled". */
function reauth(): void {
  if (reauthUntil > Date.now()) return;
  if (++reauthTries % 3 === 0) throw fail(401, 're-authentication failed');
  reauthUntil = Date.now() + 60_000;
}

function find(id: unknown): MockEntry {
  const e = entries.find((x) => x.id === id);
  if (!e) throw fail(404, 'unknown entry');
  return e;
}

function generate(length = settings.generatorLength, symbols = settings.generatorSymbols): string {
  const chars = 'abcdefghijkmnopqrstuvwxyzABCDEFGHJKLMNPQRSTUVWXYZ23456789' + (symbols ? '!#$%&*+-=?@^_~' : '');
  const bytes = crypto.getRandomValues(new Uint32Array(length));
  return Array.from(bytes, (b) => chars[b % chars.length]).join('');
}

const sorted = () =>
  [...entries].sort((a, b) => hostOf(a.origin).localeCompare(hostOf(b.origin)) || a.username.localeCompare(b.username));

export interface MockTabInfo {
  tabId: number;
  url: string;
  private: boolean;
}

/** Answers one passwords.* command; |onChange| runs after the vault changed (the sidebar mock emits the event). */
export function passwordsMock(cmd: string, args: Obj, tab: MockTabInfo | null = null, onChange?: () => void): unknown {
  const changed = <T>(v: T): T => {
    onChange?.();
    return v;
  };
  switch (cmd) {
    case 'passwords.status':
      return status();
    case 'passwords.setSettings': {
      if (typeof args.offerToSave === 'boolean') settings.offerToSave = args.offerToSave;
      if (typeof args.generatorSymbols === 'boolean') settings.generatorSymbols = args.generatorSymbols;
      if (args.generatorLength !== undefined) {
        const n = args.generatorLength;
        if (typeof n !== 'number' || !Number.isInteger(n) || n < 8 || n > 64) throw fail(400, 'generatorLength: 8..64');
        settings.generatorLength = n;
      }
      return status();
    }
    case 'passwords.list':
      return { entries: sorted().map(entryOf) };
    case 'passwords.reveal': {
      const e = find(args.id);
      reauth();
      return { id: e.id, password: e.password, notes: e.notes, history: e.history };
    }
    case 'passwords.copy': {
      const e = find(args.id);
      if (args.field === 'password') reauth();
      console.info('[dev mock] clipboard:', args.field === 'password' ? '(password)' : e.username);
      return { ok: true, clearMs: 30_000 };
    }
    case 'passwords.add': {
      const url = String(args.url ?? '');
      const m = /^(https?:\/\/[^/?#]+)/i.exec(url);
      if (!m) throw fail(400, 'url: not a web address (http or https)');
      const password = String(args.password ?? '');
      if (!password || password.length > 1024) throw fail(400, 'password: 1 to 1024 characters');
      const origin = m[1]!.toLowerCase();
      const username = String(args.username ?? '');
      if (entries.some((e) => e.origin === origin && e.username === username)) {
        throw fail(409, 'a login for this origin and username exists');
      }
      const e: MockEntry = {
        id: newId(), origin, username, password, notes: String(args.notes ?? ''), history: [],
        createdMs: Date.now(), modifiedMs: Date.now(), usedMs: 0, timesUsed: 0,
      };
      entries.push(e);
      return changed(entryOf(e));
    }
    case 'passwords.update': {
      let e = find(args.id);
      if (typeof args.password === 'string' || typeof args.notes === 'string') reauth();
      if (typeof args.username === 'string' && args.username !== e.username) {
        if (entries.some((o) => o.origin === e.origin && o.username === args.username)) {
          throw fail(409, 'that username exists for the origin');
        }
        const replacement = { ...e, id: newId(), username: args.username };
        entries.splice(entries.indexOf(e), 1, replacement);
        e = replacement;
      }
      if (typeof args.password === 'string' && args.password !== e.password) {
        e.history = [{ password: e.password, replacedMs: Date.now() }, ...e.history];
        e.password = args.password;
      }
      if (typeof args.notes === 'string') e.notes = args.notes;
      e.modifiedMs = Date.now();
      return changed(entryOf(e));
    }
    case 'passwords.delete': {
      const e = find(args.id);
      entries.splice(entries.indexOf(e), 1);
      deleted.set(e.id, { entry: e, at: Date.now() });
      return changed({ ok: true });
    }
    case 'passwords.undoDelete': {
      const d = deleted.get(String(args.id));
      if (!d || Date.now() - d.at > 60_000) throw fail(410, 'too late');
      deleted.delete(d.entry.id);
      entries.push(d.entry);
      return changed(entryOf(d.entry));
    }
    case 'passwords.listNever':
      return { origins: [...never] };
    case 'passwords.removeNever':
      never = never.filter((o) => o !== args.origin);
      return changed({ origins: [...never] });
    case 'passwords.import':
      // No file dialog in a normal browser: alternate between a cancelled dialog and a Chrome file.
      if (imports++ % 2) return { cancelled: true };
      return changed({ added: 3, updated: 1, skipped: 2, failed: 0, format: 'chrome' });
    case 'passwords.export':
      reauth();
      return { ok: true, count: entries.length };
    case 'passwords.clearAll': {
      const n = entries.length;
      entries.splice(0);
      return changed({ deleted: n });
    }
    case 'passwords.generate': {
      const length = typeof args.length === 'number' ? args.length : undefined;
      if (length !== undefined && (!Number.isInteger(length) || length < 8 || length > 64)) throw fail(400, 'length: 8..64');
      return { password: generate(length, typeof args.symbols === 'boolean' ? args.symbols : undefined) };
    }
    case 'passwords.copyGenerated':
      if (typeof args.password !== 'string' || !/^[\x21-\x7e]{8,128}$/.test(args.password)) throw fail(400, 'password');
      return { ok: true, clearMs: 30_000 };
    case 'passwords.forTab': {
      if (!tab || args.tabId !== tab.tabId) throw fail(404, 'unknown tab');
      const m = /^(https?:\/\/[^/?#]+)/i.exec(tab.url);
      const origin = m ? m[1]!.toLowerCase() : '';
      const host = hostOf(origin);
      const accounts = origin
        ? [
            ...entries.filter((e) => e.origin === origin).map((e) => ({ id: e.id, username: e.username, host, exact: true })),
            ...entries
              .filter((e) => e.origin !== origin && site(hostOf(e.origin)) === site(host))
              .map((e) => ({ id: e.id, username: e.username, host: hostOf(e.origin), exact: false })),
          ]
        : [];
      // The dev mock pretends a sign-in field has focus on pages with saved logins, a new-password field elsewhere.
      return { tabId: tab.tabId, applicable: !!origin, origin, field: accounts.length ? 'login' : 'new', accounts, private: tab.private };
    }
    case 'passwords.fill':
      find(args.id);
      console.info('[dev mock] fill', args);
      return { ok: true };
    case 'passwords.fillGenerated':
      console.info('[dev mock] fillGenerated');
      return { ok: true };
    default:
      throw fail(404, `dev mock: unknown command ${cmd}`);
  }
}
