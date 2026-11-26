// Data of "Tabs from other devices" (SYNC-011) and of tabs sent to this device (SYNC-012): reply validation (every
// reply is untrusted input), the search filter, how a window's tabs are grouped for display, and the "updated 3 min
// ago" wording. Pure TypeScript without imports, so ui/tests/synctabs.test.mjs can load it directly.
// Contract: docs/bridge/synctabs.md.

export type ListState = 'signed_out' | 'not_synced' | 'tabs_off' | 'ok';

export interface RemoteTab {
  url: string;
  title: string;
  pinned: boolean;
  /** Group id within its window, '' for none. */
  group: string;
  /** The window's active tab. */
  active: boolean;
}

export interface RemoteGroup {
  id: string;
  title: string;
  color: string;
  collapsed: boolean;
}

export interface RemoteWindow {
  tabs: RemoteTab[];
  groups: RemoteGroup[];
}

export interface RemoteDevice {
  id: string;
  name: string;
  platform: string;
  /** When its tabs were last written (ms since epoch). */
  updated: number;
  lastSeen: number;
  /** Not updated for 30 days or more. */
  stale: boolean;
  windows: RemoteWindow[];
}

export interface TabsList {
  state: ListState;
  devices: RemoteDevice[];
  /** The sidebar section under this window's tabs is shown (pref synctabs.sidebar). */
  sidebar: boolean;
  /** Devices the user folded (true) or unfolded (false) in the sidebar; others use the default (stale: folded). */
  folded: Map<string, boolean>;
}

export interface SendTarget {
  id: string;
  name: string;
  platform: string;
  lastSeen: number;
}

export interface ReceivedTab {
  id: string;
  url: string;
  title: string;
  sent: number;
  /** Sender's device name, '' when unknown. */
  from: string;
  platform: string;
}

export interface Received {
  windowId: number;
  activeWindowId: number;
  items: ReceivedTab[];
}

const obj = (v: unknown): Record<string, unknown> | null => (typeof v === 'object' && v !== null && !Array.isArray(v) ? (v as Record<string, unknown>) : null);
const str = (v: unknown, max = 4096): string => (typeof v === 'string' ? v.slice(0, max) : '');
const num = (v: unknown): number => (typeof v === 'number' && Number.isFinite(v) ? v : 0);
const list = (v: unknown): unknown[] => (Array.isArray(v) ? v : []);
const isWeb = (url: string): boolean => /^https?:\/\/[^\s]+$/i.test(url);

function parseTab(v: unknown): RemoteTab | null {
  const o = obj(v);
  const url = str(o?.url, 8192);
  if (!o || !isWeb(url)) return null;
  return { url, title: str(o.title, 512), pinned: o.pinned === true, group: str(o.group, 32), active: o.active === true };
}

function parseGroup(v: unknown): RemoteGroup | null {
  const o = obj(v);
  const id = str(o?.id, 32);
  if (!o || !id) return null;
  return { id, title: str(o.title, 256), color: str(o.color, 16), collapsed: o.collapsed === true };
}

function parseDevice(v: unknown): RemoteDevice | null {
  const o = obj(v);
  const id = str(o?.id, 64);
  // Removed from the sync account (or revoked): not shown.
  if (!o || !id || o.removed === true) return null;
  const windows: RemoteWindow[] = [];
  for (const w of list(o.windows)) {
    const wo = obj(w);
    if (!wo) continue;
    const tabs = list(wo.tabs).map(parseTab).filter((t): t is RemoteTab => t !== null);
    if (!tabs.length) continue;
    windows.push({ tabs, groups: list(wo.groups).map(parseGroup).filter((g): g is RemoteGroup => g !== null) });
  }
  return {
    id,
    name: str(o.name, 256) || 'Unnamed device',
    platform: str(o.platform, 64),
    updated: num(o.updated),
    lastSeen: num(o.lastSeen),
    stale: o.stale === true,
    windows,
  };
}

const STATES: readonly ListState[] = ['signed_out', 'not_synced', 'tabs_off', 'ok'];

