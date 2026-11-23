// Light / dark / system theme (THM-001) and the Matte / Glossy finish (THM-013) for the sidebar and every internal
// page. Sets <html data-theme> from the appearance.theme setting; src/styles/tokens.css turns that into colors.
// Without the attribute the OS preference applies, and the browser also switches Chromium's color mode
// (prefers-color-scheme) from the same setting before any page loads, so the first paint is already right and
// this only confirms it.
//
// The finish (appearance.finish) is <html data-finish="matte|glossy">. Glossy is a separate stylesheet,
// public/glossy.css (outside the page bundles and their size budgets), that only applies under
// data-finish="glossy". The browser serves pages with both already in the HTML while Glossy is on
// (app/core/ui_scheme.cc), so they paint glossy from the first frame; a live switch adds the stylesheet here.
//
//  - Sidebar: initSidebarTheme(call, onFeatureEvent) with the store's functions (settings.changed events).
//  - Internal pages: initPageTheme() reads settings.getTheme (allowed for every page host) at load and again
//    whenever the color scheme or the tab's visibility changes. Pages that hold an event subscription also
//    get settings.changed events (lib/page-bridge.ts re-dispatches them as a "veyra:settings" window event,
//    and the page asks again), so a finish change applies to them live; the error page catches up when shown.
//  - The settings page applies settings.changed events itself with applyTheme().
import { connectPage } from './page-bridge';

export type ThemeName = 'system' | 'light' | 'dark';
export type FinishName = 'matte' | 'glossy';

export const THEMES: readonly ThemeName[] = ['system', 'light', 'dark'];
export const FINISHES: readonly FinishName[] = ['matte', 'glossy'];

export const isThemeName = (v: unknown): v is ThemeName => typeof v === 'string' && (THEMES as string[]).includes(v);
export const isFinishName = (v: unknown): v is FinishName => v === 'matte' || v === 'glossy';

/** Applies |theme| to this document (invalid values fall back to the OS preference). */
export function applyTheme(theme: unknown): void {
  document.documentElement.dataset.theme = isThemeName(theme) ? theme : 'system';
}

/**
 * Applies |finish| to this document (anything but "glossy" is Matte). Every Glossy rule is in glossy.css, so the
 * page stays all Matte until the stylesheet has loaded and then turns Glossy at once.
 */
export function applyFinish(finish: unknown): void {
  const root = document.documentElement;
  const glossy = finish === 'glossy';
  root.dataset.finish = glossy ? finish : 'matte';
  if (glossy && !document.getElementById('veyra-glossy')) {
    document.head.insertAdjacentHTML('beforeend', '<link id="veyra-glossy" rel="stylesheet" href="/glossy.css">');
    // Set again once loaded: the sidebar then reports its new colors to the window frame (lib/panel.ts watches
    // the attributes of <html>).
    document.getElementById('veyra-glossy')!.onload = () => (root.dataset.finish = root.dataset.finish);
  }
}

/** The theme from a settings.getTheme reply, or null if malformed. */
export function parseThemeReply(reply: unknown): ThemeName | null {
  if (typeof reply !== 'object' || reply === null) return null;
  const theme = (reply as Record<string, unknown>).theme;
  return isThemeName(theme) ? theme : null;
}

/** Applies a settings.getTheme reply ({theme, finish}); a malformed one changes nothing. */
function applyReply(reply: unknown): void {
  const theme = parseThemeReply(reply);
  if (theme) {
    applyTheme(theme);
    applyFinish((reply as Record<string, unknown>).finish);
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

/** Sidebar: |call| and |onEvent| are the store's call() and onFeatureEvent(). */
export function initSidebarTheme(call: Call, onEvent: (name: string, listener: (data: Record<string, unknown>) => void) => unknown): void {
  onEvent('settings.changed', (data) => {
    const theme = themeFromChange(data);
    if (theme) applyTheme(theme);
    const finish = finishFromChange(data);
    if (finish) applyFinish(finish);
  });
  // The bridge connects after the first render: retry until it answers (about 2 s at most).
  let attempts = 0;
  const load = (): void => {
    call('settings.getTheme').then(applyReply, () => {
      if (++attempts < 20) setTimeout(load, 100);
    });
  };
  load();
}
