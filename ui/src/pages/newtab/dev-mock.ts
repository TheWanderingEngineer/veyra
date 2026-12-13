// Dev mock for `npm run dev` (http://localhost:5173/newtab.html): an in-memory stand-in for every command the
// new tab page calls. Loaded lazily and only when window.cefQuery is missing, so it never ships in the page
// budget. Query switches: ?mock=crashed (crash restore card), ?mock=fail (history/session commands answer
// 404, as before those features exist), ?mock=empty (no shortcuts, no history, no session). Live backgrounds: a
// small catalog without files (no posters, nothing plays); a download runs a fake progress (newtab.live events,
// sent the way NewTab.svelte relays them), and ?mock=live-fail makes it fail.
import { PageBridgeError } from '../../lib/page-bridge';

type Args = Record<string, unknown>;
const mode = new URLSearchParams(location.search).get('mock') ?? '';

const config: Args = {
  style: 'search',
  clock24h: true,
  greetingName: '',
  recentlyClosed: true,
  syncBackground: true,
  search: { rows: 2, density: 'comfortable', shortcuts: true, topSites: true, background: 'none' },
  minimal: { background: 'none' },
  clock: {
    rows: 1,
    density: 'comfortable',
    shortcuts: true,
    topSites: true,
    background: 'dusk',
    seconds: false,
    greeting: true,
    weight: 'light',
    size: 'large',
  },
  layout: { align: 'top', searchBox: 'solid' },
  backdrop: { dim: 0, blur: 0, brightness: 100, motion: 'normal', text: 'auto', imageTone: 'dark' },
  tiles: { shape: 'rounded', labels: true },
  widgets: { focus: false, quote: false },
  focus: { text: '', done: false, day: 0 },
};

// newtab.setWallpaper chunks being received, and the stored image (base64, no data: prefix).
let upload = { token: '', parts: [] as string[] };
let wallpaper: string | null = null;

let nextId = 1;
const shortcuts: { id: number; title: string; url: string }[] =
  mode === 'empty'
    ? []
    : [
        { id: nextId++, title: 'GitHub', url: 'https://github.com/' },
        { id: nextId++, title: 'MDN', url: 'https://developer.mozilla.org/' },
        { id: nextId++, title: 'Dev server', url: 'http://localhost:5173/' },
      ];

const topSites = [
  ['https://news.ycombinator.com/', 'Hacker News', 120],
  ['https://github.com/', 'GitHub', 98],
  ['https://www.wikipedia.org/', 'Wikipedia', 64],
  ['https://docs.rs/', 'Docs.rs', 41],
  ['https://stackoverflow.com/', 'Stack Overflow', 37],
  ['https://www.youtube.com/', 'YouTube', 33],
  ['https://mail.proton.me/', 'Proton Mail', 30],
  ['https://calendar.example.com/', '', 22],
  ['https://svelte.dev/docs', 'Svelte docs', 18],
  ['https://bitbucket.example.org/', 'Bitbucket', 11],
].map(([url, title, visitCount]) => ({ url, title, visitCount }));

const now = Date.now();
const closed = [
  { id: 41, kind: 'tab', url: 'https://svelte.dev/docs/svelte/$state', title: '$state • Svelte docs', tabs: 1, closedAt: now - 90_000 },
  { id: 40, kind: 'window', url: 'https://github.com/', title: 'GitHub', tabs: 4, closedAt: now - 30 * 60_000 },
  { id: 39, kind: 'tab', url: 'https://en.wikipedia.org/wiki/Fold', title: 'Fold - Wikipedia', tabs: 1, closedAt: now - 5 * 3600_000 },
];
const removed: typeof closed = [];

let session = {
  available: mode !== 'empty',
  windows: 2,
  tabs: 14,
  savedAt: now - 3600_000,
  crashed: mode === 'crashed',
};

const fail = (cmd: string, code: number, message: string): never => {
  throw new PageBridgeError(cmd, code, message);
};

function setConfig(cmd: string, patch: Args) {
  for (const [key, value] of Object.entries(patch)) {
    if (!(key in config)) fail(cmd, 400, `${key}: unknown key`);
    if (typeof value === 'object' && value !== null) {
      Object.assign(config[key] as Args, value);
    } else {
      config[key] = value;
    }
  }
  return structuredClone(config);
}

