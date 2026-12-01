import { mount, unmount } from 'svelte';
import '../../styles/page.css';
import '../../styles/kit.css';
import './settings.css';
import { initPageTheme } from '../../lib/theme';
import Settings from './Settings.svelte';
import { needsRemount, routeOf, type Route } from './route';

initPageTheme();

const target = document.getElementById('app');
if (!target) throw new Error('#app missing');
target.classList.add('st'); // settings.css

// veyra://settings/site/... is the site settings page (PERM-003), a lazy chunk; the routes switch without a
// navigation (history.pushState + "veyra:route", privacyApi.ts go()), since pages cannot navigate to veyra:// URLs.
// Hash changes (#shields) stay within the mounted page: see route.ts.
let app: Record<string, unknown> | null = null;
let mounted: { route: Route; pathname: string } | null = null;
async function route(): Promise<void> {
  const pathname = location.pathname;
  if (!needsRemount(mounted, pathname)) return;
  mounted = { route: routeOf(pathname), pathname };
  const page = mounted.route === 'site' ? (await import('./Sites.svelte')).default : Settings;
  if (app) void unmount(app);
  app = mount(page, { target: target! });
  scrollTo(0, 0);
}
addEventListener('popstate', () => void route());
addEventListener('veyra:route', () => void route());
void route();
