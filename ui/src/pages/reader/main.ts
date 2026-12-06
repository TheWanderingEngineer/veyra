import { mount } from 'svelte';
import './reader.css';
import Reader from './Reader.svelte';

// The reader keeps its own colors (Light, Sepia, Dark, System; reader.css), also in private windows.
const target = document.getElementById('app');
if (!target) throw new Error('#app missing');

export default mount(Reader, { target });