function normalize(cmd: string, raw: unknown): string {
  const text = typeof raw === 'string' ? raw.trim() : '';
  try {
    const local = /^(localhost|127\.0\.0\.1|\[::1\]|[^/]*\.localhost)([:/]|$)/i.test(text);
    const u = new URL(text.includes('://') ? text : `${local ? 'http' : 'https'}://${text}`);
    if ((u.protocol === 'https:' || u.protocol === 'http:') && u.hostname && !u.username) return u.href;
  } catch {
    /* fall through */
  }
  return fail(cmd, 400, 'invalid url');
}

const list = () => ({ items: shortcuts.map((s, position) => ({ ...s, position })), max: 24 });

const liveCollections = [
  ['cozy-rooms', 'Cozy rooms', 'Bedrooms, living rooms, cafes and fireplaces'],
  ['rainy-days', 'Rainy days', 'Rain on windows, streets and roofs'],
  ['snow-winter', 'Snow and winter', 'Snowfall, cabins and frosty nights'],
  ['night-lights', 'Night and city lights', 'Streets, trains, neon and night skies over towns'],
  ['pixel-art', 'Pixel art', 'Pixel scenes'],
].map(([id, name, description]) => ({ id, name, description }));
const liveItems: Args[] = [
  ['rainy-window', 'Cat at a rainy window', 'rainy-days', 'cat rain window night anime'],
  ['rain-on-glass', 'Rain on glass', 'rainy-days', 'rain glass blue'],
  ['fireplace', 'Fireplace', 'cozy-rooms', 'fireplace fire warm night'],
  ['morning-book', 'Book by the morning window', 'cozy-rooms', 'book coffee morning window'],
  ['snowy-coffee-shop', 'Snowy coffee shop', 'snow-winter', 'snow coffee shop night'],
  ['night-city', 'Night city', 'night-lights', 'city neon night street'],
  ['pixel-town', 'Pixel sunny town', 'pixel-art', 'pixel town sun day'],
].map(([id, name, collection, tags], i) => ({
  id, name, collection, tags, bytes: 6_000_000 + i * 2_300_000, posterBytes: 90_000, previewBytes: 240_000, seconds: 12 + i * 3,
  width: 2560, height: 1440, tone: 'dark', poster: null, posterState: 'none', preview: null, previewState: 'none',
  video: null, state: 'none', received: 0, error: '',
}));

let liveFavorites = ['fireplace', 'night-city'];

function liveDownload(cmd: string, id: unknown) {
  const item = liveItems.find((x) => x.id === id) ?? fail(cmd, 404, 'unknown background');
  if (item.state === 'ready' || item.state === 'downloading') return item;
  Object.assign(item, { state: 'downloading', received: 0, error: '' });
  const send = () => dispatchEvent(new CustomEvent('veyra:live', { detail: { item: { ...item } } }));
  const timer = setInterval(() => {
    item.received = Math.min(Number(item.bytes), Number(item.received) + Number(item.bytes) / 12);
    if (mode === 'live-fail' && Number(item.received) > Number(item.bytes) / 2) {
      Object.assign(item, { state: 'failed', error: 'The file did not match (size or SHA-256).' });
      clearInterval(timer);
    } else if (item.received === item.bytes) {
      item.state = 'ready';
      clearInterval(timer);
    }
    send();
  }, 250);
  return item;
}

