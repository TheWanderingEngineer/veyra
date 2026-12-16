import { mount } from 'svelte';
import '../../styles/page.css';
import '../../styles/kit.css';
import { initPageTheme } from '../../lib/theme';
import Welcome from './Welcome.svelte';

// veyra://welcome/ (ONB-001): a tab page of its own, so it costs nothing to any other page and nothing at all once
// the welcome is done (app/features/welcome/welcome_feature.cc never opens it again).
initPageTheme();
const target = document.getElementById('app');
if (!target) throw new Error('#app missing');

export default mount(Welcome, { target });