export function parseList(v: unknown): TabsList {
  const o = obj(v);
  const state = STATES.includes(o?.state as ListState) ? (o!.state as ListState) : 'signed_out';
  const devices = list(o?.devices)
    .map(parseDevice)
    .filter((d): d is RemoteDevice => d !== null && d.windows.length > 0);
  // Recently updated first; inactive devices last.
  devices.sort((a, b) => Number(a.stale) - Number(b.stale) || b.updated - a.updated || a.id.localeCompare(b.id));
  const folded = new Map<string, boolean>();
  const fo = obj(o?.folded);
  if (fo) {
    for (const [id, v] of Object.entries(fo)) {
      if (DEVICE_ID.test(id) && typeof v === 'boolean' && folded.size < 256) folded.set(id, v);
    }
  }
  return { state, devices, sidebar: o?.sidebar !== false, folded };
}

/** A sync device ID (base64url, as the browser checks it for synctabs.setSidebar). */
export const DEVICE_ID = /^[A-Za-z0-9_-]{1,64}$/;

export function parseTargets(v: unknown): { signedIn: boolean; devices: SendTarget[] } {
  const o = obj(v);
  const devices: SendTarget[] = [];
  for (const d of list(o?.devices)) {
    const dd = obj(d);
    const id = str(dd?.id, 64);
    if (!dd || !id) continue;
    devices.push({ id, name: str(dd.name, 256) || 'Unnamed device', platform: str(dd.platform, 64), lastSeen: num(dd.lastSeen) });
  }
  return { signedIn: o?.signedIn === true, devices };
}

export function parseReceived(v: unknown): Received {
  const o = obj(v);
  const items: ReceivedTab[] = [];
  for (const t of list(o?.items)) {
    const to = obj(t);
    const id = str(to?.id, 64);
    const url = str(to?.url, 8192);
    if (!to || !id || !isWeb(url)) continue;
    items.push({ id, url, title: str(to.title, 512), sent: num(to.sent), from: str(to.from, 256), platform: str(to.platform, 64) });
  }
  return { windowId: num(o?.windowId), activeWindowId: num(o?.activeWindowId), items };
}

/** The window shows the received-tab notice: it is the profile's active window (or the browser named none). */
export function showsReceived(r: Received): boolean {
  return r.items.length > 0 && (r.activeWindowId === 0 || r.activeWindowId === r.windowId);
}

