// Defensive parsing of events coming from the browser process. Malformed events are dropped, unknown
// extra fields are ignored (forward compatible), unknown event names are ignored.
import type { BridgeEvent, Extension, NavState, PanelLayout, ProfileInfo, StateSnapshot, Tab, TabGroup } from './types';

export { PROTOCOL_VERSION } from './protocol-version';

type Obj = Record<string, unknown>;
const isObj = (v: unknown): v is Obj => typeof v === 'object' && v !== null && !Array.isArray(v);
const isId = (v: unknown): v is number => typeof v === 'number' && Number.isSafeInteger(v);
/** A positive id or count (pos: else 0). */
const isPos = (v: unknown): v is number => isId(v) && v > 0;
const pos = (v: unknown): number => (isPos(v) ? v : 0);

function parseTab(v: unknown): Tab | null {
  if (!isObj(v)) return null;
  const { id, title, url, loading, favicon, group } = v;
  if (!isId(id) || typeof title !== 'string' || typeof url !== 'string' || typeof loading !== 'boolean') return null;
  if (favicon !== null && favicon !== undefined && typeof favicon !== 'string') return null;
  return {
    id,
    title,
    url,
    loading,
    favicon: favicon ?? null,
    // Added with the tab strip, optional like `private`: anything but `true` / a positive id is "no".
    pinned: v.pinned === true,
    group: pos(group) || null,
    audible: v.audible === true,
    muted: v.muted === true,
    sleeping: v.sleeping === true,
    renamed: v.renamed === true,
    pageTitle: typeof v.pageTitle === 'string' ? v.pageTitle : title,
    // TAB-008: the number of the tab's hover card picture (0: none).
    thumb: pos(v.thumb),
    // TAB-017: when a ghost tab closes (wall ms; 0: not a ghost).
    ghost: pos(v.ghost),
    // MEM-009: never sleeps.
    keepAwake: v.keepAwake === true,
  };
}

/** `state.groups` (optional): a malformed group is left out; its tabs then show ungrouped. */
function parseGroups(v: unknown): TabGroup[] {
  const out: TabGroup[] = [];
  for (const g of Array.isArray(v) ? v : []) {
    if (!isObj(g) || !isPos(g.id) || typeof g.title !== 'string' || typeof g.color !== 'string') continue;
    const group: TabGroup = { id: g.id, title: g.title, color: g.color, collapsed: g.collapsed === true };
    if (g.mirrored === true) group.mirrored = true;  // docs/bridge/sharedgroups.md
    out.push(group);
  }
  return out;
}

function parseNav(v: unknown): NavState | null {
  if (!isObj(v)) return null;
  const { canGoBack, canGoForward, loading, url, secure } = v;
  if (
    typeof canGoBack !== 'boolean' ||
    typeof canGoForward !== 'boolean' ||
    typeof loading !== 'boolean' ||
    typeof url !== 'string' ||
    typeof secure !== 'boolean'
  )
    return null;
  return { canGoBack, canGoForward, loading, url, secure };
}

// Sidebar only (bridge.ts); internal pages take PROTOCOL_VERSION from protocol-version.ts.
/** `state.profile`: wrong types drop the snapshot. An unknown color id is kept; styles/profiles.css shows indigo. */
function parseProfile(v: unknown): ProfileInfo | null {
  if (!isObj(v)) return null;
  const { id, name, color, avatar, picture } = v;
  if (!isPos(id) || typeof name !== 'string' || typeof color !== 'string' || typeof avatar !== 'string') return null;
  // PRF-003: the picture (a data URL) is checked where it is shown (Avatar.svelte pictureSrc); absent before 0.2.6.
  return { id, name, color, avatar, picture: typeof picture === 'string' ? picture : '' };
}

function parseState(v: unknown): StateSnapshot | null {
  if (!isObj(v) || !Array.isArray(v.tabs)) return null;
  const tabs: Tab[] = [];
  const seen = new Set<number>();
  for (const t of v.tabs) {
    const tab = parseTab(t);
    if (!tab || seen.has(tab.id)) return null;
    seen.add(tab.id);
    tabs.push(tab);
  }
  const groups = parseGroups(v.groups);
  // A tab of an unknown group is shown ungrouped.
  const groupIds = new Set(groups.map((g) => g.id));
  for (const t of tabs) if (!groupIds.has(t.group!)) t.group = null;
  const activeId = v.activeId;
  if (activeId !== null && !isId(activeId)) return null;
  const nav = parseNav(v.nav);
  if (!nav) return null;
  // Optional (added with profiles): absent is fine, present must be well-formed.
  const profile = v.profile === undefined ? null : parseProfile(v.profile);
  if (v.profile !== undefined && !profile) return null;
  const profileCount = v.profileCount ?? 1;
  if (!isId(profileCount) || profileCount < 0) return null;
  return {
    tabs,
    groups,
    activeId: activeId !== null && seen.has(activeId) ? activeId : null,
    nav,
    // Optional (added with private windows): anything but `true` is a normal window.
    private: v.private === true,
    profile,
    profileCount,
  };
}

const EXT_ID = /^[a-p]{32}$/;

/** `extensions` event: every field is required; a malformed item or a duplicate id drops the whole event. */
function parseExtensions(v: unknown): Extension[] | null {
  if (!isObj(v) || !Array.isArray(v.items)) return null;
  const seen = new Set<string>();
  const items: Extension[] = [];
  for (const x of v.items) {
    if (!isObj(x)) return null;
    const { id, name, icon, hasPopup, enabled } = x;
    if (typeof id !== 'string' || !EXT_ID.test(id) || seen.has(id) || typeof name !== 'string') return null;
    if ((icon !== null && typeof icon !== 'string') || typeof hasPopup !== 'boolean' || typeof enabled !== 'boolean') return null;
    seen.add(id);
    items.push({ id, name, icon, hasPopup, enabled, hasOptions: x.hasOptions === true });
  }
  return items;
}

/** `layout` event: every field required. */
function parseLayout(v: unknown): PanelLayout | null {
  if (!isObj(v)) return null;
  const { collapsed, peek, expandOnHover, width, inset } = v;
  if (typeof collapsed !== 'boolean' || typeof peek !== 'boolean' || typeof expandOnHover !== 'boolean') return null;
  if (!isId(width) || !isId(inset)) return null;
  // WIN-007 focus mode, VT-006 auto-hide: optional, anything but `true` is off.
  return { collapsed, peek, expandOnHover, width, inset, zen: v.zen === true, autoHide: v.autoHide === true, autoHideShown: v.autoHideShown === true };
}

export function parseEvent(raw: string): BridgeEvent | null {
  let msg: unknown;
  try {
    msg = JSON.parse(raw);
  } catch {
    return null;
  }
  if (!isObj(msg)) return null;
  switch (msg.event) {
    case 'state': {
      const data = parseState(msg.data);
      return data ? { event: 'state', data } : null;
    }
    case 'extensions': {
      const items = parseExtensions(msg.data);
      return items ? { event: 'extensions', data: { items } } : null;
    }
    case 'focusAddress':
      return { event: 'focusAddress', data: {} };
    case 'layout': {
      const data = parseLayout(msg.data);
      return data ? { event: 'layout', data } : null;
    }
    default:
      return null;
  }
}
