// Development-only stand-in for the browser process. It implements the same `cefQuery` function the
// CEF message router injects, so the real bridge code path is exercised. Lives in its own lazily
// imported chunk; it is only loaded when `window.cefQuery` is undefined (never inside CEF).
// Note: the URL-vs-search decision below only imitates the native side for demo purposes.
import { mockProfiles, onMockProfilesChanged, profilesMock } from './profiles-mock';
import { passwordsMock } from './passwordsMock';
import { shieldsMock, shieldsSettings } from './shieldsMock';
import { updateMock } from './updateMock';
import { synctabsMock } from '../components/synctabs/synctabsMock';
import type { CefQueryFn, CefQueryRequest, Extension, StateSnapshot, Tab, TabGroup } from './types';

interface MockTab {
  id: number;
  history: string[];
  index: number;
  loading: boolean;
  timer: number | undefined;
  pinned?: boolean;
  group?: number | null;
  muted?: boolean;
  /** MEM-001: put to sleep (tabs.sleep); woken by tabs.activate. */
  sleeping?: boolean;
  /** MEM-009: tabs.keepAwake. */
  keepAwake?: boolean;
  /** TAB-014: tabs.rename ("" = none). */
  name?: string;
  /** TAB-017: when the ghost tab closes (0 / absent: not a ghost). */
  ghost?: number;
}

const NEW_TAB_URL = 'veyra://newtab';
const FOLD_FAVICON =
  'data:image/svg+xml,' +
  encodeURIComponent(
    '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 16 16"><rect width="16" height="16" rx="3.6" fill="#4B3FD1"/>' +
      '<path fill="#C9C3FF" d="M10.3 3.6L13.4 3.6L9.55 12.6L6.45 12.6Z"/><path fill="#FFF" d="M2.6 3.6L5.7 3.6L9.55 12.6L6.45 12.6Z"/></svg>',
  );

// Fake installed extensions: one with a PNG icon, one with icon null (letter placeholder), one without a
// popup, and one disabled (not shown). Ids are 32 characters a-p like real Chromium ids.
const EXTENSIONS: Extension[] = [
  {
    id: 'nngceckbapebfimnlniiiahkandclblb',
    name: 'Bitwarden',
    icon: 'data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAABAAAAAQCAYAAAAf8/9hAAAAMElEQVR4nGNgYGBgEI+9858czECJZrghVDeAEKCfAcSKD2cDBi4WBj4l0t8ASrMzAJIillNtOdpCAAAAAElFTkSuQmCC',
    hasPopup: true,
    enabled: true,
  },
  { id: 'aapbdbdomjkkjkaonfhkkikfgjllcleb', name: 'Google Translate', icon: null, hasPopup: true, enabled: true },
  {
    id: 'mcpagecdefghijklmnopabcdefghijkl',
    name: 'Page Counter',
    icon: 'data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAABAAAAAQCAYAAAAf8/9hAAAAL0lEQVR4nGNgYGBguFah8Z8czECJZrghw9gAdECSAbjASDKA4kAcHOmAfgZQmp0BOXmcKwKvR+0AAAAASUVORK5CYII=',
    hasPopup: false,
    enabled: true,
  },
  { id: 'cjpalhdlnbpafiamejdnhcphjbkeiagm', name: 'uBlock Origin', icon: null, hasPopup: true, enabled: false },
];

const TITLES: Record<string, string> = {
  'en.wikipedia.org': 'Chromium (web browser) - Wikipedia',
  'developer.mozilla.org': 'Content-Security-Policy - HTTP | MDN',
  'github.com': 'chromiumembedded/cef: Chromium Embedded Framework',
  'example.com': 'Example Domain',
  'neverssl.com': 'NeverSSL - helping you get online',
};

function hostOf(url: string): string {
  try {
    return new URL(url).host;
  } catch {
    return '';
  }
}

function titleFor(url: string): string {
  if (url === NEW_TAB_URL) return 'New Tab';
  try {
    const u = new URL(url);
    if (u.hostname === 'search.brave.com') return `${u.searchParams.get('q') ?? ''} - Brave Search`;
    return TITLES[u.hostname] ?? u.hostname;
  } catch {
    return url;
  }
}