/** Display host of a URL ("example.org"), '' if none. */
export function hostOf(url: string): string {
  const m = /^https?:\/\/(?:[^@/?#]*@)?([^/:?#]+)/i.exec(url);
  return m ? m[1]!.toLowerCase().replace(/^www\./, '') : '';
}

export const tabLabel = (t: { title: string; url: string }): string => t.title.trim() || hostOf(t.url) || t.url;

/** One block of a window as shown: pinned tabs, a group with its tabs, or ungrouped tabs in between. */
export interface Block {
  key: string;
  group: RemoteGroup | null;
  pinned: boolean;
  tabs: RemoteTab[];
}

/** The window's tabs in order, cut into blocks: pinned first, then runs of ungrouped tabs and groups. */
export function blocksOf(w: RemoteWindow): Block[] {
  const groups = new Map(w.groups.map((g) => [g.id, g]));
  const out: Block[] = [];
  const pinned = w.tabs.filter((t) => t.pinned);
  if (pinned.length) out.push({ key: 'pinned', group: null, pinned: true, tabs: pinned });
  for (const t of w.tabs) {
    if (t.pinned) continue;
    const g = groups.get(t.group) ?? null;
    const last = out[out.length - 1];
    if (last && !last.pinned && last.group === g) last.tabs.push(t);
    else out.push({ key: `${g ? `g${g.id}` : 'u'}:${out.length}`, group: g, pinned: false, tabs: [t] });
  }
  return out;
}

export const urlsOfDevice = (d: RemoteDevice): string[] => d.windows.flatMap((w) => w.tabs.map((t) => t.url));
export const tabCount = (d: RemoteDevice): number => d.windows.reduce((n, w) => n + w.tabs.length, 0);

/** Devices with the tabs matching |q| (title, URL or group name; case-insensitive); all of them for ''. */
export function filterDevices(devices: readonly RemoteDevice[], q: string): RemoteDevice[] {
  const needle = q.trim().toLowerCase();
  if (!needle) return [...devices];
  const out: RemoteDevice[] = [];
  for (const d of devices) {
    const nameHit = d.name.toLowerCase().includes(needle);
    const windows: RemoteWindow[] = [];
    for (const w of d.windows) {
      const hitGroups = new Set(w.groups.filter((g) => g.title.toLowerCase().includes(needle)).map((g) => g.id));
      const tabs = nameHit
        ? w.tabs
        : w.tabs.filter((t) => hitGroups.has(t.group) || t.title.toLowerCase().includes(needle) || t.url.toLowerCase().includes(needle));
      if (tabs.length) windows.push({ tabs, groups: w.groups });
    }
    if (windows.length) out.push({ ...d, windows });
  }
  return out;
}

/** "just now", "3 min ago", "2 h ago", "yesterday", "5 days ago", "on 12 Nov" / "on 12 Nov 2025". */
export function ago(ms: number, now: number): string {
  if (!ms) return 'a while ago';
  const s = Math.max(0, now - ms) / 1000;
  if (s < 60) return 'just now';
  if (s < 3600) return `${Math.floor(s / 60)} min ago`;
  if (s < 86400) return `${Math.floor(s / 3600)} h ago`;
  if (s < 2 * 86400) return 'yesterday';
  if (s < 7 * 86400) return `${Math.floor(s / 86400)} days ago`;
  const d = new Date(ms);
  const months = ['Jan', 'Feb', 'Mar', 'Apr', 'May', 'Jun', 'Jul', 'Aug', 'Sep', 'Oct', 'Nov', 'Dec'];
  const year = d.getFullYear() !== new Date(now).getFullYear() ? ` ${d.getFullYear()}` : '';
  return `on ${d.getDate()} ${months[d.getMonth()]}${year}`;
}

export type PlatformKind = 'windows' | 'mac' | 'linux' | 'phone' | 'other';

/** The device's platform ("windows-x64", "macos-arm64", ...) as an icon kind. */
export function platformKind(p: string): PlatformKind {
  const s = p.toLowerCase();
  if (s.startsWith('windows')) return 'windows';
  if (s.startsWith('mac')) return 'mac';
  if (s.startsWith('linux')) return 'linux';
  if (s.startsWith('android') || s.startsWith('ios')) return 'phone';
  return 'other';
}

/** 24 px stroked glyphs of the platform kinds (laptop, desktop, phone). */
export const PLATFORM_GLYPH: Record<PlatformKind, string> = {
  windows: 'M4 5.5h16v10H4zM9 19h6M12 15.5V19',
  linux: 'M4 5.5h16v10H4zM9 19h6M12 15.5V19',
  mac: 'M5 6h14v9H5zM3 18h18',
  phone: 'M8 3.5h8a1 1 0 0 1 1 1v15a1 1 0 0 1-1 1H8a1 1 0 0 1-1-1v-15a1 1 0 0 1 1-1zM11 17.5h2',
  other: 'M5 6h14v9H5zM3 18h18',
};

// ---------------------------------------------------------------------------------------------------------------
// The sidebar section (SidebarSynced.svelte): other devices' tabs under this window's own tabs.

/** Tabs a device shows in the sidebar before "Show N more". */
export const SIDEBAR_TABS = 8;

/** The devices the sidebar section lists: none unless synced, "Open tabs" on and the section switched on. */
export const sidebarDevices = (l: TabsList | null): RemoteDevice[] => (l && l.state === 'ok' && l.sidebar ? l.devices : []);

/** Folded in the sidebar: the user's choice, else folded when inactive for 30 days. */
export const isFoldedIn = (folded: ReadonlyMap<string, boolean>, d: RemoteDevice): boolean => folded.get(d.id) ?? d.stale;

/** One row of a device in the sidebar: a group's label (not focusable) or a tab. */
export type SideRow =
  | { kind: 'group'; key: string; group: RemoteGroup; count: number }
  | { kind: 'tab'; key: string; tab: RemoteTab; group: RemoteGroup | null };

/**
 * A device's rows in the sidebar, every window one after the other (no window captions: the sidebar is compact):
 * pinned tabs, then runs of ungrouped tabs and groups (blocksOf). At most |limit| tabs; a group's label comes with
 * its first shown tab. |hidden| is the number of tabs left out.
 */
export function sidebarRows(d: RemoteDevice, limit: number): { rows: SideRow[]; hidden: number } {
  const rows: SideRow[] = [];
  let shown = 0;
  let total = 0;
  d.windows.forEach((w, wi) => {
    for (const b of blocksOf(w)) {
      b.tabs.forEach((tab, ti) => {
        total++;
        if (shown >= limit) return;
        if (b.group && ti === 0) rows.push({ kind: 'group', key: `${wi}:${b.key}:h`, group: b.group, count: b.tabs.length });
        rows.push({ kind: 'tab', key: `${wi}:${b.key}:${ti}`, tab, group: b.group });
        shown++;
      });
    }
  });
  return { rows, hidden: total - shown };
}
