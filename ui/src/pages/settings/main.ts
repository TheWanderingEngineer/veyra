import { mount } from 'svelte';
import '../../styles/page.css';
import { initPageTheme } from '../../lib/theme';
import Settings from './Settings.svelte';

initPageTheme();

const target = document.getElementById('app');
if (!target) throw new Error('#app missing');

export default mount(Settings, { target });
