import { mount } from 'svelte';
import '../../styles/page.css';
import History from './History.svelte';

const target = document.getElementById('app');
if (!target) throw new Error('#app missing');

export default mount(History, { target });
