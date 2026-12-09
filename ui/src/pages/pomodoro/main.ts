import { mount } from 'svelte';
import '../../styles/page.css';
import '../../styles/kit.css';
import './pomodoro.css';
import { initPageTheme } from '../../lib/theme';
import Pomodoro from './Pomodoro.svelte';

initPageTheme();

const target = document.getElementById('app');
if (!target) throw new Error('#app missing');

export default mount(Pomodoro, { target });