export async function devMock(cmd: string, args: Args): Promise<unknown> {
  console.info('[dev mock]', cmd, args);
  if (mode === 'fail' && (cmd.startsWith('history.') || cmd.startsWith('session.'))) {
    fail(cmd, 404, 'unknown command');
  }
  switch (cmd) {
    case 'about.version':
      return { veyra: '0.1.0-dev', cef: 'mock', chromium: 'mock' };
    case 'nav.go':
    case 'tabs.new':
      return { ok: true };
    case 'newtab.getConfig':
      return structuredClone(config);
    case 'newtab.setConfig':
      return setConfig(cmd, args);
    case 'newtab.getWallpaper':
      return { image: wallpaper ? `data:image/webp;base64,${wallpaper}` : null, bytes: wallpaper ? Math.floor((wallpaper.length * 3) / 4) : 0 };
    case 'newtab.setWallpaper': {
      if (args.token !== upload.token) upload = { token: String(args.token), parts: [] };
      upload.parts[Number(args.part)] = String(args.data);
      if (Number(args.part) === Number(args.parts) - 1) {
        wallpaper = upload.parts.join('');
        upload = { token: '', parts: [] };
        return { ok: true, complete: true, bytes: Math.floor((wallpaper.length * 3) / 4) };
      }
      return { ok: true, complete: false };
    }
    case 'newtab.clearWallpaper':
      wallpaper = null;
      return { ok: true };
    case 'newtab.listShortcuts':
      return list();
    case 'newtab.liveList':
      return { available: true, collections: liveCollections, items: structuredClone(liveItems), favorites: [...liveFavorites] };
    case 'newtab.liveFavorite': {
      if (!liveItems.some((x) => x.id === args.id)) fail(cmd, 404, 'unknown background');
      liveFavorites = liveFavorites.filter((x) => x !== args.id);
      if (args.on === true) liveFavorites.push(String(args.id));
      return { favorites: [...liveFavorites] };
    }
    case 'newtab.livePosters':
      return { queued: 0 };
    case 'newtab.livePreview':
      return structuredClone(liveItems.find((x) => x.id === args.id) ?? fail(cmd, 404, 'unknown background'));
    case 'newtab.liveDownload':
      return structuredClone(liveDownload(cmd, args.id));
    case 'newtab.liveRemove': {
      const item = liveItems.find((x) => x.id === args.id) ?? fail(cmd, 404, 'unknown background');
      Object.assign(item, { state: 'none', received: 0, error: '' });
      return structuredClone(item);
    }
    case 'newtab.addShortcut': {
      const url = normalize(cmd, args.url);
      if (shortcuts.length >= 24) fail(cmd, 409, 'shortcut limit reached');
      if (shortcuts.some((s) => s.url === url)) fail(cmd, 409, 'already a shortcut');
      const item = { id: nextId++, title: String(args.title ?? '').trim().slice(0, 80), url };
      const index = typeof args.index === 'number' ? Math.max(0, Math.min(args.index, shortcuts.length)) : shortcuts.length;
      shortcuts.splice(index, 0, item);
      return { ...item, position: index };
    }
    case 'newtab.updateShortcut': {
      const item = shortcuts.find((s) => s.id === args.id) ?? fail(cmd, 404, 'unknown shortcut');
      if (args.url !== undefined) {
        const url = normalize(cmd, args.url);
        if (shortcuts.some((s) => s.url === url && s.id !== item.id)) fail(cmd, 409, 'already a shortcut');
        item.url = url;
      }
      if (typeof args.title === 'string') item.title = args.title.trim().slice(0, 80);
      return { ...item, position: shortcuts.indexOf(item) };
    }
    case 'newtab.removeShortcut': {
      const i = shortcuts.findIndex((s) => s.id === args.id);
      if (i < 0) fail(cmd, 404, 'unknown shortcut');
      shortcuts.splice(i, 1);
      return { ok: true };
    }
    case 'newtab.moveShortcut': {
      const i = shortcuts.findIndex((s) => s.id === args.id);
      if (i < 0) fail(cmd, 404, 'unknown shortcut');
      const [item] = shortcuts.splice(i, 1);
      const to = Math.max(0, Math.min(Number(args.index), shortcuts.length));
      shortcuts.splice(to, 0, item!);
      return list();
    }
    case 'history.topSites':
      return { items: mode === 'empty' ? [] : topSites.slice(0, Number(args.limit) || 12) };
    case 'session.lastSession':
      return session;
    case 'session.restoreLast':
      session = { ...session, available: false };
      return { ok: true };
    case 'session.recentlyClosed':
      return { items: mode === 'empty' ? [] : closed.slice(0, Number(args.limit) || 10) };
    case 'session.reopen': {
      const i = closed.findIndex((c) => c.id === args.id);
      if (i < 0) fail(cmd, 404, 'unknown entry');
      closed.splice(i, 1);
      return { ok: true };
    }
    case 'session.removeClosed': {
      const i = closed.findIndex((c) => c.id === args.id);
      if (i < 0) fail(cmd, 404, 'unknown entry');
      removed.push(...closed.splice(i, 1));
      return { ok: true };
    }
    case 'session.undoRemoveClosed': {
      const i = removed.findIndex((c) => c.id === args.id);
      if (i < 0) fail(cmd, 404, 'nothing to undo');
      closed.push(...removed.splice(i, 1));
      closed.sort((a, b) => b.closedAt - a.closedAt);
      return { ok: true };
    }
    default:
      return fail(cmd, 404, 'unknown command');
  }
}
