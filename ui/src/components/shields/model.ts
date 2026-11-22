// Shields data of one tab (docs/bridge/shields.md, `TabShields`). Shared by the always-loaded ShieldsButton and the
// lazily loaded ShieldsPopover, so it stays minimal. Replies and events are untrusted input: validated here.
export type Level = 'off' | 'standard' | 'aggressive';
export type SiteLevel = 'default' | 'standard' | 'aggressive';

export interface TabShields {
  tabId: number;
  host: string;
  applicable: boolean;
  blocked: number;
  siteEnabled: boolean;
  siteLevel: SiteLevel;
  level: Level;
  globalLevel: Level;
  private: boolean;
}

const level = (v: unknown): Level => (v === 'off' || v === 'aggressive' ? v : 'standard');

/** A `shields.get` / `shields.setSite` reply, or a `shields.changed` event applied to `old`. */
export function parseTab(v: unknown, old?: TabShields): TabShields | null {
  const o: Record<string, unknown> = { ...old, ...(v as object) };
  if (!Number.isSafeInteger(o.tabId) || typeof o.host !== 'string') return null;
  return {
    tabId: o.tabId as number,
    host: o.host,
    applicable: o.applicable === true,
    blocked: typeof o.blocked === 'number' && o.blocked > 0 ? o.blocked : 0,
    siteEnabled: o.siteEnabled !== false,
    siteLevel: o.siteLevel === 'standard' || o.siteLevel === 'aggressive' ? o.siteLevel : 'default',
    level: level(o.level),
    globalLevel: level(o.globalLevel),
    private: o.private === true,
  };
}
