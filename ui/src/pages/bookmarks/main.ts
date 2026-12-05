import { mount } from 'svelte';
import '../../styles/page.css';
import '../../styles/kit.css';
import { initPageTheme } from '../../lib/theme';
import Manager from './Manager.svelte';

initPageTheme();

const target = document.getElementById('app');
if (!target) throw new Error('#app missing');

export default mount(Manager, { target });
