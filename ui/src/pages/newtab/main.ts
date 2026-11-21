import { mount } from 'svelte';
import '../../styles/page.css';
import './newtab.css';
import './panels.css';
import NewTab from './NewTab.svelte';

const target = document.getElementById('app');
if (!target) throw new Error('#app missing');

export default mount(NewTab, { target });
