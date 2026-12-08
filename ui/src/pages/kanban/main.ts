import { mount } from 'svelte';
import '../../styles/page.css';
import '../../styles/kit.css';
import '../../styles/tones.css';
import { initPageTheme } from '../../lib/theme';
import Kanban from './Kanban.svelte';

initPageTheme();

const target = document.getElementById('app');
if (!target) throw new Error('#app missing');

export default mount(Kanban, { target });
