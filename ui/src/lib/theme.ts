// Light / dark / system theme (THM-001) for the sidebar and every internal page. Sets <html data-theme> from the
// appearance.theme setting; src/styles/tokens.css turns that into colors. Without the attribute the OS
// preference applies, and the browser also switches Chromium's color mode (prefers-color-scheme) from the same
// setting before any page loads, so the first paint is already right and this only confirms it.
//
//  - Sidebar: initSidebarTheme(call, onFeatureEvent) with the store's functions (settings.changed events).
//  - Internal pages: initPageTheme() reads settings.getTheme (allowed for every page host) at load and again
//    whenever the color scheme or the tab's visibility changes. Pages keep their single event subscription for
//    their own feature events, so they do not listen for settings.changed themselves.
//  - The settings page applies settings.changed events itself with applyTheme().
import { connectPage } from './page-bridge';

export type ThemeName = 'system' | 'light' | 'dark';

export const THEMES: readonly ThemeName[] = ['system', 'light', 'dark'];

export const isThemeName = (v: unknown): v is ThemeName => typeof v === 'string' && (THEMES as string[]).includes(v);

/** Applies |theme| to this document (invalid values fall back to the OS preference). */
export function applyTheme(theme: unknown): void {
  document.documentElement.dataset.theme = isThemeName(theme) ? theme : 'system';
}

/** The theme from a settings.getTheme reply, or null if malformed. */
export function parseThemeReply(reply: unknown): ThemeName | null {
  if (typeof reply !== 'object' || reply === null) return null;
  const theme = (reply as Record<string, unknown>).theme;
  return isThemeName(theme) ? theme : null;
}

/** A settings.changed event's theme, or null if the event is about another key. */
export function themeFromChange(data: Record<string, unknown>): ThemeName | null {
  return data.key === 'appearance.theme' && isThemeName(data.value) ? data.value : null;
}

type Call = (cmd: string, args?: Record<string, unknown>) => Promise<unknown>;

/** Internal pages: call once from the page's main.ts, before mounting. */
export function initPageTheme(): void {
  // Private window (INC-003): the browser serves the page with <html data-private>; the tint is a lazy chunk.
  if (document.documentElement.hasAttribute('data-private')) void import('../styles/private.css');
  if (typeof window.cefQuery !== 'function') return; // `npm run dev`: follow the OS.
  const bridge = connectPage();
  const refresh = () =>
    bridge.call('settings.getTheme').then(
      (reply) => {
        const theme = parseThemeReply(reply);
        if (theme) applyTheme(theme);
      },
      () => {
        /* Older browser build or not allowed: the OS preference applies. */
      },
    );
  void refresh();
  // A theme change switches Chromium's color mode too, which fires here in every page.
  window.matchMedia('(prefers-color-scheme: dark)').addEventListener('change', () => void refresh());
  document.addEventListener('visibilitychange', () => {
    if (document.visibilityState === 'visible') void refresh();
  });
}

/** Sidebar: |call| and |onEvent| are the store's call() and onFeatureEvent(). */
export function initSidebarTheme(call: Call, onEvent: (name: string, listener: (data: Record<string, unknown>) => void) => unknown): void {
  onEvent('settings.changed', (data) => {
    const theme = themeFromChange(data);
    if (theme) applyTheme(theme);
  });
  // The bridge connects after the first render: retry until it answers (about 2 s at most).
  let attempts = 0;
  const load = (): void => {
    call('settings.getTheme').then(
      (reply) => {
        const theme = parseThemeReply(reply);
        if (theme) applyTheme(theme);
      },
      () => {
        if (++attempts < 20) setTimeout(load, 100);
      },
    );
  };
  load();
}
