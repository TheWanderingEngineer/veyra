import { mount } from 'svelte';
import '../../styles/page.css';
import { applyFinish, applyTheme, initPageTheme } from '../../lib/theme';
import Palette from './Palette.svelte';

// The browser opens veyra://palette/#mode=all|tabs|keys&theme=system|light|dark&finish=<finish>&fx=<param>:<0..100>,...&
// private=0|1&mac=0|1 (see app/core/palette_window.cc): everything the first paint needs, without waiting for the bridge.
// The palette's own browser runs in the global context, so the private tint and the profile's theme cannot come from there.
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
if (params.get('private') === '1') root.setAttribute('data-private', '');
root.classList.add('palette-page');
initPageTheme();

const mode = params.get('mode');
const target = document.getElementById('app');
if (!target) throw new Error('#app missing');

export default mount(Palette, {
  target,
  props: { mode: mode === 'tabs' || mode === 'keys' ? mode : 'all', isPrivate: root.hasAttribute('data-private') },
});
