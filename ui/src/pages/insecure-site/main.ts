import { mount } from 'svelte';
import '../../styles/page.css';
import '../../styles/kit.css';
import { initPageTheme } from '../../lib/theme';
import InsecureSite from './InsecureSite.svelte';

initPageTheme();

const target = document.getElementById('app');
if (!target) throw new Error('#app missing');

export default mount(InsecureSite, { target });