/** Crude imitation of the native omnibox decision (mock only). */
function resolve(text: string): string {
  const t = text.trim();
  if (/^[a-z][a-z0-9+.-]*:/i.test(t) && !/^localhost:\d/i.test(t)) return t;
  if (/^(localhost|[\w-]+(\.[\w-]+)+)(:\d+)?(\/\S*)?$/i.test(t)) return `https://${t}`;
  return `https://search.brave.com/search?q=${encodeURIComponent(t)}`;
}

export function createMockCefQuery(): CefQueryFn {
  let nextId = 1;
  let activeId: number | null = null;
  let tabs: MockTab[] = [];
  // Tab groups (GRP-001). The mock keeps pinned tabs first and groups contiguous only as far as the UI asks.
  let groups: TabGroup[] = [];
  let nextGroup = 1;
  let reply = '{"ok":true}';
  const pruneGroups = () => (groups = groups.filter((g) => tabs.some((t) => t.group === g.id)));
  const subscribers = new Set<CefQueryRequest>();

  const urlOf = (t: MockTab) => t.history[t.index] ?? NEW_TAB_URL;
  // `npm run dev` with ?private previews a private window (INC-003).
  const isPrivate = new URLSearchParams(location.search).has('private');
  // ?profile=2 previews a window of another mock profile (with several profiles: the profile tint, PRF-003).
  const profileId = Number(new URLSearchParams(location.search).get('profile')) || 1;

  // Tab panel layout (VT-002, ui/BRIDGE.md 4.4) like the browser process: ?rail starts collapsed, ?mac adds the
  // traffic lights' inset. The page stands for the sidebar's view, so the body is cut to the view's width (52 DIP
  // as a rail), and a menu opened from the rail opens the panel over the page until shortly after it closes.
  const query = new URLSearchParams(location.search);
  const layout = { collapsed: query.has('rail'), peek: false, expandOnHover: false, width: 264, inset: query.has('mac') ? 78 : 0 };
  let popupOpen = false;
  let popupPeek = false;
  let popupTimer: number | undefined;
  function emitLayout() {
    const body = document.body.style;
    const w = layout.collapsed && !layout.peek ? 52 : layout.width;
    body.width = `${w}px`;
    body.height = '100vh';
    body.contain = 'paint'; // Clips like the view; fixed menus are placed in it.
    body.boxShadow = '1px 0 0 #8884';
    emit({ event: 'layout', data: { ...layout } });
  }
  function setPeek(peek: boolean) {
    if (!layout.collapsed) peek = false;
    if (peek) popupPeek = false;
    else if (layout.peek && popupOpen) return void (popupPeek = true);
    if (layout.peek !== peek) {
      layout.peek = peek;
      emitLayout();
    }
  }
  function setPopup(open: boolean) {
    popupOpen = open;
    clearTimeout(popupTimer);
    if (open && layout.collapsed && !layout.peek) {
      setPeek(true);
      popupPeek = true;
    } else if (!open && popupPeek) {
      popupTimer = window.setTimeout(() => {
        popupPeek = false;
        setPeek(false);
      }, 150);
    }
  }

  function snapshot(): StateSnapshot {
    const active = tabs.find((t) => t.id === activeId);
    const url = active ? urlOf(active) : '';
    return {
      tabs: tabs.map(
        (t): Tab => ({
          id: t.id,
          // While loading a new page the title is the host, as in Chromium; a renamed tab shows its name.
          title: t.name || (t.loading ? hostOf(urlOf(t)) || titleFor(urlOf(t)) : titleFor(urlOf(t))),
          renamed: !!t.name,
          pageTitle: t.loading ? hostOf(urlOf(t)) || titleFor(urlOf(t)) : titleFor(urlOf(t)),
          url: urlOf(t),
          loading: t.loading,
          favicon: urlOf(t).startsWith('veyra:') ? FOLD_FAVICON : null,
          pinned: !!t.pinned,
          group: t.group ?? null,
          audible: false,
          muted: !!t.muted,
          sleeping: t.sleeping === true,
          ...(t.keepAwake ? { keepAwake: true } : {}),
          ghost: t.ghost ?? 0,
        }),
      ),
      groups: groups.filter((g) => tabs.some((t) => t.group === g.id)),
      activeId,
      nav: {
        canGoBack: !!active && active.index > 0,
        canGoForward: !!active && active.index < active.history.length - 1,
        loading: !!active?.loading,
        url: url === NEW_TAB_URL ? '' : url,
        secure: url.startsWith('https:'),
      },
      private: isPrivate,
      profile: profileOf(),
      profileCount: mockProfiles().length,
    };
  }

  function profileOf(): StateSnapshot['profile'] {
    const p = mockProfiles().find((x) => x.id === profileId) ?? mockProfiles()[0];
    return p ? { id: p.id, name: p.name, color: p.color, avatar: p.avatar, picture: p.picture } : null;
  }

  function emit(event: object) {
    const payload = JSON.stringify(event);
    for (const s of subscribers) setTimeout(() => s.onSuccess(payload), 0);
  }
  const emitState = () => emit({ event: 'state', data: snapshot() });
  const emitExtensions = () => emit({ event: 'extensions', data: { items: EXTENSIONS } });
  onMockProfilesChanged(() => {
    emit({ event: 'profiles.changed', data: {} });
    emitState();
  });
  // Vault and Stash (../pages/vault/devMock.ts, imported on first use): its events reach the sidebar like the
  // browser's, stash.changed (badge, popover) and vault.status.
  let vaultMock: Promise<typeof import('../pages/vault/devMock')> | null = null;
  const vault = () =>
    (vaultMock ??= import('../pages/vault/devMock').then((m) => {
      m.onVaultMockEvent((event, data) => {
        if (!isPrivate && (event.startsWith('stash.') || event === 'vault.status')) emit({ event, data });
      });
      return m;
    }));

  function load(t: MockTab, ms = 600 + Math.random() * 900) {
    clearTimeout(t.timer);
    t.loading = urlOf(t) !== NEW_TAB_URL;
    if (!t.loading) return;
    t.timer = window.setTimeout(() => {
      t.loading = false;
      emitState();
    }, ms);
  }

  function navigate(t: MockTab, url: string) {
    t.history = t.history.slice(0, t.index + 1);
    t.history.push(url);
    t.index = t.history.length - 1;
    load(t);
  }

  function newTab(url?: string): MockTab {
    const t: MockTab = { id: nextId++, history: [url || NEW_TAB_URL], index: 0, loading: false, timer: undefined };
    tabs.push(t);
    if (url) load(t);
    return t;
  }

  // Seed a realistic window (already loaded).
  newTab().history = ['https://en.wikipedia.org/wiki/Chromium_(web_browser)'];
  newTab().history = ['https://github.com/chromiumembedded/cef'];
  const mdn = newTab();
  mdn.history = ['https://developer.mozilla.org/en-US/', 'https://developer.mozilla.org/en-US/docs/Web/HTTP/Headers/Content-Security-Policy'];
  mdn.index = 1;
  newTab().history = ['http://neverssl.com/'];
  newTab();
  activeId = mdn.id;
  tabs[0]!.pinned = true;
  groups = [{ id: nextGroup, title: 'Docs', color: 'blue', collapsed: false }];
  tabs[1]!.group = tabs[2]!.group = nextGroup++;

  function handle(cmd: string, args: Record<string, unknown>): string | null {
    const active = tabs.find((t) => t.id === activeId);
    const byId = (id: unknown) => tabs.find((t) => t.id === id);
    switch (cmd) {
      case 'ui.ready':
        // The native side pushes a full snapshot in response to ui.ready, then the Stash count (docs/bridge/vault.md).
        emitState();
        if (!isPrivate) vault().then((m) => m.vaultDevMock('stash.status', {}).then(m.stashChanged), () => {});
        return null;
      case 'nav.go':
        if (typeof args.text !== 'string' || !args.text.trim()) return 'text must be a non-empty string';
        if (!active) return 'no active tab';
        navigate(active, resolve(args.text));
        break;
      case 'nav.back':
        if (!active || active.index === 0) return 'cannot go back';
        active.index--;
        load(active, 300);
        break;
      case 'nav.forward':
        if (!active || active.index >= active.history.length - 1) return 'cannot go forward';
        active.index++;
        load(active, 300);
        break;
      case 'nav.history': {
        // PG-001: the pages in one direction, nearest first (no favicons in the mock).
        const step = args.forward === true ? 1 : -1;
        const entries = [];
        for (let i = (active?.index ?? 0) + step; active && i >= 0 && i < active.history.length && entries.length < 15; i += step) {
          const url = active.history[i]!;
          entries.push({ offset: i - active.index, url, display: url, title: TITLES[hostOf(url)] ?? '', favicon: null });
        }
        reply = JSON.stringify({ entries, sleeping: !!active?.sleeping });
        return null;
      }
      case 'nav.goToOffset': {
        const i = (active?.index ?? 0) + Number(args.offset);
        if (!active || active.history[i] !== args.url) return 'that page is no longer in the history';
        active.index = i;
        load(active, 300);
        break;
      }
      case 'nav.reload':
        if (!active) return 'no active tab';
        load(active);
        break;
      case 'nav.stop':
        if (!active) return 'no active tab';
        clearTimeout(active.timer);
        active.loading = false;
        break;
      case 'tabs.new': {
        if (args.url !== undefined && typeof args.url !== 'string') return 'url must be a string';
        const t = newTab(args.url as string | undefined);
        activeId = t.id;
        emitState();
        // Like Ctrl+T in Chromium: the new tab page opens with the address field focused.
        if (!args.url) emit({ event: 'focusAddress', data: {} });
        return null;
      }
      case 'tabs.activate': {
        const t = byId(args.id);
        if (!t) return 'unknown tab';
        activeId = t.id;
        t.sleeping = false;
        break;
      }
      case 'tabs.close': {
        const t = byId(args.id);
        if (!t) return 'unknown tab';
        clearTimeout(t.timer);
        const i = tabs.indexOf(t);
        tabs.splice(i, 1);
        if (activeId === t.id) activeId = (tabs[i] ?? tabs[i - 1])?.id ?? null;
        break;
      }
      case 'tabs.rename': {
        const t = byId(args.id);
        if (!t || typeof args.name !== 'string') return 'expected {id, name}';
        t.name = args.name.replace(/\s+/g, ' ').trim().slice(0, 100);
        break;
      }
      case 'tabs.pin':
      case 'tabs.mute':
      case 'tabs.duplicate':
      case 'tabs.newBelow':
      case 'tabs.reload':
      case 'tabs.closeOthers':
      case 'tabs.closeBelow':
      case 'tabs.sleep':
      case 'tabs.sleepOthers':
      case 'tabs.keepAwake':
      case 'tabs.closeDuplicates':
      case 'tabs.move':
      case 'tabs.moveToNewWindow': {
        const t = byId(args.id ?? (args.ids as number[] | undefined)?.[0]);
        if (!t) return 'unknown tab';
        const i = tabs.indexOf(t);
        if (cmd === 'tabs.pin') {
          tabs.splice(i, 1);
          t.pinned = args.pinned === true;
          t.group = null;
          tabs.splice(tabs.filter((x) => x.pinned).length, 0, t);
        } else if (cmd === 'tabs.mute') {
          t.muted = args.muted === true;
        } else if (cmd === 'tabs.duplicate' || cmd === 'tabs.newBelow') {
          const n = newTab(cmd === 'tabs.duplicate' ? urlOf(t) : undefined);
          tabs.pop();
          n.group = t.pinned ? null : t.group;
          n.pinned = cmd === 'tabs.duplicate' && t.pinned;
          tabs.splice(i + 1, 0, n);
          activeId = n.id;
        } else if (cmd === 'tabs.move') {
          tabs.splice(i, 1);
          if (typeof args.pinned === 'boolean') t.pinned = args.pinned;
          t.group = t.pinned ? null : ((args.group as number | null | undefined) ?? null);
          tabs.splice(Number(args.index), 0, t);
        } else if (cmd === 'tabs.closeOthers' || cmd === 'tabs.closeBelow') {
          tabs = tabs.filter((x, k) => x === t || x.pinned || (cmd === 'tabs.closeBelow' && k < i));
          activeId = tabs.some((x) => x.id === activeId) ? activeId : t.id;
        } else if (cmd === 'tabs.sleep' || cmd === 'tabs.sleepOthers') {
          for (const x of tabs) {
            if (cmd === 'tabs.sleep' ? x === t : x !== t && !x.pinned && !x.keepAwake) x.sleeping = true;
          }
          if (cmd === 'tabs.sleepOthers') activeId = t.id;
          else if (activeId === t.id) activeId = (tabs[i + 1] ?? tabs[i - 1])?.id ?? t.id;
          if (activeId !== null) byId(activeId)!.sleeping = false;
        } else if (cmd === 'tabs.keepAwake') {
          t.keepAwake = args.on === true;
        } else if (cmd === 'tabs.closeDuplicates') {
          tabs = tabs.filter((x, k) => x === t || x.pinned || tabs.findIndex((y) => urlOf(y) === urlOf(x)) === k);
        } else {
          console.info(`[mock] ${cmd}: the tab would move to a new window`);
          return null;
        }
        pruneGroups();
        break;
      }
      case 'groups.create': {
        const ids = (args.ids as number[]) ?? [];
        const g: TabGroup = { id: nextGroup++, title: String(args.title ?? ''), color: String(args.color ?? 'green'), collapsed: false };
        const moving = tabs.filter((t) => ids.includes(t.id));
        if (!moving.length) return 'unknown tab';
        const at = tabs.indexOf(moving[0]!);
        tabs = tabs.filter((t) => !moving.includes(t));
        for (const t of moving) Object.assign(t, { pinned: false, group: g.id });
        tabs.splice(Math.min(at, tabs.length), 0, ...moving);
        groups.push(g);
        pruneGroups();
        reply = JSON.stringify({ ok: true, id: g.id });
        break;
      }
      case 'groups.update':
      case 'groups.ungroup':
      case 'groups.close':
      case 'groups.newTab':
      case 'groups.move':
      case 'groups.addTabs':
      case 'groups.removeTabs':
      case 'groups.moveToNewWindow': {
        const g = groups.find((x) => x.id === args.id);
        if (cmd === 'groups.removeTabs') {
          for (const t of tabs) if ((args.ids as number[]).includes(t.id)) t.group = null;
        } else if (!g) {
          return 'unknown group';
        } else if (cmd === 'groups.update') {
          if (typeof args.title === 'string') g.title = args.title;
          if (typeof args.color === 'string') g.color = args.color;
          if (typeof args.collapsed === 'boolean') g.collapsed = args.collapsed;
        } else if (cmd === 'groups.ungroup') {
          for (const t of tabs) if (t.group === g.id) t.group = null;
        } else if (cmd === 'groups.close') {
          tabs = tabs.filter((t) => t.group !== g.id);
          if (!tabs.some((t) => t.id === activeId)) activeId = tabs[0]?.id ?? null;
        } else if (cmd === 'groups.newTab' || cmd === 'groups.addTabs') {
          const members = tabs.filter((t) => t.group === g.id);
          const add = cmd === 'groups.newTab' ? [newTab()] : tabs.filter((t) => (args.ids as number[]).includes(t.id));
          tabs = tabs.filter((t) => !add.includes(t));
          for (const t of add) Object.assign(t, { pinned: false, group: g.id });
          tabs.splice(tabs.indexOf(members[members.length - 1]!) + 1, 0, ...add);
          if (cmd === 'groups.newTab') activeId = add[0]!.id;
        } else if (cmd === 'groups.move') {
          const block = tabs.filter((t) => t.group === g.id);
          tabs = tabs.filter((t) => t.group !== g.id);
          tabs.splice(Number(args.index), 0, ...block);
        } else {
          console.info('[mock] groups.moveToNewWindow: the group would move to a new window');
          return null;
        }
        pruneGroups();
        break;
      }
      case 'window.new':
      case 'window.newPrivate':
        console.info(`[mock] ${cmd}: a new ${cmd === 'window.new' ? '' : 'private '}window would open`);
        return null;
      case 'tabs.zoom':
        if (args.reset !== true && args.delta !== 1 && args.delta !== -1) return 'expected {delta: -1|1} or {reset: true}';
        if (!active) return 'no active tab';
        console.info(`[mock] tabs.zoom ${args.reset === true ? 'reset' : String(args.delta)}`);
        return null;
      case 'tabs.print':
      case 'tabs.find':
        if (!active) return 'no active tab';
        console.info(`[mock] ${cmd}: the ${cmd === 'tabs.print' ? 'print preview' : 'find bar'} would open`);
        return null;
      case 'app.quit':
        console.info('[mock] app.quit: every window would close');
        return null;
      case 'extensions.refresh':
        if (isPrivate) return null; // Extensions are off in private windows (INC-004).
        emitExtensions();
        return null;
      case 'extensions.open': {
        const x = EXTENSIONS.find((e) => e.id === args.id);
        if (!x || !x.enabled) return 'unknown extension';
        if (!x.hasPopup) return 'extension has no popup';
        console.info(`[mock] extensions.open: popup of "${x.name}" (${x.id}) would open next to the sidebar`);
        return null;
      }
      case 'extensions.manage': {
        console.info('[mock] extensions.manage: opening chrome://extensions in a new tab');
        activeId = newTab('chrome://extensions').id;
        break;
      }
      case 'sidebar.setWidth':
        if (!Number.isInteger(args.width) || (args.width as number) < 200 || (args.width as number) > 480) return 'bad width';
        layout.width = args.width as number;
        emitLayout();
        return null;
      case 'sidebar.setCollapsed':
        if (typeof args.collapsed !== 'boolean') return 'collapsed must be a boolean';
        layout.collapsed = args.collapsed;
        layout.peek = popupPeek = false;
        emitLayout();
        return null;
      case 'sidebar.peek':
        if (typeof args.open !== 'boolean') return 'open must be a boolean';
        if (args.open && !layout.collapsed) return 'the tab panel is not collapsed';
        setPeek(args.open);
        if (args.open && args.focus) emit({ event: 'focusAddress', data: {} });
        return null;
      case 'sidebar.autoHideHold':
        return typeof args.on === 'boolean' ? null : 'on must be a boolean';
      case 'sidebar.popup':
        if (typeof args.open !== 'boolean') return 'open must be a boolean';
        setPopup(args.open);
        return null;
      case 'commands.run':
        if (args.id !== 'tabPanel.toggle') return null; // Other commands: nothing to show here.
        layout.collapsed = !layout.collapsed;
        layout.peek = popupPeek = false;
        emitLayout();
        return null;
      case 'frame.colors':
        return null; // Native title strip only; nothing to mock.
      // Tabs pack 2 (TAB-016/017): ghost tabs close a day after "now"; undo has nothing to undo here.
      case 'tabs.newGhost': {
        const t = newTab();
        t.ghost = Date.now() + 86_400_000;
        activeId = t.id;
        reply = JSON.stringify({ ok: true, id: t.id });
        break;
      }
      case 'tabs.setGhost': {
        const t = byId(args.id);
        if (!t || typeof args.ghost !== 'boolean') return 'expected {id, ghost}';
        t.ghost = args.ghost ? Date.now() + (Number(args.minutes) || 1440) * 60_000 : 0;
        break;
      }
      case 'tabs.undoState':
        reply = JSON.stringify({ ok: true, canUndo: false, label: '', text: '', count: 0, depth: 0 });
        return null;
      case 'tabs.undo':
        reply = JSON.stringify({ ok: true, undone: false });
        return null;
      default:
        return `unknown command ${cmd}`;
    }
    emitState();
    return null;
  }

  return (req) => {
    setTimeout(() => {
      let msg: { v?: unknown; cmd?: unknown; args?: unknown };
      try {
        msg = JSON.parse(req.request);
      } catch {
        req.onFailure(400, 'invalid JSON');
        return;
      }
      if (msg.v !== 1 || typeof msg.cmd !== 'string' || typeof msg.args !== 'object' || msg.args === null) {
        req.onFailure(400, 'invalid envelope');
        return;
      }
      if (msg.cmd === 'events.subscribe') {
        if (req.persistent) {
          subscribers.add(req);
          emitLayout(); // Sent after subscribing, like the browser process.
        } else req.onFailure(400, 'events.subscribe must be persistent');
        return;
      }
      if (msg.cmd.startsWith('profiles.')) {
        // Data replies (docs/bridge/profiles.md); every change emits profiles.changed and a new state.
        try {
          req.onSuccess(JSON.stringify(profilesMock(msg.cmd, msg.args as Record<string, unknown>, profileId)));
        } catch (e) {
          req.onFailure((e as { code?: number }).code ?? 400, (e as Error).message);
        }
        return;
      }
      if (msg.cmd.startsWith('shields.')) {
        // Feature command with a JSON reply (docs/bridge/shields.md); changes are broadcast like the real feature.
        const active = tabs.find((t) => t.id === activeId);
        const info = active ? { tabId: active.id, url: urlOf(active), private: isPrivate } : null;
        try {
          req.onSuccess(
            JSON.stringify(
              shieldsMock(msg.cmd, msg.args as Record<string, unknown>, info, () => {
                emit({ event: 'shields.settingsChanged', data: shieldsSettings() });
                if (info) {
                  const t = shieldsMock('shields.get', {}, info) as Record<string, unknown>;
                  emit({ event: 'shields.changed', data: { tabId: t.tabId, blocked: t.blocked, host: t.host, siteEnabled: t.siteEnabled, level: t.level } });
                }
              }),
            ),
          );
        } catch (e) {
          req.onFailure((e as { code?: number }).code ?? 500, String(e));
        }
        return;
      }
      if (msg.cmd.startsWith('passwords.')) {
        // Feature command with a JSON reply (docs/bridge/passwords.md); vault changes emit passwords.changed.
        const active = tabs.find((t) => t.id === activeId);
        const info = active ? { tabId: active.id, url: urlOf(active), private: isPrivate } : null;
        try {
          const onChange = () => emit({ event: 'passwords.changed', data: {} });
          req.onSuccess(JSON.stringify(passwordsMock(msg.cmd, msg.args as Record<string, unknown>, info, onChange)));
        } catch (e) {
          req.onFailure((e as { code?: number }).code ?? 500, (e as Error).message);
        }
        return;
      }
      if (msg.cmd.startsWith('update.')) {
        // Feature command with a JSON reply (docs/bridge/update.md): a normal update is ready (?update=critical etc.
        // previews other states, see ./updateMock.ts); changes are broadcast as update.changed.
        try {
          const onChange = () => emit({ event: 'update.changed', data: updateMock('update.status', {}) });
          req.onSuccess(JSON.stringify(updateMock(msg.cmd, msg.args as Record<string, unknown>, onChange)));
        } catch (e) {
          req.onFailure((e as { code?: number }).code ?? 500, (e as Error).message);
        }
        return;
      }
      if (msg.cmd.startsWith('vault.') || msg.cmd.startsWith('stash.')) {
        // Vault and Stash (docs/bridge/vault.md; ?vault=<preset>, ../pages/vault/devMock.ts): the footer's Stash button and popover.
        if (isPrivate) return req.onFailure(403, 'forbidden: not available in private windows');
        vault().then((m) => m.vaultDevMock(msg.cmd as string, msg.args as Record<string, unknown>)).then(
          (r) => req.onSuccess(JSON.stringify(r)),
          (e) => req.onFailure((e as { code?: number }).code ?? 500, (e as Error).message),
        );
        return;
      }
      if (msg.cmd.startsWith('synctabs.')) {
        // Tabs from other devices (docs/bridge/synctabs.md; ?synctabs=<preset>, ../components/synctabs/synctabsMock.ts).
        if (isPrivate) return req.onFailure(403, 'not available in private windows');
        try {
          const open = (url: string) => void handle('tabs.new', { url });
          const changed = () => emit({ event: 'synctabs.changed', data: {} });
          req.onSuccess(JSON.stringify(synctabsMock(msg.cmd, msg.args as Record<string, unknown>, open, changed)));
        } catch (e) {
          req.onFailure((e as { code?: number }).code ?? 500, (e as Error).message);
        }
        return;
      }
      if (msg.cmd.startsWith('sharedgroups.')) {
        // Mirrored tab groups (docs/bridge/sharedgroups.md): syncing, up to 10; ?mirror=paused previews sync off.
        if (isPrivate) return req.onFailure(403, 'not available in private windows');
        const a = msg.args as Record<string, unknown>;
        const g = groups.find((x) => x.id === a.id);
        const syncing = query.get('mirror') !== 'paused';
        const count = groups.filter((x) => x.mirrored).length;
        if (msg.cmd === 'sharedgroups.status') return req.onSuccess(JSON.stringify({ available: true, syncing, count, max: 10 }));
        if (!g) return req.onFailure(404, 'unknown group');
        if (msg.cmd === 'sharedgroups.mirror') {
          if (!syncing) return req.onFailure(412, 'sync is off for mirrored tab groups');
          if (!g.mirrored && count >= 10) return req.onFailure(409, 'too many mirrored groups');
          g.mirrored = true;
        } else if (msg.cmd === 'sharedgroups.stop') {
          delete g.mirrored;
        } else return req.onFailure(400, `unknown command ${msg.cmd}`);
        req.onSuccess('{"ok":true}');
        emit({ event: 'sharedgroups.changed', data: {} });
        emitState();
        return;
      }
      reply = '{"ok":true}';
      const error = handle(msg.cmd, msg.args as Record<string, unknown>);
      if (error) req.onFailure(400, error);
      else req.onSuccess(reply);
    }, 0);
    return 0;
  };
}
