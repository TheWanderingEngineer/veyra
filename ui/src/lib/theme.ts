// Light / dark / system theme (THM-001) and the finish (THM-013) for the sidebar and every internal page. Sets
// <html data-theme> from the appearance.theme setting; src/styles/tokens.css turns that into colors. Without the
// attribute the OS preference applies, and the browser also switches Chromium's color mode (prefers-color-scheme)
// from the same setting before any page loads, so the first paint is already right and this only confirms it.
//
// The finish (appearance.finish) is <html data-finish="matte|glossy|frosted|satin|paper|aurora"> and its
// adjustments (appearance.<finish>.<param>, 0..100) are data-fx-<param> attributes next to it. Every finish lives
// in one separate stylesheet, public/finish.css (outside the page bundles and their size budgets), that reads both.
// The browser serves pages with the attributes and the stylesheet already in the HTML (app/core/ui_scheme.cc), so
// they paint in their finish from the first frame; a live switch changes the attributes here.
//
//  - Sidebar: initSidebarTheme(call, onFeatureEvent) with the store's functions (settings.changed events: it asks
//    settings.getTheme again after any finish change).
//  - Internal pages: initPageTheme() reads settings.getTheme (allowed for every page host) at load and again
//    whenever the color scheme or the tab's visibility changes. Pages that hold an event subscription also
//    get settings.changed events (lib/page-bridge.ts re-dispatches them as a "veyra:settings" window event,
//    and the page asks again), so a finish change applies to them live; the error page catches up when shown.
//  - The settings page applies settings.changed events itself with applyTheme() / applyFinish().
import { connectPage } from './page-bridge';

export type ThemeName = 'system' | 'light' | 'dark';
export type FinishName = 'matte' | 'glossy' | 'frosted' | 'satin' | 'paper' | 'aurora';
/** A finish's adjustments: parameter name -> integer 0..100. */
export type FinishParams = Record<string, number>;

export const THEMES: readonly ThemeName[] = ['system', 'light', 'dark'];
export const FINISHES: readonly FinishName[] = ['matte', 'glossy', 'frosted', 'satin', 'paper', 'aurora'];

export const isThemeName = (v: unknown): v is ThemeName => typeof v === 'string' && (THEMES as string[]).includes(v);
export const isFinishName = (v: unknown): v is FinishName => typeof v === 'string' && (FINISHES as string[]).includes(v);

const PARAM = /^[a-z]{1,16}$/;
const STYLESHEET_ID = 'veyra-finish';

/** Applies |theme| to this document (invalid values fall back to the OS preference). */
export function applyTheme(theme: unknown): void {
  document.documentElement.dataset.theme = isThemeName(theme) ? theme : 'system';
}

/** The valid entries of |params| (names of 1-16 lowercase letters, integers clamped to 0..100). */
export function parseFinishParams(params: unknown): FinishParams {
  const out: FinishParams = {};
  if (typeof params !== 'object' || params === null) return out;
  for (const [name, value] of Object.entries(params as Record<string, unknown>)) {
    if (PARAM.test(name) && typeof value === 'number' && Number.isFinite(value)) {
      out[name] = Math.min(100, Math.max(0, Math.round(value)));
    } else if (PARAM.test(name) && /^#[0-9a-f]{6}$/.test(value as string)) {
      // THM-014: a palette color (data-fx-p*, public/palette.css) rides along with the parameters.
      out[name] = value as number;
    }
  }
  return out;
}

// Values the settings page shows while a slider is being dragged: they win over replies that are on their way.
let held: FinishParams | null = null;

/** Settings page: keeps |params| on this document until called again with null (a slider drag in progress). */
export function holdFinishParams(params: FinishParams | null): void {
  held = params;
  if (params) setFinishParams(params, false);
}

/** Sets data-fx-<name> for every valid entry; with |replace|, removes the attributes of other parameters. */
function setFinishParams(params: FinishParams, replace: boolean): void {
  const root = document.documentElement;
  const valid = parseFinishParams(params);
  if (replace) {
    for (const attr of [...root.attributes]) {
      if (attr.name.startsWith('data-fx-') && !(attr.name.slice(8) in valid)) root.removeAttribute(attr.name);
    }
  }
  for (const [name, value] of Object.entries(valid)) root.setAttribute(`data-fx-${name}`, String(value));
}

/** Applies the parameters of the current finish (replacing all of them). Parameters a page lacks use defaults. */
export function applyFinishParams(params: unknown): void {
  setFinishParams({ ...parseFinishParams(params), ...held }, true);
}

/**
 * Applies |finish| (anything unknown is Matte) and, if given, its parameters. A finish change without parameters
 * drops the old ones (the stylesheet's defaults apply until the parameters arrive). The browser serves every page
 * with the stylesheet linked; `npm run dev` links it here (left out of the builds: the sidebar's JS budget).
 */
export function applyFinish(finish: unknown, params?: unknown): void {
  const root = document.documentElement;
  const name = isFinishName(finish) ? finish : 'matte';
  const changed = root.dataset.finish !== name;
  root.dataset.finish = name;
  if (params !== undefined) applyFinishParams(params);
  else if (changed) setFinishParams({}, true);
  if (import.meta.env.DEV && !document.getElementById(STYLESHEET_ID)) {
    document.head.insertAdjacentHTML('beforeend', `<link id="${STYLESHEET_ID}" rel="stylesheet" href="/finish.css">`);
    // Set again once loaded: the sidebar then reports its new colors to the window frame (lib/panel.ts watches
    // the attributes of <html>).
    document.getElementById(STYLESHEET_ID)!.onload = () => (root.dataset.finish = root.dataset.finish);
  }
}

