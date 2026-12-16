// Spaces (WS-002) and the tab cleanup (TAB-013), the sidebar's pure parts (docs/bridge/spaces.md): the replies and
// events checked (untrusted input), the swipe that steps between spaces, and the cleanup panel's selection.

export interface SpaceInfo {
  id: string;
  name: string;
  /** An emoji or a short text; "" draws a dot in the space's colour. */
  icon: string;
  /** A group colour id (--group-<id> in styles/tokens.css). */
  color: string;
  /** Open tabs in the space (this window). */
  tabs: number;
}

export interface SpacesState {
  active: string;
  spaces: SpaceInfo[];
}

/** The colours a space can have (veyra::tabs::kGroupColors). */
export const SPACE_COLORS = ['blue', 'green', 'purple', 'orange', 'pink', 'cyan', 'red', 'yellow', 'grey'] as const;
export const MAX_SPACES = 24;
export const MAX_NAME = 40;

const isObj = (v: unknown): v is Record<string, unknown> => typeof v === 'object' && v !== null && !Array.isArray(v);
const str = (v: unknown, max: number): string => (typeof v === 'string' ? v.slice(0, max) : '');
const ID = /^(default|[0-9a-f]{32})$/;

/** `spaces.state` / `spaces.list`: null when it is not a state at all. */
export function parseSpaces(d: unknown): SpacesState | null {
  if (!isObj(d) || !Array.isArray(d.spaces)) return null;
  const spaces: SpaceInfo[] = [];
  for (const s of d.spaces.slice(0, MAX_SPACES)) {
    if (!isObj(s) || typeof s.id !== 'string' || !ID.test(s.id) || spaces.some((x) => x.id === s.id)) continue;
    const color = str(s.color, 16);
    spaces.push({
      id: s.id,
      name: str(s.name, MAX_NAME).trim() || 'Space',
      icon: str(s.icon, 32),
      color: (SPACE_COLORS as readonly string[]).includes(color) || /^#[0-9a-f]{6}$/.test(color) ? color : 'grey',
      tabs: typeof s.tabs === 'number' && s.tabs >= 0 ? Math.floor(s.tabs) : 0,
    });
  }
  if (!spaces.length) return null;
  const active = typeof d.active === 'string' && spaces.some((s) => s.id === d.active) ? d.active : spaces[0]!.id;
  return { active, spaces };
}

/** The CSS colour of a space (a palette token, or a custom "#rrggbb" as groups may have). */
export const colorCss = (c: string): string => (c.startsWith('#') ? c : `var(--group-${c.replace(/\W/g, '')}, var(--group-grey))`);

/** The name of the next new space ("Space 2", "Space 3", ... the first one not taken). */
export function nextSpaceName(spaces: readonly SpaceInfo[]): string {
  const taken = new Set(spaces.map((s) => s.name.toLowerCase()));
  for (let n = spaces.length + 1; ; n++) if (!taken.has(`space ${n}`)) return `Space ${n}`;
}

/** A one-glyph icon (an emoji with its modifiers, or a letter) from what the user typed; "" for none. */
export function iconOf(text: string): string {
  const t = text.trim();
  if (!t) return '';
  const Seg = (Intl as unknown as { Segmenter?: new (l?: string, o?: { granularity: string }) => { segment(s: string): Iterable<{ segment: string }> } }).Segmenter;
  const first = Seg ? ([...new Seg(undefined, { granularity: 'grapheme' }).segment(t)][0]?.segment ?? '') : [...t][0] ?? '';
  return new TextEncoder().encode(first).length <= 32 ? first : '';
}

/** What the switcher shows for a space: its emoji, else the first letter of its name (RTL names too). A named icon
 *  ("i:<name>", reserved for a later icon set) shows the letter for now. */
export function badgeOf(s: SpaceInfo): string {
  return s.icon && !s.icon.startsWith('i:') ? s.icon : iconOf(s.name).toLocaleUpperCase();
}

// --- Swipe (two fingers sideways over the sidebar) -----------------------------------------------------------------

