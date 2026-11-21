import { mount } from 'svelte';
import '../../styles/page.css';
import Manager from './Manager.svelte';

const target = document.getElementById('app');
if (!target) throw new Error('#app missing');

export default mount(Manager, { target });
