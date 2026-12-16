import { mount } from 'svelte';
import '../../styles/page.css';
import { applyFinish, applyTheme } from '../../lib/theme';
import Screenshot from './Screenshot.svelte';

// The browser opens veyra://screenshot/#theme=system|light|dark&finish=<finish>&fx=<param>:<0..100>,...&private=0|1&
// mac=0|1 (app/features/screenshot/screenshot_overlay.cc): the overlay's browser runs in the global context, so the
// profile's theme and the private tint come from here, not from settings.getTheme (not allowed for this page).
const params = new URLSearchParams(location.hash.slice(1));
const root = document.documentElement;
applyTheme(params.get('theme'));
applyFinish(
  params.get('finish'),
  Object.fromEntries((params.get('fx') ?? '').split(',').map((p) => {
    const [name = '', value = ''] = p.split(':');
    return [name, Number(value)];
  })),
);
if (params.get('private') === '1') {
  root.setAttribute('data-private', '');
  void import('../../styles/private.css');
}
root.classList.add('screenshot-page');
const target = document.getElementById('app');
if (!target) throw new Error('#app missing');

export default mount(Screenshot, { target });
