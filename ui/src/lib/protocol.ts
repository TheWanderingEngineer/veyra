// Defensive parsing of events coming from the browser process. Malformed events are dropped, unknown
// extra fields are ignored (forward compatible), unknown event names are ignored.
import type { BridgeEvent, NavState, StateSnapshot, Tab } from './types';

export const PROTOCOL_VERSION = 1;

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
  return { tabs, activeId: activeId !== null && seen.has(activeId) ? activeId : null, nav };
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
    case 'focusAddress':
      return { event: 'focusAddress', data: {} };
    default:
      return null;
  }
}