/** The theme from a settings.getTheme reply, or null if malformed. */
export function parseThemeReply(reply: unknown): ThemeName | null {
  if (typeof reply !== 'object' || reply === null) return null;
  const theme = (reply as Record<string, unknown>).theme;
  return isThemeName(theme) ? theme : null;
}

/** Applies a settings.getTheme reply ({theme, finish, params}); a malformed one changes nothing. */
function applyReply(reply: unknown): void {
  const theme = parseThemeReply(reply);
  if (theme) {
    applyTheme(theme);
    const r = reply as Record<string, unknown>;
    applyFinish(r.finish, r.params ?? {});
  }
}

/** A settings.changed event's theme, or null if the event is about another key. */
export function themeFromChange(data: Record<string, unknown>): ThemeName | null {
  return data.key === 'appearance.theme' && isThemeName(data.value) ? data.value : null;
}

/** A settings.changed event's finish, or null if the event is about another key. */
export function finishFromChange(data: Record<string, unknown>): FinishName | null {
  return data.key === 'appearance.finish' && isFinishName(data.value) ? data.value : null;
}

/** "appearance.glossy.sheen" -> {finish: "glossy", param: "sheen"}; null for any other key. */
export function finishParamKey(key: unknown): { finish: FinishName; param: string } | null {
  if (typeof key !== 'string') return null;
  const parts = key.split('.');
  if (parts.length !== 3 || parts[0] !== 'appearance' || !isFinishName(parts[1]) || !PARAM.test(parts[2]!)) return null;
  return { finish: parts[1], param: parts[2]! };
}

/**
 * Applies a settings.changed event about the finish or one of its parameters to this document; false if the event
 * is about something else. A parameter of another finish changes nothing (but is still "about the finish").
 */
export function applyFinishChange(data: Record<string, unknown>): boolean {
  if (data.key === 'appearance.finish') {
    applyFinish(data.value);
    return true;
  }
  const key = finishParamKey(data.key);
  if (!key) return false;
  if (document.documentElement.dataset.finish === key.finish && !held) {
    setFinishParams({ [key.param]: data.value as number }, false);
  }
  return true;
}

type Call = (cmd: string, args?: Record<string, unknown>) => Promise<unknown>;

/** Internal pages: call once from the page's main.ts, before mounting. */
export function initPageTheme(): void {
  // Private window (INC-003): the browser serves the page with <html data-private>; the tint is a lazy chunk.
  if (document.documentElement.hasAttribute('data-private')) void import('../styles/private.css');
  if (typeof window.cefQuery !== 'function') return; // `npm run dev`: follow the OS.
  const bridge = connectPage();
  const refresh = () =>
    bridge.call('settings.getTheme').then(applyReply, () => {
      /* Older browser build or not allowed: the OS preference applies. */
    });
  void refresh();
  // A theme change switches Chromium's color mode too, which fires here in every page.
  window.matchMedia('(prefers-color-scheme: dark)').addEventListener('change', () => void refresh());
  document.addEventListener('visibilitychange', () => {
    if (document.visibilityState === 'visible') void refresh();
  });
  // A finish change does not: pages with an event subscription get settings.changed (lib/page-bridge.ts).
  addEventListener('veyra:settings', () => void refresh());
}

// GRP-001: the size and weight of tab group names (appearance.groupTitleSize / .groupTitleWeight), smallest and
// lightest first. The sidebar gets them with settings.getTheme and sets <html data-gts / data-gtw>, which
// GroupHead.svelte reads.
export const GROUP_TITLE_SIZES = ['small', 'default', 'large', 'larger'] as const;
export const GROUP_TITLE_WEIGHTS = ['regular', 'semibold', 'bold'] as const;

/**
 * Sets data-gts / data-gtw from a settings.getTheme reply (anything unknown: the defaults), and data-snt="0" when
 * the "New tab" row should scroll away with the list (appearance.stickyNewTab false; TabList.svelte).
 */
export function applySidebarPrefs(reply: unknown): void {
  const r = ((typeof reply === 'object' && reply) || {}) as Record<string, unknown>;
  const pick = (list: readonly string[], v: unknown, fallback: string) => (list.includes(v as string) ? (v as string) : fallback);
  const root = document.documentElement.dataset;
  root.gts = pick(GROUP_TITLE_SIZES, r.groupTitleSize, 'default');
  root.gtw = pick(GROUP_TITLE_WEIGHTS, r.groupTitleWeight, 'semibold');
  root.snt = r.stickyNewTab === false ? '0' : '1';
}

/** Sidebar: |call| and |onEvent| are the store's call() and onFeatureEvent(). */
export function initSidebarTheme(call: Call, onEvent: (name: string, listener: (data: Record<string, unknown>) => void) => unknown): void {
  // The bridge connects after the first render: retry until it answers (about 2 s at most).
  let attempts = 0;
  const load = (): void => {
    call('settings.getTheme').then((r) => {
      applyReply(r);
      applySidebarPrefs(r);
    }, () => {
      if (++attempts < 20) setTimeout(load, 100);
    });
  };
  onEvent('settings.changed', (data) => {
    const theme = themeFromChange(data);
    if (theme) applyTheme(theme);
    // The finish or one of its parameters, or the group name style: the reply carries all of them (asking again
    // keeps the parsing of parameter keys out of the sidebar bundle; writes are at most every 120 ms).
    else if (typeof data.key === 'string' && data.key.startsWith('appearance.')) load();
  });
  load();
}
