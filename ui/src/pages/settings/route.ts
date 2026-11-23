// Routes of the settings document (main.ts). veyra://settings/... is the settings page; veyra://settings/site/...
// the site settings page (PERM-003). The hash (#shields, #webrtc) is the settings page's own business
// (Settings.svelte): it never remounts a page.

export type Route = 'settings' | 'site';

export const routeOf = (pathname: string): Route => (pathname.startsWith('/site') ? 'site' : 'settings');

/**
 * Whether a history change needs another page mounted. Chromium fires popstate for same-document fragment
 * navigations too (a click on <a href="#privacy">, Back from #privacy to #shields), not only for the routes
 * pushed with history.pushState: remounting on those reset the settings page, its scroll position and its
 * loaded sections on every navigation click (the click seemed to do nothing). Only a change of route remounts;
 * the site page also remounts for another origin (/site/ to /site/https://a.example).
 */
export function needsRemount(mounted: { route: Route; pathname: string } | null, pathname: string): boolean {
  if (!mounted) return true;
  const next = routeOf(pathname);
  if (next !== mounted.route) return true;
  return next === 'site' && pathname !== mounted.pathname;
}