/**
 * Turns wheel events into one space step per gesture. A precision touchpad / trackpad sends many small deltaX events;
 * the sidebar follows them (|offset|, for the slide) and steps once they add up to |threshold| px. After a step (or a
 * vertical scroll) the rest of the gesture is ignored until it has been quiet for |quietMs|.
 */
export class SwipeTracker {
  offset = 0;
  private spent = false;
  private last = 0;
  constructor(
    private readonly threshold = 90,
    private readonly quietMs = 180,
  ) {}

  /** One wheel event; returns +1 / -1 to step, 0 otherwise. |rtl|: the sidebar reads right to left. */
  wheel(dx: number, dy: number, now: number, rtl = false): -1 | 0 | 1 {
    if (now - this.last > this.quietMs) {
      this.offset = 0;
      this.spent = false;
    }
    this.last = now;
    if (this.spent) return 0;
    // Mostly vertical: the list scrolls; this gesture does not step.
    if (Math.abs(dy) > Math.abs(dx) * 1.2 && this.offset === 0) {
      this.spent = true;
      return 0;
    }
    this.offset += dx;
    if (Math.abs(this.offset) < this.threshold) return 0;
    const step = (this.offset > 0 ? 1 : -1) * (rtl ? -1 : 1);
    this.spent = true;
    this.offset = 0;
    return step as -1 | 1;
  }

  /** The gesture ended without a step (quiet): the slide eases back. */
  idle(now: number): boolean {
    if (this.offset !== 0 && now - this.last > this.quietMs) {
      this.offset = 0;
      return true;
    }
    return false;
  }
}

// --- Clean up tabs ---------------------------------------------------------------------------------------------------

export interface CleanupTab {
  id: number;
  title: string;
  url: string;
  favicon: string;
  stale: boolean;
  duplicate: boolean;
  idleDays: number;
}

export interface CleanupList {
  days: number;
  tabs: CleanupTab[];
}

export const CLEANUP_DAYS = [1, 3, 7, 14, 30] as const;

/** `spaces.cleanupList`: tabs the browser offers to close (never pinned, playing, never-sleep or mirrored ones). */
export function parseCleanup(d: unknown): CleanupList | null {
  if (!isObj(d) || !Array.isArray(d.tabs)) return null;
  const days = typeof d.days === 'number' && d.days >= 1 ? Math.floor(d.days) : 7;
  const tabs: CleanupTab[] = [];
  for (const t of d.tabs.slice(0, 1000)) {
    if (!isObj(t) || typeof t.id !== 'number' || !Number.isInteger(t.id)) continue;
    tabs.push({
      id: t.id,
      title: str(t.title, 300),
      url: str(t.url, 2048),
      favicon: str(t.favicon, 4096),
      stale: t.stale === true,
      duplicate: t.duplicate === true,
      idleDays: typeof t.idleDays === 'number' && t.idleDays >= 0 ? Math.floor(t.idleDays) : 0,
    });
  }
  return { days, tabs };
}

/** The panel's sections: duplicates first (the copies; the one kept is not listed), then tabs not used for a while. */
export function cleanupSections(list: CleanupList): { title: string; tabs: CleanupTab[] }[] {
  const dup = list.tabs.filter((t) => t.duplicate);
  const old = list.tabs.filter((t) => t.stale && !t.duplicate).sort((a, b) => b.idleDays - a.idleDays);
  const out: { title: string; tabs: CleanupTab[] }[] = [];
  if (dup.length) out.push({ title: dup.length === 1 ? 'Duplicate tab' : 'Duplicate tabs', tabs: dup });
  if (old.length) out.push({ title: `Not used for ${list.days} ${list.days === 1 ? 'day' : 'days'}`, tabs: old });
  return out;
}

/** "3 days", "2 weeks", ... for a tab's idle time. */
export function idleText(days: number): string {
  if (days < 1) return 'today';
  if (days < 14) return days === 1 ? '1 day' : `${days} days`;
  if (days < 60) return `${Math.floor(days / 7)} weeks`;
  return `${Math.floor(days / 30)} months`;
}
