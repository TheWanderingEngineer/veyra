// Defensive parsing of events coming from the browser process. Malformed events are dropped, unknown
// extra fields are ignored (forward compatible), unknown event names are ignored.
import type { BridgeEvent, Extension, NavState, ProfileInfo, StateSnapshot, Tab } from './types';

export { PROTOCOL_VERSION } from './protocol-version';

type Obj = Record<string, unknown>;
const isObj = (v: unknown): v is Obj => typeof v === 'object' && v !== null && !Array.isArray(v);
const isId = (v: unknown): v is number => typeof v === 'number' && Number.isSafeInteger(v);

function parseTab(v: unknown): Tab | null {
  if (!isObj(v)) return null;
  const { id, title, url, loading, favicon } = v;
  if (!isId(id) || typeof title !== 'string' || typeof url !== 'string' || typeof loading !== 'boolean') return null;
  if (favicon !== null && favicon !== undefined && typeof favicon !== 'string') return null;
  return { id, title, url, loading, favicon: favicon ?? null };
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
  const { id, name, color, avatar } = v;
  if (!isId(id) || id <= 0 || typeof name !== 'string' || typeof color !== 'string' || typeof avatar !== 'string') return null;
  return { id, name, color, avatar };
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
    items.push({ id, name, icon, hasPopup, enabled });
  }
  return items;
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
    default:
      return null;
  }
}
