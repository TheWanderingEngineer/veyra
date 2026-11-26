// Development stand-in for the synctabs.* commands (docs/bridge/synctabs.md), used by the sidebar mock
// (lib/mock.ts; `npm run dev` only, never inside CEF). Two devices with tabs (a Mac with a pinned tab, a group and
// more tabs than the sidebar shows at first, a phone) and an inactive laptop (folded). `?synctabs=<preset>` in the
// page URL previews another state: signed_out, not_synced, tabs_off, none (no other devices), hidden (the sidebar
// section switched off).

const preset = new URLSearchParams(location.search).get('synctabs') ?? '';
const MIN = 60_000;
const DAY = 86_400_000;

let sidebar = preset !== 'hidden';
const folded: Record<string, boolean> = {};

const tab = (url: string, title: string, more: Record<string, unknown> = {}) => ({ url, title, pinned: false, group: '', active: false, ...more });

function devices(now: number): unknown[] {
  if (preset === 'none') return [];
  return [
    {
      id: 'mac-AbC123_x',
      name: 'MacBook Air',
      platform: 'macos-arm64',
      updated: now - 3 * MIN,
      lastSeen: now - MIN,
      stale: false,
      removed: false,
      windows: [
        {
          tabs: [
            tab('https://mail.example.com/inbox', 'Inbox (3) - Mail', { pinned: true }),
            tab('https://developer.mozilla.org/en-US/docs/Web/CSS/container-type', 'container-type - CSS | MDN', { group: 'r1' }),
            tab('https://en.wikipedia.org/wiki/Chromium_(web_browser)', 'Chromium (web browser) - Wikipedia', { group: 'r1', active: true }),
            tab('https://github.com/chromiumembedded/cef', 'chromiumembedded/cef: Chromium Embedded Framework', { group: 'r1' }),
            tab('https://news.ycombinator.com/', 'Hacker News'),
            tab('https://www.youtube.com/watch?v=jfKfPfyJRdk', 'lofi hip hop radio - beats to relax/study to'),
            tab('https://example.com/', ''),
          ],
          groups: [{ id: 'r1', title: 'Research', color: 'blue', collapsed: false }],
        },
        {
          tabs: [
            tab('https://www.bbc.com/news', 'BBC News - Home'),
            tab('https://maps.example.org/?q=coffee', 'coffee - Maps'),
            tab('https://docs.example.org/a/very/long/path/that/keeps/going/and/going?with=query', 'A document with a rather long title that does not fit the sidebar'),
            tab('https://shop.example.net/cart', 'Cart', { group: 'g2' }),
            tab('https://shop.example.net/item/42', 'Item 42', { group: 'g2' }),
            tab('https://weather.example.com/', 'Weather'),
          ],
          groups: [{ id: 'g2', title: '', color: 'orange', collapsed: true }],
        },
      ],
    },
    {
      id: 'phone-ZZ9',
      name: 'Pixel 9',
      platform: 'android-arm64',
      updated: now - 2 * 3600_000,
      lastSeen: now - 3600_000,
      stale: false,
      removed: false,
      windows: [{ tabs: [tab('https://www.example.org/recipes/pasta', 'Quick pasta recipes')], groups: [] }],
    },
    {
      id: 'old-laptop',
      name: 'Old laptop',
      platform: 'windows-x64',
      updated: now - 40 * DAY,
      lastSeen: now - 40 * DAY,
      stale: true,
      removed: false,
      windows: [{ tabs: [tab('https://example.net/old', 'An old tab'), tab('https://example.net/older', 'An older tab')], groups: [] }],
    },
    { id: 'gone', name: 'Removed PC', platform: 'windows-x64', updated: now, lastSeen: 0, stale: false, removed: true, windows: [{ tabs: [tab('https://gone.example/', 'Gone')], groups: [] }] },
  ];
}

/**
 * Answers one synctabs.* command. |openUrl| opens a tab in the mock window; |changed| emits synctabs.changed.
 * Throws {code, message} for errors like the browser's replies.
 */
export function synctabsMock(cmd: string, args: Record<string, unknown>, openUrl: (url: string) => void, changed: () => void): unknown {
  const now = Date.now();
  switch (cmd) {
    case 'synctabs.list': {
      const state = ['signed_out', 'not_synced', 'tabs_off'].includes(preset) ? preset : 'ok';
      return { state, devicesKnown: true, sidebar, folded: { ...folded }, devices: state === 'ok' ? devices(now) : [] };
    }
    case 'synctabs.setSidebar':
      if (typeof args.show === 'boolean') sidebar = args.show;
      if (typeof args.deviceId === 'string' && typeof args.folded === 'boolean') folded[args.deviceId] = args.folded;
      setTimeout(changed, 200);
      return { ok: true };
    case 'synctabs.open':
      for (const u of Array.isArray(args.urls) ? args.urls : []) if (typeof u === 'string') openUrl(u);
      return { ok: true };
    case 'synctabs.received':
      return { windowId: 1, activeWindowId: 1, items: [] };
    case 'synctabs.devices':
      return {
        signedIn: preset !== 'signed_out',
        devices: preset === 'signed_out' ? [] : [{ id: 'mac-AbC123_x', name: 'MacBook Air', platform: 'macos-arm64', lastSeen: now - MIN }],
      };
    case 'synctabs.send':
      return { ok: true, device: 'MacBook Air' };
    default:
      throw Object.assign(new Error('unknown command'), { code: 404 });
  }
}
