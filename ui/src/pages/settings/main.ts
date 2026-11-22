import { mount, unmount } from 'svelte';
import '../../styles/page.css';
import { initPageTheme } from '../../lib/theme';
import Settings from './Settings.svelte';

initPageTheme();

const target = document.getElementById('app');
if (!target) throw new Error('#app missing');

// veyra://settings/site/... is the site settings page (PERM-003), a lazy chunk; the routes switch without a
// navigation (history.pushState + "veyra:route", privacyApi.ts go()), since pages cannot navigate to veyra:// URLs.
let app: Record<string, unknown> | null = null;
async function route(): Promise<void> {
  const page = location.pathname.startsWith('/site') ? (await import('./Sites.svelte')).default : Settings;
  if (app) void unmount(app);
  app = mount(page, { target: target! });
  scrollTo(0, 0);
}
addEventListener('popstate', () => void route());
addEventListener('veyra:route', () => void route());
void route();
