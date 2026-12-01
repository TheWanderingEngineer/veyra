import { mount } from 'svelte';
import '../../styles/page.css';
import FindBar from './FindBar.svelte';

// veyra://findbar/ (PG-002): the find bar of Alloy-style tabs (macOS), in its overlay over the page area. The
// browser serves the page with the finish (and the private tint) already applied and sends the theme with every
// state (app/core/find_bar.cc), so it needs no settings call of its own.
document.documentElement.classList.add('findbar-page');
const target = document.getElementById('app');
if (!target) throw new Error('#app missing');

export default mount(FindBar, { target });
